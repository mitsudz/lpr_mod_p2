/**
 * dry_run.hpp: what a dry run does at each complete support (leaf): count it,
 * and optionally count its candidates p = Q d + 1 (rad(d) | Q) in the range
 * [L(S), bound], without testing them.
 *
 * The leaf bound is the policy's grid bound (policy.hpp), or with exact leaf
 * bounds the leaf's own certified threshold capped by it. Either is sound; the
 * exact one is tighter and costs a few certified tests per leaf.
 **/

#pragma once

#include "policy.hpp"

#include "core/misc_tooling/counters.hpp"

#include <algorithm>
#include <cstdint>
#include <span>
#include <string_view>

namespace hp {

struct DryRunOptions {
    bool count_candidates = false;
    bool exact_leaf_bounds = false;
};

struct DryRunCounters {
    std::uint64_t supports = 0;              // Leaves emitted
    std::uint64_t supports_empty = 0;        // Leaves whose range [L(S), bound] is empty
    std::uint64_t candidates = 0;            // p = Q d + 1 in range (only when counted)
    std::uint64_t largest_bound_high = 0;    // Largest leaf bound (an upper bound on p), as two 64-bit halves
    std::uint64_t largest_bound_low = 0;
    std::uint64_t largest_last_prime = 0;    // Largest last prime of a leaf with a nonempty range

    template <class F>
    void for_each_field(F&& f) {
        f("supports", supports);
        f("supports_empty", supports_empty);
        f("candidates", candidates);
        f("largest_bound_high", largest_bound_high);
        f("largest_bound_low", largest_bound_low);
        f("largest_last_prime", largest_last_prime);
    }

    UInt128 largest_bound() const { return (UInt128(largest_bound_high) << 64) | largest_bound_low; }
    void note_bound(UInt128 bound) {
        if (bound > largest_bound()) {
            largest_bound_high = static_cast<std::uint64_t>(bound >> 64);
            largest_bound_low = static_cast<std::uint64_t>(bound);
        }
    }

    // Sums, except the largest values (maxima: also order-independent)
    void merge(const DryRunCounters& other) {
        supports += other.supports;
        supports_empty += other.supports_empty;
        candidates += other.candidates;
        note_bound(other.largest_bound());
        largest_last_prime = std::max(largest_last_prime, other.largest_last_prime);
    }

    bool operator==(const DryRunCounters&) const = default;
};
static_assert(dfscore::CounterSet<DryRunCounters>);

/*
 * The number of n in [1, limit] whose prime factors all lie in `primes`
 * (increasing). Recurses from the largest prime down; the work is about the
 * size of the answer times the number of primes.
 */
inline std::uint64_t count_smooth(std::span<const std::uint64_t> primes, UInt128 limit) {
    if (limit == 0) return 0;
    // index: primes[0..index) may still be used
    auto recurse = [&](auto& self, std::size_t index, UInt128 bound) -> std::uint64_t {
        if (index == 0 || bound < 2) return 1; // Only n = 1 is left
        const std::uint64_t q = primes[index - 1];
        std::uint64_t count = 0;
        for (UInt128 rest = bound;; rest /= q) {
            count += self(self, index - 1, rest);
            if (rest < q) break;
        }
        return count;
    };
    return recurse(recurse, primes.size(), limit);
}

class DryRunEmit {
public:
    DryRunEmit(const HpPolicy& policy, DryRunOptions options, DryRunCounters& counters)
        : policy_(&policy), options_(options), counters_(&counters) {}

    void operator()(const HpPolicy::Node& leaf, std::span<const std::uint64_t> support) {
        ++counters_->supports;
        UInt128 bound = leaf.bound;
        if (options_.exact_leaf_bounds) {
            bound = std::min(bound, policy_->leaf_threshold(support, bound, SplitShape{2, 0}));
        }
        const UInt128 product = leaf.product;
        const UInt128 floor = policy_->floor();
        const UInt128 low = product + 1 > floor ? product + 1 : floor;
        if (low > bound) {
            ++counters_->supports_empty;
            return;
        }
        counters_->note_bound(bound);
        counters_->largest_last_prime = std::max(counters_->largest_last_prime, support.back());
        if (options_.count_candidates) {
            // d in [ceil((low - 1) / Q), floor((bound - 1) / Q)]
            const UInt128 d_high = (bound - 1) / product;
            const UInt128 d_low = (low - 1 + product - 1) / product;
            counters_->candidates += count_smooth(support, d_high) - count_smooth(support, d_low - 1);
        }
    }

private:
    const HpPolicy* policy_;
    DryRunOptions options_;
    DryRunCounters* counters_;
};

} // namespace hp
