# The criterion for h(p) < p^α

Working notes. The derivations below are sketches that must be written out carefully (and ideally checked by someone else) before any run is trusted.

## 1. Setting

Fix α ∈ (1/2, 1) and a prime p, and let H = ⌊p^α⌋ (so H > p^{1/2}). Let A = {1, …, H} ⊂ (Z/pZ)^×. Then:

- K = A(p₀) √p log p bounds |Σ_{n≤H} χ(n)| for every non-principal χ mod p, uniformly in its order, for p ≥ p₀ (Chen, Lemma 2.1). A(p₀) = 1/(2π) + 0.8204/√p₀ + 1.0285/(√p₀ log p₀).
- N₂(H) ≤ c₂ H p^{−1/4}. **Decision (25/11/26): use c₂ = 5π**, the constant as quoted by McGown–Sorenson, since it is the larger (safer) value. Chen's Theorem 1.3 states c₂ = √5 π. **TODO:** recheck Chen's proof of Theorem 1.3 (in particular the step Σ I_λ² ≤ p(J₁ + ⋯ + J_H)²) before ever switching to √5π. The effect is small (thresholds move by ≤ 0.02 decades at p ≈ 10¹⁶–10²¹), because the term is multiplied by p^{−1/4}.
- h(p) ≤ H < p^α whenever N₁(H) > N₂(H).

## 2. Bagger–Punch Theorem 1 in Chen's setting

From the last line of the proof of BP Theorem 1 (see `papers.md` §3), N₁(H) ≥ (δρ(k) − ε) H − N·K with

```
D := δρ(k) − ε,      N := ρ(k) W(k) (s₁ + 2δ − 1) + s₂ − δρ(k) − ε.
```

So a sufficient condition for h(p) < p^α is

```
(BP-h)      (D − c₂ p^{−1/4}) · H  >  N · A(p₀) √p log p,       with D − c₂ p^{−1/4} > 0.
```

**Comparison with Chen (2.5).** Chen's kernel is e = k, his s is s₁, and he has s₂ = 0, ε = 0. His right-hand side is ρW(s₁ − 1 + 2δ)·K, while BP's is ρW(s₁ + 2δ − 1)·K − δρ·K. So with s₂ = 0, BP is Chen with the right-hand side lowered by δρ(k)·K: a small but free improvement. Large primes (s₂ > 0) are the new ingredient.

**Equivalent threshold form.** Dividing by √p log p, (BP-h) says

```
T(S, p) := N / (D − c₂ p^{−1/4})  <  R(p) := H / (A(p₀) √p log p)  ≈  p^{α − 1/2} / (A log p).
```

R(p) is the analytic ratio and T the arithmetic factor, as in the framework note `../least-primitive-roots-computation/tex/algorithm_summary.md`. Unlike Grosswald/Corollary 4, T depends weakly on p through c₂ p^{−1/4}; that term is a decreasing function of p, so bounding it at the smallest p of a node (p ≥ Q + 1, or the search floor) is sound.

Note how weak R is: α − 1/2 = 0.161 at α = 0.661, so R(10²⁰) ≈ 10^{3.2}/(0.16·46) ≈ 230. Every factor of 2 in T costs about 10^{1.9} in p. (For Grosswald, R = (p/4218)^{1/16}, an even weaker exponent, but there p ≈ 10⁵⁰.)

## 3. Monotonicity

**In p (one support).** For fixed S, D − c₂p^{−1/4} increases with p, and p^{α−1/2}/log p increases for log p > 1/(α − 1/2) (p > ~500 at α = 0.661). So if (BP-h) holds at p it holds at every larger p, and each support S has a threshold p*(S): failures can only occur for p ∈ [max(floor, Q + 1), p*(S)]. This plays the role of Corollary 4's β(S). (Being careful with H = ⌊p^α⌋: use p^α − 1 ≤ H, which is still increasing.)

**Under domination (fixed positional split, s₁ ≥ 1).** Write c′ = c₂p^{−1/4} ≥ 0 and D′ = δρ − ε − c′. Partial derivatives of T = N/D′, up to the positive factor 1/D′²:

- ∂T/∂ρ ∝ −(W(s₁ + 2δ − 1) − δ)(ε + c′) − δ(s₂ − ε) ≤ −δ(ε + c′) + δε − δs₂ ≤ 0 (uses W(s₁ + 2δ − 1) − δ ≥ s₁ + δ − 1 ≥ δ).
- ∂T/∂δ ∝ ρ[−2ε(W − 1) − c′(2W − 1) − ρW(s₁ − 1) − s₂] ≤ 0.
- ∂T/∂ε ∝ N − D′ = ρW(s₁ + 2δ − 1) − 2δρ + s₂ + c′ ≥ ρ(s₁ − 1) + s₂ + c′ ≥ 0.
- ∂T/∂c′ > 0, and c′ decreases with p.

Making any prime of S larger raises ρ (kernel prime), raises δ (sieving prime) or lowers ε (large prime), so T decreases: **T is monotone under plain domination for each positional split**, exactly as in the framework note, and the c₂p^{−1/4} term does not break it. Also D′ increases, so the side condition D′ > 0 is preserved under domination.

**Best split.** T*(S) = min over admissible splits of T is also monotone: if S′ dominates S, apply S′'s optimal split positionally to S. So a DFS node may choose its split **dynamically** (per node, from its minimal completion) and still prune soundly. This is the "reasonable dynamic way" of choosing kernel / δ / ε asked for in CLAUDE.md: the split is just an argmin, recomputed per node, never an assumption.

Admissible positional splits: kernel = the smallest ω(k) primes, sieving primes next, large primes the largest s₂; need s₁ ≥ 1 for the monotonicity argument above, and D′ > 0. Theorem 1 itself allows any partition; restricting to positional splits only loses optimality, not soundness. (Open: is the positional split always optimal for this T? Probably for kernel vs. sieving, but the boundary between sieving and large primes deserves a check.)

**Sibling skip.** As in the Grosswald code, the bound at a node comes from its minimal completion. Moving to a later sibling only raises the minimal completion, so a prune by this test discards all later siblings too.

## 4. Exactness

Corollary 4 could be cleared of denominators and checked in integers. (BP-h) contains p^α, √p, log p and π, so it cannot. Options to evaluate it rigorously:

1. **Interval arithmetic (MPFR/arb with directed rounding):** compute a lower bound for the left side and an upper bound for the right side. Every prune must be certified this way; floating point may only decide *not* to prune.
2. **Rational majorants:** replace π, log p, A(p₀) by rational upper/lower bounds and p^α by an integer comparison (H^{1000} vs p^{661} for α = 0.661). Cheaper per evaluation, but log p still needs a bound.
3. **Precompute per-node p\*:** solve for p*(S) once per node by bisection with certified evaluation, store it in the stack frame (as `cor4_bound` is stored now), and inherit it down the tree.

The DFS needs, per node, "largest p not covered" (the analogue of β). With option 3, p* is a bound on p (not on Qd), and leaves get d_max = ⌊(p* − 1)/Q⌋.

## 5. The verification step

For each surviving candidate p = Qd + 1 (with rad(d) | Q and p in the uncovered interval):

1. Compositeness filters: trial division, base-2 Fermat (reuse from `lpr`).
2. g(p): the least primitive root mod p, certified with the known factorisation of p − 1 (Jacobi filter + power tree, reuse from `lpr`). This is conditional on primality, as in `lpr`: a pseudoprime can only produce a spurious failure, never a missed prime.
3. h(p): test g^{p−1} mod p². If it is not 1, h(p) = g(p). Otherwise continue with the next primitive root mod p. By McGown–Sorenson this almost never happens (two cases below 10¹⁶).
4. Check h(p) < p^α exactly: h^{1000} < p^{661} for α = 0.661 (integers).

Sizes: in the hard range p < 10²² < 2^{74}, so p fits in 2 limbs and p² < 2^{148} in 3 limbs; the existing 3-limb Montgomery code (requires modulus < 2^{190}) covers both mod p and mod p².

## 6. Floor of the search

Below 10¹⁶ we rely on McGown–Sorenson's full computation of h(p) (Theorem 2 plus the record table: every record g(p) is below p^{0.661}; the two primes with g(p) ≠ h(p), 40487 and 6692367337, need h(p) checked separately, which is trivial). For test runs at α ≥ 0.75 a floor of 10¹⁶ leaves **nothing** to compute (see `landscape.md`), so tests need a lower, configurable floor (e.g. 10⁸, small enough to verify h(p) directly below it).
