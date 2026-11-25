/**
 * hash.hpp: the hash used for the search checksum.
 *
 * Every emitted node gets a hash of its prefix (its primes in increasing order),
 * built one prime at a time with mix64. Summing these hashes (mod 2^64) over all
 * emitted nodes gives a checksum of the set of emitted prefixes that does not
 * depend on the order of emission, so runs with any number of threads, splits or
 * checkpoint segments can be compared exactly.
 *
 * Ported from lpr src/bit_tricks.hpp (same constants, same self-checks).
 **/

#pragma once

#include <cstddef>
#include <cstdint>

namespace dfscore {

/*
 * The mixing step of the SplitMix64 generator: G. L. Steele Jr., D. Lea and
 * C. H. Flood, "Fast Splittable Pseudorandom Number Generators", OOPSLA 2014.
 * The shifts and multipliers are David Stafford's variant "Mix13" from "Better
 * Bit Mixing - Improving on MurmurHash3's 64-bit Finalizer" (2011).
 *
 * A bijection on 64-bit values with strong avalanche.
 */
constexpr std::uint64_t mix64(std::uint64_t x) {
    x += 0x9e3779b97f4a7c15ULL; // 2^64 / golden ratio (odd)
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

// Hash of a prefix extended by one more prime (the empty prefix has hash 0)
constexpr std::uint64_t extend_hash(std::uint64_t prefix_hash, std::uint64_t prime) {
    return mix64(prefix_hash ^ prime);
}

// Hash of a whole prefix, equal to extending the empty hash one prime at a time
constexpr std::uint64_t prefix_hash(const std::uint64_t* primes, std::size_t count) {
    std::uint64_t hash = 0;
    for (std::size_t i = 0; i < count; ++i) {
        hash = extend_hash(hash, primes[i]);
    }
    return hash;
}

// Self-checks: mix64(0) is SplitMix64's first output for seed 0; the prefix
// hash of (2, 3, 5) matches lpr's support_hash, so checksums are comparable.
static_assert(mix64(0) == 0xe220a8397b1dcdafULL, "mix64 self-check");
static_assert(mix64(1) == 0x910a2dec89025cc1ULL, "mix64 self-check");
inline constexpr std::uint64_t PREFIX_HASH_TEST_PRIMES[] = {2, 3, 5};
static_assert(prefix_hash(PREFIX_HASH_TEST_PRIMES, 3) == 0xb3b14f8d257d4fadULL, "prefix_hash self-check");

} // namespace dfscore
