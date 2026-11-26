/**
 * smooth.hpp: the integers all of whose prime factors lie in a given set.
 *
 * for_each_smooth(primes, low, high, visit) calls visit(d) for every d in
 * [low, high] whose prime factors are all in `primes` (increasing, distinct);
 * count_smooth counts those in [1, high]. Both recurse from the largest prime
 * down, so the work is about the number of such d up to `high` times the number
 * of primes. Used to turn a support S into its candidates p = Q d + 1.
 **/

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace dfscore {

__extension__ typedef unsigned __int128 smooth_uint128;

template <class Visit>
void for_each_smooth(std::span<const std::uint64_t> primes, smooth_uint128 low, smooth_uint128 high, Visit&& visit) {
    auto recurse = [&](auto& self, std::size_t index, smooth_uint128 value) -> void {
        if (index == 0) {
            if (value >= low) visit(value);
            return;
        }
        const std::uint64_t q = primes[index - 1];
        for (smooth_uint128 v = value;; v *= q) {
            self(self, index - 1, v);
            if (v > high / q) break;
        }
    };
    if (high >= 1 && low <= high) recurse(recurse, primes.size(), 1);
}

inline std::uint64_t count_smooth(std::span<const std::uint64_t> primes, smooth_uint128 limit) {
    if (limit == 0) return 0;
    auto recurse = [&](auto& self, std::size_t index, smooth_uint128 bound) -> std::uint64_t {
        if (index == 0 || bound < 2) return 1; // Only 1 is left
        const std::uint64_t q = primes[index - 1];
        std::uint64_t count = 0;
        for (smooth_uint128 rest = bound;; rest /= q) {
            count += self(self, index - 1, rest);
            if (rest < q) break;
        }
        return count;
    };
    return recurse(recurse, primes.size(), limit);
}

} // namespace dfscore
