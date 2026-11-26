/**
 * montgomery.hpp: fixed-width Montgomery arithmetic modulo an odd n < 2^(64 N),
 * held in N 64-bit limbs (N = 1, 2, 3, ... chosen at compile time).
 *
 * Montgomery form: with R = 2^(64 N), a residue x is held as x R mod n. The
 * Montgomery product of aR and bR is abR (mod n), computed by REDC (here the
 * CIOS form: coarsely integrated operand scanning) without dividing by n.
 * Every value is kept canonical (< n), so equality of residues is equality of
 * limbs.
 *
 * Setup needs no division and no R^2 mod n: R mod n (the form of 1) comes from
 * doubling 2^(bits(n) - 1) < n up to R, and small integers are brought into
 * Montgomery form by double-and-add from it (from_small). That covers what
 * primality and primitive-root tests need: small bases, powers, comparisons
 * with 1 and -1.
 *
 * Requirements: n odd and n >= 3. Limbs are little-endian.
 *
 * References: P. L. Montgomery, "Modular multiplication without trial
 * division", Math. Comp. 44 (1985) 519-521; C. K. Koc, T. Acar and B. S.
 * Kaliski, "Analyzing and comparing Montgomery multiplication algorithms", IEEE
 * Micro 16(3) (1996) 26-33 (CIOS).
 **/

#pragma once

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <stdexcept>

namespace dfscore {

namespace montgomery_detail {

__extension__ typedef unsigned __int128 uint128;

// x^{-1} mod 2^64 for odd x (Newton iteration: each step doubles the correct bits)
constexpr std::uint64_t inverse_mod_2_64(std::uint64_t x) {
    std::uint64_t y = x; // Correct to 3 bits for odd x
    for (int i = 0; i < 5; ++i) y *= 2 - x * y;
    return y;
}
static_assert(inverse_mod_2_64(3) * 3 == 1);
static_assert(inverse_mod_2_64(0xFFFFFFFFFFFFFFFFULL) * 0xFFFFFFFFFFFFFFFFULL == 1);

} // namespace montgomery_detail

template <std::size_t N>
class Montgomery {
    static_assert(N >= 1);

public:
    using Limbs = std::array<std::uint64_t, N>;
    using uint128 = montgomery_detail::uint128;

    explicit Montgomery(const Limbs& modulus) : n_(modulus) {
        if ((n_[0] & 1) == 0) throw std::invalid_argument("Montgomery: modulus must be odd");
        std::size_t top = N;
        while (top > 0 && n_[top - 1] == 0) --top;
        if (top == 0 || (top == 1 && n_[0] < 3)) throw std::invalid_argument("Montgomery: modulus must be >= 3");
        n_inverse_ = 0 - montgomery_detail::inverse_mod_2_64(n_[0]);
        small_modulus_ = N == 1 && (n_[0] >> 63) == 0;
        // R mod n: start from 2^(bits(n) - 1) < n and double up to 2^(64 N)
        const unsigned bits = static_cast<unsigned>(64 * (top - 1)) + (64 - static_cast<unsigned>(__builtin_clzll(n_[top - 1])));
        Limbs x{};
        x[(bits - 1) / 64] = std::uint64_t{1} << ((bits - 1) % 64);
        for (unsigned i = bits - 1; i < 64 * N; ++i) x = add(x, x);
        one_ = x;
        minus_one_ = subtract(n_, one_);
    }

    // From a 128-bit value (only meaningful when it fits in N limbs)
    static Limbs limbs_of(uint128 value) {
        Limbs x{};
        x[0] = static_cast<std::uint64_t>(value);
        if constexpr (N > 1) x[1] = static_cast<std::uint64_t>(value >> 64);
        else if (value >> 64) throw std::overflow_error("Montgomery: value does not fit in one limb");
        return x;
    }

    const Limbs& modulus() const { return n_; }
    const Limbs& one() const { return one_; }        // Montgomery form of 1
    const Limbs& minus_one() const { return minus_one_; } // Montgomery form of n - 1

    // Modular addition and subtraction of canonical values
    Limbs add(const Limbs& a, const Limbs& b) const {
        if constexpr (N == 1) {
            if (small_modulus_) { // a + b < 2n < 2^64
                const std::uint64_t r = a[0] + b[0];
                return Limbs{r >= n_[0] ? r - n_[0] : r};
            }
        }
        Limbs r;
        std::uint64_t carry = 0;
        for (std::size_t i = 0; i < N; ++i) {
            const uint128 s = uint128(a[i]) + b[i] + carry;
            r[i] = static_cast<std::uint64_t>(s);
            carry = static_cast<std::uint64_t>(s >> 64);
        }
        if (carry || !less(r, n_)) r = raw_subtract(r, n_);
        return r;
    }

    Limbs subtract(const Limbs& a, const Limbs& b) const {
        if constexpr (N == 1) {
            if (small_modulus_) return Limbs{a[0] >= b[0] ? a[0] - b[0] : a[0] + n_[0] - b[0]};
        }
        if (less(a, b)) return raw_subtract(raw_add(a, n_), b); // Wraps through 2^(64N): the true value is a + n - b < n
        return raw_subtract(a, b);
    }

    // Montgomery form of a small integer v (any v; reduced mod n): double-and-add from v's top bit
    Limbs from_small(std::uint64_t v) const {
        if (v == 0) return Limbs{};
        int bit = 63 - __builtin_clzll(v);
        Limbs r = one_;
        while (bit-- > 0) {
            r = add(r, r);
            if ((v >> bit) & 1) r = add(r, one_);
        }
        return r;
    }

    // abR^{-1} mod n (CIOS; a single-limb modulus below 2^63 has its own short path)
    Limbs multiply(const Limbs& a, const Limbs& b) const {
        if constexpr (N == 1) {
            if (small_modulus_) {
                // t = ab < n^2 < 2^126 and m n < 2^127, so t + m n < 2^128: no carry out
                const uint128 t = uint128(a[0]) * b[0];
                const std::uint64_t m = static_cast<std::uint64_t>(t) * n_inverse_;
                std::uint64_t r = static_cast<std::uint64_t>((t + uint128(m) * n_[0]) >> 64); // < 2n
                if (r >= n_[0]) r -= n_[0];
                return Limbs{r};
            }
        }
        std::array<std::uint64_t, N + 2> t{};
        for (std::size_t i = 0; i < N; ++i) {
            std::uint64_t carry = 0;
            for (std::size_t j = 0; j < N; ++j) {
                const uint128 s = uint128(a[j]) * b[i] + t[j] + carry;
                t[j] = static_cast<std::uint64_t>(s);
                carry = static_cast<std::uint64_t>(s >> 64);
            }
            uint128 s = uint128(t[N]) + carry;
            t[N] = static_cast<std::uint64_t>(s);
            t[N + 1] = static_cast<std::uint64_t>(s >> 64);
            const std::uint64_t m = t[0] * n_inverse_;
            s = uint128(m) * n_[0] + t[0];
            carry = static_cast<std::uint64_t>(s >> 64);
            for (std::size_t j = 1; j < N; ++j) {
                s = uint128(m) * n_[j] + t[j] + carry;
                t[j - 1] = static_cast<std::uint64_t>(s);
                carry = static_cast<std::uint64_t>(s >> 64);
            }
            s = uint128(t[N]) + carry;
            t[N - 1] = static_cast<std::uint64_t>(s);
            t[N] = t[N + 1] + static_cast<std::uint64_t>(s >> 64);
        }
        // t < 2n: one conditional subtraction
        Limbs r;
        for (std::size_t i = 0; i < N; ++i) r[i] = t[i];
        if (t[N] != 0 || !less(r, n_)) r = raw_subtract(r, n_);
        return r;
    }

    Limbs square(const Limbs& a) const { return multiply(a, a); }

    /*
     * base^exponent (base in Montgomery form): left-to-right sliding window over
     * odd powers, with the window size chosen by the exponent's length (1 bit
     * for short exponents, so a small exponent costs no precomputation).
     */
    Limbs power(const Limbs& base, uint128 exponent) const {
        if (exponent == 0) return one_;
        int top = 127;
        while (((exponent >> top) & 1) == 0) --top;
        const int bits = top + 1;
        const int k = bits <= 10 ? 1 : bits <= 32 ? 3 : bits <= 96 ? 4 : 5;
        std::array<Limbs, 16> odd; // odd[i] = base^(2i + 1)
        odd[0] = base;
        if (k > 1) {
            const Limbs base_squared = square(base);
            for (int i = 1; i < (1 << (k - 1)); ++i) odd[static_cast<std::size_t>(i)] = multiply(odd[static_cast<std::size_t>(i - 1)], base_squared);
        }
        Limbs r = one_;
        bool started = false;
        int i = top;
        while (i >= 0) {
            if (((exponent >> i) & 1) == 0) {
                if (started) r = square(r);
                --i;
                continue;
            }
            int low = i - k + 1 < 0 ? 0 : i - k + 1;
            while (((exponent >> low) & 1) == 0) ++low; // The window ends on a set bit
            const auto value = static_cast<unsigned>((exponent >> low) & ((uint128(1) << (i - low + 1)) - 1));
            if (started) {
                for (int t = 0; t <= i - low; ++t) r = square(r);
                r = multiply(r, odd[(value - 1) / 2]);
            } else {
                r = odd[(value - 1) / 2];
                started = true;
            }
            i = low - 1;
        }
        return r;
    }

    // 2^exponent: squarings, and doublings (modular additions) instead of multiplications
    Limbs power_of_two(uint128 exponent) const {
        if (exponent == 0) return one_;
        int top = 127;
        while (((exponent >> top) & 1) == 0) --top;
        Limbs r = add(one_, one_); // 2
        for (int bit = top - 1; bit >= 0; --bit) {
            r = square(r);
            if ((exponent >> bit) & 1) r = add(r, r);
        }
        return r;
    }

    // The ordinary value of a Montgomery form (x R^{-1} mod n), canonical
    Limbs to_ordinary(const Limbs& a) const {
        Limbs unit{};
        unit[0] = 1;
        return multiply(a, unit);
    }

    static bool less(const Limbs& a, const Limbs& b) {
        for (std::size_t i = N; i-- > 0;) {
            if (a[i] != b[i]) return a[i] < b[i];
        }
        return false;
    }

private:
    Limbs n_;
    std::uint64_t n_inverse_ = 0; // -n^{-1} mod 2^64
    bool small_modulus_ = false;  // N == 1 and n < 2^63 (the short multiply applies)
    Limbs one_{};
    Limbs minus_one_{};

    static Limbs raw_subtract(const Limbs& a, const Limbs& b) {
        Limbs r;
        std::uint64_t borrow = 0;
        for (std::size_t i = 0; i < N; ++i) {
            const std::uint64_t d = a[i] - b[i];
            const std::uint64_t next_borrow = (a[i] < b[i]) | (d < borrow);
            r[i] = d - borrow;
            borrow = next_borrow;
        }
        return r;
    }

    static Limbs raw_add(const Limbs& a, const Limbs& b) {
        Limbs r;
        std::uint64_t carry = 0;
        for (std::size_t i = 0; i < N; ++i) {
            const uint128 s = uint128(a[i]) + b[i] + carry;
            r[i] = static_cast<std::uint64_t>(s);
            carry = static_cast<std::uint64_t>(s >> 64);
        }
        return r;
    }
};

} // namespace dfscore
