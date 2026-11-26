# Plan of record

Goal: prove h(p) < p^α for all primes p (h = least primitive root mod p²), first reproducing McGown–Sorenson's α = 0.661, then α = 0.660. Method: a domination-pruned support DFS per ω (as for Grosswald in `../least-primitive-roots-computation`), with the Bagger–Punch modified prime sieve, i.e. a kernel / sieving / large-prime split chosen per node. Background: `papers.md`, `criterion.md`, `landscape.md`, `reference_codebase.md`.

## Decisions so far

| Date | Decision |
|---|---|
| 25/11/26 | Use c₂ = **5π** for the p-th-power count N₂(H) ≤ c₂ H p^{−1/4}: the safer of the two constants. Chen states √5π. **To check:** Chen's proof of Theorem 1.3 (`criterion.md` §1). |
| 25/11/26 | **One binary per ω** (a run takes ω as input), not several ω at once. A driver script can loop over ω. |
| 25/11/26 | **Full-depth support DFS** for every ω (the measured sizes in `landscape.md` §3 make it feasible). Cut nodes with arithmetic-progression sieving are kept only as a fallback. |
| 25/11/26 | Generate the valid d (rad(d) \| Q) directly instead of looping d = 1..d_max. |
| 25/11/26 | `src/core` is reusable: **C++20** with concepts, **no dependencies** (no GMP), header-only, and its DFS children are **prime values** (streamed by a segmented sieve), not table indices. |
| 25/11/26 | Use full words in identifiers (`high` / `low`, not `hi` / `lo`). |
| 25/11/26 | Test first at α > 0.75 with a **configurable floor** below 10¹⁶ (at 10¹⁶ there is nothing to search at α = 0.75), then α = 0.661, then 0.660. |
| 26/11/26 | **Configurable split choice**, never exhaustive by necessity. Every split is sound, so the choice only affects pruning strength. Strategies: *fixed* shape (kernel size, number of large primes), *window* (all shapes in given ranges), and *local search* (hill-climb from a start shape, e.g. the parent node's). Rank shapes with cheap floating point; certify only the chosen one. |
| 26/11/26 | **Integer-only certified arithmetic: dyadic intervals**, no GMP rationals. Values are [lower, upper] with both ends m / 2⁶⁴ (signed 128-bit m), rounded outward, with certain comparisons only. log₂ is computed bit by bit with directed rounding, π and ln 2 are stored as dyadic bounds, and integer roots handle p^{−1/4}. The analytic side of (BP-h) is compared in the log₂ domain. Lives in `src/core/arithmetic_kernel/dyadic.hpp` (no dependencies). |

## Milestones

### M1. Reusable core (`src/core`): **done 25/11/26**

The policy interface, generic DFS with replay, splitting by value, the work-stealing scheduler (pause / remaining tasks), counters and checksum, the prime source, and the BP Theorem 1 split evaluator. Tests use a toy problem against brute force, in every mode, under ASan / UBSan / TSan, plus a movability check. Description: `core.md`.

### M2. The h(p) criterion, exactly

The analytic + arithmetic test (BP-h) of `criterion.md` §2, evaluated rigorously.

1. **In `src/core` (done 26/11/26):**
   - `arithmetic_kernel/dyadic.hpp`: the dyadic interval type (a `SieveNumber`), certified log₂ of integers and dyadics, π and ln 2 bounds, and integer k-th roots;
   - `modified_sieve.hpp`: split strategies (fixed / window / local search) through a reusable `SplitEvaluator`.
2. **Done 26/11/26: `src/hp/criterion.hpp`** (`CertifiedCriterion`, `ScreeningCriterion`, `guided_last_uncovered`), tested by `tests/hp/test_criterion.cpp` against the exact reference `scratch/criterion_reference.py`.
   - **Soundness:** in all 27 reference cases, the certified threshold is never below the exact one.
   - **Tightness:** within 10⁻⁸–10⁻¹⁰ relative at p ≈ 10¹⁶–10²¹, and ≤ 10⁻⁶ at p ≈ 10⁸.
   - **Cost:** one certified test ≈ 3.5 µs; a guided threshold ≈ 7 µs (about 2 certified tests), against ≈ 330 µs for bisection.

   It is a certified test of (BP-h) for one support and one split at a given p, in the log₂ domain:

   log₂(D − c₂·p^{−1/4}) + log₂ H  >  log₂ N + log₂ A(p₀) + ½ log₂ p + log₂ ln p

   - H = ⌊p^α⌋: log₂ H ≥ α·log₂ p − 3x, with x = p^{−α} ≤ (p^{−1/8})^{⌊8α⌋}.
   - p^{−1/4} and p^{−1/8}: bounded above by scaled integer roots, 2^s / ⌊(p·2^{ks})^{1/k}⌋, which keep about 124/k bits.
   - ⌊p^α⌋ > √p (needed by Chen's N₂ bound): ensured by (α − ½)·log₂ p ≥ 1.
   - The floor must satisfy ln p₀ > 1/(α − ½) (monotonicity in p); the constructor refuses smaller floors.
   - ln p = log₂ p · ln 2.
   - A(p₀) has dyadic bounds.

   A prune needs only this test at one p (the node's smallest possible p). The full threshold p*(S) is a bisection over integer p, needed only to store bounds at internal nodes. Leaves may use the inherited bound for d_max, which is sound but less tight.
3. Screening: choose the split and decide "clearly not prunable" in `double`. Only a prune is certified, with the dyadic type, for the single chosen split.
4. Tests (done):
   - the floating-point and certified versions agree away from the boundary;
   - the certified p* is never below the exact reference p*, and is close to it;
   - the per-ω thresholds of `scratch/landscape.py` are reproduced: at α = 0.661 the minimal supports give p* = 10^16.69 (ω = 9) … 10^20.74 (ω = 16), and at α = 0.75 with floor 10¹⁶ the criterion already holds at the floor;
   - a floor too small for monotonicity is refused.

**M2 is complete.**

### M3. The h(p) search policy and a dry run

**Status 26/11/26:** items 1–3 done (`docs/hp_search.md`). `HpPolicy` prunes only through `max_choice` (a certified per-node bound on the next prime), so every mode searches the identical tree. The leaf bounds come from a per-node grid of certified thresholds. Tests: brute force at α = ¾ with floor 10⁸ for ω = 4–7, and all modes identical. Item 4 is done: α = 0.661 for ω = 9–16 gives 2.68·10¹⁰ supports and 7.38·10¹⁰ candidates in total, with 97% of the candidates at ω = 10–12 (table in `hp_search.md`). With the extrapolated 0.3–1 µs per candidate, a full run would take roughly 10–30 core-hours. The Python candidate estimates were too high at low ω: they counted p below the floor.

1. `HpPolicy` (a `SearchPolicy`), with configuration ω, α, floor and split limits.
   - **Node:** prefix product, prefix primes' reciprocal data, and the stored bound p* (inherited, as `cor4_bound` in lpr).
   - **expand:**
     - minimal completion;
     - inherited-bound prune;
     - best-split criterion evaluation;
     - first-child reuse;
     - Emit at depth ω − 1, with d_max = ⌊(p* − 1)/Q⌋.
   - Prime 2 is forced at depth 0.
   - Prune checks come before any skip.
2. A binary `hp --omega N --alpha A --floor F [--threads T] [--dry-run]`.
3. A dry run counts supports, nodes and checksum. Check it against the Python estimates at α = 0.75 with a low floor (exact agreement is not expected), and across single-threaded, split-test and threaded runs (exact agreement required).
4. Measure the support counts at α = 0.661 for each ω = 9–16. This replaces the estimates in `landscape.md` §3 and decides the cluster budget.

### M4. Candidates and verification

1. Enumerate the S-smooth d ≤ d_max for each leaf (a recursion over the support), giving p = Qd + 1 in [max(floor, Q + 1), p*].
2. Filters (port from lpr into `src/core/arithmetic_kernel/` or the problem directory):
   - trial division (folded chunk remainders + Granlund–Montgomery);
   - base-2 Fermat with fixed-width Montgomery (p < 2⁷⁴, so 2 limbs for p and 3 for p²).
3. Verification:
   - g(p) via Jacobi + power tree over the known factorisation of p − 1;
   - then h(p): test g^{p−1} mod p², and continue to the next primitive root if it is 1;
   - finally check h^1000 < p^661 (integers).
4. Problem counters: candidates, composites by filter, survivors, h ≠ g cases, failures and unresolved, largest h, and a histogram.
5. **Validation:** for a low floor (e.g. p ≤ 10⁸ at α = 0.75), compute h(p) directly for *every* prime in the range by brute force, and check that every p the search does not cover was verified by it, with the same h(p).

### M5. Running at scale

1. Checkpoint files and a progress monitor / log, in `src/core/misc_tooling/`. They are built on `Scheduler::pause` / `remaining_tasks` and `CounterSet::for_each_field`.
2. Slurm templates. MPI (`src/core/mpi_kernel/`) only if a single node is too slow for some ω.
3. Run α = 0.661 for ω = 9–16. Success means every run completes with 0 failures and 0 unresolved, and the summaries agree across thread counts and checkpoint segments.
4. Then α = 0.660 (the same ω range, p* up 0.1–0.75 decades). Then explore how far α can go.

## Open questions

- Chen Theorem 1.3: is √5π correct? This is only a small gain (≤ 0.02 decades), so it is low priority.
- Is the positional split always optimal for (BP-h), in particular the boundary between sieving and large primes (`criterion.md` §3)? Soundness does not depend on it, only pruning strength.
- Rigorous write-up of the monotonicity argument of `criterion.md` §3, including the c₂p^{−1/4} term and H = ⌊p^α⌋.
- Whether ω ≤ 8 and ω ≥ 17 close without search at α = 0.660 and below; this needs a rigorous version of `scratch/landscape.py`.
