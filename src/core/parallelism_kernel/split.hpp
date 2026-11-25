/**
 * split.hpp: splitting a region in two (for work stealing), and a
 * single-threaded driver that splits on purpose, to test splitting without threads.
 *
 * Only untouched siblings at the base depth b are given away. With cur the
 * sibling in progress (or about to be visited) at b, the untouched siblings are
 * the primes in (cur, range_end), where range_end is the smaller of the
 * region's base_high and the level's max_choice. PruneRest is monotone across
 * siblings, so the survivors form an initial block [low, feasible_end), found
 * by a galloping then binary search over values with sibling_fate. The thief gets
 * [mid, base_high) with mid the first prime at or above the middle value of
 * that block; the victim keeps [cur, mid).
 *
 * If no untouched sibling survives, all the remaining work is under cur, so the
 * base moves one level down (behaviour-preserving) and the search repeats. The
 * one visit the single-threaded search would make to sibling `low` (and its
 * prune) is counted then, so every DFS counter still equals a single-threaded
 * run's exactly.
 *
 * Ported from lpr src/generate_supports.hpp (split_region, sibling_fate,
 * generate_supports_split_test), on values instead of prime indices.
 **/

#pragma once

#include "../dfs.hpp"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <deque>

namespace dfscore {

/*
 * Splits off part of the region in `stack` into `out`. Call between DFS
 * iterations, on the stack's own thread. Base depths deeper than
 * max_split_depth are never split. Returns false (and leaves `out` unchanged)
 * if nothing can be given away.
 */
template <SearchPolicy P>
bool split_region(DfsStack<P>& stack, std::size_t max_split_depth, Region<typename P::Node>& out,
                  CoreCounters& counters) {
    const P& policy = stack.policy();
    const PrimeSource& source = stack.source();
    const std::size_t limit = policy.depth_limit();

    while (true) {
        const std::size_t b = stack.base_depth();
        if (b > max_split_depth || b >= limit) {
            return false;
        }
        const std::uint64_t cur = stack.current_value(b);
        const std::uint64_t max_choice = policy.max_choice(stack.node(b), b);
        const std::uint64_t range_end = std::min(stack.base_high(), max_choice);

        // pruned(v): the first prime >= v is out of range or PruneRest. Monotone in v.
        auto pruned = [&](std::uint64_t v) {
            const std::uint64_t prime = source.next_prime_at_least(v);
            return prime >= range_end || stack.sibling_fate(b, prime) == Verdict::PruneRest;
        };

        // feasible_end: the first value v >= low with pruned(v). Gallop up from low
        // (so probes stay near the survivors even when range_end is unbounded),
        // then binary search the last step.
        std::uint64_t feasible_end = range_end;
        const std::uint64_t low = cur < range_end ? source.next_prime_at_least(cur + 1) : range_end;
        if (low >= range_end || pruned(low)) {
            feasible_end = low;
        } else {
            std::uint64_t left = low + 1, right = range_end; // Values < left survive; pruned(right)
            for (std::uint64_t step = 1;; step *= 2) {
                const std::uint64_t probe = range_end - low > step ? low + step : range_end;
                if (probe >= range_end) {
                    break;
                }
                if (pruned(probe)) {
                    right = probe;
                    break;
                }
                left = probe + 1;
            }
            while (left < right) {
                const std::uint64_t probe = left + (right - left) / 2;
                if (pruned(probe)) {
                    right = probe;
                } else {
                    left = probe + 1;
                }
            }
            feasible_end = left;
        }

        if (feasible_end > low) { // At least the sibling `low` survives
            std::uint64_t mid = source.next_prime_at_least(low + (feasible_end - low) / 2);
            if (mid >= feasible_end) {
                mid = low;
            }
            stack.export_region(b, mid, stack.base_high(), out);
            stack.set_base(b, mid);
            ++counters.regions_split;
            if (b < counters.splits_at_depth.size()) {
                ++counters.splits_at_depth[b];
            }
            return true;
        }

        // Nothing at b to give away. Step down if the DFS is below b, so that all
        // remaining work is in the subtree of cur.
        if (stack.depth() <= b) {
            return false;
        }
        if (low < range_end) {
            // The search would visit sibling `low` after finishing cur and prune it:
            // count that visit exactly as run_region would
            ++counters.nodes_visited;
            typename P::Node scratch;
            const Expansion e = policy.expand(stack.node(b), b, low, scratch);
            assert(e.verdict == Verdict::PruneRest && "feasible_end == low means sibling low is pruned");
            ++counters.expansions_by_kind[e.kind];
            ++counters.pruned;
        }
        stack.set_base(b + 1, UNBOUNDED);
        ++counters.region_step_downs;
    }
}

/*
 * Split test (single-threaded): every `interval` DFS iterations the current
 * region is split and the split-off region is queued; queued regions run once
 * the current one is finished (last in first out, or first in first out with
 * `fifo`). The emitted nodes, checksum and every DFS counter must equal a plain
 * single-threaded run.
 */
template <SearchPolicy P, class Emit>
void run_split_test(const P& policy, const PrimeSource& source, Emit& emit, CoreCounters& counters,
                    std::size_t interval, bool fifo, std::size_t max_split_depth = UNBOUNDED) {
    constexpr std::size_t MAX_PENDING = 100000;
    DfsStack<P> stack(policy, source);
    std::deque<Region<typename P::Node>> pending;
    std::size_t steps = 0;

    auto poll = [&](DfsStack<P>& st) {
        if (++steps < interval || pending.size() >= MAX_PENDING) return;
        steps = 0;
        pending.emplace_back();
        if (!split_region(st, max_split_depth, pending.back(), counters)) {
            pending.pop_back();
        }
    };

    stack.run_region(emit, poll, counters);
    while (!pending.empty()) {
        if (fifo) {
            stack.load(pending.front());
            pending.pop_front();
        } else {
            stack.load(pending.back());
            pending.pop_back();
        }
        stack.run_region(emit, poll, counters);
    }
}

} // namespace dfscore
