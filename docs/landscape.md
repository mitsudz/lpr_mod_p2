# Landscape: where the work is (rough numbers)

Produced by `scratch/landscape.py` and `scratch/lastprime.py` (25/11/26). **Plain floating point, not rigorous**, using (BP-h) from `criterion.md` with c₂ = √5π, A(p) at p itself, H = p^α, and the minimal support (first ω primes, or first ω − 1 primes plus one large prime). Treat as orders of magnitude for planning only.

## 1. Which ω need computation (floor 10¹⁶)

log₁₀ of the threshold p* at the minimal support, versus the lower bound L = max(10¹⁶, p_ω# + 1). "Gap" means p* > L, i.e. some p must be searched.

| α | ω with a gap | log₁₀ p* at the hardest ω |
|---|---|---|
| 0.75 | none | — |
| 0.661 | **9–16** | 16.7 (ω = 9) … 20.7 (ω = 16) |
| 0.660 | 9–16 | 16.8 (ω = 9) … 21.5 (ω = 16) |
| 0.65 | 7–18 | up to 24.4 |

At α = 0.661 the gap range ω = 9–16 matches McGown–Sorenson's hard range exactly, which is a good sanity check of the formula and constants. ω = 17 at α = 0.661 closes with a margin of only ~0.16 decades, so exactness matters there.

Per ω at α = 0.661 (BP best split, all with s₂ = 0 at the minimal support):

| ω | 9 | 10 | 11 | 12 | 13 | 14 | 15 | 16 |
|---|---|---|---|---|---|---|---|---|
| log₁₀ L | 16.0 | 16.0 | 16.0 | 16.0 | 16.0 | 16.1 | 17.8 | 19.5 |
| log₁₀ p* (Chen, s = ω − 2) | 16.71 | 17.48 | 18.20 | 18.87 | 19.50 | 20.13 | 20.75 | 21.34 |
| log₁₀ p* (BP best) | 16.67 | 17.44 | 18.18 | 18.85 | 19.42 | 19.89 | 20.33 | 20.74 |
| best (ω(k), s₁, s₂) | (2,7,0) | (2,8,0) | (2,9,0) | (2,10,0) | (3,10,0) | (3,11,0) | (3,12,0) | (3,13,0) |

So at minimal supports BP gains only 0.02–0.6 decades over Chen's fixed s = ω − 2, mostly from choosing a 3-prime kernel for ω ≥ 13. Large primes never help at the minimal support, because there the largest primes are small (ε is large).

## 2. How large the support primes get

Supports {first ω − 1 primes, l}: the largest l for which some p in [max(10¹⁶, Q + 1), p*] is still uncovered, at α = 0.661:

| ω | 9 | 10 | 11 | 12 | 13 | 14 | 15 | 16 |
|---|---|---|---|---|---|---|---|---|
| max l, s₂ = 0 | 2.1·10⁹ | 6.0·10⁸ | 1.1·10⁸ | 1.7·10⁷ | 2.0·10⁶ | 1.8·10⁵ | 1.1·10⁴ | 645 |
| max l, s₂ ≥ 0 | 1.6·10⁹ | 4.7·10⁸ | 8.6·10⁷ | 1.4·10⁷ | 1.6·10⁶ | 1.2·10⁵ | 8.2·10³ | 530 |

Here large primes do help: putting l in ε cuts the range of the last prime by 20–30%, and these supports are where most of the tree's leaves are.

## 3. Consequences for planning

1. **Tests at α ≥ 0.75 need a lower floor.** With the 10¹⁶ floor there is nothing to search at α = 0.75 (and with Paszkiewicz's 10¹² floor neither). The floor must be a parameter; e.g. a floor of 10⁶–10⁸ gives a genuine small search at α = 0.75, and h(p) below such a floor can be checked directly.
2. **Full-depth support DFS is not feasible for small ω.** For ω = 9–12 the last prime ranges up to 10⁷–10⁹, so the Grosswald approach (list every prime, enumerate every support, loop over d) would visit an enormous number of leaves. Options, not exclusive:
   - **Cut nodes** (McGown–Sorenson; framework "depth dial"): stop the DFS at a prefix that fixes the small primes, and sieve p in the arithmetic progression p ≡ 1 (mod prefix product) over the node's uncovered interval, checking the remaining support of p − 1 by sieving. Needs an AP sieve that also factors p − 1.
   - **Treat the tail analytically**: at depth ω − 2 or ω − 1, compute the largest admissible last prime directly from the monotone criterion instead of iterating siblings (the sibling loop already stops at the first prune, but every surviving sibling is still a leaf with its own candidates).
   - **Unknown primes as large primes**: a node that has fixed all primes below some bound P but not the rest can put the unknown primes (each > P) into ε, with count bounded by log(p)/log(P). This is BP's "cheap unknowns" and is what makes s₂ > 0 useful for the cut nodes.
3. **Large ω (13–16) looks like Grosswald**: few, small primes, full-depth DFS is plausible there.
4. **d_max is large.** At ω = 9, Q ≈ 2·10⁸ and p* ≈ 5·10¹⁶ give d up to ~10⁸. Enumerate the S-smooth d directly (rad(d) | Q) rather than looping d = 1..d_max.
5. **α = 0.660 is a modest step** from 0.661 in these numbers (p* up ~0.1–0.75 decades per ω); McGown–Sorenson's "infeasible" refers to their method's cost, not to a new hard ω.
6. **Arithmetic sizes are small**: p < 10²², so 2-limb p and 3-limb p² cover everything in the hard range.
