// test_mpi_transport.cpp: core/mpi_kernel/mpi_transport.hpp under mpirun -np N.
//  - every rank sends M messages of random length (0 .. 20,000 bytes, so both
//    MPI's eager and rendezvous protocols are used) to every rank, itself
//    included; every receiver checks that each sender's messages arrive complete
//    and in the order sent (the per-pair FIFO guarantee);
//  - two transports in sequence do not see each other's messages;
//  - finish() returns on every rank with nothing left in progress.
// Failures are summed over ranks; rank 0 reports.
#include "../core/check.hpp"

#include "core/mpi_kernel/mpi_transport.hpp"
#include "core/distribution_kernel/transport.hpp"

#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <vector>

using namespace dfscore;

static_assert(Transport<MpiTransport>);

namespace {

std::string payload(int from, int to, int sequence, std::size_t length) {
    std::string s = std::to_string(from) + " " + std::to_string(to) + " " + std::to_string(sequence) + " ";
    for (std::size_t i = 0; s.size() < length; ++i) s.push_back(char('a' + (from * 7 + sequence + int(i)) % 26));
    return s;
}

void exchange(int messages, std::uint64_t seed, const std::string& tag) {
    MpiTransport t;
    const int n = t.size(), me = t.rank();
    std::mt19937_64 rng(seed + static_cast<std::uint64_t>(me));
    const char* max_length = std::getenv("MPI_TEST_MAX_LENGTH"); // To isolate eager / rendezvous problems
    std::uniform_int_distribution<std::size_t> length(0, max_length ? std::strtoull(max_length, nullptr, 10) : 20000);
    std::vector<int> next_expected(static_cast<std::size_t>(n), 0);
    std::vector<int> next_to_send(static_cast<std::size_t>(n), 0);
    const long long expected_total = static_cast<long long>(messages) * n;
    long long received = 0, sent = 0;
    bool in_order = true, intact = true;
    while (received < expected_total || sent < expected_total) { // Own last sends may come after the last receive
        // Interleave sending and receiving, as a driver does
        if (sent < expected_total) {
            const int to = static_cast<int>(sent % n);
            const int sequence = next_to_send[static_cast<std::size_t>(to)]++;
            std::string bytes = tag + " " + payload(me, to, sequence, length(rng));
            t.send(to, std::move(bytes));
            ++sent;
        }
        while (auto m = t.poll()) {
            const int from = m->first;
            int f = -1, to = -1, sequence = -1;
            char prefix[16] = {};
            if (std::sscanf(m->second.c_str(), "%15s %d %d %d", prefix, &f, &to, &sequence) != 4 || tag != prefix
                || f != from || to != me) {
                intact = false;
            } else {
                std::size_t prefix_length = tag.size() + 1;
                const std::string body = m->second.substr(prefix_length);
                if (body != payload(f, to, sequence, body.size())) intact = false;
                if (sequence != next_expected[static_cast<std::size_t>(from)]) in_order = false;
                next_expected[static_cast<std::size_t>(from)] = sequence + 1;
            }
            ++received;
        }
    }
    t.finish();
    CHECK(intact);
    CHECK(in_order);
    CHECK(t.sends_in_progress() == 0);
    if (me == 0) std::printf("  %s: %d ranks x %d messages to each rank: %s\n", tag.c_str(), n, messages,
                             intact && in_order ? "intact, in order" : "WRONG");
}

} // namespace

int main(int argc, char** argv) {
    MpiSession session(argc, argv);
    exchange(2000, 1, "first");
    exchange(500, 2, "second"); // A fresh transport: none of "first" may reach it
    int failures = check::failures, total = 0;
    MPI_Allreduce(&failures, &total, 1, MPI_INT, MPI_SUM, MPI_COMM_WORLD);
    int rank = 0;
    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    check::failures = total;
    return rank == 0 ? check::report("test_mpi_transport") : (total ? 1 : 0);
}
