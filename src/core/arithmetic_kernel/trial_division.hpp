/**
 * trial_division.hpp: trial division of integers of up to three 64-bit limbs by
 * every prime in a range, with the Granlund-Montgomery divisibility test.
 *
 * For each odd prime r we precompute inverse = r^{-1} mod 2^64 and
 * limit = floor((2^64 - 1) / r). For any 64-bit x, r | x  <=>  x * inverse
 * (mod 2^64) <= limit: multiplication by inverse is a bijection on 64-bit
 * values mapping the multiples k r (0 <= k <= limit) onto {0, ..., limit}.
 *
 * The primes are grouped into chunks of consecutive primes whose product fits in
 * 64 bits. For an input x we compute rem = x mod (chunk product) once per chunk
 * (remainder_3: folding with precomputed B^k mod product, then one
 * Moller-Granlund 2-by-1 step); since r divides the product, r | x <=> r | rem.
 * Smallest primes first: they are the likeliest divisors.
 *
 * A TrialDivision object is immutable after construction and can be shared
 * between threads.
 *
 * Ported from lpr src/trial_division.hpp. References: T. Granlund and P. L.
 * Montgomery, "Division by Invariant Integers using Multiplication", PLDI 1994
 * (the divisibility test); R. P. Brent and P. Zimmermann, "Modern Computer
 * Arithmetic", CUP 2010, sections 1.4.6 and 2.4.2 (folding); N. Moller and
 * T. Granlund, "Improved Division by Invariant Integers", IEEE Trans. Computers
 * 60(2), 2011, Alg. 4 (the 2-by-1 step).
 **/

#pragma once

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

namespace dfscore {

class TrialDivision {
public:
    __extension__ typedef unsigned __int128 uint128;

    struct PrimeTest {
        std::uint64_t inverse; // r^{-1} mod 2^64
        std::uint64_t limit;   // floor((2^64 - 1) / r)
        std::uint32_t prime;
    };

    struct Chunk {
        std::uint64_t product; // Product of the chunk's primes
        std::size_t first;     // Index of its first prime in tests()
        std::size_t count;
        std::uint64_t c1 = 0;  // B mod product (B = 2^64)
        std::uint64_t c2 = 0;  // B^2 mod product
        std::uint64_t dn = 0;  // product << shift (top bit set)
        std::uint64_t v = 0;   // Moller-Granlund reciprocal of dn
        unsigned shift = 0;    // Leading zeros of product
    };

    // Every odd prime in [min_prime, max_prime] (3 <= min_prime <= max_prime < 2^32)
    TrialDivision(std::uint32_t min_prime, std::uint32_t max_prime) : min_prime_(min_prime), max_prime_(max_prime) {
        if (min_prime < 3 || min_prime > max_prime) throw std::invalid_argument("TrialDivision: need 3 <= min <= max");
        std::vector<bool> composite(static_cast<std::size_t>(max_prime) + 1, false);
        for (std::size_t q = 2; q * q <= max_prime; ++q) {
            if (composite[q]) continue;
            for (std::size_t m = q * q; m <= max_prime; m += q) composite[m] = true;
        }
        constexpr std::uint64_t MAX = std::numeric_limits<std::uint64_t>::max();
        Chunk current{1, 0, 0};
        for (std::uint64_t r = min_prime; r <= max_prime; ++r) {
            if (composite[r]) continue;
            PrimeTest test{inverse_mod_2_64(r), MAX / r, static_cast<std::uint32_t>(r)};
            if (current.product > MAX / r) {
                chunks_.push_back(current);
                current = Chunk{1, tests_.size(), 0};
            }
            current.product *= r;
            ++current.count;
            tests_.push_back(test);
        }
        if (current.count > 0) chunks_.push_back(current);
        for (Chunk& c : chunks_) set_remainder_constants(c);
    }

    const std::vector<PrimeTest>& tests() const { return tests_; }
    const std::vector<Chunk>& chunks() const { return chunks_; }
    std::uint32_t min_prime() const { return min_prime_; }
    std::uint32_t max_prime() const { return max_prime_; }

    // x = n2 B^2 + n1 B + n0 mod the chunk's product
    static std::uint64_t remainder_3(std::uint64_t n0, std::uint64_t n1, std::uint64_t n2, const Chunk& c) {
        const uint128 low = (uint128(n1) << 64) | n0;
        uint128 t = low + uint128(n2) * c.c2;
        const std::uint64_t carry = t < low;
        t += uint128(-carry & c.c2);
        const uint128 u = uint128(static_cast<std::uint64_t>(t >> 64)) * c.c1 + static_cast<std::uint64_t>(t);
        std::uint64_t uh = static_cast<std::uint64_t>(u >> 64), ul = static_cast<std::uint64_t>(u);
        if (c.shift != 0) {
            uh = (uh << c.shift) | (ul >> (64 - c.shift));
            ul <<= c.shift;
        }
        const uint128 q = uint128(uh) * c.v + ((uint128(uh + 1) << 64) | ul);
        const std::uint64_t qh = static_cast<std::uint64_t>(q >> 64), ql = static_cast<std::uint64_t>(q);
        std::uint64_t r = ul - qh * c.dn;
        r += -static_cast<std::uint64_t>(r > ql) & c.dn;
        if (__builtin_expect(r >= c.dn, 0)) r -= c.dn;
        return r >> c.shift;
    }

    /*
     * The index of the first chunk containing a prime that divides x (x =
     * n2 B^2 + n1 B + n0), or chunks().size() if none does. A divisor equal to x
     * itself counts too: callers use this on values far above max_prime.
     */
    std::size_t first_dividing_chunk(std::uint64_t n0, std::uint64_t n1 = 0, std::uint64_t n2 = 0) const {
        for (std::size_t k = 0; k < chunks_.size(); ++k) {
            const Chunk& c = chunks_[k];
            const std::uint64_t rem = remainder_3(n0, n1, n2, c);
            for (std::size_t i = c.first; i < c.first + c.count; ++i) {
                if (rem * tests_[i].inverse <= tests_[i].limit) return k;
            }
        }
        return chunks_.size();
    }

    bool has_factor(uint128 x) const {
        return first_dividing_chunk(static_cast<std::uint64_t>(x), static_cast<std::uint64_t>(x >> 64)) < chunks_.size();
    }

private:
    std::vector<PrimeTest> tests_;
    std::vector<Chunk> chunks_;
    std::uint32_t min_prime_;
    std::uint32_t max_prime_;

    static constexpr std::uint64_t inverse_mod_2_64(std::uint64_t x) {
        std::uint64_t y = x;
        for (int i = 0; i < 5; ++i) y *= 2 - x * y;
        return y;
    }

    static void set_remainder_constants(Chunk& c) {
        const std::uint64_t d = c.product;
        c.c1 = static_cast<std::uint64_t>((uint128(1) << 64) % d);
        c.c2 = static_cast<std::uint64_t>((uint128(c.c1) << 64) % d);
        c.shift = static_cast<unsigned>(__builtin_clzll(d));
        c.dn = d << c.shift;
        c.v = static_cast<std::uint64_t>(~uint128(0) / c.dn - (uint128(1) << 64));
    }
};

} // namespace dfscore
