// toy_policies.hpp: small search problems with independently computable answers,
// used to test the core search, splitting, scheduling and replay.
#pragma once

#include "core/arithmetic_kernel/primes.hpp"
#include "core/misc_tooling/counters.hpp"
#include "core/misc_tooling/hash.hpp"
#include "core/policy.hpp"
#include "core/task.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string_view>
#include <vector>

namespace toy {

using dfscore::Expansion;
using dfscore::UNBOUNDED;
using dfscore::Verdict;

/*
 * All increasing k-tuples of primes with product <= bound, optionally skipping
 * primes = 3 (mod 4) at odd depths, and optionally capping the values at each
 * depth (level_max[d], exclusive). Pruned by the minimal completion (the prefix
 * extended by the next consecutive primes), with first-child reuse: the same
 * structure as the Grosswald / h(p) searches, with a trivially checkable answer.
 */
struct ProductTuples {
    struct Node {
        std::uint64_t product = 1;
        std::uint64_t last = 0;            // Last prime of the prefix (0 for the root)
        std::uint64_t next_after_last = 2; // The prime after `last`
        std::uint64_t min_completion = 0;  // Product of the minimal completion (saturated at bound + 1)
        bool operator==(const Node&) const = default;
    };

    enum Kind : std::uint8_t { EVALUATED = 0, FIRST_CHILD_REUSED = 1, SKIPPED_BY_CLASS = 2 };

    static constexpr std::size_t max_depth = 16;

    const dfscore::PrimeSource* source = nullptr;
    std::size_t k = 3;
    std::uint64_t bound = 1000;
    bool skip_3_mod_4_at_odd_depths = false;
    std::vector<std::uint64_t> level_max; // Empty: no caps

    std::size_t depth_limit() const { return k; }
    Node root() const { return Node{}; }
    std::uint64_t first_choice(const Node&, std::size_t, std::uint64_t prime) const { return prime + 1; }
    std::uint64_t max_choice(const Node&, std::size_t depth) const {
        return depth < level_max.size() ? level_max[depth] : UNBOUNDED;
    }

    // Prune checks come before the skip check (policy.hpp: PruneRest must stay monotone)
    Expansion expand(const Node& parent, std::size_t depth, std::uint64_t prime, Node& child) const {
        if (prime > bound / parent.product) {
            return {Verdict::PruneRest, EVALUATED}; // Even the prefix product exceeds the bound
        }
        child.product = parent.product * prime;
        child.last = prime;
        const std::size_t remaining = k - depth - 1;
        // Only internal nodes need the next prime (for first-child detection); beyond the
        // prime table it costs Miller-Rabin tests, so leaves skip it
        child.next_after_last = remaining > 0 ? source->next_prime_at_least(prime + 1) : 0;
        std::uint8_t kind = EVALUATED;
        if (depth > 0 && prime == parent.next_after_last) {
            child.min_completion = parent.min_completion; // Same minimal completion as the parent
            kind = FIRST_CHILD_REUSED;
        } else {
            std::uint64_t product = child.product;
            std::uint64_t next = prime;
            for (std::size_t i = 0; i < remaining && product <= bound; ++i) {
                next = source->next_prime_at_least(next + 1);
                product = next > bound / product ? bound + 1 : product * next;
            }
            child.min_completion = product;
            if (product > bound) {
                return {Verdict::PruneRest, EVALUATED};
            }
        }
        if (skip_3_mod_4_at_odd_depths && depth % 2 == 1 && prime % 4 == 3) {
            return {Verdict::Skip, SKIPPED_BY_CLASS};
        }
        return {remaining == 0 ? Verdict::Emit : Verdict::Descend, kind};
    }
};

// Counters of the emitted tuples
struct Counters {
    std::uint64_t tuples = 0;
    std::uint64_t product_sum = 0;
    template <class F>
    void for_each_field(F&& f) {
        f("tuples", tuples);
        f("product_sum", product_sum);
    }
    void merge(const Counters& other) { dfscore::add_fields(*this, other); }
    bool operator==(const Counters&) const = default;
};
static_assert(dfscore::CounterSet<Counters>);

struct Collector {
    Counters* counters;
    void operator()(const ProductTuples::Node& node, std::span<const std::uint64_t>) {
        ++counters->tuples;
        counters->product_sum += node.product;
    }
};

struct BruteForceResult {
    std::uint64_t tuples = 0;
    std::uint64_t product_sum = 0;
    std::uint64_t checksum = 0;
};

// The same tuples by plain recursion over a prime list (independent of the core's DFS)
inline BruteForceResult brute_force(const ProductTuples& policy, const std::vector<std::uint32_t>& primes) {
    BruteForceResult result;
    std::vector<std::uint64_t> chosen;
    std::function<void(std::size_t, std::uint64_t)> recurse = [&](std::size_t start, std::uint64_t product) {
        const std::size_t depth = chosen.size();
        for (std::size_t i = start; i < primes.size(); ++i) {
            const std::uint64_t p = primes[i];
            if (depth < policy.level_max.size() && p >= policy.level_max[depth]) break;
            if (p > policy.bound / product) break;
            if (policy.skip_3_mod_4_at_odd_depths && depth % 2 == 1 && p % 4 == 3) continue;
            chosen.push_back(p);
            if (chosen.size() == policy.k) {
                ++result.tuples;
                result.product_sum += product * p;
                result.checksum += dfscore::prefix_hash(chosen.data(), chosen.size());
            } else {
                recurse(i + 1, product * p);
            }
            chosen.pop_back();
        }
    };
    recurse(0, 1);
    return result;
}

} // namespace toy
