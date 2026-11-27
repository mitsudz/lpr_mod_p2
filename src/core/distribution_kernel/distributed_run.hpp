/**
 * distributed_run.hpp: one search across several ranks (nodes), for any
 * SearchPolicy, any CounterSet, any Transport and either strategy.
 *
 * Every rank calls run_distributed with the same policy and options; rank 0
 * also passes the initial tasks (the root task, or a checkpoint's tasks). On
 * each rank:
 *  1. a Scheduler with an external endpoint runs the rank's worker threads;
 *  2. the calling thread is the rank's driver: it passes incoming messages to
 *     the strategy (strategies.hpp) and calls its step(), every poll_interval,
 *     until the strategy has stopped (the whole search is over);
 *  3. it then closes the scheduler (no_more_tasks), joins it, and sends its
 *     statistics to rank 0 (FINAL); rank 0 merges every rank's.
 *
 * Rank 0 returns the whole search's statistics: exactly those of one
 * single-threaded run, plus whatever `start` counters it was given (a resumed
 * run). Other ranks return their own share.
 *
 * Threads per rank: the driver plus the scheduler's workers. The strategy and
 * the transport are only used by the driver thread.
 **/

#pragma once

#include "../dfs.hpp"
#include "../misc_tooling/counters.hpp"
#include "../parallelism_kernel/scheduler.hpp"
#include "message.hpp"
#include "strategies.hpp"
#include "transport.hpp"

#include <chrono>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <type_traits>
#include <vector>

namespace dfscore {

struct DistributedOptions {
    SchedulerOptions scheduler;                     // Per rank (external_endpoint is set automatically)
    StrategyKind strategy = StrategyKind::Coordinator;
    StrategyOptions strategy_options;
    std::chrono::microseconds poll_interval{100};   // How often the driver looks for messages
};

template <CounterSet Problem>
struct DistributedResult {
    CoreCounters core;       // Rank 0: the whole search; other ranks: their share
    Problem problem;
    StrategyStats strategy;  // Rank 0: summed over ranks
    int ranks = 1;
};

namespace distributed_detail {

template <class S>
class SchedulerNode final : public NodeControl {
public:
    SchedulerNode(S& s, unsigned workers) : s_(s), workers_(workers) {}
    unsigned active_regions() override { return s_.active_regions(); }
    unsigned idle_workers() override { return s_.idle_workers(); }
    unsigned workers() override { return workers_; }
    unsigned pending_tasks() override { return s_.pending_tasks(); }
    bool add_task(Task task, std::string* error) override { return s_.add_task(std::move(task), error); }
    bool request_donation() override { return s_.request_donation(); }
    Donation collect_donation(Task& out) override {
        switch (s_.collect_donation(out)) {
        case S::Donation::NoRequest: return Donation::NoRequest;
        case S::Donation::Waiting: return Donation::Waiting;
        case S::Donation::Received: return Donation::Received;
        case S::Donation::Refused: return Donation::Refused;
        }
        return Donation::NoRequest;
    }

private:
    S& s_;
    unsigned workers_;
};

template <Transport T>
class TransportMessenger final : public Messenger {
public:
    explicit TransportMessenger(T& t) : t_(t) {}
    int rank() const override { return t_.rank(); }
    int size() const override { return t_.size(); }
    void send(int to, const Message& m) override { t_.send(to, encode(m)); }

private:
    T& t_;
};

inline constexpr std::size_t STRATEGY_STAT_FIELDS = 5;

inline void append(std::vector<std::uint64_t>& v, const StrategyStats& s) {
    v.insert(v.end(), {s.requests, s.tasks_received, s.donations, s.refusals, s.token_rounds});
}

inline void add(StrategyStats& into, const std::uint64_t* v) {
    into.requests += v[0];
    into.tasks_received += v[1];
    into.donations += v[2];
    into.refusals += v[3];
    into.token_rounds += v[4];
}

} // namespace distributed_detail

/*
 * Runs this rank's part of the search; see the header comment. Call it as
 * run_distributed<MyCounters>(policy, source, transport, ...). `initial` is
 * used on rank 0 only. `start_core` / `start_problem` (rank 0 only) are added to
 * the merged result, e.g. a resumed checkpoint's statistics.
 */
template <CounterSet Problem, SearchPolicy P, Transport T, class EmitFactory>
DistributedResult<Problem> run_distributed(const P& policy, const PrimeSource& source, T& transport,
                                           std::vector<Task> initial, const DistributedOptions& options,
                                           EmitFactory factory, const CoreCounters& start_core = {},
                                           const Problem& start_problem = {}) {
    SchedulerOptions scheduler_options = options.scheduler;
    scheduler_options.external_endpoint = true;
    RunStats<Problem> stats;
    auto scheduler = make_scheduler(policy, source, scheduler_options, {}, stats, std::move(factory));
    std::thread runner([&]() { scheduler->run(); });

    using S = std::remove_reference_t<decltype(*scheduler)>;
    distributed_detail::SchedulerNode<S> node(*scheduler, scheduler_options.workers);
    distributed_detail::TransportMessenger<T> net(transport);
    auto strategy = make_strategy(options.strategy, node, net, options.strategy_options);
    if (transport.rank() == 0) strategy->start(std::move(initial));

    std::vector<std::pair<int, Message>> finals; // FINALs that arrive early (rank 0)
    auto receive = [&](bool strategy_messages) {
        while (auto incoming = transport.poll()) {
            auto m = decode(incoming->second);
            if (!m) throw std::runtime_error("distributed: undecodable message from rank " + std::to_string(incoming->first));
            if (m->kind == FINAL) finals.emplace_back(incoming->first, std::move(*m));
            else if (strategy_messages) strategy->on_message(incoming->first, *m);
        }
    };
    try {
        while (!strategy->stopped()) {
            receive(true);
            strategy->step();
            if (strategy->stopped()) break;
            std::this_thread::sleep_for(options.poll_interval);
        }
    } catch (...) {
        scheduler->no_more_tasks(); // Let the workers finish what they hold, so the thread can be joined
        runner.join();
        throw;
    }
    scheduler->no_more_tasks();
    runner.join();

    DistributedResult<Problem> result;
    result.ranks = transport.size();
    std::tie(result.core, result.problem) = stats.snapshot();
    result.strategy = strategy->stats();
    {
        Message final_message{FINAL};
        final_message.values = encode_counters(result.core, result.problem);
        distributed_detail::append(final_message.values, result.strategy);
        net.send(0, final_message);
    }
    if (transport.rank() != 0) return result;

    // Rank 0: gather every rank's statistics (including its own, sent above)
    while (static_cast<int>(finals.size()) < transport.size()) {
        receive(false);
        if (static_cast<int>(finals.size()) < transport.size()) std::this_thread::sleep_for(options.poll_interval);
    }
    DistributedResult<Problem> merged;
    merged.ranks = transport.size();
    merged.core = start_core;
    merged.problem = start_problem;
    for (const auto& [from, m] : finals) {
        if (m.values.size() < distributed_detail::STRATEGY_STAT_FIELDS) throw std::runtime_error("distributed: short FINAL");
        std::vector<std::uint64_t> counters(m.values.begin(), m.values.end() - distributed_detail::STRATEGY_STAT_FIELDS);
        CoreCounters core;
        Problem problem;
        if (!decode_counters(counters, core, problem)) {
            throw std::runtime_error("distributed: rank " + std::to_string(from) + " sent counters of another shape");
        }
        merged.core.merge(core);
        merged.problem.merge(problem);
        distributed_detail::add(merged.strategy, m.values.data() + (m.values.size() - distributed_detail::STRATEGY_STAT_FIELDS));
    }
    return merged;
}

} // namespace dfscore
