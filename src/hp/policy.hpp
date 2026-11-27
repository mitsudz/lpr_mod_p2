/**
 * policy.hpp: the h(p) support search as a dfscore::SearchPolicy.
 *
 * The tree: a node at depth c is an increasing prefix q_0 < ... < q_{c-1} of a
 * support rad(p - 1) with omega primes (q_0 = 2, since p is odd). A complete
 * support S (a leaf) needs work for the p = Q d + 1 (rad(d) | Q, Q = prod S) in
 * [L(S), p*(S)], where L(S) = max(floor, Q + 1) and p*(S) is the last p where
 * the criterion (criterion.hpp) is not proven.
 *
 * Domination. For a fixed positional split, D does not decrease and N/D (also
 * with the c2 p^(-1/4) term) does not increase when any prime of the support is
 * made larger, and the criterion is monotone in p (criterion.md, section 3).
 * Write V >= U if V is elementwise >= U (V, U increasing vectors of integers
 * >= 2, not necessarily primes: the sieve quantities are formulas in the values).
 * If the criterion holds for U at p with split shape s, it holds for every
 * support V >= U at every p' >= p with the same shape.
 *
 * What each node stores (all of it a function of the prefix alone, so it is the
 * same whichever thread creates the node, and in replay):
 *  - bound: every p > bound whose support dominates this prefix's minimal
 *    completion (the prefix followed by the next consecutive primes) is
 *    covered. It is the certified threshold of the minimal completion, capped by
 *    the parent's bound (the minimal completions are increasing down the tree).
 *  - children_high: an exclusive bound on the next prime, returned by
 *    max_choice. Choosing r there gives completions >= V(r) = (prefix, r, the
 *    primes after r); children_high is a value b for which V(b) is certified
 *    covered at L(V(b)) (or Q(V(b)) > bound), so every child r >= b is covered
 *    entirely. It is found by bisection in double and then certified. All
 *    pruning goes through it: expand never returns PruneRest, so the
 *    monotonicity that splitting relies on is structural.
 *  - At depth omega - 1 (the parents of leaves): a grid of leaf bounds,
 *    grid_bound[j] = the certified threshold of (prefix, grid_value[j]), which
 *    bounds p*(S) for every leaf S = (prefix, q) with q >= grid_value[j].
 *    The leaf's own exact threshold is optional (computed by the emit side).
 *
 * First-child reuse: the first child (q = the prime after the last one) has the
 * parent's minimal completion, so it reuses the parent's bound and split.
 *
 * Cost: a threshold is a few certified tests (criterion.hpp); children_high is a
 * double bisection (up to ~60 screening evaluations) plus usually one certified
 * test. Leaves cost a grid lookup.
 **/

#pragma once

#include "criterion.hpp"

#include "core/arithmetic_kernel/dyadic.hpp"
#include "core/arithmetic_kernel/primes.hpp"
#include "core/modified_sieve.hpp"
#include "core/policy.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

namespace hp {

using dfscore::Expansion;
using dfscore::SplitShape;
using dfscore::SplitStrategy;
using dfscore::SplitWindow;
using dfscore::Verdict;

inline constexpr std::size_t MAX_OMEGA = 26;       // The first 26 primes have a product below 2^128
inline constexpr std::size_t MAX_LEAF_GRID = 32;
inline constexpr UInt128 VALUE_CAP = UInt128{1} << 126; // Products saturate here; thresholds stay below it

struct PolicyConfig {
    std::size_t omega = 9;
    CriterionConfig criterion;
    SplitWindow window{0, 6, 0, 4};  // Shapes the local split search may use
    std::size_t leaf_grid = 16;      // Leaf bound grid points per leaf parent (1: the inherited bound only)
};

inline UInt128 saturating_multiply(UInt128 a, UInt128 b) {
    if (a != 0 && b > VALUE_CAP / a) return VALUE_CAP;
    const UInt128 product = a * b;
    return product > VALUE_CAP ? VALUE_CAP : product;
}

class HpPolicy {
public:
    struct Node {
        std::array<std::uint64_t, MAX_OMEGA> primes{}; // The prefix (entries past the depth are 0)
        UInt128 product = 1;
        UInt128 bound = 0;
        std::uint64_t next_after_last = 2;
        std::uint64_t children_high = 0;
        SplitShape shape{};                // Split chosen for the minimal completion (seeds the children's)
        std::uint32_t grid_size = 0;
        std::array<std::uint64_t, MAX_LEAF_GRID> grid_value{};
        std::array<UInt128, MAX_LEAF_GRID> grid_bound{};
        bool operator==(const Node&) const = default;
    };

    enum Kind : std::uint8_t { MINIMAL_COMPLETION = 0, FIRST_CHILD_REUSED = 1, LEAF = 2 };

    static constexpr std::size_t max_depth = MAX_OMEGA;

    HpPolicy(const PolicyConfig& config, const dfscore::PrimeSource& source)
        : config_(config), source_(&source), certified_(config.criterion), screening_(config.criterion) {
        if (config.omega < 2 || config.omega > MAX_OMEGA) throw std::invalid_argument("hp: omega must be in [2, 26]");
        if (config.leaf_grid < 1 || config.leaf_grid > MAX_LEAF_GRID) throw std::invalid_argument("hp: bad leaf grid size");
        // The root: its minimal completion is the first omega primes
        std::vector<std::uint64_t> first;
        source.primes_after(1, config.omega, first);
        root_.next_after_last = 2;
        root_.children_high = 3; // Only 2 at depth 0
        const auto [bound, shape] = threshold(first, VALUE_CAP, SplitShape{2, 0});
        if (bound >= VALUE_CAP) throw std::runtime_error("hp: the criterion is not proven below 2^126 for this omega");
        root_.bound = bound;
        root_.shape = shape;
    }

    const PolicyConfig& config() const { return config_; }
    const CertifiedCriterion& certified() const { return certified_; }
    const ScreeningCriterion& screening() const { return screening_; }
    UInt128 floor() const { return config_.criterion.floor; }

    // ---- SearchPolicy ----
    std::size_t depth_limit() const { return config_.omega; }
    Node root() const { return root_; }
    std::uint64_t first_choice(const Node&, std::size_t depth, std::uint64_t prime) const {
        return depth == 0 ? 2 : prime + 1;
    }
    std::uint64_t max_choice(const Node& node, std::size_t) const { return node.children_high; }

    Expansion expand(const Node& parent, std::size_t depth, std::uint64_t prime, Node& child) const {
        const UInt128 product = saturating_multiply(parent.product, prime);
        if (depth + 1 == config_.omega) {
            child.product = product;
            child.bound = leaf_grid_bound(parent, prime);
            return {Verdict::Emit, LEAF};
        }
        child = parent;
        child.primes[depth] = prime;
        child.product = product;
        child.next_after_last = source_->next_prime_at_least(prime + 1);
        child.grid_size = 0;
        const std::size_t count = depth + 1; // Primes in the child's prefix
        Kind kind = MINIMAL_COMPLETION;
        if (prime == parent.next_after_last) {
            kind = FIRST_CHILD_REUSED; // Same minimal completion as the parent: keep its bound and split
        } else {
            thread_local std::vector<std::uint64_t> completion;
            completion.assign(child.primes.begin(), child.primes.begin() + static_cast<std::ptrdiff_t>(count));
            source_->primes_after(prime, config_.omega - count, completion);
            const auto [bound, shape] = threshold(completion, parent.bound, parent.shape);
            child.bound = std::min(parent.bound, bound);
            child.shape = shape;
        }
        child.children_high = find_children_high(child, count);
        if (count + 1 == config_.omega) build_leaf_grid(child, count);
        return {Verdict::Descend, kind};
    }

    /*
     * The certified threshold of a complete support (increasing primes), capped
     * at `high`: every p > the result with this support satisfies the criterion.
     */
    UInt128 leaf_threshold(std::span<const std::uint64_t> support, UInt128 high, SplitShape seed) const {
        return threshold(support, high, seed).first;
    }

private:
    PolicyConfig config_;
    const dfscore::PrimeSource* source_;
    CertifiedCriterion certified_;
    ScreeningCriterion screening_;
    Node root_;

    UInt128 lowest_p(UInt128 product) const {
        const UInt128 floor = config_.criterion.floor;
        return product + 1 > floor ? product + 1 : floor;
    }

    static UInt128 product_of(std::span<const std::uint64_t> values) {
        UInt128 product = 1;
        for (std::uint64_t v : values) product = saturating_multiply(product, v);
        return product;
    }

    SplitStrategy strategy(SplitShape seed) const { return SplitStrategy::local(seed, config_.window); }

    /*
     * The split for `values` that screening prefers at p (largest margin), with
     * its certified values. nullopt if no admissible split.
     */
    struct Chosen {
        dfscore::SplitValues<double> approximate;
        dfscore::SplitValues<Dyadic> exact;
    };
    std::optional<Chosen> choose(std::span<const std::uint64_t> values, double p, SplitShape seed) const {
        thread_local dfscore::SplitEvaluator<double> screen;
        thread_local dfscore::SplitEvaluator<Dyadic> certify;
        screen.reset(values);
        const auto at = screening_.at(p);
        const auto best = dfscore::choose_split(screen, strategy(seed), [&](const dfscore::SplitValues<double>& v) {
            return -ScreeningCriterion::ratio(v, at);
        });
        if (!best) return std::nullopt;
        certify.reset(values);
        const auto exact = certify.evaluate(best->shape);
        if (!exact) return std::nullopt;
        return Chosen{*best, *exact};
    }

    // (certified threshold of `values` capped at high, split used)
    std::pair<UInt128, SplitShape> threshold(std::span<const std::uint64_t> values, UInt128 high, SplitShape seed) const {
        const UInt128 low = lowest_p(product_of(values));
        if (low > high) return {high, seed}; // Every p with such a support exceeds high: nothing to prove
        const auto chosen = choose(values, to_double(low), seed);
        if (!chosen) return {high, seed};
        return {guided_last_uncovered(certified_, screening_, chosen->approximate, chosen->exact, low, high),
                chosen->exact.shape};
    }

    // V(r) = (prefix of `count` primes, r, the primes after r), filling `out`
    void completion_from(const Node& node, std::size_t count, std::uint64_t r, std::vector<std::uint64_t>& out) const {
        out.assign(node.primes.begin(), node.primes.begin() + static_cast<std::ptrdiff_t>(count));
        out.push_back(r);
        source_->primes_after(r, config_.omega - count - 1, out);
    }

    bool screened_covered(const Node& node, std::size_t count, std::uint64_t r) const {
        thread_local std::vector<std::uint64_t> values;
        completion_from(node, count, r, values);
        const UInt128 product = product_of(values);
        if (product >= node.bound) return true;
        thread_local dfscore::SplitEvaluator<double> screen;
        screen.reset(values);
        const auto at = screening_.at(to_double(lowest_p(product)));
        const auto best = dfscore::choose_split(screen, strategy(node.shape), [&](const dfscore::SplitValues<double>& v) {
            return -ScreeningCriterion::ratio(v, at);
        });
        return best && screening_.margin(*best, at) > 0;
    }

    bool certified_covered(const Node& node, std::size_t count, std::uint64_t r) const {
        thread_local std::vector<std::uint64_t> values;
        completion_from(node, count, r, values);
        const UInt128 product = product_of(values);
        if (product >= node.bound) return true; // p >= product + 1 > bound
        const UInt128 low = lowest_p(product);
        const auto chosen = choose(values, to_double(low), node.shape);
        return chosen && certified_.holds(chosen->exact, low);
    }

    /*
     * The exclusive bound on the next prime of `node` (which has `count` primes):
     * a value b with V(b) certified covered, close above the screening boundary.
     */
    std::uint64_t find_children_high(const Node& node, std::size_t count) const {
        const std::uint64_t first = node.next_after_last;
        const std::size_t remaining = config_.omega - count; // Values still to choose, r included
        // Trivially covered from r_trivial on: product * r^remaining > bound
        if (node.product >= node.bound) return first;
        const UInt128 quotient = node.bound / node.product;
        UInt128 root = dfscore::integer_root(quotient, static_cast<unsigned>(remaining)) + 1;
        constexpr std::uint64_t VALUE_LIMIT = std::uint64_t{1} << 62;
        bool clamped = false;
        if (root > VALUE_LIMIT) {
            root = VALUE_LIMIT;
            clamped = true;
        }
        const std::uint64_t trivial = static_cast<std::uint64_t>(root);
        if (first >= trivial && !clamped) return first;

        // Screening boundary: lowest r found with screened_covered(r)
        std::uint64_t low = first, high = trivial;
        std::uint64_t boundary;
        if (screened_covered(node, count, low)) {
            boundary = low;
        } else {
            while (high - low > 1) { // !covered(low), covered(high) (trivially, or assumed at the clamp)
                const std::uint64_t mid = low + (high - low) / 2;
                if (screened_covered(node, count, mid)) high = mid;
                else low = mid;
            }
            boundary = high;
        }
        // Certify at or just above it
        // (step about 1e-9 of the boundary, growing 4x per failure)
        std::uint64_t step = std::max<std::uint64_t>(1, boundary >> 30);
        std::uint64_t r = boundary;
        while (true) {
            if (r >= trivial && !clamped) return trivial;
            if (certified_covered(node, count, r)) return r;
            if (r >= trivial) throw std::overflow_error("hp: next-prime range exceeds 2^62 without being covered");
            r = trivial - boundary > step ? boundary + step : trivial;
            step *= 4;
        }
    }

    // Leaf bound grid for a node at depth omega - 1 (its children are complete supports)
    void build_leaf_grid(Node& node, std::size_t count) const {
        const std::uint64_t first = node.next_after_last;
        const std::uint64_t end = node.children_high;
        node.grid_size = 0;
        if (first >= end) return;
        const std::size_t points = config_.leaf_grid;
        const double ratio = det::pow(double(end) / double(first), 1.0 / double(points));
        thread_local std::vector<std::uint64_t> values;
        double position = double(first);
        std::uint64_t previous = 0;
        for (std::size_t j = 0; j < points; ++j, position *= ratio) {
            std::uint64_t g = j == 0 ? first : static_cast<std::uint64_t>(position);
            if (g <= previous) continue;
            if (g >= end) break;
            values.assign(node.primes.begin(), node.primes.begin() + static_cast<std::ptrdiff_t>(count));
            values.push_back(g);
            const UInt128 bound = threshold(values, node.bound, node.shape).first;
            node.grid_value[node.grid_size] = g;
            node.grid_bound[node.grid_size] = std::min(bound, node.bound);
            ++node.grid_size;
            previous = g;
        }
    }

    // The bound for the leaf (parent, prime): the grid point at or below the prime
    static UInt128 leaf_grid_bound(const Node& parent, std::uint64_t prime) {
        std::size_t j = parent.grid_size;
        while (j > 0 && parent.grid_value[j - 1] > prime) --j;
        return j == 0 ? parent.bound : parent.grid_bound[j - 1];
    }
};

static_assert(dfscore::SearchPolicy<HpPolicy>);

} // namespace hp
