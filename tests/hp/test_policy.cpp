// test_policy.cpp: the h(p) search policy (src/hp/policy.hpp) and its dry run.
//  - Every mode (single-threaded, split test, work stealing) gives identical
//    DFS counters, checksum and dry-run counters.
//  - Against brute force over all supports: every support that clearly fails
//    the criterion at its smallest p is emitted, its leaf bound is not below its
//    (best-split) threshold, and the candidate count equals a direct recount.
#include "../core/check.hpp"

#include "hp/dry_run.hpp"
#include "hp/policy.hpp"

#include "core/dfs.hpp"
#include "core/parallelism_kernel/scheduler.hpp"
#include "core/parallelism_kernel/split.hpp"

#include <cstdint>
#include <cstdio>
#include <map>
#include <vector>

using namespace dfscore;
using hp::UInt128;

namespace {

struct Result {
    CoreCounters core;
    hp::DryRunCounters problem;
};

Result single(const hp::HpPolicy& policy, const PrimeSource& source, hp::DryRunOptions options) {
    Result r;
    hp::DryRunEmit emit(policy, options, r.problem);
    run_single(policy, source, emit, r.core);
    return r;
}

Result split_test(const hp::HpPolicy& policy, const PrimeSource& source, hp::DryRunOptions options,
                  std::size_t interval, bool fifo) {
    Result r;
    hp::DryRunEmit emit(policy, options, r.problem);
    run_split_test(policy, source, emit, r.core, interval, fifo);
    return r;
}

Result parallel(const hp::HpPolicy& policy, const PrimeSource& source, hp::DryRunOptions options, unsigned workers,
                bool stress) {
    RunStats<hp::DryRunCounters> stats;
    SchedulerOptions scheduler_options;
    scheduler_options.workers = workers;
    scheduler_options.stress = stress;
    auto scheduler = make_scheduler(policy, source, scheduler_options, {DfsStack<hp::HpPolicy>::root_task(policy)},
                                    stats, [&](unsigned, hp::DryRunCounters& counters) {
                                        return hp::DryRunEmit(policy, options, counters);
                                    });
    scheduler->run();
    auto [core, problem] = stats.snapshot();
    return {core, problem};
}

hp::PolicyConfig small_config(std::size_t omega) {
    hp::PolicyConfig config;
    config.omega = omega;
    config.criterion.alpha = hp::Alpha{3, 4};
    config.criterion.floor = 100000000; // 10^8
    return config;
}

// Records every emitted support with its product and leaf bound
struct Leaf {
    UInt128 product;
    UInt128 bound;
};
struct Recorder {
    std::map<std::vector<std::uint64_t>, Leaf>* leaves;
    void operator()(const hp::HpPolicy::Node& leaf, std::span<const std::uint64_t> support) {
        (*leaves)[std::vector<std::uint64_t>(support.begin(), support.end())] = {leaf.product, leaf.bound};
    }
};

UInt128 lowest_p(UInt128 product, UInt128 floor) { return product + 1 > floor ? product + 1 : floor; }

// Best screening margin at p over every shape in the window (exhaustive, unlike the policy's local search)
double best_margin(const hp::HpPolicy& policy, std::span<const std::uint64_t> values, double p) {
    double best = -INFINITY;
    for_each_positional_split<double>(values, policy.config().window, {}, [&](const SplitValues<double>& v) {
        best = std::max(best, policy.screening().margin(v, p));
    });
    return best;
}

UInt128 product_of(std::span<const std::uint64_t> values) {
    UInt128 product = 1;
    for (std::uint64_t v : values) product *= v;
    return product;
}

void check_modes(std::size_t omega, const PrimeSource& source) {
    const hp::HpPolicy policy(small_config(omega), source);
    for (bool exact : {false, true}) {
        const hp::DryRunOptions options{true, exact};
        const Result reference = single(policy, source, options);
        std::printf("  omega %zu (%s leaf bounds): %llu supports, %llu candidates, %llu nodes\n", omega,
                    exact ? "exact" : "grid", (unsigned long long)reference.problem.supports,
                    (unsigned long long)reference.problem.candidates, (unsigned long long)reference.core.nodes_visited);
        CHECK(reference.problem.supports > 0);
        // Exact leaf bounds only change the emit side: one split test and one threaded run suffice
        for (std::size_t interval : exact ? std::vector<std::size_t>{1000} : std::vector<std::size_t>{7, 1000}) {
            for (bool fifo : {false, true}) {
                if (exact && fifo) continue;
                const Result r = split_test(policy, source, options, interval, fifo);
                CHECK(r.core.same_search_as(reference.core));
                CHECK(r.problem == reference.problem);
            }
        }
        for (unsigned workers : {1u, 2u, 8u}) {
            for (bool stress : {false, true}) {
                if (exact && (workers != 8 || stress)) continue;
                const Result r = parallel(policy, source, options, workers, stress);
                CHECK(r.core.same_search_as(reference.core));
                CHECK(r.problem == reference.problem);
            }
        }
    }
}

/*
 * An independent search: a plain DFS over the prime table that prunes a
 * sibling (and the later ones, by domination) only when its minimal completion
 * is clearly covered (best margin over the whole window > 1e-6, in double). Every
 * complete support it reaches that clearly fails must have been emitted by the
 * policy, with a leaf bound beyond which it no longer clearly fails.
 */
void check_brute_force(std::size_t omega, const PrimeSource& source) {
    const hp::HpPolicy policy(small_config(omega), source);
    const UInt128 floor = policy.floor();
    const UInt128 root_bound = policy.root().bound;

    std::map<std::vector<std::uint64_t>, Leaf> leaves;
    Recorder recorder{&leaves};
    CoreCounters core;
    run_single(policy, source, recorder, core);

    const auto& table = source.table();
    std::vector<std::uint64_t> support = {2}, completion;
    std::uint64_t reached = 0, clearly_failing = 0, missed = 0, bound_too_low = 0;
    auto recurse = [&](auto& self, std::size_t start) -> void {
        for (std::size_t i = start; i + (omega - support.size()) <= table.size(); ++i) {
            completion = support;
            for (std::size_t j = 0; completion.size() < omega; ++j) completion.push_back(table[i + j]);
            const UInt128 product = product_of(completion);
            if (product > root_bound) break; // p > Q > every threshold
            const double low = hp::to_double(lowest_p(product, floor));
            if (best_margin(policy, completion, low) > 1e-6) break; // Clearly covered, and so are later siblings
            support.push_back(table[i]);
            if (support.size() == omega) {
                ++reached;
                if (best_margin(policy, support, low) < -1e-6) {
                    ++clearly_failing;
                    const auto it = leaves.find(support);
                    if (it == leaves.end()) {
                        ++missed;
                    } else {
                        // Past the leaf bound the support must not clearly fail
                        const double beyond = hp::to_double(it->second.bound) * (1 + 1e-6) + 1;
                        if (best_margin(policy, support, beyond) < -1e-6) ++bound_too_low;
                    }
                }
            } else {
                self(self, i + 1);
            }
            support.pop_back();
        }
    };
    recurse(recurse, 1);

    // Candidate counts: the dry run's total, and a direct recount on a sample of leaves
    hp::DryRunCounters counted;
    hp::DryRunEmit counter(policy, {true, false}, counted);
    CoreCounters core2;
    run_single(policy, source, counter, core2);
    std::uint64_t total = 0, sampled = 0, recount_mismatches = 0, index = 0;
    for (const auto& [primes, leaf] : leaves) {
        const UInt128 low = lowest_p(leaf.product, floor);
        if (low > leaf.bound) continue;
        const UInt128 d_low = (low - 1 + leaf.product - 1) / leaf.product, d_high = (leaf.bound - 1) / leaf.product;
        const std::uint64_t formula = hp::count_smooth(primes, d_high) - hp::count_smooth(primes, d_low - 1);
        total += formula;
        if (index++ % 101 != 0) continue;
        ++sampled;
        std::uint64_t direct = 0;
        for (UInt128 d = d_low; d <= d_high; ++d) {
            UInt128 rest = d;
            for (std::uint64_t q : primes) while (rest % q == 0) rest /= q;
            if (rest == 1) ++direct;
        }
        if (direct != formula) ++recount_mismatches;
    }

    std::printf("  omega %zu: brute force reached %llu supports, %llu clearly failing; policy emitted %llu; "
                "%llu leaves recounted directly\n",
                omega, (unsigned long long)reached, (unsigned long long)clearly_failing,
                (unsigned long long)leaves.size(), (unsigned long long)sampled);
    CHECK(missed == 0);
    CHECK(bound_too_low == 0);
    CHECK(recount_mismatches == 0);
    CHECK(total == counted.candidates);
    CHECK(counted.supports == leaves.size());
}

} // namespace

int main() {
    const PrimeSource source;
    for (std::size_t omega : {4, 5, 6, 7}) {
        check_brute_force(omega, source);
    }
    check_modes(5, source);
    // The root task restores by replay
    {
        const hp::HpPolicy policy(small_config(5), source);
        DfsStack<hp::HpPolicy> stack(policy, source);
        std::string why;
        CHECK(stack.restore(DfsStack<hp::HpPolicy>::root_task(policy), &why));
    }
    return check::report("test_policy");
}
