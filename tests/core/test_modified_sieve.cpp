// test_modified_sieve.cpp: the BP Theorem 1 quantities against a direct
// evaluation, the prime-sieve special case, unknown large primes, monotonicity
// under domination, the split strategies, and certified (Dyadic) evaluation.
#include "check.hpp"
#include "exact_rational.hpp"

#include "core/arithmetic_kernel/dyadic.hpp"
#include "core/arithmetic_kernel/primes.hpp"
#include "core/modified_sieve.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <random>
#include <vector>

using namespace dfscore;
using exact::Rational;

namespace {

struct Direct {
    long double D, N;
};

// BP Theorem 1 evaluated from scratch for one positional split
Direct direct(const std::vector<std::uint64_t>& primes, std::size_t kernel, std::size_t large,
              std::size_t unknown = 0, std::uint64_t unknown_bound = 1) {
    const std::size_t n = primes.size();
    long double rho = 1, delta = 1, eps = 0;
    std::uint64_t W = 1;
    for (std::size_t i = 0; i < kernel; ++i) {
        rho *= 1.0L - 1.0L / primes[i];
        W *= 2;
    }
    for (std::size_t i = kernel; i < n - large; ++i) delta -= 1.0L / primes[i];
    for (std::size_t i = n - large; i < n; ++i) eps += 1.0L / primes[i];
    eps += static_cast<long double>(unknown) / unknown_bound;
    const std::size_t s1 = n - kernel - large;
    const std::size_t s2 = large + unknown;
    return {delta * rho - eps, rho * W * (s1 + 2 * delta - 1) + s2 - delta * rho - eps};
}

bool close(long double a, long double b, long double tolerance = 1e-12L) {
    return std::fabs(a - b) <= tolerance * (1 + std::fabs(b));
}

std::vector<std::uint64_t> random_support(std::mt19937_64& rng, const std::vector<std::uint32_t>& primes,
                                          std::size_t size, std::size_t index_range) {
    std::vector<std::size_t> indices;
    while (indices.size() < size) {
        const std::size_t i = rng() % index_range;
        if (std::find(indices.begin(), indices.end(), i) == indices.end()) indices.push_back(i);
    }
    std::sort(indices.begin(), indices.end());
    std::vector<std::uint64_t> out;
    for (std::size_t i : indices) out.push_back(primes[i]);
    return out;
}

double threshold(const SplitValues<double>& v) { return sieve_threshold(v); }

} // namespace

int main() {
    const std::vector<std::uint32_t> primes = primes_up_to(100'000);
    std::mt19937_64 rng(42);
    const SplitWindow everything;
    const UnknownLarge none;

    // Values, admissible count and Corollary 8 against a direct evaluation
    bool values_ok = true, count_ok = true, corollary8_ok = true;
    for (int trial = 0; trial < 2000; ++trial) {
        const auto support = random_support(rng, primes, 1 + rng() % 25, 300);
        std::size_t count = 0;
        for_each_positional_split<double>(support, everything, none, [&](const SplitValues<double>& v) {
            ++count;
            const Direct d = direct(support, v.shape.kernel_size, v.shape.large_count);
            if (!close(v.D, d.D) || !close(v.N, d.N)) values_ok = false;
            if (v.s2 == 0) { // Corollary 8: N/D = (W(s + 2 delta - 1) - delta) / delta
                const double expected = (v.W * (v.s1 + 2 * v.delta - 1) - v.delta) / v.delta;
                if (!close(sieve_threshold(v), expected)) corollary8_ok = false;
            }
        });
        std::size_t expected_count = 0;
        for (std::size_t k = 0; k < support.size(); ++k) {
            for (std::size_t l = 0; k + l < support.size(); ++l) {
                if (direct(support, k, l).D > 0) ++expected_count;
            }
        }
        if (count != expected_count) count_ok = false;
    }
    CHECK(values_ok);
    CHECK(count_ok);
    CHECK(corollary8_ok);

    // Unknown large primes: as if `count` primes equal to the bound were added
    {
        bool unknown_ok = true;
        const std::vector<std::uint64_t> support = {2, 3, 5, 7, 11, 13, 101, 1009};
        for_each_positional_split<double>(support, everything, UnknownLarge{3, 1'000'000},
                                          [&](const SplitValues<double>& v) {
                                              const Direct d = direct(support, v.shape.kernel_size,
                                                                      v.shape.large_count, 3, 1'000'000);
                                              if (v.s2 != v.shape.large_count + 3) unknown_ok = false;
                                              if (!close(v.D, d.D) || !close(v.N, d.N)) unknown_ok = false;
                                          });
        CHECK(unknown_ok);
    }

    // Monotonicity: for a fixed shape, a dominated support never has a larger N/D
    {
        bool monotone = true;
        for (int trial = 0; trial < 2000; ++trial) {
            const auto small = random_support(rng, primes, 2 + rng() % 15, 100);
            std::vector<std::uint64_t> large = small;
            for (std::size_t i = 0; i < large.size(); ++i) { // Increase some primes, keeping order
                const std::uint64_t floor = i == 0 ? 0 : large[i - 1];
                std::uint64_t q = std::max<std::uint64_t>(large[i], floor + 1);
                if (rng() % 2) q += rng() % 500;
                while (!is_prime_u64(q)) ++q;
                large[i] = q;
            }
            for_each_positional_split<double>(small, everything, none, [&](const SplitValues<double>& a) {
                const Direct b = direct(large, a.shape.kernel_size, a.shape.large_count);
                if (b.D <= 0 || b.N / b.D > sieve_threshold(a) * (1 + 1e-12)) monotone = false;
            });
        }
        CHECK(monotone);
    }

    // Strategies
    {
        bool window_is_minimum = true, fixed_ok = true, local_never_worse = true;
        std::size_t local_optimal = 0, trials = 0, local_evaluations = 0, window_evaluations = 0;
        SplitEvaluator<double> evaluator;
        for (int trial = 0; trial < 2000; ++trial) {
            const auto support = random_support(rng, primes, 3 + rng() % 20, 200);
            evaluator.reset(support);
            // Window over everything = minimum over all admissible shapes
            double minimum = 1e300;
            for_each_positional_split<double>(support, everything, none,
                                              [&](const SplitValues<double>& v) { minimum = std::min(minimum, threshold(v)); });
            std::size_t evaluations = 0;
            const auto best = choose_split(evaluator, SplitStrategy::all_in(everything), &evaluations);
            window_evaluations += evaluations;
            if (!best || threshold(*best) != minimum) window_is_minimum = false;

            // Fixed: exactly the given shape, one evaluation
            const SplitShape chen{2, 0};
            const auto fixed = choose_split(evaluator, SplitStrategy::fixed(chen), &evaluations);
            const auto direct_fixed = evaluator.evaluate(chen);
            if (evaluations != 1 || fixed.has_value() != direct_fixed.has_value()
                || (fixed && !(fixed->shape == chen))) {
                fixed_ok = false;
            }

            // Local from Chen's shape, limited to kernel <= 6 and large <= 3
            const SplitWindow allowed{0, 6, 0, 3};
            const auto local = choose_split(evaluator, SplitStrategy::local(chen, allowed), &evaluations);
            local_evaluations += evaluations;
            if (fixed && (!local || threshold(*local) > threshold(*fixed))) local_never_worse = false;
            const auto windowed = choose_split(evaluator, SplitStrategy::all_in(allowed));
            if (local && windowed) {
                ++trials;
                if (threshold(*local) == threshold(*windowed)) ++local_optimal;
            }
        }
        std::printf("  local search (from (2, 0), kernel <= 6, large <= 3): optimal in %zu of %zu trials, "
                    "%.1f evaluations on average (full window: %.1f)\n",
                    local_optimal, trials, double(local_evaluations) / 2000, double(window_evaluations) / 2000);
        CHECK(window_is_minimum);
        CHECK(fixed_ok);
        CHECK(local_never_worse); // Optimality is not guaranteed (and not needed for soundness)
    }

    // Certified evaluation, exactly: on small supports (exact 128-bit rationals
    // suffice) the Dyadic D and N contain the true values, and admissibility
    // ("D certainly > 0") holds only when D really is > 0
    {
        bool contains = true, sound_admissibility = true;
        SplitEvaluator<Dyadic> certified;
        for (int trial = 0; trial < 3000; ++trial) {
            const auto support = random_support(rng, primes, 1 + rng() % 5, 45);
            certified.reset(support);
            const std::size_t n = support.size();
            for (std::size_t k = 0; k < n; ++k) {
                for (std::size_t l = 0; k + l < n; ++l) {
                    Rational rho(1), delta(1), eps(0);
                    std::int64_t W = 1;
                    for (std::size_t i = 0; i < k; ++i) {
                        rho = rho * Rational(support[i] - 1, support[i]);
                        W *= 2;
                    }
                    for (std::size_t i = k; i < n - l; ++i) delta = delta - Rational(1, support[i]);
                    for (std::size_t i = n - l; i < n; ++i) eps = eps + Rational(1, support[i]);
                    const Rational D = delta * rho - eps;
                    const auto s1 = static_cast<std::int64_t>(n - k - l), s2 = static_cast<std::int64_t>(l);
                    const Rational N = rho * Rational(W) * (Rational(s1) + Rational(2) * delta - Rational(1))
                                       + Rational(s2) - delta * rho - eps;
                    const auto e = certified.evaluate({k, l});
                    if (!e) continue;
                    if (D.num <= 0) sound_admissibility = false;
                    if (!exact::contains(e->D, D) || !exact::contains(e->N, N)) contains = false;
                }
            }
        }
        CHECK(contains);
        CHECK(sound_admissibility);
    }

    // Larger supports: Dyadic and double agree closely, and admissibility agrees
    // except within rounding of D = 0
    {
        bool agree = true, tight = true;
        SplitEvaluator<Dyadic> certified;
        SplitEvaluator<double> approximate;
        for (int trial = 0; trial < 300; ++trial) {
            const auto support = random_support(rng, primes, 1 + rng() % 30, 3000);
            certified.reset(support);
            approximate.reset(support);
            for (std::size_t k = 0; k < support.size(); ++k) {
                for (std::size_t l = 0; k + l < support.size(); ++l) {
                    const auto e = certified.evaluate({k, l});
                    const auto a = approximate.evaluate({k, l});
                    if (e.has_value() != a.has_value()) {
                        if (std::fabs(direct(support, k, l).D) > 1e-12) agree = false;
                        continue;
                    }
                    if (!e) continue;
                    if (!close(e->D.midpoint_double(), a->D, 1e-9) || !close(e->N.midpoint_double(), a->N, 1e-9)) agree = false;
                    // N scales with W = 2^kernel, so its width is checked relative to its size
                    const double width_N = double(e->N.width_ulps()) / 18446744073709551616.0;
                    if (width_N > 1e-13 * (1 + std::fabs(a->N)) || e->D.width_ulps() > 4096) tight = false;
                }
            }
        }
        CHECK(agree);
        CHECK(tight);
    }

    // Cost of one shape evaluation, double vs Dyadic (informational)
    {
        const std::vector<std::uint64_t> support = {2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37, 41, 43, 47, 53};
        SplitEvaluator<double> approximate(support);
        SplitEvaluator<Dyadic> exact(support);
        constexpr int REPEATS = 200000;
        double sink = 0;
        auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < REPEATS; ++i) {
            approximate.reset(support);
            sink += approximate.evaluate({3, static_cast<std::size_t>(i & 1)})->N;
        }
        const double double_ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / REPEATS;
        start = std::chrono::steady_clock::now();
        for (int i = 0; i < REPEATS; ++i) {
            exact.reset(support);
            sink += exact.evaluate({3, static_cast<std::size_t>(i & 1)})->N.lower_double();
        }
        const double dyadic_ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / REPEATS;
        std::printf("  reset + one shape, 16 primes: double %.0f ns, Dyadic %.0f ns (sink %g)\n", double_ns, dyadic_ns,
                    sink > 0 ? 1.0 : 0.0);
    }
    return check::report("test_modified_sieve");
}
