// test_distributed.cpp: the cross-node protocols (distribution_kernel/) with every rank
// a thread of this process, joined by an InProcessTransport.
//  - messages round-trip through the text wire format; counters through encode/decode;
//  - for both strategies (coordinator, stealing), 1-5 ranks with 1-3 workers
//    each, with and without random message latency: rank 0's merged statistics
//    equal one single-threaded run exactly (every DFS counter, the checksum,
//    the problem counters), and work really moves between ranks;
//  - start counters given to rank 0 are added to the result (resuming).
#include "check.hpp"
#include "toy_policies.hpp"

#include "core/dfs.hpp"
#include "core/distribution_kernel/distributed_run.hpp"
#include "core/distribution_kernel/message.hpp"
#include "core/distribution_kernel/transport.hpp"

#include <chrono>
#include <cstdio>
#include <mutex>
#include <thread>
#include <vector>

using namespace dfscore;

namespace {

auto collector_factory() {
    return [](unsigned, toy::Counters& counters) { return toy::Collector{&counters}; };
}

struct Run {
    DistributedResult<toy::Counters> rank0;
    std::uint64_t messages = 0;
    double seconds = 0;
};

Run run_ranks(const toy::ProductTuples& policy, const PrimeSource& source, StrategyKind kind,
              const std::vector<unsigned>& workers, std::chrono::microseconds max_latency, std::uint64_t seed,
              const CoreCounters& start_core = {}, const toy::Counters& start_problem = {},
              const DistributedControl<toy::Counters>& control = {}, std::vector<Task> initial_tasks = {}) {
    const int n = static_cast<int>(workers.size());
    InProcessNetwork network(n, std::chrono::microseconds(0), max_latency, seed);
    std::vector<DistributedResult<toy::Counters>> results(static_cast<std::size_t>(n));
    std::vector<std::thread> ranks;
    const auto t0 = std::chrono::steady_clock::now();
    for (int r = 0; r < n; ++r) {
        ranks.emplace_back([&, r]() {
            InProcessTransport transport(network, r);
            DistributedOptions options;
            options.scheduler.workers = workers[static_cast<std::size_t>(r)];
            options.strategy = kind;
            options.strategy_options.seed = seed;
            options.poll_interval = std::chrono::microseconds(50);
            std::vector<Task> initial;
            if (r == 0) {
                if (initial_tasks.empty()) initial.push_back(DfsStack<toy::ProductTuples>::root_task(policy));
                else initial = initial_tasks;
            }
            results[static_cast<std::size_t>(r)] = run_distributed(policy, source, transport, initial, options,
                                                                   collector_factory(), start_core, start_problem,
                                                                   control);
        });
    }
    for (auto& t : ranks) t.join();
    Run run;
    run.rank0 = results[0];
    run.messages = network.messages_sent();
    run.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    return run;
}

void check_messages() {
    Message m{TASKS, 7, UINT64_MAX, 3, {Task{0, UNBOUNDED, 2, {2, 7, 11}}, Task{1, 1000, 1, {2, 13}}}, {1, 2, 3, UINT64_MAX}};
    m.epoch = 5;
    const auto back = decode(encode(m));
    CHECK(back.has_value());
    if (back) {
        CHECK(back->kind == m.kind && back->a == m.a && back->b == m.b && back->c == m.c && back->epoch == 5);
        CHECK(back->tasks == m.tasks && back->values == m.values);
    }
    CHECK(decode(encode(Message{STOP})).has_value());
    CHECK(!decode("garbage").has_value());
    CoreCounters core;
    core.nodes_visited = 42;
    core.checksum = 0xfedcba9876543210ULL;
    toy::Counters problem{5, 99};
    CoreCounters core2;
    toy::Counters problem2;
    CHECK(decode_counters(encode_counters(core, problem), core2, problem2));
    CHECK(core2.same_search_as(core) && problem2 == problem);
}

bool exact(const Run& run, const CoreCounters& reference_core, const toy::Counters& reference) {
    return run.rank0.core.same_search_as(reference_core) && run.rank0.problem == reference;
}

/*
 * Coordinated checkpoints: collections every few milliseconds while the search
 * runs (with message latency, so tasks are in transit at the cuts). The run's
 * result stays exact; every collected state, resumed on 1 and on 3 ranks, gives
 * exactly the whole search; a stop signal ends the run at a collection whose
 * state, resumed, again gives the whole search.
 */
void check_collections(const toy::ProductTuples& policy, const PrimeSource& source, StrategyKind kind,
                       const CoreCounters& reference_core, const toy::Counters& reference, std::uint64_t seed) {
    const char* name = kind == StrategyKind::Coordinator ? "coordinator" : "stealing";
    std::mutex mutex;
    std::vector<CollectedState<toy::Counters>> states;
    DistributedControl<toy::Counters> control;
    control.save = [&](const CollectedState<toy::Counters>& s, std::string&) {
        std::lock_guard<std::mutex> lock(mutex);
        states.push_back(s);
        return true;
    };
    std::size_t resumed = 0, resumed_exact = 0, collections = 0;
    std::uint64_t late = 0;
    for (const std::vector<unsigned>& workers : {std::vector<unsigned>{2, 1}, {1, 2, 1}, {1, 1, 2, 1, 1}}) {
        for (int interval_ms : {2, 7}) {
            states.clear();
            control.checkpoint_interval = std::chrono::milliseconds(interval_ms);
            const Run run = run_ranks(policy, source, kind, workers, std::chrono::microseconds(400), seed++, {}, {},
                                      control);
            CHECK(exact(run, reference_core, reference));
            CHECK(run.rank0.status == RunStatus::Complete);
            CHECK(!states.empty() && states.back().complete && states.back().tasks.empty());
            CHECK(run.rank0.collections == states.size());
            collections += states.size();
            // Resume a few of the states (first, middle, last before the end) on 1 and 3 ranks
            std::vector<std::size_t> picks;
            if (states.size() >= 2) picks = {0, (states.size() - 1) / 2, states.size() - 2};
            for (std::size_t k : picks) {
                const auto& s = states[k];
                CHECK(!s.complete);
                for (const std::vector<unsigned>& again : {std::vector<unsigned>{2}, {1, 2, 1}}) {
                    if (s.tasks.empty()) continue;
                    const Run r = run_ranks(policy, source, kind, again, std::chrono::microseconds(0), seed++, s.core,
                                            s.problem, {}, s.tasks);
                    ++resumed;
                    if (exact(r, reference_core, reference)) ++resumed_exact;
                }
            }
            late += run.rank0.late_tasks;
            for (const auto& w : run.rank0.warnings) std::printf("  warning: %s\n", w.c_str());
        }
    }
    CHECK(resumed > 0 && resumed_exact == resumed);
    CHECK(late > 0); // The cuts did catch tasks in transit
    std::printf("  %-11s collections: %zu states saved during runs (%llu tasks in transit at the cuts), "
                "%zu resumed on 1 or 3 ranks: %zu exact\n",
                name, collections, (unsigned long long)late, resumed, resumed_exact);

    // A stop signal: the run ends at a collection, which resumes to the whole search
    std::size_t interrupted = 0, interrupted_exact = 0;
    for (const std::vector<unsigned>& workers : {std::vector<unsigned>{1, 1}, {2, 1, 1}}) {
        for (int delay_ms : {5, 40}) {
            states.clear();
            control.checkpoint_interval = std::chrono::milliseconds(0);
            stop_signals::reset();
            std::thread signaller([delay_ms]() {
                std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
                stop_signals::request();
            });
            const Run run = run_ranks(policy, source, kind, workers, std::chrono::microseconds(300), seed++, {}, {},
                                      control);
            signaller.join();
            stop_signals::reset();
            if (run.rank0.status == RunStatus::Complete) { // Finished before the signal took effect
                CHECK(exact(run, reference_core, reference));
                continue;
            }
            ++interrupted;
            CHECK(run.rank0.status == RunStatus::Interrupted);
            CHECK(states.size() == 1 && !states[0].complete);
            if (states.size() != 1) continue;
            const Run r = run_ranks(policy, source, kind, {1, 2}, std::chrono::microseconds(0), seed++, states[0].core,
                                    states[0].problem, {}, states[0].tasks);
            if (exact(r, reference_core, reference)) ++interrupted_exact;
        }
    }
    CHECK(interrupted > 0 && interrupted_exact == interrupted);
    std::printf("  %-11s stop signal: %zu runs interrupted at a collection, %zu resumed exactly\n", name, interrupted,
                interrupted_exact);
}

} // namespace

int main() {
    check_messages();

    const PrimeSource source;
    toy::ProductTuples policy;
    policy.source = &source;
    policy.k = 4;
    policy.bound = 300'000'000;
    policy.skip_3_mod_4_at_odd_depths = true;

    CoreCounters reference_core;
    toy::Counters reference;
    toy::Collector emit{&reference};
    run_single(policy, source, emit, reference_core);

    std::uint64_t seed = 1;
    for (StrategyKind kind : {StrategyKind::Coordinator, StrategyKind::Stealing}) {
        const char* name = kind == StrategyKind::Coordinator ? "coordinator" : "stealing";
        bool exact = true, moved = false;
        for (const std::vector<unsigned>& workers :
             {std::vector<unsigned>{1}, {2}, {1, 1}, {2, 1}, {1, 3}, {2, 2, 2}, {1, 1, 1, 1, 1}, {3, 1, 2, 1, 2}}) {
            for (auto latency : {std::chrono::microseconds(0), std::chrono::microseconds(300)}) {
                const Run run = run_ranks(policy, source, kind, workers, latency, seed++);
                const bool ok = run.rank0.core.same_search_as(reference_core) && run.rank0.problem == reference;
                exact = exact && ok;
                if (workers.size() > 1 && run.rank0.strategy.tasks_received > 0) moved = true;
                // Per-rank reports: one per rank, adding up to the totals
                {
                    const auto& per = run.rank0.per_rank;
                    bool sums = per.size() == workers.size();
                    std::uint64_t visited = 0, received = 0, idle = 0;
                    for (std::size_t k = 0; sums && k < per.size(); ++k) {
                        visited += per[k].core.nodes_visited;
                        received += per[k].strategy.tasks_received;
                        idle += per[k].core.worker_idle_ns;
                        sums = per[k].workers == workers[k] && per[k].run_ns > 0 && per[k].starved_ns <= per[k].run_ns;
                    }
                    CHECK(sums && visited == run.rank0.core.nodes_visited && received == run.rank0.strategy.tasks_received
                          && idle == run.rank0.core.worker_idle_ns);
                }
                std::printf("  %-11s %zu ranks (workers", name, workers.size());
                for (unsigned w : workers) std::printf(" %u", w);
                std::printf(")%s: %s, %.2f s, %llu messages, %llu tasks moved, %llu requests, %llu refusals%s\n",
                            latency.count() ? ", latency <= 300 us" : "", ok ? "exact" : "DIFFERS", run.seconds,
                            (unsigned long long)run.messages, (unsigned long long)run.rank0.strategy.tasks_received,
                            (unsigned long long)run.rank0.strategy.requests,
                            (unsigned long long)run.rank0.strategy.refusals,
                            kind == StrategyKind::Stealing
                                ? (", " + std::to_string(run.rank0.strategy.token_rounds) + " token rounds").c_str()
                                : "");
            }
        }
        CHECK(exact);
        CHECK(moved);

        check_collections(policy, source, kind, reference_core, reference, seed);
        seed += 100;

        // Start counters are added on rank 0 (resuming)
        CoreCounters start;
        start.nodes_visited = 1000;
        toy::Counters start_problem{10, 20};
        const Run resumed = run_ranks(policy, source, kind, {1, 2}, std::chrono::microseconds(0), seed++, start, start_problem);
        CHECK(resumed.rank0.core.nodes_visited == reference_core.nodes_visited + 1000);
        CHECK(resumed.rank0.problem.tuples == reference.tuples + 10);
    }
    return check::report("test_distributed");
}
