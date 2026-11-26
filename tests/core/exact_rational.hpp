// exact_rational.hpp: small exact rationals (128-bit numerator and denominator,
// overflow-checked) and an exact test that a Dyadic interval contains one.
// Floating point cannot check 2^-64 intervals (long double is only 53 bits on
// Apple silicon), so containment tests use these.
#pragma once

#include "core/arithmetic_kernel/dyadic.hpp"

#include <cstdio>
#include <cstdlib>

namespace exact {

using dfscore::Dyadic;
using dfscore::dyadic_detail::int128;
using dfscore::dyadic_detail::uint128;
using dfscore::dyadic_detail::Uint256;

[[noreturn]] inline void overflow() {
    std::printf("exact_rational: overflow in a test reference value\n");
    std::abort();
}

inline int128 checked_multiply(int128 a, int128 b) {
    int128 out;
    if (__builtin_mul_overflow(a, b, &out)) overflow();
    return out;
}

inline int128 checked_add(int128 a, int128 b) {
    int128 out;
    if (__builtin_add_overflow(a, b, &out)) overflow();
    return out;
}

inline int128 gcd(int128 a, int128 b) {
    if (a < 0) a = -a;
    if (b < 0) b = -b;
    while (b != 0) {
        const int128 t = a % b;
        a = b;
        b = t;
    }
    return a;
}

struct Rational {
    int128 num = 0;
    int128 den = 1; // Always > 0, and gcd(num, den) = 1

    Rational() = default;
    Rational(int128 n, int128 d = 1) : num(n), den(d) {
        if (den < 0) {
            num = -num;
            den = -den;
        }
        const int128 g = gcd(num, den);
        if (g > 1) {
            num /= g;
            den /= g;
        }
    }

    friend Rational operator+(const Rational& a, const Rational& b) {
        return {checked_add(checked_multiply(a.num, b.den), checked_multiply(b.num, a.den)), checked_multiply(a.den, b.den)};
    }
    friend Rational operator-(const Rational& a, const Rational& b) { return a + Rational(-b.num, b.den); }
    friend Rational operator*(const Rational& a, const Rational& b) {
        return {checked_multiply(a.num, b.num), checked_multiply(a.den, b.den)};
    }
    friend Rational operator/(const Rational& a, const Rational& b) {
        return {checked_multiply(a.num, b.den), checked_multiply(a.den, b.num)};
    }
    double to_double() const { return double(num) / double(den); }
};

// Signed 256-bit value: sign and magnitude
struct Signed256 {
    bool negative = false;
    Uint256 magnitude;
};

inline bool magnitude_less(const Uint256& a, const Uint256& b) {
    return a.high < b.high || (a.high == b.high && a.low < b.low);
}

inline bool less_equal(const Signed256& a, const Signed256& b) {
    const bool a_zero = a.magnitude.high == 0 && a.magnitude.low == 0;
    const bool b_zero = b.magnitude.high == 0 && b.magnitude.low == 0;
    const bool a_negative = a.negative && !a_zero, b_negative = b.negative && !b_zero;
    if (a_negative != b_negative) return a_negative;
    if (!a_negative) return !magnitude_less(b.magnitude, a.magnitude);
    return !magnitude_less(a.magnitude, b.magnitude);
}

// x * q for signed x, unsigned q
inline Signed256 times(int128 x, uint128 q) {
    const uint128 m = x < 0 ? uint128(0) - uint128(x) : uint128(x);
    return {x < 0, dfscore::dyadic_detail::multiply_full(m, q)};
}

// The interval [lower, upper] / 2^64 contains r exactly
inline bool contains(const Dyadic& d, const Rational& r) {
    const uint128 den = uint128(r.den);
    const uint128 num_magnitude = r.num < 0 ? uint128(0) - uint128(r.num) : uint128(r.num);
    const Signed256 scaled{r.num < 0, Uint256{num_magnitude >> 64, num_magnitude << 64}}; // num * 2^64
    return less_equal(times(d.raw_lower(), den), scaled) && less_equal(scaled, times(d.raw_upper(), den));
}

} // namespace exact
