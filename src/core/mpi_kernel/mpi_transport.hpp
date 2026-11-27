/**
 * mpi_transport.hpp: the Transport (distribution_kernel/transport.hpp) over MPI.
 * The only file in src/core that includes <mpi.h>; everything else in the
 * distribution layer is tested without MPI (InProcessTransport).
 *
 * Shape (as in lpr's mpi_comm.hpp): one rank per node; only the thread that
 * initialised MPI (the rank's driver, run_distributed) calls MPI, so the
 * thread level needed is MPI_THREAD_FUNNELED. Worker threads never touch MPI.
 *
 *   MpiSession session(argc, argv);   // MPI_Init_thread .. MPI_Finalize (RAII)
 *   {
 *       MpiTransport transport;       // a duplicate of MPI_COMM_WORLD, one per run
 *       run_distributed<...>(..., transport, ...);
 *       transport.finish();           // every rank, before the transport goes
 *   }
 *
 * send: MPI_Isend of the bytes, kept alive until MPI_Test reports the send
 *   complete (completed sends are reaped on every send and poll). A message to
 *   this rank itself goes through a local queue.
 * poll: MPI_Iprobe(ANY_SOURCE), then MPI_Recv of exactly that message.
 * Order: MPI's non-overtaking rule (two messages from one sender to one
 *   receiver, same communicator and tag, are received in the order sent) is
 *   exactly the per-pair FIFO guarantee the protocols rely on.
 * finish: completes every send while still receiving (so a peer's large,
 *   rendezvous-mode send to this rank can complete), then waits at a
 *   non-blocking barrier, still receiving, so no rank finalises while another
 *   is still sending to it. Messages that arrive then are dropped: by the time
 *   a rank calls finish, the search is over and nothing it could receive matters.
 * abort: MPI_Abort, ending every rank (a dead or failed rank must not leave
 *   the others waiting until the time limit).
 **/

#pragma once

#include <mpi.h>

#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

namespace dfscore {

class MpiSession {
public:
    MpiSession(int& argc, char**& argv) {
        int provided = 0;
        if (MPI_Init_thread(&argc, &argv, MPI_THREAD_FUNNELED, &provided) != MPI_SUCCESS) {
            throw std::runtime_error("MPI_Init_thread failed");
        }
        if (provided < MPI_THREAD_FUNNELED) {
            std::fprintf(stderr, "mpi: the MPI library only provides thread level %d (need FUNNELED)\n", provided);
            MPI_Abort(MPI_COMM_WORLD, 1);
        }
    }
    ~MpiSession() { MPI_Finalize(); }
    MpiSession(const MpiSession&) = delete;
    MpiSession& operator=(const MpiSession&) = delete;
};

class MpiTransport {
public:
    // Collective: every rank of `base` constructs one together. The transport uses
    // its own duplicate of `base`, so nothing left over from an earlier run (a late
    // request, say) can reach a later one.
    explicit MpiTransport(MPI_Comm base = MPI_COMM_WORLD) {
        check(MPI_Comm_dup(base, &comm_), "MPI_Comm_dup");
        MPI_Comm_rank(comm_, &rank_);
        MPI_Comm_size(comm_, &size_);
    }
    ~MpiTransport() { MPI_Comm_free(&comm_); }
    MpiTransport(const MpiTransport&) = delete;
    MpiTransport& operator=(const MpiTransport&) = delete;

    int rank() const { return rank_; }
    int size() const { return size_; }

    void send(int to, std::string bytes) {
        if (to < 0 || to >= size_) throw std::out_of_range("MpiTransport: no such rank");
        if (bytes.size() > static_cast<std::size_t>(INT_MAX)) throw std::length_error("MpiTransport: message too long");
        if (to == rank_) {
            self_.push_back(std::move(bytes));
            return;
        }
        sends_.emplace_back();
        Outgoing& out = sends_.back();
        out.bytes = std::move(bytes);
        check(MPI_Isend(out.bytes.data(), static_cast<int>(out.bytes.size()), MPI_BYTE, to, TAG, comm_, &out.request),
              "MPI_Isend");
        ++sent_;
        reap();
    }

    std::optional<std::pair<int, std::string>> poll() {
        reap();
        if (!self_.empty()) {
            std::string bytes = std::move(self_.front());
            self_.pop_front();
            return std::make_pair(rank_, std::move(bytes));
        }
        return receive();
    }

    // Every rank calls this once, after the search, before the MpiSession ends
    void finish() {
        while (!sends_.empty()) {
            while (receive()) {} // Drop: the search is over
            reap();
        }
        MPI_Request barrier;
        check(MPI_Ibarrier(comm_, &barrier), "MPI_Ibarrier");
        for (int done = 0; !done;) {
            while (receive()) {}
            check(MPI_Test(&barrier, &done, MPI_STATUS_IGNORE), "MPI_Test");
        }
        while (receive()) {}
    }

    [[noreturn]] void abort(int code) {
        MPI_Abort(comm_, code);
        std::abort();
    }

    std::uint64_t messages_sent() const { return sent_; }
    std::size_t sends_in_progress() const { return sends_.size(); }

private:
    static constexpr int TAG = 1;
    struct Outgoing {
        std::string bytes;
        MPI_Request request = MPI_REQUEST_NULL;
    };

    MPI_Comm comm_ = MPI_COMM_NULL;
    int rank_ = 0, size_ = 1;
    std::deque<Outgoing> sends_; // deque: elements never move, so the buffers stay put
    std::deque<std::string> self_;
    std::uint64_t sent_ = 0;

    static void check(int code, const char* what) {
        if (code != MPI_SUCCESS) throw std::runtime_error(std::string("MpiTransport: ") + what + " failed");
    }

    // Test every send (which also drives MPI's progress), then free the completed
    // ones at the front. A completed request becomes MPI_REQUEST_NULL, which tests
    // as complete, so one completed behind an incomplete one is freed later.
    void reap() {
        for (Outgoing& out : sends_) {
            int done = 0;
            check(MPI_Test(&out.request, &done, MPI_STATUS_IGNORE), "MPI_Test");
        }
        while (!sends_.empty() && sends_.front().request == MPI_REQUEST_NULL) sends_.pop_front();
    }

    std::optional<std::pair<int, std::string>> receive() {
        int flag = 0;
        MPI_Status status;
        check(MPI_Iprobe(MPI_ANY_SOURCE, TAG, comm_, &flag, &status), "MPI_Iprobe");
        if (!flag) return std::nullopt;
        int count = 0;
        check(MPI_Get_count(&status, MPI_BYTE, &count), "MPI_Get_count");
        std::string bytes(static_cast<std::size_t>(count), '\0');
        check(MPI_Recv(bytes.data(), count, MPI_BYTE, status.MPI_SOURCE, TAG, comm_, MPI_STATUS_IGNORE), "MPI_Recv");
        return std::make_pair(status.MPI_SOURCE, std::move(bytes));
    }
};

} // namespace dfscore
