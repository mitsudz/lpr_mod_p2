/**
 * verify.hpp: deciding a candidate p = Q d + 1 whose p - 1 has a known support
 * (so its factorisation is known), and computing g(p) and h(p) when p is prime.
 *
 * The reusable parts are in the core (arithmetic_kernel/): trial division,
 * Montgomery arithmetic, and the least-primitive-root search with its power
 * tree and primality proof (primitive_root.hpp). What is specific to h(p) is
 * the acceptance test: a primitive root g mod p is one mod p^2 iff
 * g^(p-1) != 1 (mod p^2), so h(p) is the least primitive root mod p passing it.
 *
 * Steps:
 *  1. trial division by small primes: a divisor proves p composite;
 *  2. Euler base 2: 2^((p-1)/2) != (2/p) proves p composite;
 *  3. the root search (primitive_root.hpp): proves p prime and gives g(p) and
 *     h(p), or proves p composite;
 *  4. no root below the limit: a Miller-Rabin witness proves p composite;
 *     otherwise the candidate is unresolved (never expected).
 * Every composite verdict is proven, so a prime is never skipped.
 *
 * Widths: Montgomery<1> mod p and <2> mod p^2 for p < 2^63; <2> and <3> for
 * p < 2^95; <2> and <4> beyond.
 **/

#pragma once

#include "core/arithmetic_kernel/montgomery.hpp"
#include "core/arithmetic_kernel/primitive_root.hpp"
#include "core/arithmetic_kernel/trial_division.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>

namespace hp {

__extension__ typedef unsigned __int128 Wide;

using dfscore::jacobi;
using dfscore::OddPrimeTree;

enum class Outcome : std::uint8_t { CompositeTrialDivision, CompositeBase2, CompositeProven, Prime, Unresolved };

struct Verification {
    Outcome outcome = Outcome::Unresolved;
    std::uint64_t g = 0; // Least primitive root mod p (when prime)
    std::uint64_t h = 0; // Least primitive root mod p^2 (when prime; 0 if beyond the limit)
};

// p^2 as N limbs (throws if it does not fit)
template <std::size_t N>
std::array<std::uint64_t, N> square_limbs(Wide p) {
    // p^2 = a0^2 + 2 a0 a1 B + a1^2 B^2 (B = 2^64), column by column with carries
    const std::uint64_t a0 = static_cast<std::uint64_t>(p), a1 = static_cast<std::uint64_t>(p >> 64);
    const Wide p00 = Wide(a0) * a0, p01 = Wide(a0) * a1, p11 = Wide(a1) * a1;
    std::array<std::uint64_t, 4> r{};
    r[0] = static_cast<std::uint64_t>(p00);
    Wide acc = (p00 >> 64) + static_cast<std::uint64_t>(p01);
    acc += static_cast<std::uint64_t>(p01);
    r[1] = static_cast<std::uint64_t>(acc);
    acc = (acc >> 64) + (p01 >> 64) + (p01 >> 64) + static_cast<std::uint64_t>(p11);
    r[2] = static_cast<std::uint64_t>(acc);
    acc = (acc >> 64) + (p11 >> 64);
    r[3] = static_cast<std::uint64_t>(acc);
    std::array<std::uint64_t, N> out{};
    for (std::size_t i = 0; i < 4; ++i) {
        if (i < N) out[i] = r[i];
        else if (r[i] != 0) throw std::overflow_error("verify: p^2 does not fit");
    }
    return out;
}

class Verifier {
public:
    // trial may be null (no trial division); roots are sought up to root_limit
    explicit Verifier(const dfscore::TrialDivision* trial, std::uint64_t root_limit = 1 << 16)
        : trial_(trial), roots_(root_limit) {}

    std::uint64_t root_limit() const { return roots_.limit(); }

    /*
     * tree: the odd primes of p - 1 (all of them); p odd, p > 3. cofactor:
     * (p - 1) / (product of the tree's primes) if known (2 d for p = Q d + 1),
     * else 0 (then it is computed).
     */
    Verification verify(Wide p, const OddPrimeTree& tree, Wide cofactor = 0) const {
        if (trial_ && p > trial_->max_prime() && trial_->has_factor(p)) return {Outcome::CompositeTrialDivision};
        if (cofactor == 0) cofactor = (p - 1) / tree.product();
        if (p >> 63 == 0) return verify_with<1, 2>(p, tree, cofactor);
        if (p >> 95 == 0) return verify_with<2, 3>(p, tree, cofactor);
        return verify_with<2, 4>(p, tree, cofactor);
    }

    // The same from the support (increasing primes starting with 2); builds the tree each time
    Verification verify(Wide p, std::span<const std::uint64_t> support) const {
        if (support.empty() || support[0] != 2) throw std::invalid_argument("verify: support must start with 2");
        return verify(p, OddPrimeTree(support.subspan(1)));
    }

    // With a chosen width mod p and mod p^2 (verify() picks the smallest; exposed for tests). No trial division.
    template <std::size_t NP, std::size_t NP2>
    Verification verify_with(Wide p, const OddPrimeTree& tree, Wide cofactor = 0) const {
        if (cofactor == 0) cofactor = (p - 1) / tree.product();
        using ModP = dfscore::Montgomery<NP>;
        const ModP mod_p(ModP::limbs_of(p));
        const int symbol = dfscore::PrimitiveRootSearch::euler_base_2(mod_p, p);
        if (symbol == 0) return {Outcome::CompositeBase2};

        std::optional<dfscore::Montgomery<NP2>> mod_p2;
        auto primitive_mod_p2 = [&](std::uint64_t g) {
            if (!mod_p2) mod_p2.emplace(square_limbs<NP2>(p));
            return mod_p2->power(mod_p2->from_small(g), p - 1) != mod_p2->one();
        };
        const dfscore::RootResult r = roots_.find_with_cofactor(mod_p, p, cofactor, symbol, tree, primitive_mod_p2);
        switch (r.outcome) {
        case dfscore::RootOutcome::Accepted: return {Outcome::Prime, r.least, r.accepted};
        case dfscore::RootOutcome::Composite: return {Outcome::CompositeProven};
        case dfscore::RootOutcome::NotFound: break;
        }
        if (r.least != 0) return {Outcome::Unresolved, r.least, 0}; // Prime, h beyond the limit
        if (dfscore::PrimitiveRootSearch::has_witness(mod_p, p)) return {Outcome::CompositeProven};
        return {Outcome::Unresolved};
    }

private:
    const dfscore::TrialDivision* trial_;
    dfscore::PrimitiveRootSearch roots_;
};

} // namespace hp
