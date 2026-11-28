// test_criterion.cpp: the certified (BP-h) test against an independent
// high-precision reference (scratch/criterion_reference.py: exact D and N,
// exact floor(p^alpha), 60-digit arithmetic), plus screening agreement.
#include "../core/check.hpp"

#include "hp/criterion.hpp"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

using namespace dfscore;
using hp::UInt128;

namespace {

struct Case {
    std::vector<std::uint64_t> support;
    std::size_t kernel;
    std::size_t large;
    std::uint64_t alpha_numerator;
    std::uint64_t alpha_denominator;
    const char* floor;
    const char* high;
    const char* last_uncovered; // Reference: largest p in [floor, high] where (BP-h) fails
    int n2 = 0;                 // 0: Chen's N2 bound, 1: the elementary one
};

const std::vector<Case> CASES = {
#include "criterion_reference.inc"
};

UInt128 parse(const char* digits) {
    UInt128 value = 0;
    for (const char* c = digits; *c; ++c) value = value * 10 + UInt128(*c - '0');
    return value;
}

double ratio(UInt128 a, UInt128 b) { return hp::to_double(a) / hp::to_double(b); }

} // namespace

int main() {
    // Alpha parsing
    {
        const hp::Alpha a = hp::Alpha::parse("661/1000"), b = hp::Alpha::parse("0.661"), c = hp::Alpha::parse("0.75");
        CHECK(a.numerator == 661 && a.denominator == 1000);
        CHECK(b.numerator == 661 && b.denominator == 1000);
        CHECK(c.numerator == 75 && c.denominator == 100);
        bool rejected = 0;
        for (const char* bad : {"1/2", "1/1", "0.5", "3/2", "abc", "1.2"}) {
            try {
                (void)hp::Alpha::parse(bad);
            } catch (const std::exception&) {
                rejected = true;
                continue;
            }
            rejected = false;
            break;
        }
        CHECK(rejected);
    }

    // A floor too small for monotonicity is refused (alpha close to 1/2)
    {
        bool refused = false;
        try {
            hp::CertifiedCriterion criterion({hp::Alpha{501, 1000}, UInt128{10000000000000000ULL}});
        } catch (const std::invalid_argument&) {
            refused = true;
        }
        CHECK(refused);
    }

    // Against the reference
    bool sound = true, tight = true, guided_sound = true, guided_tight = true;
    double certified_seconds = 0, guided_seconds = 0;
    for (const Case& c : CASES) {
        const hp::CriterionConfig config{hp::Alpha{c.alpha_numerator, c.alpha_denominator}, parse(c.floor),
                                         c.n2 ? hp::N2Bound::Elementary : hp::N2Bound::Chen};
        const hp::CertifiedCriterion certified(config);
        const hp::ScreeningCriterion screening(config);
        const SplitShape shape{c.kernel, c.large};
        const auto exact = SplitEvaluator<Dyadic>(c.support).evaluate(shape);
        const auto approximate = SplitEvaluator<double>(c.support).evaluate(shape);
        CHECK(exact.has_value() && approximate.has_value());
        if (!exact || !approximate) continue;

        const UInt128 low = parse(c.floor), high = parse(c.high), reference = parse(c.last_uncovered);
        auto start = std::chrono::steady_clock::now();
        const UInt128 result = certified.last_uncovered(*exact, low, high);
        certified_seconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        start = std::chrono::steady_clock::now();
        const UInt128 guided = hp::guided_last_uncovered(certified, screening, *approximate, *exact, low, high);
        guided_seconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();

        // Sound: a certified threshold r claims (BP-h) at r + 1, so the true last failure is <= r
        if (!(reference <= result)) sound = false;
        if (!(reference <= guided)) guided_sound = false;
        // Tight: only the floor(p^alpha) >= p^alpha - 1 bound and rounding separate them
        const double excess = reference >= low ? ratio(result - reference, reference) : ratio(result - reference, low);
        if (excess > 1e-5) tight = false;
        if (guided < result || ratio(guided - result, result + 1) > 1e-8) guided_tight = false;
        std::printf("  %s w=%2zu (%zu,%zu) alpha=%llu/%llu: reference %.9e, certified %.9e (+%.1e), guided %.9e\n",
                    c.n2 ? "elem" : "chen", c.support.size(), c.kernel, c.large, (unsigned long long)c.alpha_numerator,
                    (unsigned long long)c.alpha_denominator, hp::to_double(reference), hp::to_double(result), excess,
                    hp::to_double(guided));
    }
    CHECK(sound);
    CHECK(tight);
    CHECK(guided_sound);
    CHECK(guided_tight);
    std::printf("  per threshold: bisection %.0f us, guided %.0f us\n", 1e6 * certified_seconds / CASES.size(),
                1e6 * guided_seconds / CASES.size());

    // Screening agrees with the certified test away from the boundary
    {
        std::mt19937_64 rng(3);
        bool agrees = true;
        const std::vector<std::uint64_t> support = {2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37};
        double holds_seconds = 0;
        int calls = 0, held = 0;
        for (const hp::N2Bound n2 : {hp::N2Bound::Chen, hp::N2Bound::Elementary}) {
        const hp::CriterionConfig config{hp::Alpha{661, 1000}, UInt128{10000000000000000ULL}, n2};
        const hp::CertifiedCriterion certified(config);
        const hp::ScreeningCriterion screening(config);
        for (std::size_t k = 0; k <= 4; ++k) {
            for (std::size_t l = 0; l <= 2; ++l) {
                const auto exact = SplitEvaluator<Dyadic>(support).evaluate({k, l});
                const auto approximate = SplitEvaluator<double>(support).evaluate({k, l});
                if (!exact) continue;
                for (int trial = 0; trial < 200; ++trial) {
                    const double p_double = std::pow(10.0, 16 + 8 * double(rng() % 1000000) / 1e6);
                    const UInt128 p = hp::from_double_ceiling(p_double);
                    const double m = screening.margin(*approximate, hp::to_double(p));
                    const auto start = std::chrono::steady_clock::now();
                    const bool h = certified.holds(*exact, p);
                    holds_seconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
                    ++calls;
                    if ((m > 1e-9 && !h) || (m < -1e-9 && h)) agrees = false;
                    held += h;
                }
            }
        }
        }
        CHECK(agrees);
        CHECK(held > 0);
        std::printf("  one certified test: %.1f us\n", 1e6 * holds_seconds / calls);
    }
    return check::report("test_criterion");
}
