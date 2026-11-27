// test_hp_distributed.cpp: the h(p) search (policy, verification, counters) through the
// core's cross-node protocols, with in-process ranks: for both strategies and
// several rank / worker layouts, rank 0's merged statistics equal one
// single-threaded run exactly (alpha = 3/4, floor 10^8, omega = 6).
#include "../core/check.hpp"

#include "hp/policy.hpp"
#include "hp/search.hpp"
#include "hp/verify.hpp"

#include "core/arithmetic_kernel/trial_division.hpp"
#include "core/dfs.hpp"
#include "core/distribution_kernel/distributed_run.hpp"
#include "core/distribution_kernel/transport.hpp"

#include <cstdio>
#include <thread>
#include <vector>

using namespace dfscore;

int main() {
    const PrimeSource source;
    hp::PolicyConfig config;
    config.omega = 6;
    config.criterion.alpha = hp::Alpha{3, 4};
    config.criterion.floor = 100000000;
    const hp::HpPolicy policy(config, source);
    const TrialDivision trial(3, 300);
    const hp::Verifier verifier(&trial);

    CoreCounters reference_core;
    hp::SearchCounters reference;
    {
        hp::SearchEmit emit(policy, verifier, {}, reference);
        run_single(policy, source, emit, reference_core);
    }
    std::printf("  reference: %llu supports, %llu primes, checksum %016llx\n", (unsigned long long)reference.supports,
                (unsigned long long)reference.primes, (unsigned long long)reference_core.checksum);

    std::uint64_t seed = 3;
    for (StrategyKind kind : {StrategyKind::Coordinator, StrategyKind::Stealing}) {
        for (const std::vector<unsigned>& workers : {std::vector<unsigned>{2, 2}, {1, 2, 3}, {2, 1, 1, 2}}) {
            const int n = static_cast<int>(workers.size());
            InProcessNetwork network(n, std::chrono::microseconds(0), std::chrono::microseconds(200), seed++);
            std::vector<DistributedResult<hp::SearchCounters>> results(static_cast<std::size_t>(n));
            std::vector<std::thread> ranks;
            const auto t0 = std::chrono::steady_clock::now();
            for (int r = 0; r < n; ++r) {
                ranks.emplace_back([&, r]() {
                    InProcessTransport transport(network, r);
                    DistributedOptions options;
                    options.scheduler.workers = workers[static_cast<std::size_t>(r)];
                    options.strategy = kind;
                    options.strategy_options.seed = seed;
                    std::vector<Task> initial;
                    if (r == 0) initial.push_back(DfsStack<hp::HpPolicy>::root_task(policy));
                    results[static_cast<std::size_t>(r)] = run_distributed<hp::SearchCounters>(
                        policy, source, transport, initial, options,
                        [&](unsigned, hp::SearchCounters& c) { return hp::SearchEmit(policy, verifier, {}, c); });
                });
            }
            for (auto& t : ranks) t.join();
            const auto& r0 = results[0];
            const bool exact = r0.core.same_search_as(reference_core) && r0.problem == reference;
            CHECK(exact);
            std::printf("  %-11s %d ranks: %s, %.2f s, %llu tasks moved\n",
                        kind == StrategyKind::Coordinator ? "coordinator" : "stealing", n, exact ? "exact" : "DIFFERS",
                        std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(),
                        (unsigned long long)r0.strategy.tasks_received);
        }
    }
    return check::report("test_hp_distributed");
}
