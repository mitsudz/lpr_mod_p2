// test_dyadic.cpp: certified integer-only arithmetic. Exact containment of
// rational results, directed rounding, log2 against 80-digit references
// (scratch/dyadic_reference.py), constants, integer roots, and overflow.
#include "check.hpp"
#include "exact_rational.hpp"

#include "core/arithmetic_kernel/dyadic.hpp"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <random>
#include <stdexcept>

using namespace dfscore;
using dyadic_detail::int128;
using dyadic_detail::uint128;
using exact::Rational;

namespace {

uint128 u128(const char* digits) {
    uint128 value = 0;
    for (const char* c = digits; *c; ++c) value = value * 10 + uint128(*c - '0');
    return value;
}

int128 i128(const char* digits) {
    return *digits == '-' ? -int128(u128(digits + 1)) : int128(u128(digits));
}

// The true value t lies in [reference, reference + 1) ulps and is not an integer
// number of ulps: the interval must satisfy lower <= reference < reference + 1 <= upper
bool brackets(const Dyadic& d, int128 reference) {
    return d.raw_lower() <= reference && d.raw_upper() >= reference + 1 && d.width_ulps() <= 8;
}

} // namespace

int main() {
    std::mt19937_64 rng(7);

    // Exact containment of sums, differences, products and quotients (both signs),
    // with widths consistent with the inputs' 1-ulp widths
    {
        bool contained = true, tight = true;
        for (int trial = 0; trial < 200000; ++trial) {
            const std::uint64_t a1 = 1 + rng() % (1u << 24), b1 = 1 + rng() % (1u << 24);
            const std::uint64_t a2 = 1 + rng() % (1u << 24), b2 = 1 + rng() % (1u << 24);
            const Dyadic x = Dyadic::ratio(a1, b1), y = Dyadic::ratio(a2, b2);
            const Rational xr(a1, b1), yr(a2, b2);
            struct Case {
                Dyadic value;
                Rational truth;
                double width_bound; // In ulps
            };
            const double xv = xr.to_double(), yv = yr.to_double();
            const Case cases[] = {
                {x, xr, 1},
                {x + y, xr + yr, 2},
                {x - y, xr - yr, 2},
                {x * y, xr * yr, xv + yv + 2},
                {(y - x) * y, (yr - xr) * yr, 2 * (xv + 3 * yv) + 4},
                {x / y, xr / yr, (1 + xv / yv) / yv + 2},
                {(x - y) / y, (xr - yr) / yr, (2 + std::fabs(xv - yv) / yv) / yv + 2},
                {x / Dyadic(b2), xr / Rational(b2), 1},
            };
            for (const Case& c : cases) {
                if (!exact::contains(c.value, c.truth)) contained = false;
                if (double(c.value.width_ulps()) > 2 * c.width_bound + 2) tight = false;
            }
        }
        CHECK(contained);
        CHECK(tight);
    }

    // Directed rounding at the last bit
    {
        const Dyadic third = Dyadic::ratio(1, 3);
        CHECK(third.raw_lower() == int128(uint128(0xFFFFFFFFFFFFFFFFULL) / 3));
        CHECK(third.raw_upper() == third.raw_lower() + 1);
        const Dyadic exact = Dyadic(6) / Dyadic(3);
        CHECK(exact.raw_lower() == exact.raw_upper() && exact.raw_lower() == int128(2) << 64);
        CHECK(Dyadic(2) < Dyadic(3));
        CHECK(!(Dyadic(3) < Dyadic(3)));
        CHECK(!(third < Dyadic::ratio(1, 3))); // Overlapping intervals are not certainly ordered
        CHECK((Dyadic(5) - Dyadic(7)).certainly_negative());
    }

    // log2 of integers and dyadics against 80-digit references
    {
        struct Reference {
            const char* n;
            const char* floor_log2_times_2_64;
        };
        const Reference integers[] = {
            {"3", "29237397617229858719"},
            {"10", "61278757397652712441"},
            {"10000000000000000", "980460118362443399058"},
            {"18446744073709551557", "1180591620717411303338"},
            {"123456789012345678901", "1231183072039923001963"},
            {"340282366920938463463374607431768211455", "2361183241434822606847"},
            {"7", "51786557771265448755"},
        };
        for (const auto& r : integers) {
            CHECK(brackets(log2_of_integer(u128(r.n)), i128(r.floor_log2_times_2_64)));
        }
        const Reference dyadics[] = { // m / 2^64
            {"27670116110564327424", "10790653543520307103"},
            {"6148914691236517205", "-29237397617229858722"},
            {"12345678901234567890123", "173148966117817123421"},
        };
        for (const auto& r : dyadics) {
            const int128 m = int128(u128(r.n));
            CHECK(brackets(log2(Dyadic::from_raw(m, m)), i128(r.floor_log2_times_2_64)));
        }
        // 1 + 2^-64: log2 = 2^-64 / ln 2 + ..., about 1.44 ulps
        const int128 just_above_one = (int128(1) << 64) + 1;
        CHECK(brackets(log2(Dyadic::from_raw(just_above_one, just_above_one)), 1));
        // Powers of two are exact (contained), and 2^-64
        bool powers = true;
        for (unsigned k = 0; k < 128; ++k) {
            const Dyadic d = log2_of_integer(uint128{1} << k);
            if (!d.contains_raw(int128(k) << 64) || d.width_ulps() > 4) powers = false;
        }
        CHECK(powers);
        CHECK(log2(Dyadic::from_raw(1, 1)).contains_raw(-(int128(64) << 64)));
        // An interval argument: log2 of [3, 5] contains [log2 3, log2 5]
        const Dyadic wide = log2(Dyadic::from_raw(int128(3) << 64, int128(5) << 64));
        CHECK(wide.lower_double() <= std::log2(3.0) && wide.upper_double() >= std::log2(5.0));
    }

    // Constants
    {
        const Dyadic pi = pi_bounds(), ln2 = ln2_bounds();
        CHECK(pi.width_ulps() == 1 && ln2.width_ulps() == 1);
        CHECK(std::fabs(pi.midpoint_double() - 3.14159265358979323846) < 1e-15);
        CHECK(std::fabs(ln2.midpoint_double() - 0.69314718055994530942) < 1e-15);
        // ln 2 * log2(e^k) = k consistency: log2(2^k) * ln 2 = k ln 2 contained
        const Dyadic log2_of_1e16 = log2_of_integer(10000000000000000ULL);
        const Dyadic ln_1e16 = log2_of_1e16 * ln2;
        CHECK(ln_1e16.lower_double() <= 36.841361487904734 && ln_1e16.upper_double() >= 36.841361487904734);
    }

    // Integer roots
    {
        bool roots_ok = true;
        auto power_fits = [](uint128 r, unsigned k, uint128 n) { // r^k <= n, overflow-safe
            uint128 p = 1;
            for (unsigned i = 0; i < k; ++i) {
                if (r != 0 && p > n / r) return false;
                p *= r;
            }
            return p <= n;
        };
        for (int trial = 0; trial < 20000; ++trial) {
            const uint128 n = (uint128(rng()) << 64 | rng()) >> (rng() % 127);
            const unsigned k = 2 + rng() % 6;
            const uint128 r = integer_root(n, k);
            if (!power_fits(r, k, n) || power_fits(r + 1, k, n)) roots_ok = false;
        }
        CHECK(roots_ok);
        CHECK(integer_root(10000000000000000ULL, 4) == 10000);
        CHECK(integer_root(9999999999999999ULL, 4) == 9999);
        CHECK(integer_root(~uint128{0}, 2) == (uint128{1} << 64) - 1);
    }

    // exp2 against 90-digit references (floor(2^(v / 2^64) * 2^64), scratch/dyadic_reference.py style),
    // exact powers of two, and exp2(log2 n) containing n
    {
        struct Reference {
            const char* v;
            const char* floor_exp2_times_2_64;
        };
        const Reference references[] = {
            {"-6148914691236517206", "14641190473997345813"},
            {"-12345678901234567890", "11599845603273998113"},
            {"23058430092136939520", "43873998602179356093"},
            {"-129127208516954515633", "144115188070507514"},
            {"7905747460161236406", "24827476402245459400"},
            {"1", "18446744073709551616"},
        };
        bool references_ok = true;
        for (const auto& r : references) {
            const int128 v = r.v[0] == '-' ? -i128(r.v + 1) : i128(r.v);
            const Dyadic e = exp2(Dyadic::from_raw(v, v));
            const int128 truth_floor = i128(r.floor_exp2_times_2_64); // truth in [floor, floor + 1)
            if (!(e.raw_lower() <= truth_floor && e.raw_upper() > truth_floor && e.width_ulps() <= 64)) references_ok = false;
        }
        CHECK(references_ok);
        bool powers = true;
        for (int k = -70; k <= 60; ++k) {
            const Dyadic e = exp2(Dyadic::from_raw(int128(k) * (int128(1) << 64), int128(k) * (int128(1) << 64)));
            const int128 exact = k >= -64 ? (int128(1) << (64 + k)) : 0;
            if (k >= -64 ? !e.contains_raw(exact) : !(e.raw_lower() == 0 && e.raw_upper() <= 1)) powers = false;
        }
        CHECK(powers);
        bool round_trip = true;
        for (int trial = 0; trial < 2000; ++trial) {
            const std::uint64_t n = 1 + rng() % (std::uint64_t{1} << (1 + rng() % 60));
            const Dyadic e = exp2(log2_of_integer(n));
            if (!e.contains_raw(int128(n) << 64)) round_trip = false;
            // Negative arguments too: exp2(-log2 n) contains 1/n
            const Dyadic inverse = exp2(-log2_of_integer(n));
            const Dyadic reciprocal = Dyadic(1) / Dyadic(n);
            if (inverse.raw_upper() < reciprocal.raw_lower() || inverse.raw_lower() > reciprocal.raw_upper()) round_trip = false;
        }
        CHECK(round_trip);
        // An interval argument: exp2 of [-1, 1] contains [1/2, 2]
        const Dyadic wide = exp2(Dyadic::from_raw(-(int128(1) << 64), int128(1) << 64));
        CHECK(wide.lower_double() <= 0.5 && wide.upper_double() >= 2.0);
    }

    // Errors are never silent
    {
        bool overflow_thrown = false, domain_thrown = false, log_thrown = false;
        try {
            (void)(Dyadic(std::uint64_t{1} << 62) * Dyadic(4));
        } catch (const std::overflow_error&) {
            overflow_thrown = true;
        }
        try {
            (void)(Dyadic(1) / (Dyadic(1) - Dyadic(1)));
        } catch (const std::domain_error&) {
            domain_thrown = true;
        }
        try {
            (void)log2(Dyadic(3) - Dyadic(3));
        } catch (const std::domain_error&) {
            log_thrown = true;
        }
        CHECK(overflow_thrown);
        CHECK(domain_thrown);
        CHECK(log_thrown);
    }

    // Cost (informational)
    {
        constexpr int REPEATS = 200000;
        std::uint64_t sink = 0;
        auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < REPEATS; ++i) {
            sink += std::uint64_t(log2_of_integer(10000000000000000ULL + uint128(i)).raw_lower());
        }
        const double log_ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / REPEATS;
        start = std::chrono::steady_clock::now();
        Dyadic x = Dyadic::ratio(1, 3);
        for (int i = 0; i < REPEATS; ++i) {
            x = (x * Dyadic::ratio(7, 11) + Dyadic::ratio(1, 3)) / Dyadic(2);
        }
        const double ops_ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / REPEATS;
        std::printf("  log2 of a 54-bit integer: %.0f ns; multiply + add + 3 divisions: %.0f ns (sink %d)\n", log_ns,
                    ops_ns, int((sink ^ std::uint64_t(x.raw_lower())) & 1));
    }
    return check::report("test_dyadic");
}
