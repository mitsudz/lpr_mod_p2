/**
 * primes.hpp: primes for the DFS, without a fixed prime list.
 *
 *  - PrimeSource: a shared, read-only table of all primes up to `table_limit`
 *    (binary search for small values), a deterministic 64-bit Miller-Rabin test
 *    for larger ones, and the base primes used by segmented sieving.
 *  - PrimeCursor: walks the primes in increasing order from any starting value.
 *    It reads the table while it can, then sieves windows of odd numbers above
 *    it (segmented sieve of Eratosthenes), so a DFS level spanning 10^9 values
 *    is streamed rather than stored. Each DFS frame owns one cursor.
 *
 * Values must stay below 2^63. Windows reaching above `sieve_limit` (the square
 * of the largest base prime) fall back to Miller-Rabin per candidate: always
 * correct, only slower.
 **/

#pragma once

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace dfscore {

namespace primes_detail {

__extension__ typedef unsigned __int128 uint128;

inline std::uint64_t multiply_mod(std::uint64_t a, std::uint64_t b, std::uint64_t modulus) {
    return static_cast<std::uint64_t>(static_cast<uint128>(a) * b % modulus);
}

inline std::uint64_t power_mod(std::uint64_t base, std::uint64_t exponent, std::uint64_t modulus) {
    std::uint64_t result = 1 % modulus;
    base %= modulus;
    while (exponent > 0) {
        if (exponent & 1) {
            result = multiply_mod(result, base, modulus);
        }
        base = multiply_mod(base, base, modulus);
        exponent >>= 1;
    }
    return result;
}

// Integer square root: the largest r with r * r <= n
inline std::uint64_t integer_sqrt(std::uint64_t n) {
    std::uint64_t root = 0;
    std::uint64_t bit = std::uint64_t{1} << 31;
    while (bit > 0) {
        const std::uint64_t candidate = root | bit;
        if (static_cast<uint128>(candidate) * candidate <= n) {
            root = candidate;
        }
        bit >>= 1;
    }
    return root;
}

} // namespace primes_detail

/*
 * Deterministic Miller-Rabin for every 64-bit n: the first twelve primes as
 * bases suffice for n < 3.3 * 10^24 (Sorenson and Webster, 2017).
 */
inline bool is_prime_u64(std::uint64_t n) {
    using primes_detail::multiply_mod;
    using primes_detail::power_mod;
    constexpr std::uint64_t BASES[] = {2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37};
    if (n < 2) {
        return false;
    }
    for (std::uint64_t p : BASES) {
        if (n % p == 0) {
            return n == p;
        }
    }
    std::uint64_t odd_part = n - 1;
    unsigned twos = 0;
    while ((odd_part & 1) == 0) {
        odd_part >>= 1;
        ++twos;
    }
    for (std::uint64_t base : BASES) {
        std::uint64_t x = power_mod(base, odd_part, n);
        if (x == 1 || x == n - 1) {
            continue;
        }
        bool witness = true;
        for (unsigned i = 1; i < twos; ++i) {
            x = multiply_mod(x, x, n);
            if (x == n - 1) {
                witness = false;
                break;
            }
        }
        if (witness) {
            return false;
        }
    }
    return true;
}

// All primes up to `limit` (sieve of Eratosthenes)
inline std::vector<std::uint32_t> primes_up_to(std::uint32_t limit) {
    std::vector<std::uint32_t> out;
    if (limit < 2) {
        return out;
    }
    std::vector<bool> composite(static_cast<std::size_t>(limit) + 1, false);
    for (std::uint64_t i = 2; i <= limit; ++i) {
        if (composite[i]) {
            continue;
        }
        out.push_back(static_cast<std::uint32_t>(i));
        for (std::uint64_t j = i * i; j <= limit; j += i) {
            composite[j] = true;
        }
    }
    return out;
}

/*
 * Shared prime data. Construct once and share (read-only, so thread-safe).
 * table_limit: every prime up to it is tabled (default 2^24: about 10^6 primes).
 * The table also provides the base primes for segmented sieving, so windows are
 * sieved exactly up to sieve_limit() = (largest tabled prime)^2.
 */
class PrimeSource {
public:
    explicit PrimeSource(std::uint32_t table_limit = std::uint32_t{1} << 24)
        : table_(primes_up_to(table_limit)), table_limit_(table_limit) {
        assert(table_limit >= 1024 && "the table must at least cover the small primes");
        const std::uint64_t largest = table_.back();
        sieve_limit_ = largest * largest;
    }

    const std::vector<std::uint32_t>& table() const { return table_; }
    std::uint64_t table_limit() const { return table_limit_; }
    std::uint64_t sieve_limit() const { return sieve_limit_; }

    bool is_prime(std::uint64_t n) const {
        if (n <= table_limit_) {
            return std::binary_search(table_.begin(), table_.end(), static_cast<std::uint32_t>(n));
        }
        return is_prime_u64(n);
    }

    // The least prime >= x
    std::uint64_t next_prime_at_least(std::uint64_t x) const {
        if (x <= table_.back()) {
            return *std::lower_bound(table_.begin(), table_.end(), static_cast<std::uint32_t>(x < 2 ? 2 : x));
        }
        std::uint64_t candidate = x | 1; // x > 2 here, so the answer is odd
        while (!is_prime_u64(candidate)) {
            candidate += 2;
        }
        return candidate;
    }

    // The `count` primes after `x` (all > x), appended to `out`
    void primes_after(std::uint64_t x, std::size_t count, std::vector<std::uint64_t>& out) const {
        std::uint64_t next = x;
        for (std::size_t i = 0; i < count; ++i) {
            next = next_prime_at_least(next + 1);
            out.push_back(next);
        }
    }

private:
    std::vector<std::uint32_t> table_;
    std::uint64_t table_limit_;
    std::uint64_t sieve_limit_;
};

/*
 * Walks the primes in increasing order: seek(x) moves to the least prime >= x,
 * current() is that prime, advance() moves to the next one.
 *
 * Below the end of the table it indexes the table. Above it, it sieves windows
 * of odd numbers. The first window after a seek is small (most DFS levels stop
 * after a few siblings) and windows double up to MAX_WINDOW_ODDS, so a long run
 * of siblings costs one sieve per 2 * MAX_WINDOW_ODDS values.
 */
class PrimeCursor {
public:
    static constexpr std::size_t MIN_WINDOW_ODDS = 256;
    static constexpr std::size_t MAX_WINDOW_ODDS = std::size_t{1} << 16;

    PrimeCursor() = default;
    explicit PrimeCursor(const PrimeSource& source) : source_(&source) {}

    void attach(const PrimeSource& source) { source_ = &source; }

    void seek(std::uint64_t x) {
        assert(source_ != nullptr);
        const auto& table = source_->table();
        if (x <= table.back()) {
            in_table_ = true;
            table_index_ = static_cast<std::size_t>(
                std::lower_bound(table.begin(), table.end(), static_cast<std::uint32_t>(x < 2 ? 2 : x)) - table.begin());
            current_ = table[table_index_];
            return;
        }
        in_table_ = false;
        window_odds_ = MIN_WINDOW_ODDS;
        start_window(x | 1); // x > 2: the first candidate is odd
    }

    std::uint64_t current() const { return current_; }

    void advance() {
        if (in_table_) {
            const auto& table = source_->table();
            if (++table_index_ < table.size()) {
                current_ = table[table_index_];
                return;
            }
            in_table_ = false;
            window_odds_ = MIN_WINDOW_ODDS;
            start_window(static_cast<std::uint64_t>(table.back()) + 2);
            return;
        }
        ++position_;
        scan();
    }

private:
    const PrimeSource* source_ = nullptr;
    std::uint64_t current_ = 0;
    bool in_table_ = true;
    std::size_t table_index_ = 0;

    // Window: odd numbers window_low_ + 2i for i in [0, window_odds_); composite_[i] marks them
    std::uint64_t window_low_ = 0;
    std::size_t window_odds_ = MIN_WINDOW_ODDS;
    std::size_t position_ = 0;
    std::vector<std::uint8_t> composite_;

    // Sieve the window starting at odd `low`, then move to its first prime
    void start_window(std::uint64_t low) {
        assert(low & 1);
        window_low_ = low;
        position_ = 0;
        sieve_window();
        scan();
    }

    // From position_, find the next prime in this or later windows
    void scan() {
        while (true) {
            while (position_ < window_odds_ && composite_[position_]) {
                ++position_;
            }
            if (position_ < window_odds_) {
                current_ = window_low_ + 2 * position_;
                return;
            }
            window_low_ += 2 * window_odds_;
            window_odds_ = std::min(window_odds_ * 2, MAX_WINDOW_ODDS);
            position_ = 0;
            sieve_window();
        }
    }

    void sieve_window() {
        composite_.assign(window_odds_, 0);
        const std::uint64_t high = window_low_ + 2 * (window_odds_ - 1); // Largest value in the window
        if (high > source_->sieve_limit()) { // Beyond what the base primes can sieve: test each candidate
            for (std::size_t i = 0; i < window_odds_; ++i) {
                composite_[i] = !is_prime_u64(window_low_ + 2 * i);
            }
            return;
        }
        const auto& table = source_->table();
        for (std::size_t k = 1; k < table.size(); ++k) { // Odd base primes
            const std::uint64_t p = table[k];
            if (p * p > high) {
                break;
            }
            // First odd multiple of p that is >= max(p^2, window_low_)
            std::uint64_t start = std::max(p * p, (window_low_ + p - 1) / p * p);
            if ((start & 1) == 0) {
                start += p;
            }
            for (std::uint64_t value = start; value <= high; value += 2 * p) {
                composite_[(value - window_low_) / 2] = 1;
            }
        }
        // Windows always start above the table, so no base prime lies inside one
        // (which would otherwise be left unmarked, correctly, by start >= p^2)
        assert(window_low_ > table.back());
    }
};

} // namespace dfscore
