// test_mpi_distributed.cpp: run_distributed over MpiTransport, under mpirun -np N.
// For both strategies and a few worker counts per rank, rank 0's merged
// statistics equal one single-threaded run exactly (every DFS counter, the
// checksum, the problem counters), for
//  - the toy ProductTuples policy (tests/core/toy_policies.hpp), and
//  - the h(p) search at alpha = 3/4, floor 10^8, omega = 6 (as test_hp_distributed).
#include "../core/check.hpp"
#include "../core/toy_policies.hpp"

#include "hp/policy.hpp"
#include "hp/search.hpp"
#include "hp/verify.hpp"

#include "core/arithmetic_kernel/trial_division.hpp"
#include "core/dfs.hpp"
#include "core/distribution_kernel/distributed_run.hpp"
#include "core/mpi_kernel/mpi_transport.hpp"

#include <chrono>
#include <cstdio>
#include <vector>

using namespace dfscore;

namespace {

int world_rank() {
    int r = 0;
    MPI_Comm_rank(MPI_COMM_WORLD, &r);
    return r;
}

template <class Counters, class Policy, class Factory>
void run_case(const char* name, const Policy& policy, const PrimeSource& source, Factory factory,
              const CoreCounters& reference_core, const Counters& reference) {
    for (StrategyKind kind : {StrategyKind::Coordinator, StrategyKind::Stealing}) {
        for (unsigned workers : {1u, 2u, 3u}) {
            const auto t0 = std::chrono::steady_clock::now();
            MpiTransport transport;
            DistributedOptions options;
            options.scheduler.workers = workers;
            options.strategy = kind;
            options.strategy_options.seed = 7 + workers;
            std::vector<Task> initial;
            if (transport.rank() == 0) initial.push_back(DfsStack<Policy>::root_task(policy));
            const auto result = run_distributed<Counters>(policy, source, transport, initial, options, factory);
            transport.finish();
            if (transport.rank() != 0) continue;
            const bool exact = result.core.same_search_as(reference_core) && result.problem == reference;
            CHECK(exact);
            std::printf("  %-5s %-11s %d ranks x %u workers: %s, %.2f s, %llu tasks moved\n", name,
                        kind == StrategyKind::Coordinator ? "coordinator" : "stealing", transport.size(), workers,
                        exact ? "exact" : "DIFFERS",
                        std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(),
                        (unsigned long long)result.strategy.tasks_received);
        }
    }
}

} // namespace

int main(int argc, char** argv) {
    MpiSession session(argc, argv);
    const PrimeSource source;

    {
        toy::ProductTuples policy;
        policy.source = &source;
        policy.k = 4;
        policy.bound = 300'000'000;
        policy.skip_3_mod_4_at_odd_depths = true;
        CoreCounters reference_core;
        toy::Counters reference;
        toy::Collector emit{&reference};
        run_single(policy, source, emit, reference_core);
        run_case<toy::Counters>("toy", policy, source,
                                [](unsigned, toy::Counters& c) { return toy::Collector{&c}; }, reference_core,
                                reference);
    }
    {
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
        run_case<hp::SearchCounters>(
            "h(p)", policy, source,
            [&](unsigned, hp::SearchCounters& c) { return hp::SearchEmit(policy, verifier, {}, c); }, reference_core,
            reference);
    }

    int failures = check::failures, total = 0;
    MPI_Allreduce(&failures, &total, 1, MPI_INT, MPI_SUM, MPI_COMM_WORLD);
    check::failures = total;
    return world_rank() == 0 ? check::report("test_mpi_distributed") : (total ? 1 : 0);
}
