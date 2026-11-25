/**
 * task.hpp: a unit of remaining work, as plain values.
 *
 * A region of the search tree is a fixed prefix (the primes chosen above
 * base_depth) plus the siblings at base_depth with values in
 * [path[base_depth], base_high); depths below base_depth are unrestricted. Its
 * leaves form one contiguous block in lexicographic order.
 *
 * A Task is a region together with a position inside it: path[d] for d < depth
 * is the prime chosen at depth d, and path[depth] is the next value to try at
 * the current depth. Everything before the position has been searched; nothing
 * after it has. Tasks are what work stealing hands between nodes, what
 * checkpoints store, and what restore() (dfs.hpp) rebuilds a DFS stack from.
 *
 * Paths store prime values, not indices into a prime list, so a task does not
 * depend on how primes are generated.
 **/

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

namespace dfscore {

inline constexpr std::uint64_t UNBOUNDED = std::numeric_limits<std::uint64_t>::max();

struct Task {
    std::size_t base_depth = 0;
    std::uint64_t base_high = UNBOUNDED;
    std::size_t depth = 0;
    std::vector<std::uint64_t> path; // depth + 1 values

    bool operator==(const Task&) const = default;
};

/*
 * True if no two tasks cover a common prefix (else false, with a reason).
 * In lexicographic order of value tuples a task covers [low, high), where low
 * is its path and high is (path[0..base_depth), base_high). A shorter bound
 * compares on fewer values. Sorted by low, the intervals are disjoint iff each
 * ends at or before the next begins. Ported from lpr (on values, not indices).
 */
inline bool tasks_disjoint(const std::vector<Task>& tasks, std::string* error) {
    struct Interval {
        std::vector<std::uint64_t> low, high;
        std::size_t task;
    };
    std::vector<Interval> intervals;
    for (std::size_t k = 0; k < tasks.size(); ++k) {
        const Task& t = tasks[k];
        if (t.depth == t.base_depth && t.path[t.base_depth] >= t.base_high) {
            continue; // Finished: covers nothing
        }
        Interval interval{t.path,
                          std::vector<std::uint64_t>(t.path.begin(), t.path.begin() + static_cast<std::ptrdiff_t>(t.base_depth)),
                          k};
        interval.high.push_back(t.base_high);
        intervals.push_back(std::move(interval));
    }
    std::sort(intervals.begin(), intervals.end(), [](const Interval& a, const Interval& b) { return a.low < b.low; });
    for (std::size_t i = 0; i + 1 < intervals.size(); ++i) {
        const Interval& a = intervals[i];
        const Interval& b = intervals[i + 1];
        // b.low >= a.high on their common values, and if equal there b.low must be
        // at least as long (a shorter lower bound would include tuples below a.high)
        const std::size_t m = std::min(a.high.size(), b.low.size());
        const auto m_signed = static_cast<std::ptrdiff_t>(m);
        const bool equal = std::equal(b.low.begin(), b.low.begin() + m_signed, a.high.begin());
        const bool after = std::lexicographical_compare(a.high.begin(), a.high.begin() + m_signed,
                                                        b.low.begin(), b.low.begin() + m_signed);
        if (!(after || (equal && b.low.size() >= a.high.size()))) {
            if (error) {
                *error = "tasks " + std::to_string(a.task + 1) + " and " + std::to_string(b.task + 1) + " overlap";
            }
            return false;
        }
    }
    return true;
}

// One line of text: "base_depth base_high depth v0 v1 ... v_depth"
inline std::string to_text(const Task& task) {
    std::ostringstream out;
    out << task.base_depth << ' ' << task.base_high << ' ' << task.depth;
    for (std::uint64_t value : task.path) {
        out << ' ' << value;
    }
    return out.str();
}

// Inverse of to_text; false if the line is malformed
inline bool from_text(const std::string& line, Task& task) {
    std::istringstream in(line);
    Task parsed;
    if (!(in >> parsed.base_depth >> parsed.base_high >> parsed.depth)) {
        return false;
    }
    parsed.path.resize(parsed.depth + 1);
    for (std::uint64_t& value : parsed.path) {
        if (!(in >> value)) {
            return false;
        }
    }
    std::string extra;
    if (in >> extra) {
        return false;
    }
    task = std::move(parsed);
    return true;
}

} // namespace dfscore
