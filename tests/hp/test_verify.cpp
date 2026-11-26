// test_verify.cpp: the candidate verification (M4).
//  - Montgomery<N> (N = 1, 2, 3) against a reference built only from additions;
//  - TrialDivision against plain division; jacobi against Euler's criterion;
//  - for_each_smooth / count_smooth against direct factoring;
//  - Verifier (g(p), h(p), proven composites) against a naive order computation,
//    including McGown-Sorenson's two primes with h != g, base-2 pseudoprimes, and
//    every Montgomery width on the same inputs;
//  - the whole search at alpha = 3/4, floor 10^8: every prime whose support
//    clearly fails the criterion at p is verified, with the naive h(p), and the
//    counters agree between one and eight threads.
#include "../core/check.hpp"

#include "hp/dry_run.hpp"
#include "hp/policy.hpp"
#include "hp/search.hpp"
#include "hp/verify.hpp"

#include "core/arithmetic_kernel/montgomery.hpp"
#include "core/arithmetic_kernel/primes.hpp"
#include "core/arithmetic_kernel/trial_division.hpp"
#include "core/dfs.hpp"
#include "core/parallelism_kernel/scheduler.hpp"

#include <cstdint>
#include <cstdio>
#include <map>
#include <random>
#include <vector>

using namespace dfscore;
using hp::Wide;

namespace {

// ---- Reference arithmetic (additions only for moduli >= 2^64, values < 2^127) ----
Wide add_mod(Wide a, Wide b, Wide n) {
    const Wide s = a + b; // < 2^128
    return s >= n ? s - n : s;
}
Wide multiply_mod(Wide a, Wide b, Wide n) {
    if (n >> 64 == 0) return (a % n) * (b % n) % n; // Native: both factors below 2^64
    Wide r = 0;
    for (int bit = 127; bit >= 0; --bit) {
        r = add_mod(r, r, n);
        if ((b >> bit) & 1) r = add_mod(r, a, n);
    }
    return r;
}
Wide power_mod(Wide b, Wide e, Wide n) {
    Wide r = 1 % n;
    b %= n;
    for (int bit = 127; bit >= 0; --bit) {
        r = multiply_mod(r, r, n);
        if ((e >> bit) & 1) r = multiply_mod(r, b, n);
    }
    return r;
}

template <std::size_t N>
Wide value_of(const std::array<std::uint64_t, N>& limbs) {
    Wide v = limbs[0];
    if constexpr (N > 1) v |= Wide(limbs[1]) << 64;
    return v;
}

template <std::size_t N>
void check_montgomery(std::mt19937_64& rng, Wide n) {
    const Montgomery<N> m(Montgomery<N>::limbs_of(n));
    bool ok = true;
    for (int trial = 0; trial < 300; ++trial) {
        const std::uint64_t x = rng(), y = rng() % 100000;
        const Wide e = (Wide(rng()) << 64 | rng()) >> (rng() % 128);
        const auto mx = m.from_small(x), my = m.from_small(y);
        if (value_of<N>(m.to_ordinary(mx)) != Wide(x) % n) ok = false;
        if (value_of<N>(m.to_ordinary(m.multiply(mx, my))) != multiply_mod(Wide(x) % n, Wide(y) % n, n)) ok = false;
        if (value_of<N>(m.to_ordinary(m.add(mx, my))) != add_mod(Wide(x) % n, Wide(y) % n, n)) ok = false;
        if (value_of<N>(m.to_ordinary(m.subtract(mx, my))) != add_mod(Wide(x) % n, n - Wide(y) % n, n) % n) ok = false;
        if (value_of<N>(m.to_ordinary(m.power(mx, e))) != power_mod(x, e, n)) ok = false;
        if (m.power_of_two(e) != m.power(m.from_small(2), e)) ok = false;
    }
    if (value_of<N>(m.to_ordinary(m.minus_one())) != n - 1) ok = false;
    CHECK(ok);
}

// ---- Naive h(p) and g(p): orders computed directly (p < 2^63) ----
std::vector<std::uint64_t> distinct_primes(Wide n) {
    std::vector<std::uint64_t> out;
    for (std::uint64_t q = 2; Wide(q) * q <= n; q += (q == 2 ? 1 : 2)) {
        if (n % q == 0) {
            out.push_back(q);
            while (n % q == 0) n /= q;
        }
    }
    if (n > 1) out.push_back(static_cast<std::uint64_t>(n));
    return out;
}

// Least g of order exactly `order` modulo `modulus`, where `order_primes` are the primes of `order`
std::uint64_t least_of_order(Wide modulus, Wide order, const std::vector<std::uint64_t>& order_primes) {
    for (std::uint64_t g = 2;; ++g) {
        if (power_mod(g, order, modulus) != 1) continue;
        bool full = true;
        for (std::uint64_t q : order_primes) {
            if (power_mod(g, order / q, modulus) == 1) {
                full = false;
                break;
            }
        }
        if (full) return g;
    }
}

struct Naive {
    std::uint64_t g, h;
};
Naive naive_roots(Wide p, const std::vector<std::uint64_t>& support) {
    const std::uint64_t g = least_of_order(p, p - 1, support);
    std::vector<std::uint64_t> primes = support;
    primes.push_back(static_cast<std::uint64_t>(p));
    const std::uint64_t h = least_of_order(p * p, p * (p - 1), primes);
    return {g, h};
}

void check_verifier_on(const hp::Verifier& verifier, Wide p, const std::vector<std::uint64_t>& support, bool& ok,
                       const Naive* expected) {
    const hp::Verification v = verifier.verify(p, support);
    const Naive n = expected ? *expected : naive_roots(p, support);
    if (v.outcome != hp::Outcome::Prime || v.g != n.g || v.h != n.h) {
        ok = false;
        std::printf("  verify mismatch at p = %llu: got g %llu h %llu, expected g %llu h %llu\n",
                    (unsigned long long)p, (unsigned long long)v.g, (unsigned long long)v.h, (unsigned long long)n.g,
                    (unsigned long long)n.h);
    }
}

// ---- The search at alpha = 3/4, floor 10^8 ----
hp::PolicyConfig validation_config(std::size_t omega) {
    hp::PolicyConfig config;
    config.omega = omega;
    config.criterion.alpha = hp::Alpha{3, 4};
    config.criterion.floor = 100000000;
    return config;
}

double best_margin(const hp::HpPolicy& policy, std::span<const std::uint64_t> values, double p) {
    double best = -INFINITY;
    for_each_positional_split<double>(values, policy.config().window, {}, [&](const SplitValues<double>& v) {
        best = std::max(best, policy.screening().margin(v, p));
    });
    return best;
}

void check_search(std::size_t omega, const PrimeSource& source, const TrialDivision& trial) {
    const hp::HpPolicy policy(validation_config(omega), source);
    const hp::Verifier verifier(&trial);
    const Wide floor = policy.floor(), root_bound = policy.root().bound;

    std::map<Wide, hp::Verification> recorded;
    hp::SearchCounters counters;
    hp::SearchEmit emit(policy, verifier, {}, counters, [&](Wide p, const hp::Verification& v) { recorded[p] = v; });
    CoreCounters core;
    run_single(policy, source, emit, core);

    // Recorded verdicts are right: composites composite, primes prime with the naive g and h
    bool verdicts_right = true;
    for (const auto& [p, v] : recorded) {
        const bool prime = is_prime_u64(static_cast<std::uint64_t>(p));
        if (v.outcome == hp::Outcome::Prime) {
            const Naive n = naive_roots(p, distinct_primes(p - 1));
            if (!prime || v.g != n.g || v.h != n.h) verdicts_right = false;
        } else if (prime || v.outcome == hp::Outcome::Unresolved) {
            verdicts_right = false;
        }
    }
    CHECK(verdicts_right);
    CHECK(counters.candidates == recorded.size());
    CHECK(counters.unresolved == 0 && counters.failures == 0);

    // Every prime with omega(p - 1) = omega whose support clearly fails at p is verified:
    // supports by the brute-force DFS of test_policy.cpp, primes by enumerating d
    const auto& table = source.table();
    std::vector<std::uint64_t> support = {2}, completion;
    std::uint64_t required = 0, missing = 0;
    auto recurse = [&](auto& self, std::size_t start) -> void {
        for (std::size_t i = start; i + (omega - support.size()) <= table.size(); ++i) {
            completion = support;
            for (std::size_t j = 0; completion.size() < omega; ++j) completion.push_back(table[i + j]);
            Wide product = 1;
            for (std::uint64_t q : completion) product *= q;
            if (product > root_bound) break;
            const Wide low = product + 1 > floor ? product + 1 : floor;
            if (best_margin(policy, completion, hp::to_double(low)) > 1e-6) break;
            support.push_back(table[i]);
            if (support.size() == omega) {
                const Wide d_low = (low - 1 + product - 1) / product, d_high = (root_bound - 1) / product;
                dfscore::for_each_smooth(support, d_low, d_high, [&](Wide d) {
                    const Wide p = product * d + 1;
                    if (best_margin(policy, support, hp::to_double(p)) >= -1e-6) return;
                    if (!is_prime_u64(static_cast<std::uint64_t>(p))) return;
                    ++required;
                    const auto it = recorded.find(p);
                    if (it == recorded.end() || it->second.outcome != hp::Outcome::Prime) ++missing;
                });
            } else {
                self(self, i + 1);
            }
            support.pop_back();
        }
    };
    recurse(recurse, 1);
    std::printf("  omega %zu: %llu candidates, %llu primes (%llu with h != g, largest h %llu); %llu primes required by "
                "brute force, %llu missing\n",
                omega, (unsigned long long)counters.candidates, (unsigned long long)counters.primes,
                (unsigned long long)counters.h_differs_from_g, (unsigned long long)counters.largest_h,
                (unsigned long long)required, (unsigned long long)missing);
    CHECK(required > 0);
    CHECK(missing == 0);

    // Eight threads give the same counters
    RunStats<hp::SearchCounters> stats;
    SchedulerOptions options;
    options.workers = 8;
    auto scheduler = make_scheduler(policy, source, options, {DfsStack<hp::HpPolicy>::root_task(policy)}, stats,
                                    [&](unsigned, hp::SearchCounters& c) { return hp::SearchEmit(policy, verifier, {}, c); });
    scheduler->run();
    const auto [parallel_core, parallel_counters] = stats.snapshot();
    CHECK(parallel_core.same_search_as(core));
    CHECK(parallel_counters == counters);
}

} // namespace

int main() {
    std::mt19937_64 rng(11);

    // Montgomery against the additions-only reference, for 1, 2 and 3 limbs
    for (Wide n : {Wide(3), Wide(1000003), Wide(0xFFFFFFFFFFFFFFC5ULL), Wide(0x8000000000000001ULL)}) {
        check_montgomery<1>(rng, n);
        check_montgomery<2>(rng, n);
        check_montgomery<3>(rng, n);
    }
    for (int trial = 0; trial < 6; ++trial) {
        const Wide n = ((Wide(rng()) << 64 | rng()) >> (1 + rng() % 60)) | 1;
        check_montgomery<2>(rng, n);
        check_montgomery<3>(rng, n);
    }

    // Smooth numbers against direct factoring
    {
        bool ok = true;
        for (const std::vector<std::uint64_t>& primes :
             {std::vector<std::uint64_t>{2}, {2, 3}, {2, 3, 5, 7}, {2, 7, 13, 101}, {3, 5}}) {
            for (Wide low : {Wide(1), Wide(17), Wide(1000)}) {
                const Wide high = 20000;
                std::uint64_t direct = 0, visited = 0, direct_to_high = 0;
                for (Wide d = 1; d <= high; ++d) {
                    Wide rest = d;
                    for (std::uint64_t q : primes) while (rest % q == 0) rest /= q;
                    if (rest == 1) {
                        ++direct_to_high;
                        if (d >= low) ++direct;
                    }
                }
                dfscore::for_each_smooth(primes, low, high, [&](Wide d) {
                    ++visited;
                    if (d < low || d > high) ok = false;
                });
                if (visited != direct || dfscore::count_smooth(primes, high) != direct_to_high) ok = false;
            }
        }
        CHECK(ok);
    }

    // Trial division against plain division
    {
        const TrialDivision trial(3, 1151);
        bool ok = true;
        for (int t = 0; t < 20000; ++t) {
            Wide x = (Wide(rng()) << 64) | rng();
            if (t % 2) x = x / 1151 * trial.tests()[rng() % trial.tests().size()].prime; // Often divisible
            bool expected = false;
            for (const auto& test : trial.tests()) expected = expected || x % test.prime == 0;
            if (trial.has_factor(x) != expected) ok = false;
        }
        CHECK(ok);
    }

    // Jacobi against Euler's criterion
    {
        bool ok = true;
        for (std::uint64_t p : {3, 5, 7, 11, 101, 1000003}) {
            for (std::uint64_t a = 0; a < 200; ++a) {
                const Wide e = power_mod(a, (p - 1) / 2, p);
                const int euler = e == 0 ? 0 : (e == 1 ? 1 : -1);
                if (hp::jacobi(a, p) != euler) ok = false;
            }
        }
        // The 64-bit-step version agrees with the general one, for 128-bit n
        for (int t = 0; t < 20000; ++t) {
            const Wide n = ((Wide(rng()) << 64) | rng()) >> (rng() % 120) | 1;
            const std::uint64_t a = t % 3 == 0 ? rng() : rng() % 70000;
            if (dfscore::jacobi_small(a, n) != hp::jacobi(a, n)) ok = false;
        }
        CHECK(ok);
    }

    const TrialDivision trial(3, 1151);
    const hp::Verifier verifier(&trial);
    const hp::Verifier no_trial(nullptr);

    // McGown-Sorenson's two primes with g(p) != h(p), and random primes up to 2^62
    {
        bool ok = true;
        for (Wide p : {Wide(40487), Wide(6692367337ULL)}) { // g != h
            const auto support = distinct_primes(p - 1);
            const Naive n = naive_roots(p, support);
            CHECK(n.g != n.h);
            check_verifier_on(verifier, p, support, ok, &n);
        }
        // Fermat primes: p - 1 has no odd prime (an empty power tree)
        for (Wide p : {Wide(5), Wide(17), Wide(257), Wide(65537)}) {
            check_verifier_on(no_trial, p, distinct_primes(p - 1), ok, nullptr);
        }
        int checked = 0;
        while (checked < 300) {
            // p - 1 a product of random small primes, so it is easy to factor
            Wide m = 2;
            const unsigned top_bits = 20 + static_cast<unsigned>(rng() % 42);
            while (m < (Wide(1) << top_bits)) m *= trial.tests()[rng() % 40].prime;
            const Wide p = m + 1;
            if (p >> 62 || !is_prime_u64(static_cast<std::uint64_t>(p))) continue;
            const auto support = distinct_primes(p - 1);
            check_verifier_on(verifier, p, support, ok, nullptr);
            // Every Montgomery width gives the same answer
            const hp::OddPrimeTree tree(std::span<const std::uint64_t>(support).subspan(1));
            const hp::Verification a = no_trial.verify_with<1, 2>(p, tree), b = no_trial.verify_with<2, 3>(p, tree),
                                   c = no_trial.verify_with<2, 4>(p, tree);
            if (a.g != b.g || a.h != b.h || a.g != c.g || a.h != c.h || b.outcome != a.outcome) ok = false;
            ++checked;
        }
        CHECK(ok);
    }

    // Base-2 pseudoprimes pass Fermat and must still be proven composite
    {
        bool ok = true;
        for (std::uint64_t n : std::initializer_list<std::uint64_t>{341, 561, 645, 1105, 1387, 1729, 1905, 2047, 2465, 2701, 2821, 3277, 4033, 4369, 4371,
                                4681, 5461, 6601, 7957, 8321, 8481, 8911, 3215031751ULL, 4294967297ULL}) {
            const hp::Verification v = no_trial.verify(n, distinct_primes(n - 1));
            if (v.outcome != hp::Outcome::CompositeProven && v.outcome != hp::Outcome::CompositeBase2) ok = false;
        }
        CHECK(ok);
    }

    // The search at alpha = 3/4
    const PrimeSource source;
    for (std::size_t omega : {4, 5}) {
        check_search(omega, source, trial);
    }
    return check::report("test_verify");
}
