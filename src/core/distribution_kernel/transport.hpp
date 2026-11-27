/**
 * transport.hpp: how the ranks of a distributed search exchange messages.
 *
 * The protocols (strategies.hpp) only need this:
 *
 *   rank()            this process's number, 0 .. size() - 1
 *   size()            the number of ranks
 *   send(to, bytes)   queue a message to rank `to` (it may be this rank);
 *                     never blocks for long and never fails silently
 *   poll()            the next message that has arrived, as (from, bytes), or nullopt
 *
 * with one guarantee: messages from one rank to another arrive in the order
 * they were sent (MPI's non-overtaking rule). Messages may take any time to
 * arrive. Only one thread per rank (its driver) calls send and poll.
 *
 * Implementations:
 *  - InProcessTransport (here): the ranks are threads of one process sharing an
 *    InProcessNetwork. With a latency range, every message is delayed by a random
 *    amount, while each (sender, receiver) pair stays in order. Used to test the
 *    protocols exhaustively without MPI, and under ThreadSanitizer.
 *  - MpiTransport (mpi_kernel/, later): the only code that includes <mpi.h>.
 **/

#pragma once

#include <atomic>
#include <chrono>
#include <concepts>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace dfscore {

template <class T>
concept Transport = requires(T& t, const T& ct, int to, std::string bytes) {
    { ct.rank() } -> std::convertible_to<int>;
    { ct.size() } -> std::convertible_to<int>;
    t.send(to, std::move(bytes));
    { t.poll() } -> std::same_as<std::optional<std::pair<int, std::string>>>;
};

/*
 * The shared state of n in-process ranks: one inbox per receiver, holding one
 * queue per sender (so per-pair order is kept even with random delays).
 */
class InProcessNetwork {
public:
    using clock = std::chrono::steady_clock;

    // latency: each message becomes visible after a uniform random delay in [min, max]
    explicit InProcessNetwork(int ranks, std::chrono::microseconds min_latency = {},
                              std::chrono::microseconds max_latency = {}, std::uint64_t seed = 1)
        : inboxes_(static_cast<std::size_t>(ranks)), min_(min_latency), max_(max_latency), rng_(seed) {
        if (ranks < 1) throw std::invalid_argument("InProcessNetwork: at least one rank");
        if (max_latency < min_latency) throw std::invalid_argument("InProcessNetwork: bad latency range");
        for (auto& inbox : inboxes_) inbox.from.resize(static_cast<std::size_t>(ranks));
    }

    int size() const { return static_cast<int>(inboxes_.size()); }

    void send(int from, int to, std::string bytes) {
        if (to < 0 || to >= size()) throw std::out_of_range("InProcessNetwork: no such rank");
        Inbox& inbox = inboxes_[static_cast<std::size_t>(to)];
        std::lock_guard<std::mutex> lock(inbox.mutex);
        auto& queue = inbox.from[static_cast<std::size_t>(from)];
        clock::time_point at = clock::now() + delay();
        if (!queue.empty() && at < queue.back().at) at = queue.back().at; // Keep this pair in order
        queue.push_back({at, std::move(bytes)});
        sent_.fetch_add(1, std::memory_order_relaxed);
    }

    std::optional<std::pair<int, std::string>> poll(int rank) {
        Inbox& inbox = inboxes_[static_cast<std::size_t>(rank)];
        std::lock_guard<std::mutex> lock(inbox.mutex);
        const auto now = clock::now();
        const int n = size();
        for (int k = 0; k < n; ++k) { // Round robin over senders, so none is starved
            const int from = (inbox.next + k) % n;
            auto& queue = inbox.from[static_cast<std::size_t>(from)];
            if (!queue.empty() && queue.front().at <= now) {
                std::string bytes = std::move(queue.front().bytes);
                queue.pop_front();
                inbox.next = (from + 1) % n;
                return std::make_pair(from, std::move(bytes));
            }
        }
        return std::nullopt;
    }

    std::uint64_t messages_sent() const { return sent_.load(std::memory_order_relaxed); }

private:
    struct Pending {
        clock::time_point at;
        std::string bytes;
    };
    struct Inbox {
        std::mutex mutex;
        std::vector<std::deque<Pending>> from;
        int next = 0;
    };
    std::vector<Inbox> inboxes_;
    std::chrono::microseconds min_, max_;
    std::mutex rng_mutex_;
    std::mt19937_64 rng_;
    std::atomic<std::uint64_t> sent_{0};

    clock::duration delay() {
        if (max_.count() == 0) return {};
        std::lock_guard<std::mutex> lock(rng_mutex_);
        std::uniform_int_distribution<long long> d(min_.count(), max_.count());
        return std::chrono::microseconds(d(rng_));
    }
};

// One rank's view of an InProcessNetwork
class InProcessTransport {
public:
    InProcessTransport(InProcessNetwork& network, int rank) : network_(&network), rank_(rank) {}
    int rank() const { return rank_; }
    int size() const { return network_->size(); }
    void send(int to, std::string bytes) { network_->send(rank_, to, std::move(bytes)); }
    std::optional<std::pair<int, std::string>> poll() { return network_->poll(rank_); }

private:
    InProcessNetwork* network_;
    int rank_;
};

static_assert(Transport<InProcessTransport>);

} // namespace dfscore
