// test_scheduler.cpp: the work-stealing search equals the single-threaded search
// exactly, for several thread counts, and pausing yields consistent snapshots.
#include "check.hpp"
#include "toy_policies.hpp"

#include "core/dfs.hpp"
#include "core/parallelism_kernel/scheduler.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

using namespace dfscore;

namespace {

struct Result {
    CoreCounters core;
    toy::Counters problem;
};

auto collector_factory() {
    return [](unsigned, toy::Counters& counters) { return toy::Collector{&counters}; };
}

Result parallel(const toy::ProductTuples& policy, const PrimeSource& source, unsigned workers, bool stress,
                std::size_t max_split_depth = UNBOUNDED) {
    RunStats<toy::Counters> stats;
    SchedulerOptions options;
    options.workers = workers;
    options.stress = stress;
    options.max_split_depth = max_split_depth;
    auto scheduler = make_scheduler(policy, source, options, {DfsStack<toy::ProductTuples>::root_task(policy)}, stats,
                                    collector_factory());
    scheduler->run();
    auto [core, problem] = stats.snapshot();
    return {core, problem};
}

void check_parallel(const char* name, const toy::ProductTuples& policy, const PrimeSource& source) {
    Result single;
    toy::Collector emit{&single.problem};
    run_single(policy, source, emit, single.core);
    for (unsigned workers : {1u, 2u, 8u}) {
        for (bool stress : {false, true}) {
            const auto start = std::chrono::steady_clock::now();
            const Result r = parallel(policy, source, workers, stress);
            const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            std::printf("  %s, %u workers%s: %.2f s, %llu regions split\n", name, workers, stress ? " (stress)" : "",
                        seconds, static_cast<unsigned long long>(r.core.regions_split));
            CHECK(r.problem == single.problem);
            CHECK(r.core.same_search_as(single.core));
        }
    }
    // Splitting only near the root still covers everything
    const Result shallow = parallel(policy, source, 4, false, 1);
    CHECK(shallow.problem == single.problem);
    CHECK(shallow.core.same_search_as(single.core));
}

/*
 * Pause a running search repeatedly. At each pause the remaining tasks must
 * verify, and statistics so far plus a single-threaded run of the remaining
 * tasks must equal the whole search (exactly what a checkpoint relies on).
 */
void check_pauses(const toy::ProductTuples& policy, const PrimeSource& source) {
    Result single;
    toy::Collector single_emit{&single.problem};
    run_single(policy, source, single_emit, single.core);

    RunStats<toy::Counters> stats;
    SchedulerOptions options;
    options.workers = 8;
    auto scheduler = make_scheduler(policy, source, options, {DfsStack<toy::ProductTuples>::root_task(policy)}, stats,
                                    collector_factory());
    std::thread runner([&]() { scheduler->run(); });

    int pauses = 0, consistent = 0;
    using Scheduler = std::remove_reference_t<decltype(*scheduler)>;
    while (true) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        const auto result = scheduler->pause(std::chrono::milliseconds(5000));
        if (result != Scheduler::PauseResult::Paused) {
            CHECK(result == Scheduler::PauseResult::SearchFinishing);
            break;
        }
        ++pauses;
        std::vector<Task> remaining;
        std::string error;
        const bool ok = scheduler->remaining_tasks(remaining, error);
        if (!ok) std::printf("  remaining_tasks: %s\n", error.c_str());
        auto [core, problem] = stats.snapshot();
        Result rest;
        toy::Collector rest_emit{&rest.problem};
        const bool reran = run_tasks(policy, source, remaining, rest_emit, rest.core, &error);
        core.merge(rest.core);
        problem.merge(rest.problem);
        if (ok && reran && core.same_search_as(single.core) && problem == single.problem) ++consistent;
        scheduler->resume();
    }
    runner.join();
    std::printf("  pauses: %d, consistent: %d\n", pauses, consistent);
    CHECK(pauses > 0);
    CHECK(consistent == pauses);
    auto [core, problem] = stats.snapshot();
    CHECK(problem == single.problem);
    CHECK(core.same_search_as(single.core));
}

} // namespace

int main() {
    const PrimeSource source;

    toy::ProductTuples a;
    a.source = &source;
    a.k = 4;
    a.bound = 30'000'000;
    a.skip_3_mod_4_at_odd_depths = true;
    check_parallel("4-tuples <= 3e7", a, source);

    // A wide last level beyond the prime table (most work is in two subtrees)
    toy::ProductTuples wide;
    wide.source = &source;
    wide.k = 3;
    wide.bound = 600'000'000;
    wide.level_max = {3, 6};
    check_parallel("(2, 3|5, l) <= 6e8", wide, source);

    toy::ProductTuples b = a;
    b.bound = 300'000'000;
    check_pauses(b, source);

    // An empty search (bound below the smallest tuple) terminates
    toy::ProductTuples empty = a;
    empty.bound = 10;
    const Result r = parallel(empty, source, 4, false);
    CHECK(r.problem.tuples == 0);
    return check::report("test_scheduler");
}
