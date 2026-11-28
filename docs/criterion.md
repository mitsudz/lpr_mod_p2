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

## 7. Which ω need a search (certified, 26/11/26)

At α = 0.661 with floor 10¹⁶, **only ω = 9–16 need a search**. This is checked twice, independently:
- **The C++ policy** (`hp --dry-run`) for ω = 2–8 and 17–25: the certified bound of the minimal support lies below its smallest p, so 0 supports are emitted. Above that, products exceed 2¹²⁶.
- **`scratch/omega_closure.py`**, in exact arithmetic for every ω. Output: `scratch/omega_closure_a661.txt`.
  - **Part 1, ω = 2–71.** It tests the minimal support at L = max(floor, p_ω# + 1) with every positional split (large ≤ 6). D and N are exact fractions, ⌊p^α⌋ is exact (the integer 1000th root of p^661), and π, ln 2, ln p and A(p₀) have safe rational bounds. Only ω = 9–16 are not proved.
  - **Part 2, every ω ≥ 72.** The split with every prime but the last in the kernel (s₁ = 1, s₂ = 0) has N/D = 2^ω − 1. So (BP-h) at P = p_ω# + 1 follows from (1 − ε₁)(1 − P^−α)·T(ω) > A, where T(ω) = P^(α−½) / (2^ω ln P) and ε₁ = c₂P^(−1/4)/D.
    - For ω ≥ Ω (q = the next prime, ln P ≥ 88): T(ω+1)/T(ω) ≥ q^(α−½)(1 − 1/P)^(α−½) / (2(1 + ln q / 88)) ≥ 1. This is because f(q) = (α − ½) ln q − ln 2 − ln(1 + ln q / 88) is increasing in q and f(q_(Ω+1)) > 0 (60-digit decimals).
    - ε₁ and P^−α decrease with ω.
    - So one exact check at Ω proves every ω ≥ Ω.
    - **α = 0.661:** Ω = 72, f(367) = 0.193.
    - **α = 0.660** (`scratch/omega_closure_a660.txt`): Ω = 74, f(379) = 0.192. There, **ω = 9–17 need a search**, one more than at 0.661.

By domination and monotonicity in p (§3), the minimal support at L covers every support of that size. This needs no upper bound on p, and so none from McGown–Sorenson's p < 10²³³.

## 8. Chen's Theorem 1.3 (the N₂ bound): a gap (26/11/26)

Everything here relies on Theorem 1.3, N₂(H) ≤ √5 π H p^(−1/4), as do McGown–Sorenson's α = 0.661 and Chen's own α = 0.74. N₂(H) counts the n ≤ H that are p-th powers mod p², i.e. n^(p−1) ≡ 1 (mod p²). Reading the proof (pp. 391–393):

1. **The constant.** The proof ends with (Σ I_λ²)^(1/4) ≤ (25π⁴H⁴/p)^(1/4) = √5 π H p^(−1/4). So Chen's constant is √5π. McGown–Sorenson's 5π is a misquote, but larger and so harmless. We keep 5π.
2. **The first steps are fine but lossy.** Since Σ_j e_p(kλj) = p·[λ ≡ 0], the expression before (2.2) is exactly p^(−1/2)(p I₀)^(1/2). Chen bounds it by a second Cauchy–Schwarz, giving N₂ ≤ (Σ_λ I_λ²)^(1/4).
3. **The key step is not justified, and as written it uses a false bound.**
   - It claims Σ_λ I_λ² ≤ p(J₁ + ⋯ + J_H)². J_d counts solutions of x ≡ s₀y (mod p) with 1 ≤ x, y ≤ H and gcd(x, y) = d, "for any s₀".
   - Lemma 2.3 (J₁ ≤ 30H²/p) is stated for H > √p. It is applied to J_d through boxes of side H/d for **every** d ≤ H, including d > H/√p, where its hypothesis fails.
   - The resulting bound J₁ + ⋯ + J_H ≤ 5π²H²/p is **false for s₀ = 1**. There x ≡ y (mod p) with x, y ≤ H < p forces x = y, so J_d = 1 for every d and the sum is H. Meanwhile 5π²H²/p < H whenever H < p/(5π²), which is the case here (H ≈ p^0.661).
   - In addition, the link between I_λ and the congruences x ≡ s₀y (mod p) is not explained. I_λ counts pairs whose discrete logarithms agree mod p, which is a mod p² condition: equivalently, Fermat quotients that differ by a fixed amount. That condition does not obviously reduce to x ≡ s₀y (mod p).
4. **The repaired form is not established either.** `papers/h_p_prime_sieve_modifications.md` repairs the d-sum: for small boxes, coprime solutions are unique, so J_d ≤ 1 there. That gives N₂ ≤ p^(1/4)(5π²H²/p + H)^(1/2). But it keeps Chen's unexplained reduction from step 3, so it is **not** established either.
5. **Effect if the repaired form were the right one.** It is much larger: at p = 10¹⁷, α = 0.65 it is about 11% of the main term, against 0.08%. At α = 0.661 with plain weights it would leave ω = 7–17 open, up to about 10^21.8 (`papers/h_p_prime_sieve_modifications.md`).

**What this means.** Our α = 0.661 computation, like McGown–Sorenson's, is a proof only *conditional on Theorem 1.3*. To make it unconditional we need a correct explicit bound for #{n ≤ H : n^(p−1) ≡ 1 (mod p²)}, either from the literature on Fermat quotients or proved here, and then the search with that N₂, which the criterion code can take as an option. Heuristically N₂(H) ≈ H/p ≪ 1, so the true count is tiny and only the proof is missing.

### 8a. What the literature and a computation say (28/11/26)

**Chen's proof in known terms.** By step 2, N₂ ≤ √I₀, with I₀ = #{(x, y) ∈ [1, H]² : q(x) = q(y)} and q the Fermat quotient. That is Shparlinski's W_p(H) (`papers/markdown/Shparlinski_fermat_quot.txt`, proof of Theorem 12). Shparlinski bounds it by N(p², G, H), the number of solutions of u·x ≡ y (mod p²) with |x|, |y| ≤ H, where G is the subgroup of order p − 1 (the p-th powers). Bourgain–Konyagin–Shparlinski (IMRN 2008, Theorem 1; `papers/markdown/shparlinski_discrete_log_fixed_points.txt`) give, with ν = 2, m = p² and #G = p − 1:

```
N(p², G, H) ≤ H p^(1/12 + o(1)) + H² p^(−1/2 + o(1)),   so   N₂ ≤ H p^(−1/4 + o(1)) at H = p^0.66.
```

So Theorem 1.3 is an explicit form of BKS at ν = 2, and Chen's J-count is that lattice count. But BKS lose p^(o(1)) in one place only: the product-set lemma for Farey fractions (their Lemma 2 / Corollary 3), #(A·A) ≥ exp(−9 log Q / log log Q)·(#A)². At Q ≈ p^0.66 with p = 10⁹ to 10³⁰ that factor is e^(−60) to e^(−130). Made explicit as written, their proof gives a useless constant. The other steps (the dyadic split by the size of each u's shortest solution, and the counting in Lemma 4(ii)) are explicit.

Other results:
- Shparlinski ("On vanishing Fermat quotients", Theorem 6): N₂ ≪ H p^(−1/3 + o(1)) at α = 0.66. This is better than Chen's exponent but not explicit.
- Bourgain–Ford–Konyagin–Shparlinski: N₂ ≪ H/p only for H ≥ p^(1.84), with o(1) terms.
- Heath-Brown's Theorem 2: Burgess for the order-p characters mod p² saves only about p^(−0.01) at H = p^0.66.

**Computation** (`scratch/chen_n2/`: `chen_n2.cpp`, exact counts; `results.csv`). This covers 28 primes from 10³ to 3·10⁷, including the Wieferich primes 1093 and 3511, at α = 0.5, 0.55, 0.6, 0.661 and 0.7. E = Σ_λ I_λ² was checked by brute force on small primes.

| Quantity | Observed |
|---|---|
| N₂ | 1 for every prime but the Wieferich ones (6–8 there) |
| I₀ / (H + H²/p) | 0.96–1.02; 2.3–2.8 for the Wieferich primes (q(2) = 0 makes n and 2n collide) |
| E·p/H⁴ (≥ 1 trivially) | at α = 0.661: 4.1 at p = 1093, falling to 1.05 at 3·10⁷; at α = 0.5: about 11 |
| E / (Chen's 25π⁴H⁴/p) | at most 0.0095 |

So every inequality in Chen's chain holds numerically with a factor of at least 100 to spare. The failure is in the proof, not the statement.

## 9. A proved N₂ bound (elementary, 28/11/26)

**Lemma.** For a prime p and 1 ≤ H < p:

```
I₀ := #{(x, y) ∈ [1, H]² : x^(p−1) ≡ y^(p−1) (mod p²)}  ≤  H (2√p + 1),
so   N₂(H) ≤ √I₀ ≤ √((2√p + 1) H).
```

**Proof.**
1. x^(p−1) ≡ y^(p−1) (mod p²) says exactly that u ≡ x y⁻¹ (mod p²) lies in G = {w : w^(p−1) ≡ 1}. G is the subgroup of order p − 1 of the cyclic group (Z/p²)*. (H < p, so x and y are units.) Hence I₀ = Σ_{u ∈ G} S_u, where S_u = #{(x, y) ∈ [1, H]² : x ≡ u y (mod p²)}.
2. **Collinearity.** Two solutions (x₁, y₁) and (x₂, y₂) for the same u have x₁y₂ − x₂y₁ ≡ u y₁y₂ − u y₂y₁ ≡ 0 (mod p²), and |x₁y₂ − x₂y₁| < H² < p². So x₁y₂ = x₂y₁. Hence if S_u > 0, every solution is k·(x₀, y₀) for the primitive solution (x₀, y₀), and S_u = ⌊H/m_u⌋ with m_u = max(x₀, y₀). Distinct u have distinct (x₀, y₀), since u ≡ x₀ y₀⁻¹.
3. **Counting.** So I₀ = Σ ⌊H/m⌋ over a set of at most p − 1 primitive pairs (x₀, y₀) ∈ [1, H]², with m = max(x₀, y₀).
   - The number of pairs with max m is at most c(m) := 2m − 1.
   - H/m is decreasing in m, so the sum is at most the greedy one: fill c(1), c(2), … in order. Since c(1) + ⋯ + c(M) = M², take M = ⌈√(p − 1)⌉. Then

   ```
   I₀ ≤ Σ_{m=1}^{M} (2m − 1) H/m ≤ H(2M − 1) ≤ H(2√p + 1).
   ```

   - Finally N₂ = #{n ≤ H : q(n) = 0} = c₀, the size of one class of the q-histogram, and I₀ = Σ_v c_v² ≥ c₀². ∎

**In the criterion.**
- `CriterionConfig::n2 = N2Bound::Elementary`, or `hp --n2 elementary`, replaces c₂ p^(−1/4) by θ(p) = √((2√p + 1)/(p^α − 1)), which bounds N₂/H because H ≥ p^α − 1.
- θ is decreasing in p, since α > ½, so §3's monotonicity argument is unchanged.
- **Certified:** √p ≤ (isqrt(p·2^(2k)) + 1)/2^k, log₂(p^α − 1) ≥ α log₂ p − 3p^(−α) as before, and θ = 2^((log₂(2√p + 1) − log₂(p^α − 1))/2) through `dfscore::exp2`, which is new in `dyadic.hpp`: range reduction to 2^k·e^z, a 30-term series in interval arithmetic, and an explicit tail.
- **Tested:**
  - `test_dyadic` checks exp2 against 90-digit references, powers of two and round trips.
  - `test_criterion` checks 13 elementary cases against `scratch/criterion_reference.py`, matching to within 10⁻¹¹ relative at p ≥ 10¹⁶, and checks screening agreement.
  - `chen_n2 --structure` checks the lemma's ingredients directly for p ≤ 10⁵ and α = 0.5–0.9: one collinear class per u, Σ ⌊H/m_u⌋ = I₀, and the bound.

**Strength.** At α = 0.661, N₂/H ≤ θ ≈ √2 p^(−0.0805): 0.27 at p = 10⁹, 0.035 at 10²⁰, 1.3·10⁻⁸ at 10¹⁰⁰. Chen's claimed 5π p^(−1/4) is 0.088, 1.6·10⁻⁴ and 1.6·10⁻²⁴ there. The lemma's worst case, every u ∈ G having a short solution, is far from the truth. At α = 0.661 only 1–27 of the p − 1 values of u have any solution in the box for p ≤ 10⁵, and I₀ ≈ H. Bounding the number of u with short solutions (BKS's #V) is what a better explicit bound needs.

**Which ω need a search with only proved bounds** (`scratch/omega_closure.py ALPHA 120 elementary`; outputs `scratch/omega_closure_a66{1,0}_elementary.txt`):
- **α = 0.661:** ω = 7–17, against 9–16 with Chen. The tail from Ω = 72 is unchanged.
- **α = 0.660:** ω = 7–17 (Chen: 9–17), Ω = 74.

Certified thresholds for the minimal supports (`tests/hp/criterion_reference.inc`) rise from 10^16.7 to 10^18.4 at ω = 9, for example, and reach 10^21.7 at ω = 16.

**Cost of an unconditional α = 0.661** (elementary dry runs, `hp --n2 elementary --dry-run --count-candidates`, M2 laptop, 8 threads, 30-minute cap; outputs in `scratch/dry_runs/elementary/`). Verification is costed at 2 µs per candidate per thread below 2⁶³ and 3.5 µs above, as in `running.md` §3.

| ω | candidates, elementary | Chen | ratio | dry run | verification (core-hours) |
|---|---|---|---|---|---|
| 7 | 2.45·10¹⁰ (complete) | none needed | — | 593 s | 14 |
| 8 | ≥ 1.35·10¹¹ (capped at 25 min, still growing) | none needed | — | > 25 min | ≥ 75, plausibly 100–300 |
| 9–12 | not run; ×40–90 of Chen gives 2·10¹⁰ – 3·10¹² each | 5·10⁸ – 3.6·10¹⁰ | — | — | 10–1800 each |
| 13 | ≥ 1.65·10¹⁰ (capped, growing linearly) | 1.4·10⁹ | ≥ 12 | > 25 min | ≥ 60 |
| 14 | 4.59·10⁹ | 1.1·10⁸ | 42 | 1384 s | 4.5 |
| 15 | 1.60·10⁸ | 3.7·10⁶ | 43 | 138 s | 0.2 |
| 16 | 1.66·10⁶ | 1.8·10⁴ | 90 | 4.3 s | — |
| 17 | 1,677 | none needed | — | 0.1 s | — |

Total, extrapolated: roughly 2,000–4,000 core-hours, dominated by ω = 10 and 11, against about 50 with Chen. The DFS itself is also far dearer (ω = 14: 3 core-hours against 0.07). This is feasible on Friday as a campaign of many jobs. The ω = 8–13 figures are lower bounds or extrapolations until their dry runs finish.
