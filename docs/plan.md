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

## Milestones

### M1. Reusable core (`src/core`): **done 25/11/26**

The policy interface, generic DFS with replay, splitting by value, the work-stealing scheduler (pause / remaining tasks), counters and checksum, the prime source, and the BP Theorem 1 split evaluator. Tests use a toy problem against brute force, in every mode, under ASan / UBSan / TSan, plus a movability check. Description: `core.md`.

### M2. The h(p) criterion, exactly

The analytic + arithmetic test (BP-h) of `criterion.md` §2, evaluated rigorously, in a problem directory outside `src/core` (e.g. `src/hp/`).

1. A number type for the sieve quantities (D, N), plugged into `modified_sieve.hpp` as its `SieveNumber`. Options:
   - exact rationals (GMP `mpq_class`), since D and N are rational in the primes;
   - intervals with outward rounding (MPFR).
2. A certified threshold p*(S): the largest p not covered by (BP-h) for a support (or its minimal completion), found by bisection on p with conservative bounds:
   - A(p₀) and π bounded by rationals;
   - log p bounded above;
   - p^α compared via integers, e.g. H^1000 vs p^661 for α = 0.661;
   - c₂ p^{−1/4} bounded at the node's smallest p.

   A fast floating-point version screens first; floating point may only decide *not* to prune.
3. Tests:
   - the floating-point and certified versions agree away from the boundary;
   - the certified p* is never below the floating-point p*;
   - `scratch/landscape.py` per-ω thresholds are reproduced (gap range ω = 9–16 at α = 0.661, none at α = 0.75 with floor 10¹⁶).

### M3. The h(p) search policy and a dry run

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
