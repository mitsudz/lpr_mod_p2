// test_partition.cpp: partition (distribution_kernel/partition.hpp) and static shards
// (distribution_kernel/shards.hpp), on the toy problems.
//  - For many targets, the tasks are disjoint, and the partition's own counters
//    plus a run of every task equal one run of the whole search exactly (every
//    DFS counter, the checksum, the problem counters);
//  - shards written as checkpoint files, each run with run_controlled (with
//    checkpoints), merge to exactly the whole search; incomplete, missing,
//    repeated or foreign shards are refused.
#include "check.hpp"
#include "toy_policies.hpp"

#include "core/dfs.hpp"
#include "core/distribution_kernel/partition.hpp"
#include "core/distribution_kernel/shards.hpp"
#include "core/misc_tooling/checkpoint.hpp"
#include "core/parallelism_kernel/run_control.hpp"

#include <cstdio>
#include <string>
#include <vector>

using namespace dfscore;

namespace {

struct Totals {
    CoreCounters core;
    toy::Counters problem;
};

Totals whole(const toy::ProductTuples& policy, const PrimeSource& source) {
    Totals t;
    toy::Collector emit{&t.problem};
    run_single(policy, source, emit, t.core);
    return t;
}

void check_partitions(const char* name, const toy::ProductTuples& policy, const PrimeSource& source) {
    const Totals reference = whole(policy, source);
    bool exact = true, disjoint = true;
    for (std::size_t target : {1, 2, 3, 7, 64, 500, 4000}) {
        const Partition part = partition(policy, source, target);
        std::string why;
        if (!tasks_disjoint(part.tasks, &why)) disjoint = false;
        Totals t;
        t.core = part.counters;
        toy::Collector emit{&t.problem};
        CoreCounters run;
        if (!run_tasks(policy, source, part.tasks, emit, run, &why)) {
            std::printf("  %s, target %zu: a task does not run: %s\n", name, target, why.c_str());
            exact = false;
            continue;
        }
        t.core.merge(run);
        if (!t.core.same_search_as(reference.core) || !(t.problem == reference.problem)) {
            std::printf("  %s, target %zu: totals differ (nodes %llu vs %llu)\n", name, target,
                        (unsigned long long)t.core.nodes_visited, (unsigned long long)reference.core.nodes_visited);
            exact = false;
        }
        if (target == 500) std::printf("  %s: target 500 gave %zu tasks\n", name, part.tasks.size());
    }
    CHECK(disjoint);
    CHECK(exact);
}

using Ck = Checkpoint<toy::Counters>;

void check_shards(const toy::ProductTuples& policy, const PrimeSource& source) {
    const Totals reference = whole(policy, source);
    const Partition part = partition(policy, source, 200);
    Ck prototype;
    prototype.format = "toy-checkpoint";
    prototype.fingerprint.set("bound", std::to_string(policy.bound));
    const std::size_t K = 5;
    auto shards = make_shards(part, K, prototype);
    CHECK(shards.size() == K);

    // Write, run each with checkpoints, reload
    std::vector<Ck> finished;
    bool ran = true;
    for (std::size_t i = 0; i < K; ++i) {
        const std::string path = "build/test_partition_shard_" + std::to_string(i) + ".ckpt";
        std::string error;
        if (!write_atomic(path, shards[i], error)) ran = false;
        Ck start;
        start.format = prototype.format;
        if (!load(path, start, error)) ran = false;
        ControlOptions options;
        options.scheduler.workers = 1 + i % 3;
        options.checkpoint_path = path;
        options.checkpoint_interval = std::chrono::milliseconds(5);
        options.poll_interval = std::chrono::milliseconds(2);
        const auto result = run_controlled(policy, source, start, options,
                                           [](unsigned, toy::Counters& c) { return toy::Collector{&c}; },
                                           [](const auto&) {});
        if (result.status != RunStatus::Complete) ran = false;
        Ck done;
        done.format = prototype.format;
        if (!load(path, done, error) || !done.complete) ran = false;
        finished.push_back(done);
    }
    CHECK(ran);

    std::string error;
    const auto merged = merge_shards(finished, error);
    CHECK(merged.has_value());
    if (merged) {
        CHECK(merged->complete);
        CHECK(merged->core.same_search_as(reference.core));
        CHECK(merged->problem == reference.problem);
        CHECK(merged->fingerprint == without_shard_keys(shards[0].fingerprint));
    }
    // Refusals
    {
        auto missing = finished;
        missing.pop_back();
        CHECK(!merge_shards(missing, error));
        auto repeated = finished;
        repeated[1] = repeated[0];
        CHECK(!merge_shards(repeated, error));
        auto unfinished = finished;
        unfinished[2] = shards[2]; // Not run
        CHECK(!merge_shards(unfinished, error) || shards[2].tasks.empty());
        auto foreign = finished;
        const auto other = make_shards(partition(policy, source, 37), K, prototype);
        foreign[3] = other[3];
        foreign[3].complete = true;
        foreign[3].tasks.clear();
        CHECK(!merge_shards(foreign, error));
    }
}

} // namespace

int main() {
    const PrimeSource source;

    toy::ProductTuples a;
    a.source = &source;
    a.k = 4;
    a.bound = 30'000'000;
    a.skip_3_mod_4_at_odd_depths = true;
    check_partitions("4-tuples <= 3e7 (skips)", a, source);

    toy::ProductTuples wide;
    wide.source = &source;
    wide.k = 3;
    wide.bound = 600'000'000;
    wide.level_max = {3, 6};
    check_partitions("(2, 3|5, l) <= 6e8 (wide last level)", wide, source);

    toy::ProductTuples empty = a;
    empty.bound = 10;
    check_partitions("empty search", empty, source);

    check_shards(a, source);
    return check::report("test_partition");
}
