/**
 * dyadic.hpp: certified real arithmetic with integers only.
 *
 * A Dyadic is an interval [lower, upper] of reals whose ends are m / 2^64 with m
 * a signed 128-bit integer (64 integer bits including the sign, 64 fractional
 * bits; magnitudes below 2^63). Every operation rounds its lower end down and
 * its upper end up, so the true value of any expression always lies inside
 * the computed interval. Comparisons are "certain": a < b only when a.upper <
 * b.lower. So a decision taken on Dyadic values is always correct, and
 * rounding can only make a test give up, never give a wrong answer.
 *
 * Also here:
 *  - log2 of a positive integer (up to 128 bits) or of a Dyadic, computed bit
 *    by bit (normalise, square, read off a bit) with directed rounding;
 *  - 2^x of a Dyadic (a series in interval arithmetic, with an explicit tail);
 *  - bounds for pi and ln 2;
 *  - integer k-th roots of 128-bit integers.
 *
 * Overflow is never silent: it throws std::overflow_error. Dividing by an
 * interval that is not certainly positive throws std::domain_error.
 *
 * Dyadic satisfies SieveNumber (modified_sieve.hpp), so the sieve quantities
 * D and N can be computed in it directly.
 **/

#pragma once

#include <algorithm>
#include <bit>
#include <cstdint>
#include <stdexcept>
#include <string>

namespace dfscore {

namespace dyadic_detail {

__extension__ typedef unsigned __int128 uint128;
__extension__ typedef __int128 int128;

// Leading zero bits of a 128-bit value (128 for 0). std::countl_zero does not take
// unsigned __int128 in libstdc++'s strict C++20 mode, so it is not used for it.
constexpr int countl_zero_128(uint128 x) {
    const auto high = static_cast<std::uint64_t>(x >> 64), low = static_cast<std::uint64_t>(x);
    if (high != 0) return __builtin_clzll(high);
    return low != 0 ? 64 + __builtin_clzll(low) : 128;
}
static_assert(countl_zero_128(1) == 127 && countl_zero_128(uint128{1} << 100) == 27 && countl_zero_128(0) == 128);

inline constexpr unsigned FRACTION_BITS = 64;
inline constexpr uint128 ONE = uint128{1} << FRACTION_BITS;
inline constexpr uint128 LOW_MASK = (uint128{1} << 64) - 1;
inline constexpr uint128 MAGNITUDE_LIMIT = uint128{1} << 127; // Magnitudes must stay below this

struct Uint256 {
    uint128 high = 0;
    uint128 low = 0;
};

// The full 256-bit product of two 128-bit integers
inline Uint256 multiply_full(uint128 a, uint128 b) {
    const uint128 a0 = a & LOW_MASK, a1 = a >> 64;
    const uint128 b0 = b & LOW_MASK, b1 = b >> 64;
    const uint128 p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
    const uint128 middle = (p00 >> 64) + (p01 & LOW_MASK) + (p10 & LOW_MASK); // < 3 * 2^64
    Uint256 out;
    out.low = (middle << 64) | (p00 & LOW_MASK);
    out.high = p11 + (p01 >> 64) + (p10 >> 64) + (middle >> 64);
    return out;
}

// x / 2^shift (1 <= shift <= 128), rounded down or up; throws if it does not fit in 128 bits
inline uint128 shift_right(const Uint256& x, unsigned shift, bool round_up) {
    uint128 result;
    bool inexact;
    if (shift == 128) {
        result = x.high;
        inexact = x.low != 0;
    } else {
        if ((x.high >> shift) != 0) {
            throw std::overflow_error("dyadic: product too large");
        }
        result = (x.high << (128 - shift)) | (x.low >> shift);
        inexact = (x.low & ((uint128{1} << shift) - 1)) != 0;
    }
    if (round_up && inexact) {
        if (result == ~uint128{0}) throw std::overflow_error("dyadic: rounding overflow");
        ++result;
    }
    return result;
}

// (a * b) / 2^64, rounded down or up
inline uint128 multiply_fraction(uint128 a, uint128 b, bool round_up) {
    return shift_right(multiply_full(a, b), FRACTION_BITS, round_up);
}

// (a * 2^64) / b for b > 0, rounded down or up (binary long division over 192 bits)
inline uint128 divide_fraction(uint128 a, uint128 b, bool round_up) {
    if ((a >> 64) >= b) {
        throw std::overflow_error("dyadic: quotient too large");
    }
    if (b <= LOW_MASK && (a >> 64) == 0) { // Fast path: a < 2^64, so a * 2^64 fits in 128 bits
        const uint128 numerator = a << 64;
        uint128 quotient = numerator / b;
        if (round_up && numerator % b != 0) ++quotient;
        return quotient;
    }
    // Long division of the 192-bit numerator a * 2^64 by b (< 2^127)
    uint128 remainder = 0, quotient = 0;
    for (int bit = 191; bit >= 0; --bit) {
        const uint128 next_bit = bit >= 64 ? (a >> (bit - 64)) & 1 : 0;
        remainder = (remainder << 1) | next_bit;
        quotient <<= 1;
        if (remainder >= b) {
            remainder -= b;
            quotient |= 1;
        }
    }
    if (round_up && remainder != 0) ++quotient;
    return quotient;
}

inline uint128 magnitude(int128 x) { return x < 0 ? uint128(0) - uint128(x) : uint128(x); }

inline int128 with_sign(uint128 m, bool negative) {
    if (m >= MAGNITUDE_LIMIT) throw std::overflow_error("dyadic: value out of range");
    return negative ? -int128(m) : int128(m);
}

// a * b / 2^64 for signed fixed-point a, b, rounded toward -infinity (down) or +infinity (up)
inline int128 multiply_signed(int128 a, int128 b, bool up) {
    const bool negative = (a < 0) != (b < 0);
    // Rounding the magnitude up moves a negative result down
    const uint128 m = multiply_fraction(magnitude(a), magnitude(b), negative ? !up : up);
    return with_sign(m, negative && m != 0);
}

// a / n for a positive integer n (a in fixed point, so this is the fixed-point quotient)
inline int128 divide_by_integer(int128 a, std::uint64_t n, bool up) {
    const bool negative = a < 0;
    const uint128 m = magnitude(a);
    uint128 quotient = m / n;
    const bool round_magnitude_up = negative ? !up : up;
    if (round_magnitude_up && m % n != 0) ++quotient;
    return with_sign(quotient, negative && quotient != 0);
}

// a * 2^64 / b for b > 0, rounded down or up
inline int128 divide_signed(int128 a, int128 b, bool up) {
    const bool negative = a < 0;
    const uint128 m = divide_fraction(magnitude(a), uint128(b), negative ? !up : up);
    return with_sign(m, negative && m != 0);
}

inline int128 checked_add(int128 a, int128 b) {
    int128 out;
    if (__builtin_add_overflow(a, b, &out) || magnitude(out) >= MAGNITUDE_LIMIT) {
        throw std::overflow_error("dyadic: sum out of range");
    }
    return out;
}

inline int128 checked_subtract(int128 a, int128 b) {
    int128 out;
    if (__builtin_sub_overflow(a, b, &out) || magnitude(out) >= MAGNITUDE_LIMIT) {
        throw std::overflow_error("dyadic: difference out of range");
    }
    return out;
}

} // namespace dyadic_detail

class Dyadic {
public:
    using int128 = dyadic_detail::int128;
    using uint128 = dyadic_detail::uint128;
    static constexpr unsigned FRACTION_BITS = dyadic_detail::FRACTION_BITS;

    Dyadic() = default;

    // The integer n, exactly
    explicit Dyadic(std::uint64_t n) {
        if (n >= (std::uint64_t{1} << 63)) throw std::overflow_error("dyadic: integer out of range");
        lower_ = upper_ = int128(n) << FRACTION_BITS;
    }

    // The interval [lower / 2^64, upper / 2^64] (requires lower <= upper)
    static Dyadic from_raw(int128 lower, int128 upper) {
        if (lower > upper) throw std::domain_error("dyadic: empty interval");
        Dyadic d;
        d.lower_ = lower;
        d.upper_ = upper;
        return d;
    }

    // An interval containing numerator / denominator
    static Dyadic ratio(std::uint64_t numerator, std::uint64_t denominator) {
        return Dyadic(numerator) / Dyadic(denominator);
    }

    int128 raw_lower() const { return lower_; }
    int128 raw_upper() const { return upper_; }
    double lower_double() const { return static_cast<double>(lower_) / 18446744073709551616.0; }
    double upper_double() const { return static_cast<double>(upper_) / 18446744073709551616.0; }
    double midpoint_double() const { return (lower_double() + upper_double()) / 2; }
    // Width in units of 2^-64
    uint128 width_ulps() const { return uint128(upper_ - lower_); }

    bool certainly_positive() const { return lower_ > 0; }
    bool certainly_negative() const { return upper_ < 0; }
    bool contains_raw(int128 value) const { return lower_ <= value && value <= upper_; }

    friend Dyadic operator+(const Dyadic& a, const Dyadic& b) {
        return from_raw(dyadic_detail::checked_add(a.lower_, b.lower_), dyadic_detail::checked_add(a.upper_, b.upper_));
    }

    friend Dyadic operator-(const Dyadic& a, const Dyadic& b) {
        return from_raw(dyadic_detail::checked_subtract(a.lower_, b.upper_),
                        dyadic_detail::checked_subtract(a.upper_, b.lower_));
    }

    friend Dyadic operator-(const Dyadic& a) { return from_raw(-a.upper_, -a.lower_); }

    friend Dyadic operator*(const Dyadic& a, const Dyadic& b) {
        using dyadic_detail::multiply_signed;
        if (a.lower_ >= 0 && b.lower_ >= 0) { // Common case: both non-negative
            return from_raw(multiply_signed(a.lower_, b.lower_, false), multiply_signed(a.upper_, b.upper_, true));
        }
        const int128 ends_a[2] = {a.lower_, a.upper_};
        const int128 ends_b[2] = {b.lower_, b.upper_};
        int128 lowest = 0, highest = 0;
        bool first = true;
        for (int128 x : ends_a) {
            for (int128 y : ends_b) {
                const int128 down = multiply_signed(x, y, false);
                const int128 up = multiply_signed(x, y, true);
                lowest = first ? down : std::min(lowest, down);
                highest = first ? up : std::max(highest, up);
                first = false;
            }
        }
        return from_raw(lowest, highest);
    }

    // Requires b certainly positive
    friend Dyadic operator/(const Dyadic& a, const Dyadic& b) {
        using dyadic_detail::divide_signed;
        if (!b.certainly_positive()) throw std::domain_error("dyadic: divisor not certainly positive");
        // Fast path: dividing by an exact integer (e.g. a prime) needs one 128 / 64 division per end
        if (b.lower_ == b.upper_ && (uint128(b.lower_) & dyadic_detail::LOW_MASK) == 0) {
            const std::uint64_t n = static_cast<std::uint64_t>(uint128(b.lower_) >> FRACTION_BITS);
            return from_raw(dyadic_detail::divide_by_integer(a.lower_, n, false),
                            dyadic_detail::divide_by_integer(a.upper_, n, true));
        }
        // For b > 0 the quotient is increasing in a and monotone in b with the sign of a
        const int128 lower = divide_signed(a.lower_, a.lower_ >= 0 ? b.upper_ : b.lower_, false);
        const int128 upper = divide_signed(a.upper_, a.upper_ >= 0 ? b.lower_ : b.upper_, true);
        return from_raw(lower, upper);
    }

    // Certain comparisons
    friend bool operator<(const Dyadic& a, const Dyadic& b) { return a.upper_ < b.lower_; }
    friend bool operator>(const Dyadic& a, const Dyadic& b) { return b < a; }

    // The smallest interval containing both
    friend Dyadic hull(const Dyadic& a, const Dyadic& b) {
        return from_raw(std::min(a.lower_, b.lower_), std::max(a.upper_, b.upper_));
    }

private:
    int128 lower_ = 0;
    int128 upper_ = 0;
};

namespace dyadic_detail {

/*
 * log2(m / 2^shift) for m > 0, as a lower (round_up = false) or upper bound,
 * in units of 2^-64. Write m = 2^e * y with y in [1, 2); then log2 = e - shift
 * + log2(y), and the bits of log2(y) are read off by repeated squaring: square
 * y, and if the result is >= 2, the next bit is 1 and y is halved.
 *
 * Soundness: let r_i be the bits so far plus 2^-i log2(y_i). Exactly, r_i =
 * log2(y) for all i. If every square is rounded down, y_i never exceeds its
 * exact value relative to the bits read (r_{i+1} <= r_i), and y_i >= 1 at the
 * end, so the bits alone are a lower bound. If every square is rounded up,
 * r_{i+1} >= r_i, and y_i < 4 at the end, so bits + 2 * 2^-64 is an upper bound.
 * y is held with 125 fractional bits (it stays below 4).
 */
inline int128 log2_bound(uint128 m, int shift, bool round_up) {
    if (m == 0) throw std::domain_error("dyadic: log2 of a non-positive number");
    constexpr unsigned Y_BITS = 125;                // Fractional bits of y
    const int e = 127 - countl_zero_128(m);        // 2^e <= m < 2^(e+1)
    uint128 y;                                      // y = m / 2^e, in [1, 2), scaled by 2^Y_BITS
    if (e <= static_cast<int>(Y_BITS)) {
        y = m << (Y_BITS - e);
    } else {
        const unsigned drop = e - Y_BITS;
        y = m >> drop;
        if (round_up && (m & ((uint128{1} << drop) - 1)) != 0) ++y;
    }
    uint128 bits = 0;
    for (unsigned i = 0; i < 64; ++i) {
        y = shift_right(multiply_full(y, y), Y_BITS, round_up);
        bits <<= 1;
        if (y >= (uint128{2} << Y_BITS)) {
            bits |= 1;
            y = round_up ? (y + 1) / 2 : y / 2;
        }
    }
    int128 result = (int128(e) - shift) * int128(ONE) + int128(bits);
    if (round_up) result += 2;
    return result;
}

} // namespace dyadic_detail

// log2 of a positive integer, as a Dyadic interval
inline Dyadic log2_of_integer(dyadic_detail::uint128 n) {
    return Dyadic::from_raw(dyadic_detail::log2_bound(n, 0, false), dyadic_detail::log2_bound(n, 0, true));
}

// log2 of a certainly positive Dyadic
inline Dyadic log2(const Dyadic& x) {
    if (!x.certainly_positive()) throw std::domain_error("dyadic: log2 of a value not certainly positive");
    const auto lower = dyadic_detail::log2_bound(dyadic_detail::uint128(x.raw_lower()), Dyadic::FRACTION_BITS, false);
    const auto upper = dyadic_detail::log2_bound(dyadic_detail::uint128(x.raw_upper()), Dyadic::FRACTION_BITS, true);
    return Dyadic::from_raw(lower, upper);
}

// pi and ln 2 as [floor, floor + 1] of the value times 2^64.
// floor(pi * 2^64) = 57952155664616982739 = 3 * 2^64 + 2611923443488327891 and
// floor(ln 2 * 2^64) = 12786308645202655659 (80-digit references: scratch/dyadic_reference.py).
inline Dyadic pi_bounds() {
    const Dyadic::int128 scaled = (Dyadic::int128(3) << 64) + Dyadic::int128(2611923443488327891ULL);
    return Dyadic::from_raw(scaled, scaled + 1);
}

inline Dyadic ln2_bounds() {
    const Dyadic::int128 scaled = Dyadic::int128(12786308645202655659ULL);
    return Dyadic::from_raw(scaled, scaled + 1);
}

namespace dyadic_detail {

/*
 * 2^(v / 2^64) as an interval, for one raw point v. Write v = k 2^64 + f with
 * 0 <= f < 2^64; then 2^v = 2^k e^z with z = (f / 2^64) ln 2 in [0, ln 2). The
 * series sum_{n <= 30} z^n / n! is evaluated in interval arithmetic (so it is
 * enclosed), and every omitted term is positive with sum below
 * 2 z^31 / 31! < 2^-100, which is added to the upper end. Then the ends are
 * scaled by 2^k, rounding outwards.
 */
inline Dyadic exp2_point(int128 v) {
    const int128 k = v >> 64; // Floor (arithmetic shift)
    const int128 f = v - (k << 64);
    const Dyadic z = Dyadic::from_raw(f, f) * ln2_bounds();
    Dyadic sum(1), term(1);
    for (std::uint64_t n = 1; n <= 30; ++n) {
        term = term * z / Dyadic(n);
        sum = sum + term;
    }
    int128 lower = sum.raw_lower(), upper = sum.raw_upper() + 1; // + tail (< 2^-64)
    if (k >= 0) {
        if (k > 61) throw std::overflow_error("dyadic: exp2 out of range");
        const Dyadic scale(std::uint64_t{1} << static_cast<unsigned>(k));
        return Dyadic::from_raw(lower, upper) * scale;
    }
    const int128 drop = -k;
    if (drop >= 126) return Dyadic::from_raw(0, 1);
    const unsigned d = static_cast<unsigned>(drop);
    const int128 mask = (int128(1) << d) - 1;
    lower >>= d;                                     // Down (lower >= 0)
    upper = (upper >> d) + ((upper & mask) != 0);   // Up
    return Dyadic::from_raw(lower, upper);
}

} // namespace dyadic_detail

// 2^x as an interval (2^x is increasing, so the ends of x give the ends of the result)
inline Dyadic exp2(const Dyadic& x) {
    const Dyadic low = dyadic_detail::exp2_point(x.raw_lower());
    const Dyadic high = dyadic_detail::exp2_point(x.raw_upper());
    return Dyadic::from_raw(low.raw_lower(), high.raw_upper());
}

// floor(n^(1/k)) for k >= 1
inline dyadic_detail::uint128 integer_root(dyadic_detail::uint128 n, unsigned k) {
    using dyadic_detail::uint128;
    if (k == 0) throw std::domain_error("integer_root: k must be positive");
    if (k == 1 || n < 2) return n;
    // Does r^k <= n hold? (stops multiplying once the product exceeds n)
    auto power_at_most = [&](uint128 r) {
        uint128 product = 1;
        for (unsigned i = 0; i < k; ++i) {
            if (product > n / r) return false;
            product *= r;
        }
        return true;
    };
    const int bits = 128 - dyadic_detail::countl_zero_128(n);
    uint128 low = 1, high = uint128{1} << ((bits + k - 1) / k); // high^k > n
    while (high - low > 1) {                                    // Invariant: low^k <= n < high^k
        const uint128 mid = low + (high - low) / 2;
        if (power_at_most(mid)) low = mid;
        else high = mid;
    }
    return low;
}

} // namespace dfscore
