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
              const CoreCounters& start_core = {}, const toy::Counters& start_problem = {}) {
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
            if (r == 0) initial.push_back(DfsStack<toy::ProductTuples>::root_task(policy));
            results[static_cast<std::size_t>(r)] = run_distributed(policy, source, transport, initial, options,
                                                                   collector_factory(), start_core, start_problem);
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
    const auto back = decode(encode(m));
    CHECK(back.has_value());
    if (back) {
        CHECK(back->kind == m.kind && back->a == m.a && back->b == m.b && back->c == m.c);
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
