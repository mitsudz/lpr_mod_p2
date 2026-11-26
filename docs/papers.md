# The papers in `papers/`

## 1. Chen, *Explicit upper bound on the least primitive root modulo p²* (IJNT 18(2), 2022)

`papers/Explicit_upper_bound_on_the_least_primitive_root_m.pdf`. Proves h(p) < p^0.74 for all p. Statements checked against the PDF page images, not only the text extraction.

### Idea

A primitive root g mod p (with 1 ≤ g < p) fails to be primitive mod p² iff g^{p−1} ≡ 1 (mod p²), iff g is a p-th power residue mod p². So with
- N₁(H) = #{n ≤ H : n is a primitive root mod p},
- N₂(H) = #{n ≤ H : n is a p-th power mod p²},

N₁(H) − N₂(H) > 0 implies h(p) ≤ H.

### Statements

Notation: rad(p − 1) = e·p₁⋯p_s, where p₁ ≤ … ≤ p_s are the **s largest** primes of p − 1 (1 ≤ s ≤ ω) and e is the product of the ω − s smallest. δ = 1 − Σᵢ 1/pᵢ.

- **Lemma 2.1 (Pólya–Vinogradov, Lapkova's constant).** For q ≥ q₀ > 1 and χ primitive mod q,
  |Σ_{n≤M} χ(n)| ≤ A(q₀) √q log q, with **A(q₀) = 1/(2π) + 0.8204/q₀^{1/2} + 1.0285/(q₀^{1/2} log q₀)**.
  For p ≥ 10¹², A(p) ≤ 0.16. (Every non-principal character mod a prime p is primitive, so this applies to all characters of order d > 1.)
- **Lemma 2.2.** The e-free indicator: (φ(e)/e) Σ_{d|e} μ(d)/φ(d) Σ_{χ∈Γ_d} χ(n).
- **Theorem 1.2.** N₁(H) ≥ δ (φ(e)/e) { H − 2^{ω(e)} ((s − 1)/δ + 2) A(p) √p log p }.
- **Lemma 2.3 (Cilleruelo–Garaev).** For H > p^{1/2}, the number of solutions of x ≡ s₀y (mod p), 1 ≤ x, y ≤ H, gcd(x, y) = 1 is at most 30H²/p.
- **Theorem 1.3.** N₂(H) ≤ **5^{1/2} π H p^{−1/4}** (needs H > p^{1/2}, i.e. α > 1/2).
- **Inequality (2.5)** (H = p^α), the sufficient condition for h(p) < p^α:

  ```
  δ (φ(e)/e) { p^α − 2^{ω(e)} ((s−1)/δ + 2) A(p) √p log p } − 5^{1/2} π p^{α − 1/4} > 0
  ```

- **Lemmas 2.4, 2.5** (only for the analytic large-p range): n/φ(n) ≤ e^γ log log n (1 + 2.51/log log n), and ≤ 1.8 e^γ log log n for n ≥ 10¹²; ω(n) ≤ 1.3841 log n / log log n (Robin).

### How Chen used it (α = 0.74)

1. g(p) = h(p) for p ≤ 10¹² except p = 40487 and 6692367337 (Paszkiewicz), so assume p ≥ 10¹².
2. s = 0 (no sieving, δ = 1, e = rad(p−1)) proves (2.5) for p ≥ 10⁴⁰, so ω ≤ 28.
3. ω ≤ 7: s = 0 works. 8 ≤ ω ≤ 28: s = ω − 3, with pᵢ bounded below by the (ω − s + i)-th prime, and the lower bound p ≥ 1 + p_ω# where needed.
4. Remark 2.6: at α = 0.73 the case ω = 11 is left over; suggests a tree algorithm (Hunter; Jarso–Trudgian Algorithm 1) for smaller α. That is what McGown–Sorenson then did.

### Points to watch

- McGown–Sorenson quote (2.5) with **5π** in place of 5^{1/2}π. The PDF of Chen clearly has 5^{1/2}π (Theorem 1.3 and (2.5)); 5π is larger, so it is the conservative choice. **Decided: we use 5π** (see `criterion.md` §1); recheck Chen's proof of Theorem 1.3 before ever relying on √5.
- Chen's Theorem 1.2 is the s₂ = 0 prime sieve in a slightly weaker form than Bagger–Punch Corollary 8 (see `criterion.md` §2).
- H must be an integer: the clean statement is h(p) ≤ ⌊p^α⌋, and since p^α is irrational for prime p and rational α < 1, this gives h(p) < p^α. Use |A| = ⌊p^α⌋ ≥ p^α − 1 in a rigorous version.

## 2. McGown & Sorenson, *Computation of the least primitive root* (arXiv:2206.14193v2, 2023)

`papers/mcgown-sorenson.pdf`. Our target to reproduce and beat.

### Results

- Computed g(p) and h(p) for **all p ≤ 10¹⁶** (≈ 645 days wall time on 192 cores, ≈ 3M CPU hours): wheel M = 2·3⋯29, each residue class a mod M sieved for primes, a − 1 mod M sieved for full factorisations of p − 1, Montgomery multiplication.
- **Theorem 2:** the only p ≤ 10¹⁶ with g(p) ≠ h(p) are 40487 and 6692367337. Record values of g(p) up to 10¹⁶: largest is g = 417 at p = 6525032504501281.
- **Theorem 4:** h(p) < p^{2/3} for all p; the proof actually gives **α = 0.661**. "0.660 would have required more work than is feasible – 0.661 seems the limit of this method for h(p)."
- Theorem 3 (g(p) < p^{5/8} for p > 3) and Theorem 5 (table of α, p_α for g) use a different criterion (McGown–Trudgian) and are not our concern, but the method is the same.

### How Theorem 4 was proved (§3.2)

1. Start from (2.5) (as quoted, with 5π). With no upper bound on p known, explicit bounds on ω and φ(e)/e give **p < 10²³³, hence ω ≤ 105**.
2. Per-ω parameter choice: s = 0 for ω ≤ 6; s = 4, 6 for ω = 7, 8; s = 14 for ω ≥ 17; all of ω = 2–8 and 17–105 close directly.
3. **9 ≤ ω ≤ 16** is the hard range. They use a **16-bit mask**: bit i says whether the i-th prime (2, 3, 5, …, 53) divides p − 1. Each odd mask gives exact knowledge of which small primes are in the support, hence a better lower bound on δ, with s = ω − 2. For each mask the gap [lower, upper] of p not covered is written out.
4. A second program (SageMath) takes each (mask, gap), builds the modulus from the mask, sieves the arithmetic progression for primes in the gap, and computes h(p) for each. No third program (full-support enumeration) was needed for h(p).
5. Floor of the search: 10¹⁶, from their own computation.
6. **Cost:** no figure is given for Theorem 4. For the analogous Theorem 3 search (§3.1) the mask program "takes under a minute" and the SageMath gap-sieving script took "about five hours"; §3.2 says Theorem 4's programs work "in roughly the same way". The 645-day / 3M CPU-hour figure is the exhaustive table for p ≤ 10¹⁶ (the floor), **not** the α = 0.661 search. So the cost to beat for reproducing 0.661 is hours, not 645 days.

So their tree is a fixed 16-level DFS (a "cut" at depth 16 in the framework language of `../least-primitive-roots-computation/tex/algorithm_summary.md`) followed by sieving arithmetic progressions. There is no domination pruning, no per-node minimal completion, and no large-prime set.

## 3. Bagger & Punch, *The modified prime sieve for primitive elements in finite fields* (arXiv:2507.21515v1, 2025)

`papers/bagger-punch_modified_prime_sieve.pdf`.

### Theorem 1 (the modified prime sieve)

Let A ⊆ F_{q^r}, and let K(q, r) bound |Σ_{γ∈A} χ(γ)| for every non-trivial multiplicative character χ, **uniformly in its order**. Write

```
rad(q^r − 1) = k · p₁⋯p_{s₁} · l₁⋯l_{s₂},
δ = 1 − Σ 1/pᵢ,   ε = Σ 1/lⱼ,   ρ(k) = φ(k)/k,   W(k) = 2^{ω(k)}.
```

If **δρ(k) > ε** and

```
|A| > [ ρ(k) W(k) (s₁ + 2δ − 1) + s₂ − δρ(k) − ε ] / [ δρ(k) − ε ] · K,
```

then A contains a primitive element. The proof only uses the character-sum expansion and inclusion–exclusion in a cyclic group, so it applies verbatim to (Z/pZ)^× (q = p, r = 1), with A = {1, …, H}.

The proof's final step, worth keeping in this form (it is linear in |A|, which is what we need to subtract N₂):

```
N(q^r − 1, A) ≥ (δρ(k) − ε)|A| − (ρ(k)W(k)(s₁ + 2δ − 1) + s₂ − δρ(k) − ε) K.
```

### Special cases

- **Corollary 8 (prime sieve, s₂ = 0):** |A| > [W(k)(s + 2δ − 1) − δ]/δ · K.
- **Corollary 9 (unsieved, s₁ = s₂ = 0):** |A| > (W(q^r − 1) − 1) K.

### How they choose the split (end of §2)

For fixed (s₁, s₂): the lⱼ are the s₂ largest primes, the pᵢ the next s₁ largest, k the rest; iterate over all (s₁, s₂) with δρ(k) > ε and take the smallest bound. With unknown factorisation, replace the primes by the corresponding consecutive primes (the minimal support). Their actual computations (§5, Prop 14) only use Corollary 8 (s₂ = 0).

### Other content

§3–§6 apply this to primitive elements avoiding affine hyperplanes (q fixed, r varying), with a "leaping" induction on ω (Lemma 20) to handle ω up to ~10¹⁸ analytically. Not directly relevant, but the leaping argument is the template if we ever need to close a long range of ω without search. Explicit Mertens bound (Prop 21) and prime-counting bounds (Prop 22) are quoted there.
