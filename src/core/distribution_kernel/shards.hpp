/**
 * shards.hpp: static distribution. A partition (partition.hpp) is dealt into K
 * shard checkpoints; each shard is then an ordinary run (resume the shard's
 * checkpoint, in any mode, on any node, with its own periodic checkpoints and
 * requeueing), and the finished shards are merged.
 *
 * A shard is a Checkpoint with zero statistics (shard 0 also carries the
 * partition's own visits, so the merge is exact) and some of the tasks. Its
 * fingerprint is the search's, plus:
 *     shard      "i/K"
 *     shard_set  a hash of every task of every shard, and K
 * The shard_set ties the shards of one partition together: the merge refuses
 * shards of another partition, and a missing or repeated shard index.
 *
 * Dealing: task j goes to shard j mod K. The partition lists shallow (usually
 * larger) regions and deep ones in its refinement order, so round robin mixes
 * them; within a shard the scheduler balances by work stealing. Static
 * shards cannot rebalance across shards: use many more tasks than shards, or
 * the dynamic protocols (distribution_kernel, later), when that matters.
 *
 * merge_shards checks that every shard is complete, that the fingerprints agree
 * apart from "shard", that the indices are exactly 0..K-1, and that all share
 * one shard_set; then it adds the statistics (CounterSet::merge) and returns a
 * complete Checkpoint of the whole search.
 **/

#pragma once

#include "../misc_tooling/checkpoint.hpp"
#include "../misc_tooling/hash.hpp"
#include "../task.hpp"
#include "partition.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace dfscore {

inline constexpr const char* SHARD_KEY = "shard";
inline constexpr const char* SHARD_SET_KEY = "shard_set";

namespace shard_detail {

inline std::string hex64(std::uint64_t v) {
    char buffer[17];
    std::snprintf(buffer, sizeof buffer, "%016llx", static_cast<unsigned long long>(v));
    return buffer;
}

// Order-sensitive hash of every task, and K
inline std::string set_id(const std::vector<Task>& tasks, std::size_t shards) {
    std::uint64_t h = mix64(0x5ead5ead5ead5eadULL ^ shards);
    for (const Task& t : tasks) {
        for (char c : to_text(t)) h = mix64(h ^ static_cast<unsigned char>(c));
        h = mix64(h ^ 0x0a);
    }
    return hex64(h) + "-" + std::to_string(shards);
}

inline bool parse_index(const std::string& text, std::size_t& index, std::size_t& count) {
    const std::size_t slash = text.find('/');
    if (slash == std::string::npos) return false;
    try {
        index = std::stoul(text.substr(0, slash));
        count = std::stoul(text.substr(slash + 1));
    } catch (...) {
        return false;
    }
    return count > 0 && index < count;
}

} // namespace shard_detail

/*
 * K shard checkpoints from a partition. `prototype` supplies the format and the
 * search's fingerprint (its tasks and statistics are ignored).
 */
template <CounterSet Problem>
std::vector<Checkpoint<Problem>> make_shards(const Partition& part, std::size_t shards,
                                             const Checkpoint<Problem>& prototype) {
    if (shards == 0) throw std::invalid_argument("make_shards: at least one shard");
    const std::string set = shard_detail::set_id(part.tasks, shards);
    std::vector<Checkpoint<Problem>> out(shards);
    for (std::size_t i = 0; i < shards; ++i) {
        Checkpoint<Problem>& ck = out[i];
        ck.format = prototype.format;
        ck.fingerprint = prototype.fingerprint;
        ck.fingerprint.set(SHARD_KEY, std::to_string(i) + "/" + std::to_string(shards));
        ck.fingerprint.set(SHARD_SET_KEY, set);
        if (i == 0) ck.core = part.counters;
    }
    for (std::size_t j = 0; j < part.tasks.size(); ++j) out[j % shards].tasks.push_back(part.tasks[j]);
    for (auto& ck : out) ck.complete = ck.tasks.empty(); // A shard without tasks is done already
    return out;
}

// The search's fingerprint of a shard (without the shard keys), for comparing with a run's own
inline Fingerprint without_shard_keys(const Fingerprint& f) {
    Fingerprint out;
    for (const auto& [k, v] : f.entries) {
        if (k != SHARD_KEY && k != SHARD_SET_KEY) out.entries.emplace_back(k, v);
    }
    return out;
}

/*
 * Merges finished shards into one complete checkpoint of the whole search.
 * nullopt, with a reason, if the set is incomplete or inconsistent.
 */
template <CounterSet Problem>
std::optional<Checkpoint<Problem>> merge_shards(const std::vector<Checkpoint<Problem>>& shards, std::string& error) {
    if (shards.empty()) {
        error = "no shards";
        return std::nullopt;
    }
    const std::string* set = shards[0].fingerprint.find(SHARD_SET_KEY);
    const std::string* first_index = shards[0].fingerprint.find(SHARD_KEY);
    std::size_t index = 0, count = 0;
    if (!set || !first_index || !shard_detail::parse_index(*first_index, index, count)) {
        error = "the first file is not a shard";
        return std::nullopt;
    }
    if (shards.size() != count) {
        error = "found " + std::to_string(shards.size()) + " shards of " + std::to_string(count);
        return std::nullopt;
    }
    const Fingerprint search = without_shard_keys(shards[0].fingerprint);
    std::vector<bool> seen(count, false);
    Checkpoint<Problem> merged;
    merged.format = shards[0].format;
    merged.fingerprint = search;
    merged.complete = true;
    for (const auto& ck : shards) {
        const std::string* s = ck.fingerprint.find(SHARD_SET_KEY);
        const std::string* idx = ck.fingerprint.find(SHARD_KEY);
        std::size_t i = 0, k = 0;
        if (!s || !idx || !shard_detail::parse_index(*idx, i, k)) {
            error = "a file is not a shard";
            return std::nullopt;
        }
        if (*s != *set || k != count) {
            error = "shard " + *idx + " belongs to another shard set";
            return std::nullopt;
        }
        if (seen[i]) {
            error = "shard " + *idx + " appears twice";
            return std::nullopt;
        }
        seen[i] = true;
        if (!(without_shard_keys(ck.fingerprint) == search) || ck.format != merged.format) {
            error = "shard " + *idx + " was written by a different search";
            return std::nullopt;
        }
        if (!ck.complete) {
            error = "shard " + *idx + " is not finished (" + std::to_string(ck.tasks.size()) + " tasks left)";
            return std::nullopt;
        }
        merged.core.merge(ck.core);
        merged.problem.merge(ck.problem);
        merged.segments += ck.segments;
        merged.elapsed_seconds += ck.elapsed_seconds; // Total over shards (CPU-node time, not wall time)
    }
    return merged;
}

} // namespace dfscore
