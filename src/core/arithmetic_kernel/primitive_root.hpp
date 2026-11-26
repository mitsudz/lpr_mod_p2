/**
 * primitive_root.hpp: least primitive roots modulo n with a known factorisation
 * of n - 1, proving n prime along the way.
 *
 * Setting: n odd, and the distinct primes of n - 1 are 2 and the odd primes
 * q_1 < ... < q_k (all of them: the search relies on it). Nothing is assumed
 * about n being prime; every "composite" answer is proven, and a root is only
 * returned together with a primality proof.
 *
 * Primality (Lucas, with possibly different bases per prime): if for every
 * prime q | n - 1 some a_q has a_q^(n-1) = 1 and a_q^((n-1)/q) != 1 (mod n),
 * then q^v_q(n-1) divides the order of a_q, so n - 1 divides the exponent of
 * (Z/n)^*, which forces n prime. Here:
 *  - q = 2 is settled by base 2 when 2^((n-1)/2) = -1 (euler_base_2), and
 *    otherwise by the root g found, via g^((n-1)/2) = -1;
 *  - the odd q are settled by g itself: the power tree checks g^((n-1)/q) != 1,
 *    and g^(n-1) = (g^((n-1)/q_1))^(q_1) = 1 is checked from the first leaf.
 *
 * The search for g = 2, 3, ... (perfect powers skipped: if a^m is a primitive
 * root, so is a):
 *  - Jacobi (g/n) = 0 proves n composite (1 < g < n); (g/n) = 1 rules g out
 *    (a prime n has g^((n-1)/2) = (g/n));
 *  - the lazy power tree (lpr's design): with Q' = q_1...q_k and E = (n-1)/Q',
 *    the root holds r = g^E, a node over a set T of the q holds
 *    r^(Q'/prod T), and a child is its parent raised to the product of its
 *    sibling's primes, so the leaf of q holds g^((n-1)/q). Leaves are reached
 *    left to right (smallest q first) and the walk stops at the first leaf
 *    equal to 1. A full walk costs about |E| + log2(k) |Q'| squarings instead
 *    of k |n|;
 *  - accept(g) (e.g. a condition modulo n^2) decides whether the search stops
 *    at this primitive root or continues to the next.
 *
 * Arithmetic: Montgomery<N> (montgomery.hpp), chosen by the caller.
 **/

#pragma once

#include "montgomery.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace dfscore {

using root_uint128 = montgomery_detail::uint128;

// Jacobi symbol (a/n) for odd n > 0
inline int jacobi(root_uint128 a, root_uint128 n) {
    a %= n;
    int t = 1;
    while (a != 0) {
        while ((a & 1) == 0) {
            a >>= 1;
            const unsigned r = static_cast<unsigned>(n & 7);
            if (r == 3 || r == 5) t = -t;
        }
        std::swap(a, n);
        if ((a & 3) == 3 && (n & 3) == 3) t = -t;
        a %= n;
    }
    return n == 1 ? t : 0;
}

// n mod m for a 64-bit m, with 64-bit operations only (no 128-bit division)
inline std::uint64_t mod_small(root_uint128 n, std::uint64_t m) {
    if (m < (std::uint64_t{1} << 32)) {
        const std::uint64_t base = (UINT64_MAX % m + 1) % m; // 2^64 mod m
        const std::uint64_t high = static_cast<std::uint64_t>(n >> 64) % m, low = static_cast<std::uint64_t>(n) % m;
        return (high * base % m + low) % m; // high * base < 2^64
    }
    return static_cast<std::uint64_t>(n % m);
}

// Jacobi (a/n) for odd n > 0 and a 64-bit a: one reduction of n mod a, then 64-bit steps
inline int jacobi_small(std::uint64_t a, root_uint128 n) {
    if (a == 0) return n == 1 ? 1 : 0;
    int t = 1;
    const unsigned n_mod_8 = static_cast<unsigned>(n & 7);
    while ((a & 1) == 0) { // (2/n)
        a >>= 1;
        if (n_mod_8 == 3 || n_mod_8 == 5) t = -t;
    }
    if (a == 1) return t;
    // Reciprocity: (a/n) = (n/a) (-1)^((a-1)/2 (n-1)/2), for odd a, n
    if ((a & 3) == 3 && (n & 3) == 3) t = -t;
    std::uint64_t x = mod_small(n, a), y = a; // Now (x/y), both 64-bit, y odd
    while (x != 0) {
        while ((x & 1) == 0) {
            x >>= 1;
            const std::uint64_t r = y & 7;
            if (r == 3 || r == 5) t = -t;
        }
        std::swap(x, y);
        if ((x & 3) == 3 && (y & 3) == 3) t = -t;
        x %= y;
    }
    return y == 1 ? t : 0;
}

/*
 * A balanced binary product tree over increasing odd primes, built once per
 * factorisation shape and shared by every n with those primes (all
 * candidates of one support). Node 0 is the root.
 */
class OddPrimeTree {
public:
    struct Node {
        root_uint128 product;
        std::uint32_t left = 0, right = 0; // Children (both 0 for a leaf)
        std::uint64_t prime = 0;           // The leaf's prime
    };

    OddPrimeTree() = default;
    explicit OddPrimeTree(std::span<const std::uint64_t> odd_primes) { reset(odd_primes); }

    void reset(std::span<const std::uint64_t> odd_primes) {
        nodes_.clear();
        primes_.assign(odd_primes.begin(), odd_primes.end());
        if (!primes_.empty()) build(0, primes_.size());
    }

    bool empty() const { return primes_.empty(); }
    const std::vector<std::uint64_t>& primes() const { return primes_; }
    const Node& node(std::size_t i) const { return nodes_[i]; }
    root_uint128 product() const { return primes_.empty() ? 1 : nodes_[0].product; }

private:
    std::vector<Node> nodes_;
    std::vector<std::uint64_t> primes_;

    std::uint32_t build(std::size_t low, std::size_t high) {
        const auto index = static_cast<std::uint32_t>(nodes_.size());
        nodes_.emplace_back();
        if (high - low == 1) {
            nodes_[index].product = primes_[low];
            nodes_[index].prime = primes_[low];
            return index;
        }
        const std::size_t mid = low + (high - low) / 2;
        const std::uint32_t l = build(low, mid);
        const std::uint32_t r = build(mid, high);
        nodes_[index].left = l;
        nodes_[index].right = r;
        nodes_[index].product = nodes_[l].product * nodes_[r].product;
        return index;
    }
};

enum class RootOutcome : std::uint8_t {
    Accepted,  // n is prime; `accepted` is the least primitive root with accept(g); `least` is g(n)
    Composite, // Proven composite
    NotFound,  // No accepted root below the limit (n prime iff least != 0)
};

struct RootResult {
    RootOutcome outcome = RootOutcome::NotFound;
    std::uint64_t least = 0;    // The least primitive root (0 if none found)
    std::uint64_t accepted = 0; // The least accepted primitive root (0 if none)
};

class PrimitiveRootSearch {
public:
    explicit PrimitiveRootSearch(std::uint64_t limit = 1 << 16) : limit_(limit), perfect_power_(limit + 1, false) {
        for (std::uint64_t a = 2; a * a <= limit; ++a) {
            for (std::uint64_t v = a * a; v <= limit; v *= a) perfect_power_[v] = true;
        }
    }

    std::uint64_t limit() const { return limit_; }

    /*
     * The Euler base-2 pretest: x = 2^((n-1)/2). Returns (2/n) (+1 or -1) if x
     * equals it, and 0 if not, which proves n composite (a prime has x = (2/n)).
     */
    template <std::size_t N>
    static int euler_base_2(const Montgomery<N>& mod_n, root_uint128 n) {
        const auto x = mod_n.power_of_two((n - 1) >> 1);
        const int symbol = (n & 7) == 1 || (n & 7) == 7 ? 1 : -1;
        if (symbol == 1 ? x == mod_n.one() : x == mod_n.minus_one()) return symbol;
        return 0;
    }

    /*
     * The least primitive root g of n with accept(g), given that euler_base_2
     * returned `base_2_symbol` (+1 or -1) and that tree holds every odd prime of
     * n - 1. accept(g) is called only for primitive roots, after n is proven prime.
     */
    template <std::size_t N, class Accept>
    RootResult find(const Montgomery<N>& mod_n, root_uint128 n, int base_2_symbol, const OddPrimeTree& tree,
                    Accept&& accept) const {
        const root_uint128 odd_product = tree.product();
        if ((n - 1) % odd_product != 0) throw std::invalid_argument("primitive root: tree primes do not divide n - 1");
        return find_with_cofactor(mod_n, n, (n - 1) / odd_product, base_2_symbol, tree, accept);
    }

    /*
     * The same, given the cofactor e = (n - 1) / (product of the tree's primes),
     * when the caller knows it (e.g. n = Q d + 1 with Q = 2 * product gives
     * e = 2 d), saving a 128-bit division per candidate.
     */
    template <std::size_t N, class Accept>
    RootResult find_with_cofactor(const Montgomery<N>& mod_n, root_uint128 n, root_uint128 e, int base_2_symbol,
                                  const OddPrimeTree& tree, Accept&& accept) const {
        const root_uint128 odd_product = tree.product();
        if (e * odd_product != n - 1 || (e & 1) != 0) throw std::invalid_argument("primitive root: wrong cofactor");
        const root_uint128 half_e = e >> 1;
        bool proven = false;
        const bool two_settled = base_2_symbol == -1; // 2^((n-1)/2) = -1 settles q = 2
        RootResult result;
        for (std::uint64_t g = 2; g <= limit_; ++g) {
            if (perfect_power_[g]) continue;
            if (root_uint128(g) >= n) break;
            const int j = jacobi_small(g, n);
            if (j == 0) return {RootOutcome::Composite, 0, 0};
            if (j == 1) continue;
            const auto base = mod_n.from_small(g);
            const auto s = mod_n.power(base, half_e); // g^(E/2)
            const auto r = mod_n.square(s);          // g^E
            typename Montgomery<N>::Limbs first_leaf = r;
            std::uint64_t first_prime = 0;
            if (!tree.empty() && !tree_passes(mod_n, tree, 0, r, first_leaf, first_prime)) continue;
            if (!proven) {
                // g^(n-1) = 1, from the first leaf (or r itself without odd primes)
                const auto full = tree.empty() ? r : mod_n.power(first_leaf, first_prime);
                if (full != mod_n.one()) return {RootOutcome::Composite, 0, 0};
                if (!two_settled || tree.empty()) {
                    // g^((n-1)/2) = s^Q' must be -1 (Euler, as (g/n) = -1)
                    const auto half = tree.empty() ? s : mod_n.power(s, odd_product);
                    if (half != mod_n.minus_one()) return {RootOutcome::Composite, 0, 0};
                }
                proven = true;
                result.least = g;
            }
            if (accept(g)) {
                result.outcome = RootOutcome::Accepted;
                result.accepted = g;
                return result;
            }
        }
        result.outcome = RootOutcome::NotFound;
        return result;
    }

    /*
     * A Miller-Rabin witness among small bases: true proves n composite. (For
     * when no primitive root was found: a prime always has one.)
     */
    template <std::size_t N>
    static bool has_witness(const Montgomery<N>& mod_n, root_uint128 n) {
        int s = 0;
        root_uint128 t = n - 1;
        while ((t & 1) == 0) {
            t >>= 1;
            ++s;
        }
        for (std::uint64_t a : {2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37, 41, 43, 47}) {
            if (root_uint128(a) >= n) break;
            auto x = mod_n.power(mod_n.from_small(a), t);
            if (x == mod_n.one() || x == mod_n.minus_one()) continue;
            bool witness = true;
            for (int i = 1; i < s; ++i) {
                x = mod_n.square(x);
                if (x == mod_n.minus_one()) {
                    witness = false;
                    break;
                }
            }
            if (witness) return true;
        }
        return false;
    }

private:
    std::uint64_t limit_;
    std::vector<bool> perfect_power_;

    // Leaves of the subtree at `index`, whose node value is v, all != 1? Left to right, stopping early.
    template <std::size_t N>
    static bool tree_passes(const Montgomery<N>& mod_n, const OddPrimeTree& tree, std::uint32_t index,
                            const typename Montgomery<N>::Limbs& v, typename Montgomery<N>::Limbs& first_leaf,
                            std::uint64_t& first_prime) {
        const auto& node = tree.node(index);
        if (node.left == 0 && node.right == 0) {
            if (first_prime == 0) {
                first_prime = node.prime;
                first_leaf = v;
            }
            return v != mod_n.one();
        }
        const auto left_value = mod_n.power(v, tree.node(node.right).product);
        if (!tree_passes(mod_n, tree, node.left, left_value, first_leaf, first_prime)) return false;
        const auto right_value = mod_n.power(v, tree.node(node.left).product);
        return tree_passes(mod_n, tree, node.right, right_value, first_leaf, first_prime);
    }
};

} // namespace dfscore
