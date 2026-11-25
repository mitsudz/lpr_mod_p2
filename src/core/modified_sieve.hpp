/**
 * modified_sieve.hpp: the arithmetic side of the modified prime sieve
 * (Bagger and Punch, arXiv:2507.21515, Theorem 1).
 *
 * For a support rad(N) = k * p_1...p_{s1} * l_1...l_{s2} (kernel k, sieving
 * primes p_i, large primes l_j):
 *
 *   rho = phi(k)/k,  W = 2^omega(k),  delta = 1 - sum 1/p_i,  eps = sum 1/l_j,
 *   D = delta*rho - eps,
 *   N = rho*W*(s1 + 2*delta - 1) + s2 - delta*rho - eps,
 *
 * and the sieve gives N(e-free elements of A) >= D*|A| - N*K, so if D > 0 and
 * |A| > (N/D) K then A contains a primitive element. A problem combines D and
 * N with its own analytic side (|A| and K); that part is not in the core.
 *
 * Splits here are positional (the kernel is the smallest primes, the large
 * primes the largest, the sieving primes in between). For a fixed positional
 * split with s1 >= 1, N/D is monotone under domination (making any prime larger
 * never increases it), which is what licenses pruning by minimal completions;
 * the best positional split is then also monotone. Only splits with s1 >= 1
 * and D > 0 are admissible.
 *
 * The number type T is a template parameter: double for fast screening, or an
 * exact / interval type supplied by the problem (the core has no dependencies).
 * Floating point must only ever decide not to prune; certify prunes exactly.
 *
 * Unknown primes: a node may know only that p - 1 has `unknown_count` further
 * prime factors, each > `unknown_lower_bound`. They are put in the large set:
 * s2 grows by the count and eps by at most count / bound (an upper bound,
 * which can only increase N/D, so it is safe).
 **/

#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace dfscore {

// What the sieve arithmetic needs from a number type
template <class T>
concept SieveNumber = std::copyable<T> && requires(const T& a, const T& b, std::uint64_t n) {
    T(n);
    { a + b } -> std::convertible_to<T>;
    { a - b } -> std::convertible_to<T>;
    { a * b } -> std::convertible_to<T>;
    { a / b } -> std::convertible_to<T>;
    { a < b } -> std::convertible_to<bool>;
};

template <class T>
struct SplitValues {
    std::size_t kernel_size = 0; // omega(k)
    std::size_t s1 = 0;          // Sieving primes
    std::size_t s2 = 0;          // Large primes, including unknown ones
    T rho{};
    std::uint64_t W = 1;
    T delta{};
    T eps{};
    T D{};
    T N{};
};

struct SplitLimits {
    std::size_t max_kernel = 64; // Largest kernel size tried
    std::size_t max_large = 64;  // Largest number of known large primes tried
    std::size_t unknown_count = 0;
    std::uint64_t unknown_lower_bound = 0; // Each unknown prime exceeds this (needed if unknown_count > 0)
};

/*
 * Calls cb(const SplitValues<T>&) for every admissible positional split of the
 * increasing primes `primes` (s1 >= 1, D > 0). O(1) per split after an O(n)
 * pass (suffix sums of reciprocals).
 */
template <SieveNumber T, class Callback>
void for_each_positional_split(std::span<const std::uint64_t> primes, const SplitLimits& limits, Callback&& cb) {
    const std::size_t n = primes.size();
    const T zero(std::uint64_t{0});
    const T one(std::uint64_t{1});

    // suffix[i] = sum_{j >= i} 1/primes[j]
    std::vector<T> suffix(n + 1, zero);
    for (std::size_t i = n; i-- > 0;) {
        suffix[i] = suffix[i + 1] + one / T(primes[i]);
    }
    T unknown_eps = zero;
    if (limits.unknown_count > 0) {
        unknown_eps = T(static_cast<std::uint64_t>(limits.unknown_count)) / T(limits.unknown_lower_bound);
    }

    T rho = one;
    std::uint64_t W = 1;
    for (std::size_t kernel = 0; kernel < n && kernel <= limits.max_kernel; ++kernel) {
        if (kernel > 0) {
            const T q(primes[kernel - 1]);
            rho = rho * (q - one) / q;
            W *= 2;
        }
        for (std::size_t large = 0; large <= limits.max_large && kernel + large < n; ++large) {
            SplitValues<T> v;
            v.kernel_size = kernel;
            v.s1 = n - kernel - large;
            v.s2 = large + limits.unknown_count;
            v.rho = rho;
            v.W = W;
            v.delta = one - (suffix[kernel] - suffix[n - large]);
            v.eps = suffix[n - large] + unknown_eps;
            v.D = v.delta * v.rho - v.eps;
            if (!(zero < v.D)) {
                continue;
            }
            const T two(std::uint64_t{2});
            v.N = v.rho * T(W) * (T(static_cast<std::uint64_t>(v.s1)) + two * v.delta - one)
                  + T(static_cast<std::uint64_t>(v.s2)) - v.delta * v.rho - v.eps;
            cb(static_cast<const SplitValues<T>&>(v));
        }
    }
}

/*
 * The admissible split minimising score(split) (any type with <); nullopt if
 * there is none. The usual score is N / D, or something that also folds in a
 * problem's analytic terms.
 */
template <SieveNumber T, class Score>
auto best_split(std::span<const std::uint64_t> primes, const SplitLimits& limits, Score&& score)
    -> std::optional<SplitValues<T>> {
    std::optional<SplitValues<T>> best;
    std::optional<decltype(score(std::declval<const SplitValues<T>&>()))> best_score;
    for_each_positional_split<T>(primes, limits, [&](const SplitValues<T>& v) {
        auto s = score(v);
        if (!best_score || s < *best_score) {
            best_score = s;
            best = v;
        }
    });
    return best;
}

// The plain threshold N/D of BP Theorem 1: |A| > (N/D) K suffices
template <SieveNumber T>
T sieve_threshold(const SplitValues<T>& v) {
    return v.N / v.D;
}

} // namespace dfscore
