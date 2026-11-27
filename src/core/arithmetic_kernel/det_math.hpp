/**
 * det_math.hpp: log, log2, exp2 and pow in double that give the same bits on
 * every IEEE-754 machine.
 *
 * Why: the C library's log/exp/pow are only accurate to about 1 ulp, and the
 * library may pick different code at run time (e.g. glibc's FMA and non-FMA
 * versions), so two CPUs can disagree in the last bit. When doubles only steer
 * a search (choose which point gets certified exactly), that makes runs differ
 * between machines while staying correct. These functions use only operations
 * IEEE-754 defines exactly (+ - * / with round to nearest, frexp, ldexp,
 * floor), in a fixed order, one operation per statement, so the compiler cannot
 * fuse a multiply and an add into an FMA even where contraction is enabled.
 *
 * Accuracy: log, log2 and exp2 within a few ulp; pow(x, y) within a few ulp
 * times |y log2 x|. Plenty for screening; not for anything that must be exact.
 *
 * Domains: log/log2 of x > 0 (0 gives -inf, negative or NaN gives NaN,
 * +inf gives +inf); exp2 overflows to +inf above 1024 and underflows to 0
 * below -1075; pow requires x > 0.
 **/

#pragma once

#include <cmath>
#include <limits>

namespace dfscore::det {

inline constexpr double LN2 = 0x1.62e42fefa39efp-1;     // ln 2 rounded to nearest
inline constexpr double INV_LN2 = 0x1.71547652b82fep0;  // 1 / ln 2 rounded to nearest
inline constexpr double SQRT_HALF = 0x1.6a09e667f3bcdp-1;

namespace det_detail {

// 1 / (2k + 1), k = 0 .. 12, each the correctly rounded quotient
inline constexpr double ODD_RECIPROCALS[13] = {
    0x1.0000000000000p+0, 0x1.5555555555555p-2, 0x1.999999999999ap-3, 0x1.2492492492492p-3, 0x1.c71c71c71c71cp-4,
    0x1.745d1745d1746p-4, 0x1.3b13b13b13b14p-4, 0x1.1111111111111p-4, 0x1.e1e1e1e1e1e1ep-5, 0x1.af286bca1af28p-5,
    0x1.8618618618618p-5, 0x1.642c8590b2164p-5, 0x1.47ae147ae147bp-5};

// ln 2^k / k!, k = 0 .. 13, each correctly rounded (scratch/det_math_coefficients.py)
inline constexpr double EXP2_COEFFICIENTS[14] = {
    0x1.0000000000000p+0,  0x1.62e42fefa39efp-1,  0x1.ebfbdff82c58fp-3,  0x1.c6b08d704a0c0p-5,
    0x1.3b2ab6fba4e77p-7,  0x1.5d87fe78a6731p-10, 0x1.430912f86c787p-13, 0x1.ffcbfc588b0c7p-17,
    0x1.62c0223a5c824p-20, 0x1.b5253d395e7c4p-24, 0x1.e4cf5158b8ecap-28, 0x1.e8cac7351bb25p-32,
    0x1.c3bd650fc2986p-36, 0x1.816193166d0f9p-40};

// ln m for m in [sqrt(1/2), sqrt(2)): 2 atanh(s), s = (m - 1) / (m + 1), |s| <= 0.1716
inline double log_reduced(double m) {
    const double numerator = m - 1.0;
    const double denominator = m + 1.0;
    const double s = numerator / denominator;
    const double z = s * s;
    // 2 (s + s^3/3 + ... + s^25/25): the next term is below 2^-60 of the first
    double sum = ODD_RECIPROCALS[12];
    for (int k = 11; k >= 0; --k) {
        const double scaled = sum * z;
        sum = scaled + ODD_RECIPROCALS[k];
    }
    const double times_s = sum * s;
    return times_s + times_s;
}

// x = m 2^e with m in [sqrt(1/2), sqrt(2)); false for x that is not finite and positive
inline bool reduce(double x, double& m, int& e) {
    if (!(x > 0) || !(x < std::numeric_limits<double>::infinity())) return false;
    m = std::frexp(x, &e); // [1/2, 1)
    if (m < SQRT_HALF) {
        m = m + m;
        e -= 1;
    }
    return true;
}

inline double special_log(double x) {
    if (x == 0) return -std::numeric_limits<double>::infinity();
    if (x == std::numeric_limits<double>::infinity()) return x;
    return std::numeric_limits<double>::quiet_NaN();
}

} // namespace det_detail

inline double log(double x) {
    double m;
    int e;
    if (!det_detail::reduce(x, m, e)) return det_detail::special_log(x);
    const double tail = det_detail::log_reduced(m);
    const double head = double(e) * LN2;
    return head + tail;
}

inline double log2(double x) {
    double m;
    int e;
    if (!det_detail::reduce(x, m, e)) return det_detail::special_log(x);
    const double ln_m = det_detail::log_reduced(m);
    const double tail = ln_m * INV_LN2;
    return double(e) + tail;
}

inline double exp2(double y) {
    if (y != y) return y;
    if (y > 1024) return std::numeric_limits<double>::infinity();
    if (y < -1076) return 0.0;
    const double shifted = y + 0.5;
    const double n = std::floor(shifted);
    const double f = y - n; // [-1/2, 1/2] (exact: n is within 1/2 + 1 of y)
    // 2^f = sum (f ln 2)^k / k!, k <= 13: the next term is below 2^-57
    double sum = det_detail::EXP2_COEFFICIENTS[13];
    for (int k = 12; k >= 0; --k) {
        const double scaled = sum * f;
        sum = scaled + det_detail::EXP2_COEFFICIENTS[k];
    }
    return std::ldexp(sum, static_cast<int>(n));
}

inline double pow(double x, double y) {
    const double l = log2(x);
    const double product = y * l;
    return exp2(product);
}

} // namespace dfscore::det
