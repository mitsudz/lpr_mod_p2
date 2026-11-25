/**
 * counters.hpp: run statistics.
 *
 * CoreCounters are the search's own counts (DFS, splitting, stealing). A problem
 * adds its own counters as any type satisfying CounterSet. Each thread counts
 * into private copies (no locking on the hot path) and periodically adds them
 * into a RunStats, which the monitor reads and the caller prints at the end.
 *
 * Every field is visited by for_each_field (name, value), so checkpoints and
 * summaries can handle any counter set generically. All fields are sums mod
 * 2^64, so merging is order-independent: a parallel run's DFS counters and
 * checksum must equal a single-threaded run's exactly.
 *
 * Ported from lpr src/stats.hpp, without the Grosswald-specific fields.
 **/

#pragma once

#include "../policy.hpp"

#include <array>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dfscore {

// A problem's counters: default-constructible (zero), mergeable, and enumerable.
// for_each_field must call f(std::string_view name, std::uint64_t& value) for every field.
template <class C>
concept CounterSet = std::default_initializable<C> && std::copyable<C>
    && requires(C& counters, const C& other) {
           counters.merge(other);
           counters.for_each_field([](std::string_view, std::uint64_t&) {});
       };

/*
 * Adds every field of `from` into the same field of `into` (mod 2^64). Any type
 * whose fields are all sums can implement merge() as add_fields(*this, other).
 */
template <class C>
void add_fields(C& into, const C& from) {
    C copy = from; // for_each_field takes non-const references
    std::vector<std::uint64_t> values;
    copy.for_each_field([&](std::string_view, std::uint64_t& value) { values.push_back(value); });
    std::size_t i = 0;
    into.for_each_field([&](std::string_view, std::uint64_t& value) { value += values[i++]; });
}

// A problem without counters of its own
struct NoCounters {
    void merge(const NoCounters&) {}
    template <class F>
    void for_each_field(F&&) {}
};

inline constexpr std::size_t MAX_SPLIT_DEPTHS = 64;

struct CoreCounters {
    // DFS (identical across single-threaded and parallel runs)
    std::uint64_t nodes_visited = 0;    // Calls of expand during the search
    std::uint64_t emitted = 0;          // Emit verdicts
    std::uint64_t pruned = 0;           // PruneRest verdicts
    std::uint64_t skipped = 0;          // Skip verdicts
    std::uint64_t checksum = 0;         // Sum of the prefix hashes of emitted nodes
    std::array<std::uint64_t, MAX_EXPANSION_KINDS> expansions_by_kind = {};

    // Splitting and work stealing (depend on timing)
    std::uint64_t regions_split = 0;    // Regions split off and handed over
    std::uint64_t region_step_downs = 0; // Base depth moved down: the base level had nothing to give
    std::array<std::uint64_t, MAX_SPLIT_DEPTHS> splits_at_depth = {};
    std::uint64_t steal_requests = 0;
    std::uint64_t steal_refusals = 0;
    std::uint64_t steal_withdrawals = 0; // Requests withdrawn unanswered at termination
    std::uint64_t requests_refused_idle = 0; // Refused by a worker without a region
    std::uint64_t requests_refused_busy = 0; // Refused by a busy worker with nothing to give
    std::uint64_t worker_idle_ns = 0;
    std::uint64_t steal_wait_ns = 0;
    std::uint64_t steal_backoff_ns = 0;
    std::uint64_t split_ns = 0;

    template <class F>
    void for_each_field(F&& f) {
        f("nodes_visited", nodes_visited);
        f("emitted", emitted);
        f("pruned", pruned);
        f("skipped", skipped);
        f("checksum", checksum);
        for (std::size_t k = 0; k < expansions_by_kind.size(); ++k) {
            f(indexed("expansions_by_kind", k), expansions_by_kind[k]);
        }
        f("regions_split", regions_split);
        f("region_step_downs", region_step_downs);
        for (std::size_t d = 0; d < splits_at_depth.size(); ++d) {
            f(indexed("splits_at_depth", d), splits_at_depth[d]);
        }
        f("steal_requests", steal_requests);
        f("steal_refusals", steal_refusals);
        f("steal_withdrawals", steal_withdrawals);
        f("requests_refused_idle", requests_refused_idle);
        f("requests_refused_busy", requests_refused_busy);
        f("worker_idle_ns", worker_idle_ns);
        f("steal_wait_ns", steal_wait_ns);
        f("steal_backoff_ns", steal_backoff_ns);
        f("split_ns", split_ns);
    }

    // Every field is a sum (wrapping, for the checksum)
    void merge(const CoreCounters& other) { add_fields(*this, other); }

    // The fields that must be identical between any two runs of the same search
    // (everything except splitting, stealing and timing)
    bool same_search_as(const CoreCounters& other) const {
        return nodes_visited == other.nodes_visited && emitted == other.emitted && pruned == other.pruned
               && skipped == other.skipped && checksum == other.checksum
               && expansions_by_kind == other.expansions_by_kind;
    }

private:
    static std::string indexed(std::string_view name, std::size_t index) {
        return std::string(name) + "." + std::to_string(index);
    }
};

static_assert(CounterSet<CoreCounters>);
static_assert(CounterSet<NoCounters>);

/*
 * The merged statistics of a run. Threads add their private counters with add()
 * (which zeroes them, so each count is added exactly once); snapshot() reads a
 * consistent copy.
 */
template <CounterSet Problem>
class RunStats {
public:
    void add(CoreCounters& core, Problem& problem) {
        std::lock_guard<std::mutex> lock(mutex_);
        core_.merge(core);
        problem_.merge(problem);
        core = CoreCounters{};
        problem = Problem{};
    }

    std::pair<CoreCounters, Problem> snapshot() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return {core_, problem_};
    }

private:
    mutable std::mutex mutex_;
    CoreCounters core_;
    Problem problem_;
};

// One thread's private counters, published into a RunStats at most once per interval
template <CounterSet Problem>
struct LocalStats {
    CoreCounters core;
    Problem problem;
    std::chrono::steady_clock::time_point last_publish = std::chrono::steady_clock::now();

    void publish(RunStats<Problem>& stats) {
        stats.add(core, problem);
        last_publish = std::chrono::steady_clock::now();
    }

    void maybe_publish(RunStats<Problem>& stats, std::chrono::milliseconds interval) {
        if (std::chrono::steady_clock::now() - last_publish >= interval) {
            publish(stats);
        }
    }
};

} // namespace dfscore
