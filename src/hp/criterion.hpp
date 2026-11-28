/**
 * criterion.hpp: the sufficient condition (BP-h) for h(p) < p^alpha, where h(p)
 * is the least primitive root modulo p^2 (docs/criterion.md, section 2):
 *
 *   (D - c2 p^(-1/4)) * floor(p^alpha)  >  N * A(p0) * sqrt(p) * ln p,
 *
 * with D, N the Bagger-Punch quantities of a split of rad(p - 1)
 * (core/modified_sieve.hpp), c2 = 5 pi (Chen's Theorem 1.3 as quoted by McGown
 * and Sorenson; docs/plan.md), A(p0) = 1/(2 pi) + 0.8204/sqrt(p0) +
 * 1.0285/(sqrt(p0) ln p0) the Polya-Vinogradov constant of Chen's Lemma 2.1,
 * valid for every p >= p0 (p0 is the search floor).
 *
 * CertifiedCriterion decides the condition rigorously with integer-only dyadic
 * interval arithmetic (core/arithmetic_kernel/dyadic.hpp), in the log2 domain:
 *
 *   lower bound of  log2(D - 5 pi p^(-1/4)) + alpha log2 p - 3 p^(-alpha)
 *   > upper bound of  log2 N + log2 A(p0) + (1/2) log2 p + log2(log2 p * ln 2).
 *
 * The left side bounds the true left side from below: p^(-1/4) and p^(-1/2) are
 * bounded above via scaled integer roots (about 30 and 61 bits of precision),
 * and floor(p^alpha) >= p^alpha - 1 = p^alpha (1 - x) with x = p^(-alpha) <=
 * (p^(-1/8))^floor(8 alpha) <= p^(-1/2) <= 1/2, and log2(1 - x) >= -3x for
 * x <= 1/2. The right side is
 * increasing in each of its (positive) inputs, each bounded from above.
 * Also required (certainly): D - c2 p^(-1/4) > 0, N > 0, and floor(p^alpha) >
 * sqrt(p) (Chen's bound on N2 needs H > p^(1/2)); this last one is ensured by
 * (alpha - 1/2) log2 p >= 1, i.e. p^alpha >= 2 sqrt(p).
 *
 * Monotonicity in p: for fixed D, N the true condition, once it holds at p,
 * holds at every larger p, provided ln p >= 1/(alpha - 1/2) (then
 * p^(alpha - 1/2) / ln p is increasing; the other factors are too). The
 * constructor requires the floor to satisfy this. So a single certified point
 * p covers every p' >= p: that is what last_uncovered returns, and it is sound
 * even though the rounded test itself need not be monotone.
 *
 * The N2 term. c2 p^(-1/4) bounds N2(H)/H by Chen's Theorem 1.3, whose proof
 * has a gap (docs/criterion.md section 8). N2Bound::Elementary uses instead the
 * proved bound of section 9: N2(H) <= sqrt(I0) <= sqrt((2 sqrt(p) + 1) H), so
 *   N2/H <= theta(p) := sqrt((2 sqrt(p) + 1) / (p^alpha - 1)),
 * certified as 2^((log2(2 isqrt(p) + 3) - (alpha log2 p - 3x)) / 2) with the x
 * below. theta is decreasing in p (alpha > 1/2), so monotonicity holds as for
 * Chen's term.
 *
 * ScreeningCriterion is the same formula in double (with the same bounding
 * terms), for choosing splits and for ruling prunes out quickly. It never
 * decides a prune on its own.
 **/

#pragma once

#include "core/arithmetic_kernel/det_math.hpp"
#include "core/arithmetic_kernel/dyadic.hpp"
#include "core/modified_sieve.hpp"

#include <bit>
#include <cmath>
#include <numbers>
#include <cstdint>
#include <stdexcept>
#include <string>

namespace hp {

namespace det = dfscore::det;
using dfscore::Dyadic;
using dfscore::SplitValues;
using UInt128 = dfscore::dyadic_detail::uint128;

// alpha = numerator / denominator, with 1/2 < alpha < 1
struct Alpha {
    std::uint64_t numerator = 661;
    std::uint64_t denominator = 1000;

    double value() const { return double(numerator) / double(denominator); }

    // "661/1000" or a decimal such as "0.661" (read exactly as 661/1000)
    static Alpha parse(const std::string& text) {
        Alpha a;
        const auto slash = text.find('/');
        if (slash != std::string::npos) {
            a.numerator = std::stoull(text.substr(0, slash));
            a.denominator = std::stoull(text.substr(slash + 1));
        } else {
            const auto dot = text.find('.');
            if (dot == std::string::npos || text.substr(0, dot) != "0") {
                throw std::invalid_argument("alpha must be a fraction n/d or a decimal 0.xxx");
            }
            const std::string digits = text.substr(dot + 1);
            if (digits.empty() || digits.size() > 18) throw std::invalid_argument("alpha: bad decimal");
            a.numerator = std::stoull(digits);
            a.denominator = 1;
            for (std::size_t i = 0; i < digits.size(); ++i) a.denominator *= 10;
        }
        if (a.denominator == 0 || 2 * a.numerator <= a.denominator || a.numerator >= a.denominator) {
            throw std::invalid_argument("alpha must lie strictly between 1/2 and 1");
        }
        return a;
    }
};

// Which bound on N2(H) (the integers <= H that are p-th powers mod p^2) the criterion uses
enum class N2Bound {
    Chen,       // 5 pi p^(-1/4) H: Chen's Theorem 1.3 as quoted by McGown-Sorenson (proof has a gap)
    Elementary, // sqrt((2 sqrt(p) + 1) H): proved (docs/criterion.md section 9)
};

inline const char* n2_bound_name(N2Bound b) { return b == N2Bound::Chen ? "chen" : "elementary"; }

inline N2Bound parse_n2_bound(const std::string& text) {
    if (text == "chen") return N2Bound::Chen;
    if (text == "elementary") return N2Bound::Elementary;
    throw std::invalid_argument("n2 bound must be chen or elementary");
}

struct CriterionConfig {
    Alpha alpha;
    UInt128 floor = UInt128{10000000000000000ULL}; // p0: every p considered satisfies p >= floor
    N2Bound n2 = N2Bound::Chen;
};

namespace detail {

inline UInt128 integer_sqrt(UInt128 n) { return dfscore::integer_root(n, 2); }

/*
 * An upper bound for n^(-1/k), as a Dyadic: with s chosen so that n * 2^(k s)
 * has at most 124 bits, r = floor((n * 2^(k s))^(1/k)) satisfies r / 2^s <=
 * n^(1/k), so 2^s / r >= n^(-1/k). About 124/k - 1 bits of precision (r < 2^62).
 */
inline Dyadic inverse_root_upper(UInt128 n, unsigned k) {
    const int bits = 128 - dfscore::dyadic_detail::countl_zero_128(n);
    const unsigned s = bits >= 124 ? 0 : static_cast<unsigned>((124 - bits) / static_cast<int>(k));
    const UInt128 r = dfscore::integer_root(n << (k * s), k);
    return Dyadic(std::uint64_t{1} << s) / Dyadic(static_cast<std::uint64_t>(r));
}

inline std::uint64_t to_u64(UInt128 n) {
    if (n >> 63) throw std::overflow_error("hp: value does not fit in 63 bits");
    return static_cast<std::uint64_t>(n);
}

} // namespace detail

class CertifiedCriterion {
public:
    explicit CertifiedCriterion(const CriterionConfig& config) : config_(config) {
        if (config.floor < 16) throw std::invalid_argument("hp: the floor must be at least 16");
        alpha_ = Dyadic(config.alpha.numerator) / Dyadic(config.alpha.denominator);
        c2_ = Dyadic(5) * dfscore::pi_bounds();
        eighths_in_alpha_ = static_cast<unsigned>(8 * config.alpha.numerator / config.alpha.denominator); // >= 4
        ln2_ = dfscore::ln2_bounds();

        // Monotonicity: ln(floor) >= 1/(alpha - 1/2) = 2d / (2n - d), certainly
        const Dyadic ln_floor = dfscore::log2_of_integer(config.floor) * ln2_;
        const Dyadic needed = Dyadic(2 * config.alpha.denominator)
                              / Dyadic(2 * config.alpha.numerator - config.alpha.denominator);
        if (!(needed < ln_floor)) {
            throw std::invalid_argument("hp: the floor is too small for the criterion to be monotone in p "
                                        "(need ln(floor) > 1/(alpha - 1/2))");
        }

        // Upper bound for A(floor): sqrt(floor) >= isqrt(floor), ln(floor) >= its lower bound
        const Dyadic root_floor(detail::to_u64(detail::integer_sqrt(config.floor)));
        const Dyadic first = Dyadic(1) / (Dyadic(2) * dfscore::pi_bounds());
        const Dyadic second = Dyadic::ratio(8204, 10000) / root_floor;
        const Dyadic third = Dyadic::ratio(10285, 10000) / (root_floor * ln_floor);
        const Dyadic A = first + second + third; // Its upper end is >= A(floor)
        const Dyadic::int128 A_upper = A.raw_upper();
        log2_A_upper_ = dfscore::log2(Dyadic::from_raw(A_upper, A_upper));
    }

    const CriterionConfig& config() const { return config_; }

    // True only if (BP-h) certainly holds at p (requires p >= floor)
    bool holds(const SplitValues<Dyadic>& split, UInt128 p) const {
        if (p < config_.floor) throw std::domain_error("hp: p below the floor");
        if (!split.D.certainly_positive() || !split.N.certainly_positive()) return false;

        const Dyadic log2_p = dfscore::log2_of_integer(p);

        // floor(p^alpha) > sqrt(p): ensured by (alpha - 1/2) log2 p >= 1
        if (!(Dyadic(1) < (alpha_ - Dyadic::ratio(1, 2)) * log2_p)) return false;

        // log2 floor(p^alpha) >= log2(p^alpha - 1) >= alpha log2 p - 3x, with
        // x = p^(-alpha) <= (p^(-1/8))^floor(8 alpha)
        const Dyadic eighth = detail::inverse_root_upper(p, 8);
        Dyadic x = Dyadic(1);
        for (unsigned i = 0; i < eighths_in_alpha_; ++i) x = x * eighth;
        const Dyadic log2_H = alpha_ * log2_p - Dyadic(3) * x;

        // D - (bound on N2 / H), the bound rounded up
        Dyadic n2_term;
        if (config_.n2 == N2Bound::Chen) {
            n2_term = c2_ * detail::inverse_root_upper(p, 4); // c2 p^(-1/4)
        } else {
            // sqrt(p) <= (r + 1) / 2^k with r = isqrt(p 2^(2k)), so 2 sqrt(p) + 1 <= (2 (r + 1) + 2^k) / 2^k
            const int bits = 128 - dfscore::dyadic_detail::countl_zero_128(p);
            const unsigned k = bits >= 126 ? 0 : std::min(62u, static_cast<unsigned>((126 - bits) / 2));
            const UInt128 r = detail::integer_sqrt(p << (2 * k));
            const UInt128 numerator = 2 * (r + 1) + (UInt128{1} << k);
            const Dyadic log2_numerator = dfscore::log2_of_integer(numerator) - Dyadic(k);
            n2_term = dfscore::exp2((log2_numerator - log2_H) / Dyadic(2));
        }
        const Dyadic effective_D = split.D - n2_term;
        if (!effective_D.certainly_positive()) return false;

        const Dyadic left = dfscore::log2(effective_D) + log2_H;

        const Dyadic ln_p = log2_p * ln2_;
        const Dyadic right = dfscore::log2(split.N) + log2_A_upper_ + log2_p / Dyadic(2) + dfscore::log2(ln_p);
        return right < left;
    }

    /*
     * The largest p in [low, high] not proven covered: every p > the result (up to
     * any value, by monotonicity) satisfies (BP-h). Returns low - 1 if it holds
     * at low, and high if it is not proven even at high. Bisection: about
     * log2(high - low) certified tests. Requires floor <= low <= high.
     */
    UInt128 last_uncovered(const SplitValues<Dyadic>& split, UInt128 low, UInt128 high) const {
        if (low > high) throw std::domain_error("hp: empty range");
        if (holds(split, low)) return low - 1;
        if (!holds(split, high)) return high;
        UInt128 not_proven = low, proven = high; // Invariant: !holds(not_proven), holds(proven)
        while (proven - not_proven > 1) {
            const UInt128 mid = not_proven + (proven - not_proven) / 2;
            if (holds(split, mid)) proven = mid;
            else not_proven = mid;
        }
        return proven - 1;
    }

private:
    CriterionConfig config_;
    Dyadic alpha_;
    Dyadic c2_;
    Dyadic ln2_;
    Dyadic log2_A_upper_;
    unsigned eighths_in_alpha_ = 4;
};

// The same formula (with the same bounding terms) in double, for screening only.
// Uses det_math (not the C library) so every machine screens identically, and so
// certifies the same points: runs agree bit for bit across CPUs and compilers.
class ScreeningCriterion {
public:
    explicit ScreeningCriterion(const CriterionConfig& config) : alpha_(config.alpha.value()), n2_(config.n2) {
        const double p0 = std::ldexp(double(config.floor >> 64), 64) + double(std::uint64_t(config.floor));
        const double root = std::sqrt(p0);
        log2_A_ = det::log2(1 / (2 * std::numbers::pi) + 0.8204 / root + 1.0285 / (root * det::log(p0)));
    }

    /*
     * The terms that depend on p alone, computed once per p (choosing a split
     * compares many shapes at one p):
     *   margin = log2((D - n2_term) / N) + constant, with
     *   n2_term  = 5 pi p^(-1/4) (Chen), or sqrt((2 sqrt(p) + 1) / (p^alpha - 1)) (elementary),
     *   constant = alpha log2 p - 3 p^(-alpha) - log2 A - (1/2) log2 p - log2(ln p).
     */
    struct AtP {
        double n2_term;
        double constant;
    };
    AtP at_log2(double log2_p) const {
        const double minus_alpha = -alpha_ * log2_p;
        const double small = 3 * det::exp2(minus_alpha);
        const double log2_H = alpha_ * log2_p - small;
        double n2_term;
        if (n2_ == N2Bound::Chen) {
            const double quarter = -0.25 * log2_p;
            n2_term = 5 * std::numbers::pi * det::exp2(quarter);
        } else {
            const double half = 0.5 * log2_p;
            const double root = det::exp2(half);
            const double twice = 2 * root;
            const double numerator = twice + 1;
            const double exponent = det::log2(numerator) - log2_H;
            n2_term = det::exp2(0.5 * exponent);
        }
        const double ln_p = log2_p * det::LN2;
        const double constant = log2_H - log2_A_ - log2_p / 2 - det::log2(ln_p);
        return {n2_term, constant};
    }
    AtP at(double p) const { return at_log2(det::log2(p)); }

    // (D - n2_term) / N, or -inf if not positive: margin is increasing in it, so
    // shapes can be compared on it without logarithms
    static double ratio(const SplitValues<double>& split, const AtP& at) {
        const double effective_D = split.D - at.n2_term;
        if (effective_D <= 0 || split.N <= 0) return -INFINITY;
        return effective_D / split.N;
    }

    // log2(left side) - log2(right side); positive means (BP-h) holds (approximately)
    double margin(const SplitValues<double>& split, const AtP& at) const {
        const double r = ratio(split, at);
        if (r == -INFINITY) return -INFINITY;
        return det::log2(r) + at.constant;
    }
    double margin(const SplitValues<double>& split, double p) const { return margin(split, at(p)); }

    /*
     * Approximate largest p in [low, high] with margin <= 0 (low - 1 if none, high
     * if all). Works on x = log2 p, where the margin is smooth, so a safeguarded
     * regula falsi (the Illinois variant) needs about 8 evaluations where
     * bisection needs about 50: margin(a) <= 0 < margin(b) throughout; a step
     * that falls outside (a, b), meets an infinite margin, or fails to halve the
     * interval twice running is replaced by a bisection step.
     */
    double last_uncovered(const SplitValues<double>& split, double low, double high) const {
        if (margin(split, low) > 0) return low - 1;
        if (margin(split, high) <= 0) return high;
        double a = det::log2(low), b = det::log2(high);
        double ga = margin(split, at_log2(a)), gb = margin(split, at_log2(b));
        int side = 0, slow = 0; // side: which end moved last (-1 a, +1 b)
        for (int i = 0; i < 200; ++i) {
            const double width = b - a;
            if (!(width > 1e-15 * b)) break;
            double x;
            const bool finite = ga > -INFINITY && gb < INFINITY;
            if (finite && slow < 2) {
                const double numerator = a * gb - b * ga;
                const double denominator = gb - ga;
                x = numerator / denominator;
                if (!(x > a && x < b)) x = (a + b) / 2;
            } else {
                x = (a + b) / 2;
                slow = 0;
            }
            const double gx = margin(split, at_log2(x));
            if (gx > 0) {
                b = x;
                gb = gx;
                if (side == +1) ga = ga / 2; // Illinois: b moved twice, so shrink the stuck end's weight
                side = +1;
            } else {
                a = x;
                ga = gx;
                if (side == -1) gb = gb / 2;
                side = -1;
            }
            slow = (b - a) > width / 2 ? slow + 1 : 0;
        }
        return det::exp2(a);
    }

private:
    double alpha_;
    N2Bound n2_;
    double log2_A_;
};

inline double to_double(UInt128 n) { return std::ldexp(double(n >> 64), 64) + double(std::uint64_t(n)); }

inline UInt128 from_double_ceiling(double x) {
    if (!(x >= 0) || x >= 3.4e38) throw std::overflow_error("hp: value out of range");
    const double high = std::floor(std::ldexp(x, -64));
    const double low = x - std::ldexp(high, 64);
    return (UInt128(static_cast<std::uint64_t>(high)) << 64) + UInt128(static_cast<std::uint64_t>(std::ceil(low)));
}

/*
 * The threshold with one or a few certified tests in the usual case. Estimate it
 * in double, then certify a point just above the estimate, widening the slack
 * (1e-9, 1e-7, 1e-5, 1e-3 relative) until one is proven; fall back to the
 * certified bisection otherwise. Sound in every case: the result r always has
 * holds(r + 1) certified, or r = high. Slightly looser than last_uncovered.
 */
inline UInt128 guided_last_uncovered(const CertifiedCriterion& certified, const ScreeningCriterion& screening,
                                     const SplitValues<double>& approximate, const SplitValues<Dyadic>& exact,
                                     UInt128 low, UInt128 high) {
    if (low > high) throw std::domain_error("hp: empty range");
    const double low_double = to_double(low), high_double = to_double(high);
    if (screening.margin(approximate, low_double) > 0 && certified.holds(exact, low)) {
        return low - 1;
    }
    const double estimate = screening.last_uncovered(approximate, low_double, high_double);
    if (estimate < high_double) {
        for (double slack : {1e-9, 1e-7, 1e-5, 1e-3}) {
            UInt128 point = from_double_ceiling(estimate * (1 + slack)) + 1;
            if (point < low) point = low;
            if (point > high) break;
            if (certified.holds(exact, point)) return point - 1;
        }
    }
    return certified.last_uncovered(exact, low, high);
}

} // namespace hp
