// test_dfs.cpp: the single-threaded search, region splitting and replay,
// against brute-force enumeration.
#include "check.hpp"
#include "toy_policies.hpp"

#include "core/dfs.hpp"
#include "core/parallelism_kernel/split.hpp"

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using namespace dfscore;

namespace {

struct Result {
    CoreCounters core;
    toy::Counters problem;
};

Result single(const toy::ProductTuples& policy, const PrimeSource& source) {
    Result r;
    toy::Collector emit{&r.problem};
    run_single(policy, source, emit, r.core);
    return r;
}

void check_against_brute_force(const char* name, const toy::ProductTuples& policy, const PrimeSource& source,
                               const std::vector<std::uint32_t>& primes,
                               std::vector<std::size_t> split_intervals = {1, 7, 1000}) {
    const Result r = single(policy, source);
    const toy::BruteForceResult expected = toy::brute_force(policy, primes);
    std::printf("  %s: %llu tuples, %llu nodes\n", name, static_cast<unsigned long long>(r.problem.tuples),
                static_cast<unsigned long long>(r.core.nodes_visited));
    CHECK(r.problem.tuples == expected.tuples);
    CHECK(r.problem.product_sum == expected.product_sum);
    CHECK(r.core.emitted == expected.tuples);
    CHECK(r.core.checksum == expected.checksum);

    // Split tests: emitted set and every DFS counter equal the plain run
    for (std::size_t interval : split_intervals) {
        for (bool fifo : {false, true}) {
            Result s;
            toy::Collector emit{&s.problem};
            run_split_test(policy, source, emit, s.core, interval, fifo);
            CHECK(s.problem == r.problem);
            CHECK(s.core.same_search_as(r.core));
            CHECK(s.core.regions_split > 0);
        }
    }
}

// Every position of a split-test run restores, replays to the same frames, and
// the search from a mid-run snapshot (counters so far + remaining tasks) equals the whole
void check_replay(const toy::ProductTuples& policy, const PrimeSource& source) {
    const Result whole = single(policy, source);
    DfsStack<toy::ProductTuples> stack(policy, source);
    DfsStack<toy::ProductTuples> replay(policy, source);
    std::vector<Region<toy::ProductTuples::Node>> pending;
    Result before;
    toy::Collector emit{&before.problem};
    std::size_t steps = 0;
    bool replay_ok = true;
    bool snapshot_ok = true;
    bool snapshot_taken = false;
    std::string why;

    auto poll = [&](DfsStack<toy::ProductTuples>& st) {
        ++steps;
        if (steps % 5 == 0) { // Every position replays to identical frames
            Task task = st.task();
            if (!replay.restore(task, &why) || !replay.same_frames(st, task.depth)) replay_ok = false;
            std::string text = to_text(task);
            Task parsed;
            if (!from_text(text, parsed) || !(parsed == task)) replay_ok = false;
        }
        if (steps % 50 == 0) {
            pending.emplace_back();
            if (!split_region(st, UNBOUNDED, pending.back(), before.core)) pending.pop_back();
        }
        if (steps == 3000 && !snapshot_taken) { // Snapshot: remaining = this position + pending regions
            snapshot_taken = true;
            std::vector<Task> remaining{st.task()};
            for (const auto& region : pending) remaining.push_back(region.task());
            if (!tasks_disjoint(remaining, &why)) snapshot_ok = false;
            Result rest;
            toy::Collector rest_emit{&rest.problem};
            if (!run_tasks(policy, source, remaining, rest_emit, rest.core, &why)) snapshot_ok = false;
            CoreCounters total = before.core;
            total.merge(rest.core);
            toy::Counters total_problem = before.problem;
            total_problem.merge(rest.problem);
            if (!total.same_search_as(whole.core) || !(total_problem == whole.problem)) snapshot_ok = false;
        }
    };
    stack.run_region(emit, poll, before.core);
    while (!pending.empty()) {
        stack.load(pending.back());
        pending.pop_back();
        stack.run_region(emit, poll, before.core);
    }
    CHECK(snapshot_taken);
    CHECK(replay_ok);
    CHECK(snapshot_ok);
    CHECK(before.problem == whole.problem);
    CHECK(before.core.same_search_as(whole.core));

    // Malformed tasks are refused
    CHECK(!replay.restore(Task{0, UNBOUNDED, 1, {4, 5}}, &why));           // A chosen prime that is not prime
    CHECK(replay.restore(Task{0, UNBOUNDED, 1, {2, 4}}, &why));            // The next value to try need not be
    CHECK(!replay.restore(Task{0, UNBOUNDED, 1, {5, 3}}, &why));           // Not increasing
    CHECK(replay.restore(Task{1, 10, 1, {2, 3}}, &why));                   // Valid
    CHECK(!replay.restore(Task{0, 3, 1, {3, 5}}, &why));                   // Leaves its region
    CHECK(!replay.restore(Task{0, UNBOUNDED, 1, {2}}, &why));              // Wrong path length
}

} // namespace

int main() {
    const PrimeSource source;
    const std::vector<std::uint32_t> primes = primes_up_to(200'000'000);

    toy::ProductTuples a;
    a.source = &source;
    a.k = 4;
    a.bound = 10'000'000;
    check_against_brute_force("4-tuples <= 1e7", a, source, primes);

    toy::ProductTuples skip = a;
    skip.skip_3_mod_4_at_odd_depths = true;
    check_against_brute_force("4-tuples <= 1e7, skipping 3 mod 4 at odd depths", skip, source, primes);

    toy::ProductTuples one = a;
    one.k = 1;
    one.bound = 100'000;
    check_against_brute_force("1-tuples <= 1e5", one, source, primes);

    // A wide last level beyond the prime table: (2, 3 or 5, l) with l up to 1e8
    toy::ProductTuples wide;
    wide.source = &source;
    wide.k = 3;
    wide.bound = 600'000'000;
    wide.level_max = {3, 6}; // Depth 0: only 2; depth 1: 3 or 5
    // Coarser splits here: a split beyond the table probes with Miller-Rabin
    check_against_brute_force("(2, 3|5, l) <= 6e8", wide, source, primes, {1000, 100000});

    check_replay(a, source);
    check_replay(skip, source);
    return check::report("test_dfs");
}
