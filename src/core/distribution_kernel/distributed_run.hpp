/**
 * distributed_run.hpp: one search across several ranks (nodes), for any
 * SearchPolicy, any CounterSet, any Transport and either strategy, with
 * coordinated checkpoints.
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
 * COORDINATED CHECKPOINTS (DistributedControl). Rank 0 collects the state of
 * the whole search every checkpoint_interval, and when a stop signal reaches
 * any rank (that rank reports SIGNAL; rank 0 alone acts). A collection:
 *  - rank 0 sends PAUSE to every rank (itself included), and stops stepping its
 *    strategy at once (so it cannot decide STOP while ranks are pausing);
 *  - on PAUSE a rank stops running its strategy, pauses its scheduler, and
 *    answers PAUSED with its remaining tasks (Scheduler::remaining_tasks, each
 *    checked by replay; plus the strategy's held_tasks, e.g. rank 0's pool),
 *    its statistics, and for every peer the number of tasks it has sent to it
 *    and received from it. While paused it sends nothing else, and keeps
 *    every message that arrives for after the collection;
 *  - a task can be in transit at the cut: sent by a rank before its pause,
 *    arriving after the receiver's. Every message carries its sender's epoch
 *    (collections finished); a paused rank receiving one of its own epoch
 *    copies its tasks to rank 0 (LATE). From the counts rank 0 knows exactly
 *    how many such tasks exist (sum over pairs of sent - received), and waits
 *    for all of them (pairs keep their order, so each arrives);
 *  - rank 0 then holds every region of the search exactly once: it checks them
 *    disjoint, hands the state (tasks, summed statistics plus `start`) to
 *    control.save, and sends RESUME (each rank delivers the messages it kept,
 *    in order, and carries on) or, after a signal, EXIT (each rank abandons its
 *    regions and returns Interrupted).
 * The state is that of a single-node checkpoint, so it can be resumed by any
 * number of ranks, or by one node without MPI. Nothing in a collection
 * depends on the strategy except held_tasks(), and stop_decided(), which keeps
 * rank 0 from starting a collection that ranks already stopping would not answer.
 *
 * Threads per rank: the driver plus the scheduler's workers. The strategy and
 * the transport are only used by the driver thread.
 **/

#pragma once

#include "../dfs.hpp"
#include "../misc_tooling/counters.hpp"
#include "../parallelism_kernel/run_control.hpp"
#include "../parallelism_kernel/scheduler.hpp"
#include "message.hpp"
#include "strategies.hpp"
#include "transport.hpp"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <functional>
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

// The state of the whole search at a collection's cut (rank 0)
template <CounterSet Problem>
struct CollectedState {
    CoreCounters core;        // Includes the run's start counters
    Problem problem;
    std::vector<Task> tasks;  // Every region still to do, each once
    bool complete = false;    // The final state of a finished search (no tasks)
};

template <CounterSet Problem>
struct DistributedControl {
    // Rank 0: save a collected state (e.g. as a Checkpoint); false with a reason on
    // failure. Without it, no collections happen (and signals are not watched).
    std::function<bool(const CollectedState<Problem>&, std::string&)> save;
    std::chrono::milliseconds checkpoint_interval{0}; // 0: only on a stop signal (and at the end)
    bool watch_signals = true;                        // stop_signals::requested() on any rank stops the run
    bool save_final = true;                           // Also save the finished state (complete, no tasks)
    std::chrono::milliseconds pause_timeout{120000};  // How long a rank waits for its workers to stop
};

// One rank's share of a run, for judging the balance (DistributedResult::per_rank)
struct RankReport {
    unsigned workers = 0;
    std::uint64_t run_ns = 0;      // This rank's run, from start to the end of the search
    std::uint64_t starved_ns = 0;  // Time with no work on the rank at all (every worker idle, nothing pending)
    CoreCounters core;             // Its counters in this run (worker_idle_ns: summed over its workers)
    StrategyStats strategy;
};

template <CounterSet Problem>
struct DistributedResult {
    CoreCounters core;       // Rank 0: the whole search; other ranks: their share
    Problem problem;
    StrategyStats strategy;  // Rank 0: summed over ranks
    int ranks = 1;
    RunStatus status = RunStatus::Complete;
    std::uint64_t collections = 0;   // Rank 0: states saved (including the final one)
    std::uint64_t late_tasks = 0;    // Rank 0: tasks caught in transit at collections' cuts
    std::vector<std::string> warnings;
    std::vector<RankReport> per_rank; // Rank 0, finished runs: every rank's share, by rank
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

// Sends through the transport, stamping the epoch and counting the tasks of
// strategy messages per destination (the driver's PAUSED and LATE carry copies)
template <Transport T>
class TransportMessenger final : public Messenger {
public:
    TransportMessenger(T& t, const std::uint64_t& epoch) : t_(t), epoch_(epoch), sent_(static_cast<std::size_t>(t.size()), 0) {}
    int rank() const override { return t_.rank(); }
    int size() const override { return t_.size(); }
    void send(int to, const Message& m) override {
        Message stamped = m;
        stamped.epoch = epoch_;
        if (m.kind < PAUSE) sent_[static_cast<std::size_t>(to)] += m.tasks.size(); // Strategy messages only
        t_.send(to, encode(stamped));
    }
    const std::vector<std::uint64_t>& tasks_sent() const { return sent_; }

private:
    T& t_;
    const std::uint64_t& epoch_;
    std::vector<std::uint64_t> sent_;
};

inline constexpr std::size_t STRATEGY_STAT_FIELDS = 5;
inline constexpr std::size_t RANK_FIELDS = 3; // workers, run_ns, starved_ns, after the strategy statistics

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

template <CounterSet Problem>
std::size_t counter_fields() {
    return encode_counters(CoreCounters{}, Problem{}).size();
}

template <CounterSet Problem>
void merge_values(const std::vector<std::uint64_t>& values, std::size_t from, CoreCounters& core, Problem& problem,
                  int rank) {
    const std::size_t fields = counter_fields<Problem>();
    if (values.size() < from + fields) throw std::runtime_error("distributed: short statistics from rank " + std::to_string(rank));
    std::vector<std::uint64_t> counters(values.begin() + static_cast<std::ptrdiff_t>(from),
                                        values.begin() + static_cast<std::ptrdiff_t>(from + fields));
    CoreCounters c;
    Problem p;
    if (!decode_counters(counters, c, p)) {
        throw std::runtime_error("distributed: rank " + std::to_string(rank) + " sent counters of another shape");
    }
    core.merge(c);
    problem.merge(p);
}

// The core counters alone of one rank's statistics (checked by merge_values)
template <CounterSet Problem>
CoreCounters core_part(const std::vector<std::uint64_t>& values) {
    std::vector<std::uint64_t> counters(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(counter_fields<Problem>()));
    CoreCounters c;
    Problem p;
    decode_counters(counters, c, p);
    return c;
}

} // namespace distributed_detail

/*
 * Runs this rank's part of the search; see the header comment. Call it as
 * run_distributed<MyCounters>(policy, source, transport, ...). `initial` is
 * used on rank 0 only. `start_core` / `start_problem` (rank 0 only) are added to
 * the merged result, e.g. a resumed checkpoint's statistics. `control`
 * (rank 0's save is the one that matters) enables coordinated checkpoints.
 */
template <CounterSet Problem, SearchPolicy P, Transport T, class EmitFactory>
DistributedResult<Problem> run_distributed(const P& policy, const PrimeSource& source, T& transport,
                                           std::vector<Task> initial, const DistributedOptions& options,
                                           EmitFactory factory, const CoreCounters& start_core = {},
                                           const Problem& start_problem = {},
                                           const DistributedControl<Problem>& control = {}) {
    using clock = std::chrono::steady_clock;
    const int n = transport.size();
    const int me = transport.rank();
    const bool root = me == 0;

    SchedulerOptions scheduler_options = options.scheduler;
    scheduler_options.external_endpoint = true;
    RunStats<Problem> stats;
    auto scheduler = make_scheduler(policy, source, scheduler_options, {}, stats, std::move(factory));
    std::thread runner([&]() { scheduler->run(); });

    using S = std::remove_reference_t<decltype(*scheduler)>;
    distributed_detail::SchedulerNode<S> node(*scheduler, scheduler_options.workers);
    std::uint64_t epoch = 0; // Collections this rank has finished
    distributed_detail::TransportMessenger<T> net(transport, epoch);
    auto strategy = make_strategy(options.strategy, node, net, options.strategy_options);
    if (root) strategy->start(std::move(initial));

    DistributedResult<Problem> result;
    result.ranks = n;
    std::vector<std::uint64_t> received(static_cast<std::size_t>(n), 0); // Tasks received per sender
    auto deliver = [&](int from, const Message& m) {
        received[static_cast<std::size_t>(from)] += m.tasks.size();
        strategy->on_message(from, m);
    };

    // This rank's collection state
    bool paused = false, exiting = false, saved_on_exit = false, signal_reported = false;
    std::vector<std::pair<int, Message>> kept; // Arrived while paused, for after the collection
    // Rank 0's
    const bool collecting_enabled = root && static_cast<bool>(control.save);
    bool collecting = false, exit_after = false, signal_seen = false;
    int reports = 0;
    std::vector<Task> gathered;
    CoreCounters gathered_core;
    Problem gathered_problem;
    std::vector<std::uint64_t> pair_sent(static_cast<std::size_t>(n) * n, 0), pair_received(pair_sent.size(), 0);
    std::uint64_t late_expected = 0, late_received = 0;
    bool late_known = false, stall_reported = false;
    clock::time_point collection_started{};
    auto next_collection = clock::now() + control.checkpoint_interval;

    std::vector<std::pair<int, Message>> finals; // FINALs that arrive early (rank 0)

    // Balance: time with no work at all on this rank (sampled once per loop, outside collections)
    const auto run_started = clock::now();
    auto last_sample = run_started;
    std::uint64_t starved_ns = 0;

    auto pause_here = [&]() {
        while (true) {
            const auto p = scheduler->pause(control.pause_timeout);
            if (p == S::PauseResult::Paused) break;
            if (p == S::PauseResult::SearchFinishing) throw std::logic_error("distributed: a worker exited during the search");
            result.warnings.push_back("rank " + std::to_string(me) + ": workers slow to pause; retrying");
        }
        std::vector<Task> tasks;
        std::string error;
        if (!scheduler->remaining_tasks(tasks, error)) throw std::runtime_error("distributed: remaining tasks: " + error);
        for (Task& t : strategy->held_tasks()) tasks.push_back(std::move(t));
        const auto [core, problem] = stats.snapshot();
        Message reply{PAUSED, 0, 0, 0, std::move(tasks), encode_counters(core, problem)};
        const auto& sent = net.tasks_sent();
        reply.values.insert(reply.values.end(), sent.begin(), sent.end());
        reply.values.insert(reply.values.end(), received.begin(), received.end());
        net.send(0, reply);
        paused = true;
    };

    auto handle = [&](int from, Message m) {
        switch (m.kind) {
        case FINAL:
            finals.emplace_back(from, std::move(m));
            return;
        case PAUSE:
            pause_here();
            return;
        case RESUME:
            ++epoch;
            paused = false;
            scheduler->resume();
            for (auto& [f, k] : kept) deliver(f, k);
            kept.clear();
            return;
        case EXIT:
            ++epoch;
            exiting = true;
            saved_on_exit = m.a != 0;
            return;
        case SIGNAL:
            signal_seen = true;
            return;
        case PAUSED: {
            if (!collecting) throw std::logic_error("distributed: PAUSED outside a collection");
            ++reports;
            for (Task& t : m.tasks) gathered.push_back(std::move(t));
            distributed_detail::merge_values(m.values, 0, gathered_core, gathered_problem, from);
            const std::size_t at = distributed_detail::counter_fields<Problem>();
            if (m.values.size() != at + 2 * static_cast<std::size_t>(n)) throw std::runtime_error("distributed: bad PAUSED");
            for (int j = 0; j < n; ++j) {
                pair_sent[static_cast<std::size_t>(from) * n + j] = m.values[at + j];             // from -> j
                pair_received[static_cast<std::size_t>(j) * n + from] = m.values[at + n + j];     // j -> from, as seen by from
            }
            return;
        }
        case LATE:
            if (!collecting) throw std::logic_error("distributed: LATE outside a collection");
            late_received += m.tasks.size();
            for (Task& t : m.tasks) gathered.push_back(std::move(t));
            return;
        default:
            break;
        }
        // A strategy message
        if (paused || exiting) {
            if (!m.tasks.empty() && m.epoch == epoch && paused) net.send(0, Message{LATE, 0, 0, 0, m.tasks, {}});
            kept.emplace_back(from, std::move(m));
            return;
        }
        deliver(from, m);
    };

    auto receive = [&]() {
        while (auto incoming = transport.poll()) {
            auto m = decode(incoming->second);
            if (!m) throw std::runtime_error("distributed: undecodable message from rank " + std::to_string(incoming->first));
            handle(incoming->first, std::move(*m));
            if (exiting) return;
        }
    };

    // Rank 0: start, then finish, collections
    auto collection_step = [&]() {
        if (!collecting_enabled) return;
        const auto now = clock::now();
        if (!collecting) {
            const bool due = control.checkpoint_interval.count() > 0 && now >= next_collection;
            if ((due || signal_seen) && !strategy->stop_decided()) {
                collecting = true;
                exit_after = signal_seen;
                reports = 0;
                gathered.clear();
                gathered_core = start_core;
                gathered_problem = start_problem;
                late_expected = late_received = 0;
                late_known = false;
                stall_reported = false;
                collection_started = now;
                for (int r = 0; r < n; ++r) net.send(r, Message{PAUSE});
            }
            return;
        }
        if (!stall_reported && now - collection_started > std::chrono::seconds(10)) { // Diagnostic only
            stall_reported = true;
            std::fprintf(stderr, "distributed: collection stalled for 10 s: %d of %d ranks paused, late tasks %llu of %llu%s\n",
                         reports, n, (unsigned long long)late_received, (unsigned long long)late_expected,
                         late_known ? "" : " (expected not yet known)");
            for (int i = 0; i < n && reports == n; ++i) {
                for (int j = 0; j < n; ++j) {
                    const std::size_t k = static_cast<std::size_t>(i) * n + j;
                    if (pair_sent[k] != pair_received[k]) {
                        std::fprintf(stderr, "  %d -> %d: sent %llu, received %llu\n", i, j,
                                     (unsigned long long)pair_sent[k], (unsigned long long)pair_received[k]);
                    }
                }
            }
        }
        if (reports < n) return;
        if (!late_known) {
            for (std::size_t k = 0; k < pair_sent.size(); ++k) {
                if (pair_received[k] > pair_sent[k]) throw std::logic_error("distributed: a rank received more tasks than were sent to it");
                late_expected += pair_sent[k] - pair_received[k];
            }
            late_known = true;
        }
        if (late_received < late_expected) return;
        if (late_received > late_expected) throw std::logic_error("distributed: more late tasks than in transit");
        result.late_tasks += late_received;
        CollectedState<Problem> state{gathered_core, gathered_problem, std::move(gathered), false};
        gathered.clear();
        std::string error;
        bool ok = tasks_disjoint(state.tasks, &error);
        if (!ok) error = "collected tasks overlap: " + error;
        else ok = control.save(state, error);
        if (ok) ++result.collections;
        else result.warnings.push_back("checkpoint not saved: " + error);
        collecting = false;
        next_collection = clock::now() + control.checkpoint_interval;
        if (exit_after || signal_seen) { // A signal during the collection ends the run here too
            for (int r = 0; r < n; ++r) net.send(r, Message{EXIT, ok ? 1u : 0u});
            result.core = state.core;
            result.problem = state.problem;
        } else {
            for (int r = 0; r < n; ++r) net.send(r, Message{RESUME});
        }
    };

    try {
        while (true) {
            receive();
            if (exiting) break;
            // Rank 0 stops stepping as soon as it starts a collection, not only once its
            // own PAUSE arrives (which the transport may delay): otherwise it could
            // decide STOP in between, and a rank already paused would keep that STOP
            // for after a collection that never ends.
            if (!paused && !collecting) {
                strategy->step();
                if (strategy->stopped()) break;
            }
            if (control.watch_signals && stop_signals::requested() && !signal_reported) {
                signal_reported = true;
                if (root) signal_seen = true;
                else net.send(0, Message{SIGNAL});
            }
            collection_step();
            std::this_thread::sleep_for(options.poll_interval);
            const auto now = clock::now();
            if (!paused && node.active_regions() == 0) {
                starved_ns += static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(now - last_sample).count());
            }
            last_sample = now;
        }
    } catch (...) {
        if (paused) scheduler->abandon();
        else scheduler->no_more_tasks(); // Let the workers finish what they hold, so the thread can be joined
        runner.join();
        throw;
    }

    if (exiting) { // A collection ended the run: its state holds what is left
        scheduler->abandon();
        runner.join();
        result.status = saved_on_exit ? RunStatus::Interrupted : RunStatus::InterruptedUnsaved;
        result.strategy = strategy->stats();
        if (!root) std::tie(result.core, result.problem) = stats.snapshot();
        return result;
    }

    scheduler->no_more_tasks();
    runner.join();
    std::tie(result.core, result.problem) = stats.snapshot();
    result.strategy = strategy->stats();
    {
        Message final_message{FINAL};
        final_message.values = encode_counters(result.core, result.problem);
        distributed_detail::append(final_message.values, result.strategy);
        const auto run_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(clock::now() - run_started).count();
        final_message.values.insert(final_message.values.end(),
                                    {std::uint64_t{scheduler_options.workers}, static_cast<std::uint64_t>(run_ns), starved_ns});
        net.send(0, final_message);
    }
    if (!root) return result;

    // Rank 0: gather every rank's statistics (including its own, sent above)
    while (static_cast<int>(finals.size()) < n) {
        while (auto incoming = transport.poll()) {
            auto m = decode(incoming->second);
            if (!m) throw std::runtime_error("distributed: undecodable message from rank " + std::to_string(incoming->first));
            if (m->kind == FINAL) finals.emplace_back(incoming->first, std::move(*m));
        }
        if (static_cast<int>(finals.size()) < n) std::this_thread::sleep_for(options.poll_interval);
    }
    DistributedResult<Problem> merged;
    merged.ranks = n;
    merged.core = start_core;
    merged.problem = start_problem;
    merged.collections = result.collections;
    merged.late_tasks = result.late_tasks;
    merged.warnings = result.warnings;
    merged.per_rank.resize(static_cast<std::size_t>(n));
    const std::size_t at = distributed_detail::counter_fields<Problem>();
    for (const auto& [from, m] : finals) {
        if (m.values.size() != at + distributed_detail::STRATEGY_STAT_FIELDS + distributed_detail::RANK_FIELDS) {
            throw std::runtime_error("distributed: bad FINAL from rank " + std::to_string(from));
        }
        distributed_detail::merge_values(m.values, 0, merged.core, merged.problem, from);
        RankReport& report = merged.per_rank[static_cast<std::size_t>(from)];
        report.core = distributed_detail::core_part<Problem>(m.values);
        distributed_detail::add(report.strategy, m.values.data() + at);
        distributed_detail::add(merged.strategy, m.values.data() + at);
        const std::uint64_t* rank_fields = m.values.data() + at + distributed_detail::STRATEGY_STAT_FIELDS;
        report.workers = static_cast<unsigned>(rank_fields[0]);
        report.run_ns = rank_fields[1];
        report.starved_ns = rank_fields[2];
    }
    if (collecting_enabled && control.save_final) {
        CollectedState<Problem> state{merged.core, merged.problem, {}, true};
        std::string error;
        if (control.save(state, error)) ++merged.collections;
        else merged.warnings.push_back("final state not saved: " + error);
    }
    return merged;
}

} // namespace dfscore
