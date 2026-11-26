/**
 * dfs.hpp: the generic depth-first search over increasing tuples of primes.
 *
 * DfsStack<P> holds one frame per depth: the state (P::Node) of the prefix of
 * that length, its prefix hash, and a PrimeCursor walking the candidate primes
 * for the next choice. run_region searches one region (task.hpp), calling
 * P::expand for every sibling it visits and the caller's emit at every Emit.
 *
 * All problem logic is in P::expand. run_region, restore (rebuilding a stack
 * from a Task by replaying its path) and sibling_fate (used to split regions)
 * all call it, so a replayed or split region is searched exactly as the
 * single-threaded search would search it.
 *
 * Ported from lpr src/generate_supports.hpp (DfsStack, run_region, restore).
 **/

#pragma once

#include "arithmetic_kernel/primes.hpp"
#include "misc_tooling/counters.hpp"
#include "misc_tooling/hash.hpp"
#include "policy.hpp"
#include "task.hpp"

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <type_traits>
#include <vector>

namespace dfscore {

/*
 * A region handed from one worker to another: the frames above and at its base
 * depth (copied, so the receiver need not replay them), the chosen primes above
 * the base, and the first sibling value at the base.
 */
template <class Node>
struct Region {
    std::size_t base_depth = 0;
    std::uint64_t base_high = UNBOUNDED;
    std::uint64_t start = 0;              // First value to try at base_depth
    std::vector<Node> nodes;              // nodes[d] for d <= base_depth
    std::vector<std::uint64_t> hashes;    // Prefix hashes, as nodes
    std::vector<std::uint64_t> prefix;    // The primes chosen at depths < base_depth

    Task task() const {
        Task t{base_depth, base_high, base_depth, prefix};
        t.path.push_back(start);
        return t;
    }
};

template <SearchPolicy P>
class DfsStack {
public:
    using Node = typename P::Node;
    static constexpr std::size_t CAPACITY = P::max_depth;

    DfsStack(const P& policy, const PrimeSource& source) : policy_(&policy), source_(&source) {
        assert(policy.depth_limit() >= 1 && policy.depth_limit() <= CAPACITY);
        for (auto& frame : frames_) {
            frame.cursor.attach(source);
        }
        reset_root();
    }

    DfsStack(const DfsStack&) = delete;
    DfsStack& operator=(const DfsStack&) = delete;

    // The whole search: the empty prefix, every value allowed at depth 0
    void reset_root() {
        frames_[0].node = policy_->root();
        frames_[0].hash = 0;
        depth_ = 0;
        base_depth_ = 0;
        base_high_ = UNBOUNDED;
        frames_[0].cursor.seek(policy_->first_choice(frames_[0].node, 0, 0));
    }

    // The task for the whole search
    static Task root_task(const P& policy) {
        Node root = policy.root();
        return Task{0, UNBOUNDED, 0, {policy.first_choice(root, 0, 0)}};
    }

    // The current position. Valid at the top of a run_region iteration (a safe point).
    Task task() const {
        Task t{base_depth_, base_high_, depth_, {}};
        t.path.assign(prefix_.begin(), prefix_.begin() + static_cast<std::ptrdiff_t>(depth_));
        t.path.push_back(frames_[depth_].cursor.current());
        return t;
    }

    // Become `region`: copy its frames and start at its first sibling
    void load(const Region<Node>& region) {
        assert(region.nodes.size() == region.base_depth + 1 && region.prefix.size() == region.base_depth);
        for (std::size_t d = 0; d <= region.base_depth; ++d) {
            frames_[d].node = region.nodes[d];
            frames_[d].hash = region.hashes[d];
        }
        for (std::size_t d = 0; d < region.base_depth; ++d) {
            prefix_[d] = region.prefix[d];
        }
        depth_ = region.base_depth;
        base_depth_ = region.base_depth;
        base_high_ = region.base_high;
        frames_[depth_].cursor.seek(region.start);
    }

    // Copy the frames at and above `base` into `out` (for handing over a split-off region)
    void export_region(std::size_t base, std::uint64_t start, std::uint64_t high, Region<Node>& out) const {
        out.base_depth = base;
        out.base_high = high;
        out.start = start;
        out.nodes.resize(base + 1);
        out.hashes.resize(base + 1);
        for (std::size_t d = 0; d <= base; ++d) {
            out.nodes[d] = frames_[d].node;
            out.hashes[d] = frames_[d].hash;
        }
        out.prefix.assign(prefix_.begin(), prefix_.begin() + static_cast<std::ptrdiff_t>(base));
    }

    /*
     * Becomes `task` by replaying its path from the root through P::expand.
     * Returns false (with a reason) if the task is malformed or is not a
     * position run_region can reach: a value that is not prime, below the
     * level's first choice, at or above its bound or the region's base_high,
     * or a choice that expand does not descend into. Callers holding the live
     * frames compare them afterwards (same_frames).
     */
    bool restore(const Task& task, std::string* error) {
        auto fail = [&](const std::string& why) {
            if (error) *error = why;
            return false;
        };
        const std::size_t limit = policy_->depth_limit();
        if (task.depth >= limit) return fail("depth out of range");
        if (task.base_depth > task.depth) return fail("base depth below the position");
        if (task.path.size() != task.depth + 1) return fail("path length does not match depth");
        reset_root();
        for (std::size_t d = 0; d <= task.depth; ++d) {
            const std::uint64_t value = task.path[d];
            const std::uint64_t previous = d == 0 ? 0 : task.path[d - 1];
            if (value < policy_->first_choice(frames_[d].node, d, previous)) return fail("value below the level's first choice");
            if (d == task.depth) {
                break; // The next value to try: the search resumes at the least prime >= it
            }
            if (!source_->is_prime(value)) return fail("value is not prime");
            if (value >= policy_->max_choice(frames_[d].node, d)) return fail("value beyond the level's bound");
            if (d == task.base_depth && value >= task.base_high) return fail("path leaves its region");
            const Expansion e = policy_->expand(frames_[d].node, d, value, frames_[d + 1].node);
            if (e.verdict != Verdict::Descend) return fail("path prefix is not descended into at depth " + std::to_string(d));
            prefix_[d] = value;
            frames_[d].cursor.seek(value);
            frames_[d + 1].hash = extend_hash(frames_[d].hash, value);
        }
        depth_ = task.depth;
        base_depth_ = task.base_depth;
        base_high_ = task.base_high;
        frames_[depth_].cursor.seek(task.path[depth_]);
        return true;
    }

    // Same nodes and hashes at depths 0..depth (the replay cross-check)
    bool same_frames(const DfsStack& other, std::size_t depth) const {
        for (std::size_t d = 0; d <= depth; ++d) {
            if (!(frames_[d].node == other.frames_[d].node) || frames_[d].hash != other.frames_[d].hash) {
                return false;
            }
        }
        return true;
    }

    bool same_frames(const Region<Node>& region) const {
        for (std::size_t d = 0; d <= region.base_depth; ++d) {
            if (!(frames_[d].node == region.nodes[d]) || frames_[d].hash != region.hashes[d]) {
                return false;
            }
        }
        return true;
    }

    std::size_t depth() const { return depth_; }
    std::size_t base_depth() const { return base_depth_; }
    std::uint64_t base_high() const { return base_high_; }
    const Node& node(std::size_t d) const { return frames_[d].node; }
    std::uint64_t current_value(std::size_t d) const { return frames_[d].cursor.current(); }
    std::span<const std::uint64_t> prefix(std::size_t length) const { return {prefix_.data(), length}; }
    const P& policy() const { return *policy_; }
    const PrimeSource& source() const { return *source_; }

    void set_base(std::size_t depth, std::uint64_t high) {
        assert(depth <= depth_);
        base_depth_ = depth;
        base_high_ = high;
    }

    /*
     * Searches the region in this stack, calling emit(node, primes) at every
     * Emit. poll(stack) is called at the top of every iteration, when the stack
     * is between nodes (a safe point); it may split the region, which only moves
     * the base depth down or lowers base_high. If poll returns bool, false
     * abandons the region at once (the stack is left at that safe point).
     */
    template <class Emit, class Poll>
    void run_region(Emit& emit, Poll&& poll, CoreCounters& counters) {
        [[maybe_unused]] const std::size_t limit = policy_->depth_limit(); // Only in asserts
        while (true) {
            if constexpr (std::is_same_v<std::invoke_result_t<Poll&, DfsStack&>, bool>) {
                if (!poll(*this)) return;
            } else {
                poll(*this);
            }
            const std::size_t d = depth_;
            Frame& frame = frames_[d];
            const std::uint64_t value = frame.cursor.current();
            if ((d == base_depth_ && value >= base_high_) || value >= policy_->max_choice(frame.node, d)) {
                if (!backtrack()) break;
                continue;
            }
            ++counters.nodes_visited;
            const Expansion e = policy_->expand(frame.node, d, value, frames_[d + 1].node);
            assert(e.kind < MAX_EXPANSION_KINDS);
            ++counters.expansions_by_kind[e.kind];
            switch (e.verdict) {
            case Verdict::PruneRest:
                ++counters.pruned;
                if (!backtrack()) return;
                break;
            case Verdict::Skip:
                ++counters.skipped;
                frame.cursor.advance();
                break;
            case Verdict::Emit: {
                prefix_[d] = value;
                const std::uint64_t hash = extend_hash(frame.hash, value);
                frames_[d + 1].hash = hash;
                ++counters.emitted;
                counters.checksum += hash;
                emit(static_cast<const Node&>(frames_[d + 1].node), std::span<const std::uint64_t>(prefix_.data(), d + 1));
                frame.cursor.advance();
                break;
            }
            case Verdict::Descend:
                assert(d + 1 < limit && "Descend at the last depth");
                prefix_[d] = value;
                frames_[d + 1].hash = extend_hash(frame.hash, value);
                ++depth_;
                frames_[depth_].cursor.seek(policy_->first_choice(frames_[depth_].node, depth_, value));
                break;
            }
        }
    }

    /*
     * What expand decides for choosing `value` at depth `d` under the current
     * frame at d, without counting anything or changing the stack. Used by
     * split_region to locate the siblings that survive.
     */
    Verdict sibling_fate(std::size_t d, std::uint64_t value) {
        return policy_->expand(frames_[d].node, d, value, scratch_).verdict;
    }

private:
    struct Frame {
        Node node;
        std::uint64_t hash = 0; // Hash of the prefix of this frame's length
        PrimeCursor cursor;     // The candidate values for the choice at this depth
    };

    const P* policy_;
    const PrimeSource* source_;
    std::array<Frame, CAPACITY + 1> frames_;
    std::array<std::uint64_t, CAPACITY> prefix_ = {};
    Node scratch_;
    std::size_t depth_ = 0;
    std::size_t base_depth_ = 0;
    std::uint64_t base_high_ = UNBOUNDED;

    // Pop the current depth and advance the parent; false once the region is done
    bool backtrack() {
        if (depth_ == base_depth_) return false;
        --depth_;
        frames_[depth_].cursor.advance();
        return true;
    }
};

// A poll that does nothing (single-threaded searches)
struct NoPoll {
    template <class Stack>
    void operator()(Stack&) const {}
};

// Searches the whole tree on the calling thread
template <SearchPolicy P, class Emit>
void run_single(const P& policy, const PrimeSource& source, Emit& emit, CoreCounters& counters) {
    DfsStack<P> stack(policy, source);
    stack.run_region(emit, NoPoll{}, counters);
}

/*
 * Searches the given tasks on the calling thread (e.g. the remaining tasks of a
 * snapshot). False, with a reason, if a task does not restore.
 */
template <SearchPolicy P, class Emit>
bool run_tasks(const P& policy, const PrimeSource& source, const std::vector<Task>& tasks, Emit& emit,
               CoreCounters& counters, std::string* error) {
    DfsStack<P> stack(policy, source);
    for (const Task& task : tasks) {
        if (!stack.restore(task, error)) {
            return false;
        }
        stack.run_region(emit, NoPoll{}, counters);
    }
    return true;
}

} // namespace dfscore
