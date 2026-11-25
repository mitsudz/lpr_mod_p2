/**
 * policy.hpp: the interface between the generic search and a problem.
 *
 * The core runs a depth-first search over strictly increasing tuples of primes
 * (q_0 < q_1 < ... ) of length at most depth_limit(). A node at depth d is a
 * prefix of d primes; its children choose q_d. Everything problem-specific
 * (what a node stores, when a subtree can be discarded, what to do at a leaf)
 * is supplied by a policy type satisfying SearchPolicy.
 *
 * The single hook with problem logic is expand(parent, depth, prime, child): it
 * decides the fate of choosing `prime` at `depth` under `parent`, and fills in
 * the child's state. The DFS, region replay (restore) and work splitting
 * (sibling_fate) all go through it, so they can never disagree.
 *
 * Soundness contract (the policy's responsibility; a violation silently loses
 * work rather than crashing):
 *  - PruneRest means no completion of this choice, nor of any later sibling,
 *    needs to be visited. Splitting relies on this being monotone: once a
 *    sibling returns PruneRest, every larger sibling would too.
 *  - Skip discards only this sibling. A sibling at or after the first PruneRest
 *    sibling must itself return PruneRest, never Skip: test prune conditions
 *    before skip conditions.
 *  - Emit hands the node to the problem's emit callable and does not descend
 *    (a leaf, or a "cut" node whose remaining support is handled by the problem).
 *  - Descend is not allowed at depth depth_limit() - 1.
 *  - expand must be deterministic and must not depend on anything but its
 *    arguments and the policy's immutable configuration.
 **/

#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace dfscore {

enum class Verdict : std::uint8_t { Descend, Emit, PruneRest, Skip };

// The outcome of expand: the verdict and a policy-defined tag (< MAX_EXPANSION_KINDS)
// saying which check decided it, which the core counts (e.g. "first child reused",
// "inherited bound prune", "criterion evaluated").
struct Expansion {
    Verdict verdict;
    std::uint8_t kind = 0;
};

inline constexpr std::size_t MAX_EXPANSION_KINDS = 16;

template <class P>
concept SearchPolicy = requires(const P& policy, const typename P::Node& parent, typename P::Node& child,
                                std::size_t depth, std::uint64_t prime) {
    typename P::Node;
    requires std::copyable<typename P::Node>;
    requires std::default_initializable<typename P::Node>;
    requires std::equality_comparable<typename P::Node>; // For replay cross-checks

    // Capacity of the DFS stack (a compile-time bound on depth_limit())
    { P::max_depth } -> std::convertible_to<std::size_t>;
    // Number of primes in a complete tuple; nodes at this depth are never created
    { policy.depth_limit() } -> std::convertible_to<std::size_t>;
    // State of the empty prefix
    { policy.root() } -> std::convertible_to<typename P::Node>;
    // Smallest value allowed at `depth` under `parent`, whose last prime is
    // `prime` (0 at depth 0). Usually prime + 1. The DFS starts at the least prime >= it.
    { policy.first_choice(parent, depth, prime) } -> std::convertible_to<std::uint64_t>;
    // Exclusive upper bound on the values chosen at `depth` under `parent`
    // (UINT64_MAX if only PruneRest ends the level)
    { policy.max_choice(parent, depth) } -> std::convertible_to<std::uint64_t>;
    // The decision for choosing `prime` at `depth`; fills `child` unless pruned or skipped
    { policy.expand(parent, depth, prime, child) } -> std::same_as<Expansion>;
};

// What the core calls at every Emit: the emitted node's state and its primes
template <class E, class Node>
concept EmitFor = requires(E& emit, const Node& node, std::span<const std::uint64_t> primes) {
    emit(node, primes);
};

} // namespace dfscore
