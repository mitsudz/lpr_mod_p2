# The h(p) search: policy, dry run and full search (M3, M4)

Code: `src/hp/policy.hpp` (`HpPolicy`, a `dfscore::SearchPolicy`), `src/hp/dry_run.hpp` (the leaf side of a dry run), `src/hp/main.cpp` (the `hp` binary, `make hp`). Tests: `tests/hp/test_policy.cpp`. The criterion itself is in `criterion.md` and `src/hp/criterion.hpp`.

## The tree

A node at depth c is an increasing prefix q₀ < … < q_{c−1} of a support with ω primes, and q₀ = 2 (p is odd). A leaf is a complete support S, with Q = ∏S. It needs work for the p = Qd + 1 (rad(d) | Q) in [L(S), p*(S)]:
- L(S) = max(floor, Q + 1);
- p*(S) is the last p where the criterion is not proven.

## What licenses pruning

**Domination.** Write V ≥ U when V is elementwise ≥ U. U and V are increasing vectors of integers ≥ 2 and need not be primes: D and N are just formulas in the values.

For a fixed split shape:
- D does not decrease when a value grows, and N/(D − c₂p^{−1/4}) does not increase;
- the criterion is monotone in p (`criterion.md` §3).

So if the criterion holds for U at p with shape σ, it holds for every V ≥ U at every p′ ≥ p with shape σ.

## What a node stores

Every field is a function of the prefix alone, so the same node is built by any thread, by replay and by splitting:

| Field | Meaning |
|---|---|
| `bound` | Every p > `bound` whose support dominates the prefix's minimal completion is covered. It is the certified threshold of the minimal completion, capped by the parent's `bound`. |
| `children_high` | Exclusive bound on the next prime, returned by `max_choice`. With V(r) = (prefix, r, the primes after r), it is a value b with V(b) certified covered at L(V(b)), or with Q(V(b)) > `bound`. So every child r ≥ b is covered entirely. |
| `shape` | The split chosen for the minimal completion. It seeds the local split search of the children. |
| leaf grid | Only at depth ω − 1, the parents of leaves. `grid_bound[j]` is the certified threshold of (prefix, `grid_value[j]`), so it bounds p*(S) for every leaf S = (prefix, q) with q ≥ `grid_value[j]`. The points are geometric in [first child, `children_high`). Default 16 points. |

How `children_high` is found:
1. A bisection over r in `double` screening, using the split from a local search.
2. A certified test just above that, at about 10⁻⁹ relative, then 4× steps on failure.
3. The trivial value from Q(V(r)) ≥ Q·r^k > `bound` as the last resort.

**All pruning goes through `max_choice`.** `expand` never returns `PruneRest`, so sibling verdicts cannot be non-monotone through rounding, and every mode searches exactly the same tree.

**First-child reuse.** The first child has its parent's minimal completion, so it keeps the parent's `bound` and `shape`. Kind `FIRST_CHILD_REUSED`. Other internal children compute theirs (`MINIMAL_COMPLETION`). Leaves (`LEAF`) only look up the grid.

**Soundness does not depend on the floating point.** Screening only chooses splits and positions bisections. Every bound and every `children_high` is backed by a certified test (`CertifiedCriterion::holds`) or by the trivial product bound.

## Dry run

At each leaf, `DryRunEmit` does three things:
- counts the support;
- optionally (`--exact-leaf-bounds`) replaces the grid bound by the leaf's own certified threshold;
- optionally (`--count-candidates`) counts the d in [⌈(L − 1)/Q⌉, ⌊(bound − 1)/Q⌋] with rad(d) | Q, without testing them.

`count_smooth` is a recursion from the largest prime down.

```
make hp
build/release/hp --omega 12 --dry-run --threads 8 --count-candidates [--progress 60]
    [--alpha 0.661] [--floor 1e16] [--exact-leaf-bounds] [--leaf-grid 16]
    [--kernel-max 6] [--large-max 4] [--mode parallel|single|split-test --split-interval N]
```

The summary gives:
- `supports`;
- `supports_empty`: leaves whose range is empty, possible near the boundary;
- `candidates`;
- `largest_bound` and `largest_last_prime`;
- the DFS counters and checksum. These, and every dry-run counter, must agree across modes and thread counts.

## Tests (`tests/hp/test_policy.cpp`)

- **Brute force** at α = ¾, floor 10⁸, ω = 4–7. An independent DFS over the prime table prunes a sibling only when its minimal completion is clearly covered: the best margin over the *whole* split window exceeds 10⁻⁶. The test checks that:
  - every support it reaches that clearly fails was emitted by the policy;
  - past each leaf bound, the support no longer clearly fails;
  - the dry run's candidate total equals the sum of the per-leaf counts, and those counts agree with direct trial division on a sample of about 1% of leaves.
- **Modes** at ω = 5: single, split test (every 7 and every 1000 iterations, LIFO and FIFO), and work stealing with 1, 2 and 8 workers, with and without stress. All give identical DFS counters, checksum and dry-run counters, with grid and with exact leaf bounds.
- The root task restores by replay.

## Results at α = 0.661, floor 10¹⁶ (c₂ = 5π, kernel ≤ 6, large ≤ 4, grid leaf bounds)

Measured on an M2 laptop with 8 threads, with candidates counted (`scratch/dry_runs/`):

| ω | supports | candidates | largest last prime | largest bound | time |
|---|---|---|---|---|---|
| 9 | 391,520,783 | 511,284,587 | 1,686,466,897 | 10^16.689 | 9.8 s |
| 10 | 10,786,746,887 | 25,473,212,122 | 480,699,731 | 10^17.457 | 257 s |
| 11 | 10,744,134,163 | 36,353,584,381 | 88,136,329 | 10^18.188 | 1,345 s |
| 12 | 2,775,567,626 | 9,939,881,043 | 14,198,399 | 10^18.857 | 793 s |
| 13 | 437,434,080 | 1,396,276,769 | 1,647,353 | 10^19.425 | 225 s |
| 14 | 40,902,485 | 109,842,145 | 122,363 | 10^19.895 | 34 s |
| 15 | 1,831,081 | 3,705,697 | 8,209 | 10^20.334 | 3.5 s |
| 16 | 13,980 | 18,395 | 523 | 10^20.741 | 0.4 s (1 thread) |

**Total: 2.68·10¹⁰ supports and 7.38·10¹⁰ candidates, in about 45 min of dry run on 8 threads.** ω = 10–12 hold 97% of the candidates.

Cross-checks:
- The supports agree with the Python estimates where those finished: ω = 9 gives 3.9·10⁸, and ω = 15 gives 1.8·10⁶.
- They also agree with the counts of unresolved supports in `papers/h_p_prime_sieve_modifications.md`: 42.3·10⁶ at ω = 14, 1.90·10⁶ at ω = 15 and 15,058 at ω = 16. Those counts use √5π with their own split optimisation, against our 5π with a local split search.
- **The candidate counts in `landscape.md` §3 were too high at low ω.** `scratch/dfs_estimate.py` counted all S-smooth d ≤ p*/Q, including those with p below the floor. At ω = 9 that is 4.1·10⁹ against the true 5.1·10⁸.
- Grid against exact leaf bounds: candidates differ by 0.4% at ω = 16 (18,395 against 18,324) and by 0.6% at α = ¾, ω = 5.

## Cost and where the time goes

- An internal node costs about 100–250 µs: its thresholds, the `children_high` bisection and the 16-point leaf grid. A profile shows about 60% of that in the bit-by-bit certified log₂ (4 per certified test). Cutting `--leaf-grid` to 1 halves the time at ω = 15.
- A leaf costs tens of ns plus candidate counting.
- Low ω (9–12) is dominated by leaves, high ω (14–16) by internal nodes.

## Full search (M4)

Without `--dry-run`, `SearchEmit` (`src/hp/search.hpp`) enumerates the candidates p = Qd + 1 of each leaf with `for_each_smooth`, and `Verifier` (`src/hp/verify.hpp`) decides each one:

1. **Trial division** by the primes 3–300 (`--trial-max`, default 300, `dfscore::TrialDivision`). A divisor proves p composite.
2. **Euler base 2** (`PrimitiveRootSearch::euler_base_2`). 2^((p−1)/2) ≠ (2/p) proves p composite. When it equals −1, it also settles q = 2 for the primality proof.
3. **g(p).** Try g = 2, 3, …, skipping perfect powers (if a^m is a primitive root, so is a). For each g:
   - Jacobi (g/p) = 0 proves p composite, and (g/p) = 1 rules g out;
   - g^((p−1)/q) = 1 for an odd q of the support rules g out;
   - otherwise g^((p−1)/2) must be −1. If it is, g has order p − 1, which proves p prime (Lucas) and gives g = g(p), because the support is exactly the set of primes of p − 1. If it is not, Euler's criterion fails and p is composite.
4. **h(p)** is the first primitive root mod p with g^(p−1) ≢ 1 (mod p²).
5. **If no primitive root is found** (`--root-limit`, default 2¹⁶), a Miller–Rabin witness proves p composite; otherwise p is *unresolved*.

**Every composite verdict is proven**, so a prime is never skipped. The check h(p) < p^α is h² < p, which suffices because α > ½. A prime with h² ≥ p is a *failure*. The run prints `RESULT: every candidate verified` and exits 0 only if there are 0 failures and 0 unresolved candidates.

**Arithmetic widths.**

| p | mod p | mod p² |
|---|---|---|
| < 2⁶³ | `Montgomery<1>` | `Montgomery<2>` |
| < 2⁹⁵ | `Montgomery<2>` | `Montgomery<3>` |
| beyond | `Montgomery<2>` | `Montgomery<4>` |

**Tests** (`tests/hp/test_verify.cpp`):
- `Montgomery<1/2/3>` against a reference made only of additions;
- `TrialDivision` against plain division;
- `jacobi` against Euler's criterion;
- g and h against a naive order computation, on 300 random primes up to 2⁶² and on McGown–Sorenson's 40487 and 6692367337, where h ≠ g. Every Montgomery width gives the same answers;
- 24 base-2 pseudoprimes are proven composite;
- the full search at α = ¾, floor 10⁸, ω = 4, 5:
  - every recorded verdict is right (`is_prime_u64` and the naive h);
  - every prime whose support clearly fails at p is verified (an independent brute-force enumeration requires 196,707 primes at ω = 5, and none are missing);
  - 1 and 8 threads give identical counters.

### Results at α = 0.661 (8 threads, M2 laptop)

| ω | candidates | composite (trial division / base 2 / other) | primes | largest h | time | dry-run time |
|---|---|---|---|---|---|---|
| 9 | 511,284,587 | 279,078,010 / 153,155,073 / 24 | 79,051,480 | 283 | 131 s | 10 s |
| 14 | 109,842,145 | 53,354,810 / 40,051,139 / 2 | 16,436,194 | 381 | 80 s | 34 s |
| 15 | 3,705,697 | — | 556,416 | 291 | 6 s | 3.5 s |
| 16 | 18,395 | 8,022 / 7,600 / 0 | 2,773 | 137 | 0.2 s | 0.2 s |

All four have 0 failures and 0 unresolved, and h(p) = g(p) for every prime.

**The rest of α = 0.661** (ω = 10–13) ran on Friday and is verified; the results are in `running.md`, "Results".

**Throughput** is about 1.9 µs per candidate per thread for p < 2⁶³ (ω = 9, one limb) and about 3.4 µs above (ω = 14, two limbs). ω = 10–12, where p < 2⁶³, hold 97% of the candidates, so the remaining α = 0.661 work (ω = 10–13, about 7.3·10¹⁰ candidates) is about 40 core-hours: roughly 5–6 h on this laptop.

**Speed-ups since (M5)**, mostly ported from lpr:
- the root search is now the core's `PrimitiveRootSearch`, with the lazy power tree built once per support and the cofactor 2d passed in;
- an Euler base-2 pretest;
- Jacobi with 64-bit steps;
- one-word Montgomery fast paths and sliding-window powers;
- the trial-division cut-off lowered to 300.

On ω = 9, against the same 0x74cb… checksum and the same 79,051,480 primes:

| Trial-division cut-off | Time |
|---|---|
| 300 | 122 s |
| 600 | 124 s |
| 1151 | 129 s |
| 3000 | 140 s |

The best ω = 9 time on a cool laptop is 114 s, against 131 s before the speed-ups.

**Checkpoints and cluster runs:** `hp --checkpoint FILE [--resume FILE]`, with the generic core machinery (`core.md`, "Controlled runs"). The workflow, resources and the exact expected counts per ω are in `running.md`.
