// test_primes.cpp: Miller-Rabin, PrimeSource and PrimeCursor against plain sieving.
#include "check.hpp"
#include "core/arithmetic_kernel/primes.hpp"

#include <algorithm>
#include <cstdint>
#include <random>
#include <vector>

using namespace dfscore;

namespace {

// The primes the cursor visits from `start` while below `end`
std::vector<std::uint64_t> walk(const PrimeSource& source, std::uint64_t start, std::uint64_t end) {
    std::vector<std::uint64_t> out;
    PrimeCursor cursor(source);
    cursor.seek(start);
    while (cursor.current() < end) {
        out.push_back(cursor.current());
        cursor.advance();
    }
    return out;
}

std::uint64_t next_prime_by_miller_rabin(std::uint64_t x) {
    while (!is_prime_u64(x)) ++x;
    return x;
}

} // namespace

int main() {
    const std::uint32_t LIMIT = 10'000'000;
    const std::vector<std::uint32_t> reference = primes_up_to(LIMIT);
    std::vector<bool> is_prime_reference(LIMIT + 1, false);
    for (std::uint32_t p : reference) is_prime_reference[p] = true;

    // Miller-Rabin against the sieve, and on known hard cases
    {
        bool all = true;
        for (std::uint64_t n = 0; n <= 2'000'000; ++n) {
            if (is_prime_u64(n) != is_prime_reference[n]) all = false;
        }
        CHECK(all);
        CHECK(!is_prime_u64(3215031751ULL));               // Strong pseudoprime to bases 2, 3, 5, 7
        CHECK(!is_prime_u64(3825123056546413051ULL));      // Strong pseudoprime to bases 2..23
        CHECK(is_prime_u64((std::uint64_t{1} << 61) - 1)); // Mersenne prime
        CHECK(is_prime_u64(18446744073709551557ULL));      // Largest 64-bit prime
        CHECK(!is_prime_u64(18446744073709551557ULL - 2));
    }

    // A small table (so windows are used early), then the default table
    for (std::uint32_t table_limit : {std::uint32_t{4096}, std::uint32_t{1} << 24}) {
        const PrimeSource source(table_limit);

        // Whole walk from 0 up to the limit equals the sieve
        const auto walked = walk(source, 0, LIMIT + 1);
        CHECK(walked.size() == reference.size());
        CHECK(std::equal(walked.begin(), walked.end(), reference.begin()));

        // Seeks at random points (including around the end of the table)
        std::mt19937_64 rng(table_limit);
        bool seeks_ok = true, next_ok = true, is_prime_ok = true;
        for (int trial = 0; trial < 2000; ++trial) {
            // The first 50 points straddle the end of the table when it lies inside the reference range
            const bool near_table_end = trial < 50 && table_limit + 2025 < LIMIT;
            const std::uint64_t x = near_table_end ? table_limit - 25 + trial : rng() % (LIMIT - 2000);
            const auto it = std::lower_bound(reference.begin(), reference.end(), static_cast<std::uint32_t>(x));
            const auto part = walk(source, x, x + 2000);
            std::vector<std::uint64_t> expected;
            for (auto j = it; j != reference.end() && *j < x + 2000; ++j) expected.push_back(*j);
            if (part != expected) seeks_ok = false;
            if (it != reference.end() && source.next_prime_at_least(x) != *it) next_ok = false;
            if (source.is_prime(x) != is_prime_reference[x]) is_prime_ok = false;
        }
        CHECK(seeks_ok);
        CHECK(next_ok);
        CHECK(is_prime_ok);

        // Large values (beyond the sieve limit of the small table: Miller-Rabin windows)
        bool large_ok = true;
        for (int trial = 0; trial < 200; ++trial) {
            const std::uint64_t x = 1'000'000'000'000ULL + rng() % 1'000'000'000'000ULL;
            PrimeCursor cursor(source);
            cursor.seek(x);
            std::uint64_t expected = next_prime_by_miller_rabin(x);
            for (int step = 0; step < 50; ++step) {
                if (cursor.current() != expected) large_ok = false;
                cursor.advance();
                expected = next_prime_by_miller_rabin(expected + 1);
            }
        }
        CHECK(large_ok);

        std::vector<std::uint64_t> after;
        source.primes_after(10, 4, after);
        CHECK((after == std::vector<std::uint64_t>{11, 13, 17, 19}));
    }
    return check::report("test_primes");
}
