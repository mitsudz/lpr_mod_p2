/**
 * partition.hpp: cutting a whole search into about N disjoint tasks that cover
 * it exactly once, for any SearchPolicy. The tasks can be run anywhere, in any
 * order, by any mix of single-threaded runs, schedulers and nodes (shards.hpp,
 * and later the cross-node protocols), and their statistics simply add up.
 *
 * A region (task.hpp) is a fixed prefix plus the siblings in [low, base_high)
 * at its base depth b. Starting from the root task, regions are refined, in
 * first-in first-out order (shallowest first), until there are enough:
 *
 *  - Halving. If the region has at least two surviving siblings, split it at
 *    the first prime at or above the middle value of the surviving block,
 *    exactly as split_region does: the lower half gets base_high = mid, the
 *    upper half keeps the region's base_high. Survivors are found with the
 *    policy's monotone PruneRest (policy.hpp), so no work is lost.
 *  - Descending. If exactly one sibling v survives and the policy descends into
 *    it, the region is replaced by v's children: base depth b + 1, values from
 *    first_choice upward.
 *  - Otherwise (an Emit or Skip sibling, or no survivor) the region stays as it is.
 *
 * Exact statistics. A single-threaded run of a region visits (calls expand on)
 * its siblings. Halving changes nothing about that: the lower half stops at
 * base_high without a visit, and the upper half still makes the visit to the
 * first pruned sibling. Descending removes two visits from every task: the one
 * to v itself and, if the next sibling lies inside the region, the visit that
 * prunes it. partition() makes those visits itself and counts them in
 * Partition::counters, so
 *     Partition::counters + the statistics of running every task
 *         = the statistics of one run of the whole search,
 * every DFS counter and the checksum included. (Expansions made only to locate
 * survivors, like split_region's, are not counted: a single run never makes them.)
 **/

#pragma once

#include "../dfs.hpp"
#include "../misc_tooling/counters.hpp"
#include "../policy.hpp"
#include "../task.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <stdexcept>
#include <string>
#include <vector>

namespace dfscore {

struct Partition {
    std::vector<Task> tasks;   // Disjoint; together they cover the search exactly once
    CoreCounters counters;     // The visits made here that a single run makes outside the tasks
};

/*
 * About `target` tasks (at least 1; fewer only if the search cannot be cut that
 * finely). `max_base_depth` stops descending below that base depth.
 */
template <SearchPolicy P>
Partition partition(const P& policy, const PrimeSource& source, std::size_t target,
                    std::size_t max_base_depth = UNBOUNDED) {
    Partition result;
    if (target == 0) target = 1;
    std::deque<Task> open = {DfsStack<P>::root_task(policy)}; // Regions that may still be refined
    DfsStack<P> stack(policy, source);
    typename P::Node scratch;

    while (!open.empty() && open.size() + result.tasks.size() < target) {
        Task region = std::move(open.front());
        open.pop_front();
        std::string why;
        if (!stack.restore(region, &why)) throw std::logic_error("partition: a region does not restore: " + why);
        const std::size_t b = region.base_depth;
        const auto& node = stack.node(b);
        const std::uint64_t low = stack.current_value(b); // The least prime >= region.path[b]
        const std::uint64_t range_end = std::min(region.base_high, policy.max_choice(node, b));

        // pruned(v): the first prime >= v is out of range or PruneRest (monotone in v)
        auto pruned = [&](std::uint64_t v) {
            const std::uint64_t prime = source.next_prime_at_least(v);
            return prime >= range_end || stack.sibling_fate(b, prime) == Verdict::PruneRest;
        };
        if (low >= range_end || pruned(low)) { // No survivor: the run only makes (and counts) one visit
            result.tasks.push_back(std::move(region));
            continue;
        }
        const std::uint64_t second = source.next_prime_at_least(low + 1);
        if (!pruned(second)) {
            // At least two survivors: find the end of the surviving block (gallop, then bisect)
            std::uint64_t left = second + 1, right = range_end; // Values < left survive; pruned(right)
            for (std::uint64_t step = 1;; step *= 2) {
                const std::uint64_t probe = range_end - second > step ? second + step : range_end;
                if (probe >= range_end) break;
                if (pruned(probe)) {
                    right = probe;
                    break;
                }
                left = probe + 1;
            }
            while (left < right) {
                const std::uint64_t probe = left + (right - left) / 2;
                if (pruned(probe)) right = probe;
                else left = probe + 1;
            }
            const std::uint64_t feasible_end = left;
            std::uint64_t mid = source.next_prime_at_least(low + (feasible_end - low) / 2);
            if (mid <= low) mid = second;
            Task lower = region, upper = region;
            lower.base_high = mid;
            upper.path[b] = mid;
            open.push_back(std::move(lower));
            open.push_back(std::move(upper));
            continue;
        }
        // Exactly one survivor, low
        if (b + 1 >= policy.depth_limit() || b + 1 > max_base_depth) {
            result.tasks.push_back(std::move(region));
            continue;
        }
        const Expansion e = policy.expand(node, b, low, scratch);
        if (e.verdict != Verdict::Descend) {
            result.tasks.push_back(std::move(region));
            continue;
        }
        // Make (and count) the visits that leave the tasks: low itself, and the pruning visit to second
        ++result.counters.nodes_visited;
        ++result.counters.expansions_by_kind[e.kind];
        if (second < range_end) {
            typename P::Node pruned_child;
            const Expansion p = policy.expand(node, b, second, pruned_child);
            if (p.verdict != Verdict::PruneRest) throw std::logic_error("partition: PruneRest is not monotone");
            ++result.counters.nodes_visited;
            ++result.counters.expansions_by_kind[p.kind];
            ++result.counters.pruned;
        }
        Task child;
        child.base_depth = b + 1;
        child.base_high = UNBOUNDED;
        child.depth = b + 1;
        child.path.assign(region.path.begin(), region.path.begin() + static_cast<std::ptrdiff_t>(b));
        child.path.push_back(low);
        child.path.push_back(policy.first_choice(scratch, b + 1, low));
        open.push_back(std::move(child));
    }
    for (Task& t : open) result.tasks.push_back(std::move(t));
    std::string why;
    if (!tasks_disjoint(result.tasks, &why)) throw std::logic_error("partition: tasks overlap: " + why);
    return result;
}

} // namespace dfscore
