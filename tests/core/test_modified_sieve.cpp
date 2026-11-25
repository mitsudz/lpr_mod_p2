// test_modified_sieve.cpp: the incremental BP Theorem 1 quantities against a
// direct evaluation, the prime-sieve special case, unknown large primes, and
// monotonicity under domination.
#include "check.hpp"

#include "core/arithmetic_kernel/primes.hpp"
#include "core/modified_sieve.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <random>
#include <vector>

using namespace dfscore;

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

bool close(long double a, long double b) { return std::fabs(a - b) <= 1e-12L * (1 + std::fabs(b)); }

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

} // namespace

int main() {
    const std::vector<std::uint32_t> primes = primes_up_to(100'000);
    std::mt19937_64 rng(42);
    SplitLimits limits;

    bool values_ok = true, count_ok = true, corollary8_ok = true;
    for (int trial = 0; trial < 2000; ++trial) {
        const auto support = random_support(rng, primes, 1 + rng() % 25, 300);
        std::size_t count = 0;
        for_each_positional_split<double>(support, limits, [&](const SplitValues<double>& v) {
            ++count;
            const Direct d = direct(support, v.kernel_size, v.s2);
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

    // Unknown large primes: s2 and eps grow as if `count` primes equal to the bound were added
    {
        bool unknown_ok = true;
        SplitLimits with_unknown;
        with_unknown.unknown_count = 3;
        with_unknown.unknown_lower_bound = 1'000'000;
        const std::vector<std::uint64_t> support = {2, 3, 5, 7, 11, 13, 101, 1009};
        for_each_positional_split<double>(support, with_unknown, [&](const SplitValues<double>& v) {
            const Direct d = direct(support, v.kernel_size, v.s2 - 3, 3, 1'000'000);
            if (!close(v.D, d.D) || !close(v.N, d.N)) unknown_ok = false;
        });
        CHECK(unknown_ok);
    }

    // Monotonicity: for a fixed positional split, a dominated support (every prime
    // at least as large) never has a larger threshold N/D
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
            for_each_positional_split<double>(small, limits, [&](const SplitValues<double>& a) {
                const Direct b = direct(large, a.kernel_size, a.s2);
                if (b.D <= 0) {
                    monotone = false; // D only grows under domination, so the split stays admissible
                } else if (b.N / b.D > sieve_threshold(a) * (1 + 1e-12)) {
                    monotone = false;
                }
            });
        }
        CHECK(monotone);
    }

    // best_split picks the minimum of the score
    {
        const std::vector<std::uint64_t> support = {2, 3, 5, 7, 11, 13, 17, 19, 23};
        double minimum = 1e300;
        for_each_positional_split<double>(support, limits, [&](const SplitValues<double>& v) {
            minimum = std::min(minimum, sieve_threshold(v));
        });
        const auto best = best_split<double>(support, limits, [](const SplitValues<double>& v) { return sieve_threshold(v); });
        CHECK(best.has_value());
        CHECK(best && sieve_threshold(*best) == minimum);
    }
    return check::report("test_modified_sieve");
}
