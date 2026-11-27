/**
 * strategies.hpp: how the ranks of a distributed search find work, and how
 * they know the whole search is over. Two interchangeable strategies behind
 * one interface (Strategy), run by distributed_run.hpp:
 *
 * COORDINATOR (lpr's design). Rank 0 also acts as a coordinator with a pool of tasks.
 *  - A node that runs short of work sends WORK_REQUEST to rank 0, and reports
 *    STATUS (regions held, tasks received so far, idle workers) on every change.
 *  - Rank 0 answers requests from the pool (TASKS). When the pool is empty it
 *    sends DONATE_REQUEST to the busiest node (by its last STATUS), which splits
 *    off a region through its scheduler's endpoint and returns it (DONATION), or
 *    refuses (DONATION_REFUSED).
 *  - Termination: rank 0 sends STOP once the pool is empty, no donation is
 *    outstanding, and every rank's latest STATUS says "0 regions, and I have
 *    received every task rank 0 issued to me". That is safe because tasks only
 *    ever travel through rank 0 and messages between two ranks arrive in order:
 *    a node's donation always arrives before the STATUS it sent afterwards.
 *
 * STEALING (decentralised). Every rank is alike.
 *  - A node that runs short of work sends STEAL_REQUEST to a random other rank,
 *    which answers STEAL_REPLY with a region split off by its endpoint, or with
 *    none.
 *  - Termination: Dijkstra-Safra token ring. Only messages carrying tasks
 *    count (requests and empty replies cannot make an idle node busy). Each rank
 *    keeps count = tasks sent - tasks received, and turns black when it receives
 *    a task. A rank passes the token on (to rank + 1) only while passive (holding
 *    no region), adding its count and blackening the token if it is black, then
 *    turns white. Rank 0 starts a round while passive; when the token returns
 *    white, rank 0 is white, and the total count is 0, every rank is passive and
 *    no task is in flight, so rank 0 sends STOP.
 *
 * Both: a node is "short of work" when it holds no region, or when at least
 * request_idle workers have been idle (with nothing pending) for request_delay.
 * At most one request per node is outstanding. Rank 0 starts with the initial
 * tasks (in its pool, or in its own scheduler for STEALING).
 *
 * A strategy sees its node only through NodeControl (the scheduler's endpoint)
 * and Messenger (the transport), so it knows nothing about the problem.
 **/

#pragma once

#include "../task.hpp"
#include "message.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace dfscore {

// The scheduler endpoint operations a strategy may use (adapter in distributed_run.hpp)
class NodeControl {
public:
    enum class Donation { NoRequest, Waiting, Received, Refused };
    virtual ~NodeControl() = default;
    virtual unsigned active_regions() = 0;  // Regions on this node: held, pending, or awaiting collection
    virtual unsigned idle_workers() = 0;
    virtual unsigned workers() = 0;
    virtual unsigned pending_tasks() = 0;
    virtual bool add_task(Task task, std::string* error) = 0;
    virtual bool request_donation() = 0;
    virtual Donation collect_donation(Task& out) = 0;
};

class Messenger {
public:
    virtual ~Messenger() = default;
    virtual int rank() const = 0;
    virtual int size() const = 0;
    virtual void send(int to, const Message& m) = 0;
};

enum MessageKind : std::uint32_t {
    STATUS = 1, WORK_REQUEST, TASKS, DONATE_REQUEST, DONATION, DONATION_REFUSED, // Coordinator
    STEAL_REQUEST, STEAL_REPLY, TOKEN,                                            // Stealing
    STOP, FINAL,                                                                  // Both (FINAL: distributed_run.hpp)
    // The driver's own (distributed_run.hpp: coordinated checkpoints); never passed to a strategy
    PAUSE = 64, PAUSED, LATE, RESUME, EXIT, SIGNAL,
};

struct StrategyOptions {
    unsigned request_idle = 1;                          // Ask for work when this many workers are idle...
    std::chrono::microseconds request_delay{2000};      // ... for this long (or at once when holding nothing)
    std::chrono::milliseconds status_interval{50};      // COORDINATOR: STATUS at least this often
    std::chrono::milliseconds refused_pause{20};        // COORDINATOR: do not ask a refusing node again for this long
    std::chrono::microseconds steal_backoff{500};       // STEALING: wait after an empty reply (randomised up to 2x)
    std::uint64_t seed = 1;
};

// What a strategy counts (summed over ranks by the driver)
struct StrategyStats {
    std::uint64_t requests = 0;        // Work / steal requests sent
    std::uint64_t tasks_received = 0;  // Tasks that arrived at this node
    std::uint64_t donations = 0;       // Regions this node gave away
    std::uint64_t refusals = 0;        // Requests this node answered with nothing
    std::uint64_t token_rounds = 0;    // STEALING, rank 0: termination rounds
};

class Strategy {
public:
    virtual ~Strategy() = default;
    // Rank 0 only: the initial work
    virtual void start(std::vector<Task> initial) = 0;
    virtual void on_message(int from, const Message& m) = 0;
    // Called regularly by the driver
    virtual void step() = 0;
    // STOP has arrived (or been decided here): the search is over everywhere
    virtual bool stopped() const = 0;
    // Rank 0: STOP has been sent or decided (it may not have arrived yet). The
    // driver starts no checkpoint collection after this, since ranks that have
    // stopped would not answer it.
    virtual bool stop_decided() const { return stopped(); }
    // Tasks this strategy holds outside the node's scheduler (e.g. a pool), for checkpoints
    virtual std::vector<Task> held_tasks() const { return {}; }
    virtual const StrategyStats& stats() const = 0;
};

namespace strategy_detail {

using clock = std::chrono::steady_clock;

// "Short of work": nothing held, or enough idle workers with nothing pending for long enough
class Hunger {
public:
    explicit Hunger(const StrategyOptions& o) : options_(o) {}
    bool check(NodeControl& node) {
        if (node.active_regions() == 0) return true;
        const unsigned threshold = std::min(options_.request_idle, node.workers());
        if (threshold == 0 || node.idle_workers() < threshold || node.pending_tasks() > 0) {
            since_.reset();
            return false;
        }
        const auto now = clock::now();
        if (!since_) since_ = now;
        return now - *since_ >= options_.request_delay;
    }
    void reset() { since_.reset(); }

private:
    const StrategyOptions& options_;
    std::optional<clock::time_point> since_;
};

inline void add_all(NodeControl& node, const std::vector<Task>& tasks) {
    for (const Task& t : tasks) {
        std::string why;
        if (!node.add_task(t, &why)) throw std::runtime_error("distributed: a received task does not restore: " + why);
    }
}

} // namespace strategy_detail

// ---------------------------------------------------------------- COORDINATOR

class CoordinatorStrategy final : public Strategy {
public:
    CoordinatorStrategy(NodeControl& node, Messenger& net, StrategyOptions options)
        : node_(node), net_(net), options_(options), hunger_(options_), rng_(options.seed + static_cast<unsigned>(net.rank())) {
        if (net_.rank() == 0) ranks_.resize(static_cast<std::size_t>(net_.size()));
    }

    void start(std::vector<Task> initial) override {
        for (Task& t : initial) pool_.push_back(std::move(t));
    }

    void on_message(int from, const Message& m) override {
        switch (m.kind) {
        // Node role
        case TASKS:
            strategy_detail::add_all(node_, m.tasks);
            received_ += m.tasks.size();
            stats_.tasks_received += m.tasks.size();
            requested_ = false;
            hunger_.reset();
            status_due_ = true;
            break;
        case DONATE_REQUEST:
            if (!donating_ && node_.active_regions() > 0 && node_.request_donation()) {
                donating_ = true;
            } else {
                ++stats_.refusals;
                net_.send(0, Message{DONATION_REFUSED});
                status_due_ = true;
            }
            break;
        case STOP:
            stopped_ = true;
            break;
        // Coordinator role (rank 0)
        case WORK_REQUEST:
            waiting_.push_back(from);
            break;
        case STATUS: {
            Rank& r = ranks_[static_cast<std::size_t>(from)];
            r.known = true;
            r.regions = m.a;
            r.received = m.b;
            r.idle = m.c;
            break;
        }
        case DONATION:
            for (const Task& t : m.tasks) pool_.push_back(t);
            donor_ = -1;
            break;
        case DONATION_REFUSED:
            if (from == donor_) donor_ = -1;
            ranks_[static_cast<std::size_t>(from)].refused_until = strategy_detail::clock::now() + options_.refused_pause;
            break;
        default:
            break;
        }
    }

    void step() override {
        if (stopped_) return;
        node_step();
        if (net_.rank() == 0) coordinator_step();
    }

    bool stopped() const override { return stopped_; }
    bool stop_decided() const override { return stopped_ || stop_sent_; }
    std::vector<Task> held_tasks() const override { return {pool_.begin(), pool_.end()}; }
    const StrategyStats& stats() const override { return stats_; }

private:
    struct Rank {
        bool known = false;
        std::uint64_t regions = 0, received = 0, idle = 0, issued = 0;
        strategy_detail::clock::time_point refused_until{};
    };

    NodeControl& node_;
    Messenger& net_;
    StrategyOptions options_;
    strategy_detail::Hunger hunger_;
    std::mt19937_64 rng_;
    StrategyStats stats_;
    bool stopped_ = false;

    // Node role
    bool requested_ = false, donating_ = false, status_due_ = true;
    std::uint64_t received_ = 0;
    std::uint64_t last_regions_ = UINT64_MAX;
    strategy_detail::clock::time_point last_status_{};

    // Coordinator role
    std::deque<Task> pool_;
    std::deque<int> waiting_;
    std::vector<Rank> ranks_;
    int donor_ = -1;
    bool stop_sent_ = false;

    void node_step() {
        // A donation asked for by rank 0
        if (donating_) {
            Task t;
            const auto d = node_.collect_donation(t);
            if (d == NodeControl::Donation::Received) {
                ++stats_.donations;
                net_.send(0, Message{DONATION, 0, 0, 0, {std::move(t)}, {}});
                donating_ = false;
                status_due_ = true;
            } else if (d == NodeControl::Donation::Refused || d == NodeControl::Donation::NoRequest) {
                ++stats_.refusals;
                net_.send(0, Message{DONATION_REFUSED});
                donating_ = false;
                status_due_ = true;
            }
        }
        // Ask for work
        if (!requested_ && hunger_.check(node_)) {
            ++stats_.requests;
            requested_ = true;
            net_.send(0, Message{WORK_REQUEST});
        }
        // Report (after any donation, so it arrives first)
        const std::uint64_t regions = node_.active_regions();
        const auto now = strategy_detail::clock::now();
        if (status_due_ || regions != last_regions_ || now - last_status_ >= options_.status_interval) {
            net_.send(0, Message{STATUS, regions, received_, node_.idle_workers()});
            last_regions_ = regions;
            last_status_ = now;
            status_due_ = false;
        }
    }

    void coordinator_step() {
        // Serve waiting nodes from the pool
        while (!waiting_.empty() && !pool_.empty()) {
            const int r = waiting_.front();
            waiting_.pop_front();
            ranks_[static_cast<std::size_t>(r)].issued += 1;
            net_.send(r, Message{TASKS, 0, 0, 0, {std::move(pool_.front())}, {}});
            pool_.pop_front();
        }
        const auto now = strategy_detail::clock::now();
        // Pool empty but nodes waiting: ask the busiest node (not itself waiting) for a donation
        if (!waiting_.empty() && pool_.empty() && donor_ < 0) {
            int best = -1;
            std::uint64_t best_regions = 0;
            for (int r = 0; r < net_.size(); ++r) {
                const Rank& rk = ranks_[static_cast<std::size_t>(r)];
                if (!rk.known || rk.regions == 0 || now < rk.refused_until) continue;
                const bool asking = std::find(waiting_.begin(), waiting_.end(), r) != waiting_.end();
                const std::uint64_t score = rk.regions * 2 + (asking ? 0 : 1);
                if (score > best_regions) {
                    best_regions = score;
                    best = r;
                }
            }
            if (best >= 0) {
                donor_ = best;
                net_.send(best, Message{DONATE_REQUEST});
            }
        }
        // Termination
        if (!stop_sent_ && pool_.empty() && donor_ < 0) {
            bool all_done = true;
            for (const Rank& rk : ranks_) {
                if (!rk.known || rk.regions != 0 || rk.received != rk.issued) {
                    all_done = false;
                    break;
                }
            }
            if (all_done) {
                stop_sent_ = true;
                for (int r = 0; r < net_.size(); ++r) net_.send(r, Message{STOP});
            }
        }
    }
};

// ---------------------------------------------------------------- STEALING

class StealingStrategy final : public Strategy {
public:
    StealingStrategy(NodeControl& node, Messenger& net, StrategyOptions options)
        : node_(node), net_(net), options_(options), hunger_(options_), rng_(options.seed * 7919 + static_cast<unsigned>(net.rank())) {}

    void start(std::vector<Task> initial) override { strategy_detail::add_all(node_, initial); }

    void on_message(int from, const Message& m) override {
        switch (m.kind) {
        case STEAL_REQUEST:
            thieves_.push_back(from);
            break;
        case STEAL_REPLY:
            target_ = -1;
            if (!m.tasks.empty()) {
                strategy_detail::add_all(node_, m.tasks);
                count_ -= static_cast<std::int64_t>(m.tasks.size());
                black_ = true;
                stats_.tasks_received += m.tasks.size();
                hunger_.reset();
            } else {
                std::uniform_int_distribution<long long> jitter(options_.steal_backoff.count(), 2 * options_.steal_backoff.count());
                next_steal_ = strategy_detail::clock::now() + std::chrono::microseconds(jitter(rng_));
            }
            break;
        case TOKEN:
            token_ = Token{static_cast<std::int64_t>(m.a), m.b != 0};
            break;
        case STOP:
            stopped_ = true;
            break;
        default:
            break;
        }
    }

    void step() override {
        if (stopped_) return;
        const int n = net_.size();
        // Answer thieves, one donation at a time
        if (donating_) {
            Task t;
            const auto d = node_.collect_donation(t);
            if (d == NodeControl::Donation::Received) {
                ++stats_.donations;
                ++count_;
                net_.send(thieves_.front(), Message{STEAL_REPLY, 0, 0, 0, {std::move(t)}, {}});
                thieves_.pop_front();
                donating_ = false;
            } else if (d != NodeControl::Donation::Waiting) {
                reply_empty();
                donating_ = false;
            }
        }
        while (!donating_ && !thieves_.empty()) {
            if (node_.active_regions() > 0 && node_.request_donation()) {
                donating_ = true;
            } else {
                reply_empty();
            }
        }
        // Steal
        if (n > 1 && target_ < 0 && strategy_detail::clock::now() >= next_steal_ && hunger_.check(node_)) {
            std::uniform_int_distribution<int> pick(0, n - 2);
            int v = pick(rng_);
            if (v >= net_.rank()) ++v; // Any rank but this one
            target_ = v;
            ++stats_.requests;
            net_.send(v, Message{STEAL_REQUEST});
        }
        // Termination (Dijkstra-Safra), only while passive
        const bool passive = node_.active_regions() == 0 && !donating_;
        if (!passive) return;
        if (net_.rank() == 0 && !token_ && !token_out_) {
            start_round();
        } else if (token_) {
            const Token t = *token_;
            token_.reset();
            if (net_.rank() == 0) {
                token_out_ = false;
                if (!t.black && !black_ && t.count + count_ == 0) {
                    stopped_ = true;
                    for (int r = 0; r < n; ++r) net_.send(r, Message{STOP});
                } else {
                    start_round();
                }
            } else {
                net_.send((net_.rank() + 1) % n,
                          Message{TOKEN, static_cast<std::uint64_t>(t.count + count_), (t.black || black_) ? 1u : 0u});
                black_ = false;
            }
        }
    }

    bool stopped() const override { return stopped_; }
    const StrategyStats& stats() const override { return stats_; }

private:
    struct Token {
        std::int64_t count;
        bool black;
    };

    NodeControl& node_;
    Messenger& net_;
    StrategyOptions options_;
    strategy_detail::Hunger hunger_;
    std::mt19937_64 rng_;
    StrategyStats stats_;
    bool stopped_ = false;

    std::deque<int> thieves_;
    bool donating_ = false;
    int target_ = -1;                              // Rank asked for work, or -1
    strategy_detail::clock::time_point next_steal_{};
    std::int64_t count_ = 0;                       // Tasks sent - tasks received
    bool black_ = false;
    std::optional<Token> token_;                   // Held here
    bool token_out_ = false;                       // Rank 0: a round is in progress

    void reply_empty() {
        ++stats_.refusals;
        net_.send(thieves_.front(), Message{STEAL_REPLY});
        thieves_.pop_front();
    }

    void start_round() {
        ++stats_.token_rounds;
        black_ = false;
        token_out_ = true;
        net_.send(1 % net_.size(), Message{TOKEN, 0, 0});
    }
};

enum class StrategyKind { Coordinator, Stealing };

inline std::unique_ptr<Strategy> make_strategy(StrategyKind kind, NodeControl& node, Messenger& net, StrategyOptions options) {
    if (kind == StrategyKind::Coordinator) return std::make_unique<CoordinatorStrategy>(node, net, options);
    return std::make_unique<StealingStrategy>(node, net, options);
}

} // namespace dfscore
