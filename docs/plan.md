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

**Status 26/11/26: done** (`docs/hp_search.md`, "Full search"). The pieces:
- `src/core/arithmetic_kernel/montgomery.hpp` (`Montgomery<N>`) and `trial_division.hpp` (ported from lpr);
- `src/hp/verify.hpp`: trial division, base-2 Fermat, then g(p) by Jacobi and g^((p−1)/q). Finding g proves p prime (Lucas), and every composite verdict is proven. h(p) comes from g^(p−1) mod p²;
- `src/hp/search.hpp`: candidates p = Qd + 1 per leaf, and the counters;
- `hp` without `--dry-run`.

The check against p^α is h² < p, which suffices because α > ½. Tests (`tests/hp/test_verify.cpp`): every part against an independent reference, and the whole pipeline at α = ¾, floor 10⁸, against a brute-force enumeration with naive h(p).

At α = 0.661, **ω = 9, 14, 15 and 16 are verified** (0 failures, 0 unresolved). Throughput on 8 threads of an M2 is about 1.9 µs per candidate per thread for p < 2⁶³ (ω = 9) and 3.4 µs above (ω = 14). So ω = 10–13 (7.3·10¹⁰ candidates) would take about 5–6 h on this laptop. Running them is M5.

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

**Status 26/11/26: the α = 0.661 runs are complete** (`docs/running.md`). Done:
- **Checkpoints and controlled runs in the core** (`misc_tooling/checkpoint.hpp`, `parallelism_kernel/run_control.hpp`, `Scheduler::abandon`): periodic checkpoints, a clean stop on SIGTERM / SIGINT / SIGUSR1, resuming in any mode or thread count, and a fingerprint check including the commit.
- **The `hp` options** `--checkpoint`, `--resume` and `--progress`.
- **Slurm scripts** (`scripts/submit.sh`, `scripts/slurm/hp.slurm`, `scripts/slurm/build_hp.sh`): export a fixed commit, build on the node, checkpoint and requeue.
- **Speed-ups ported from lpr:**
  - the lazy power tree;
  - an Euler base-2 pretest;
  - the Jacobi filter with 64-bit steps;
  - perfect powers skipped;
  - trial division with its cut-off re-tuned to 300 (lower is faster now that each Fermat-type test is cheap);
  - the power-tree cofactor 2d passed in instead of divided out;
  - one-word Montgomery fast paths;
  - sliding-window powers.

  The ω = 9 search went from 131 s to about 114 s on 8 threads. The rest of the time is inherent: about 10 short powers per prime and a two-word power for the mod p² test.
- **Tests:**
  - `test_checkpoint`: format, refusals, periodic checkpoints, and 6 random interrupt chains (48 runs), all exact;
  - `make test-hp-checkpoint`: interrupt chains of the real binary with SIGTERM / SIGINT / SIGUSR1, 8 chains exact, plus 5 refusals;
  - a local Slurm simulation (fake `srun` / `scontrol`): an interrupted job requeued and resumed, with the exact final checksum.

Remaining:

1. MPI (`src/core/mpi_kernel/`) only if a single node is too slow for some ω; it looks unnecessary (`running.md`: about 50 core-hours in all).
2. ~~Run α = 0.661 for ω = 9–16.~~ **Done 26/11/26** (`running.md`, "Results"): every ω matches its predicted counts and checksum, with 0 failures and 0 unresolved; 1.09·10¹⁰ primes verified, max h(p) = 381, h = g throughout. α = 0.661 is reproduced, **conditional on Chen's Theorem 1.3** (`criterion.md` §8), exactly as McGown–Sorenson's result is.
3. Then α = 0.660 (the same ω range, p* up 0.1–0.75 decades). Then explore how far α can go.

### M6. Distribution across nodes, as reusable core layers

Decided 27/11/26. The h(p) search is a test problem here: the goal is a reusable, well-understood distribution layer that any `SearchPolicy` can plug into, including problems with much heavier nodes. Both strategies sit behind one interface, and shards come first.

**Layers** (all in `src/core`, none of them problem-specific):
1. **Partition** (`misc_tooling/partition.hpp`): cut a search into about N disjoint tasks covering it exactly once.
   - It refines regions by halving value ranges (using the policy's monotone PruneRest, as `split_region` does), and replaces a region covering a single sibling by that sibling's children.
   - The DFS visits it makes itself are counted, so the merged counters still equal a single run's exactly.
2. **Static shards** (`misc_tooling/shards.hpp`): deal the tasks into K shard checkpoints (ordinary checkpoints with zero counters and a shard id in the fingerprint).
   - Each shard is an ordinary run: `--resume shard.ckpt`, with checkpointing and requeueing as now, on any node size.
   - `merge` checks that every shard is complete and that the set is whole, then adds the counters.
3. **Scheduler external endpoint** (D1): hooks so that code outside a node can add tasks, ask a busy worker to donate a region (split on the worker's own thread, as for a local thief), and end the run.
4. **Cross-node protocol** (D3), written against an abstract **Transport** (send / poll / rank / size), with two interchangeable strategies:
   - **coordinator**: rank 0 holds a pool, nodes ask it for work, and it asks busy nodes to donate (lpr's design). Termination and checkpoints are simple because one node sees everything.
   - **decentralised**: nodes steal from random nodes directly. Termination is detected with a token ring (Dijkstra–Safra), and checkpoints use a coordinated snapshot.

   (An `estimated_work` hook was planned and dropped, 28/11/26: an idle rank simply asks again, and splits give away half the remaining range at the shallowest depth, usually the largest piece. The one imbalance seen, on ω = 11, was in static shards. Per-rank idle counters measure whether anything is left to fix.)
5. **Transports**:
   - `InProcessTransport`: threads plus queues, so the whole protocol is tested in one process, under TSan, with no MPI;
   - `mpi_kernel/MpiTransport`: the only file that includes `<mpi.h>`.

**Status 27/11/26:** D1–D5 are done and tested locally (`docs/distributed.md`): coordinated checkpoints (D4), `MpiTransport`, `hp_mpi` and `scripts/slurm/hp_mpi.slurm` (D5). Screening is now deterministic across machines (`core/arithmetic_kernel/det_math.hpp`, `-ffp-contract=off`; timed: no slowdown, ω = 14 dry run 3% faster). 28/11/26: per-rank balance reports (`DistributedResult::per_rank`, printed by `hp_mpi`) in place of the `estimated_work` hook. Next: the 4-node ω = 11 check on Friday, then α = 0.660.

**Milestones:**

| Step | What | Gate |
|---|---|---|
| D2 | partition + shards + merge; `hp --make-shards / --merge-shards`; Slurm array script | merged totals equal a single run (every DFS counter and the checksum); ω = 11 sharded over Friday `smp` nodes |
| D1 | Scheduler external endpoint | existing tests unchanged; a fake endpoint test |
| D3 | Transport, `InProcessTransport`, coordinator strategy | toy and hp with 1–8 in-process nodes, delay stress, TSan; exact |
| D3b | decentralised strategy (random stealing, Dijkstra–Safra termination) | the same tests, through the same interface |
| D4 | coordinated checkpoints across nodes (both strategies) | interrupt/resume chains across node counts; exact |
| D5 | `MpiTransport`, `hp_mpi`, Slurm script | local `mpirun`; then 2–4 Friday nodes |
| D6 | (optional) elastic file pool: jobs join and leave | later |

`docs/distributed.md` explains each protocol, its invariants and why it is correct, written for learning.

## Open questions

- **Chen Theorem 1.3 (decisive, 26/11/26):** the proof has a gap (`criterion.md` §8). Lemma 2.3 is applied outside its hypothesis; the bound it yields is false for s₀ = 1; and the reduction from I_λ to congruences mod p is unexplained. So α = 0.661, ours and McGown–Sorenson's, is conditional on Theorem 1.3 until we have a correct explicit bound on #{n ≤ H : n^(p−1) ≡ 1 (mod p²)}. (√5π is Chen's own constant; 5π is a misquote but safe.)
- Is the positional split always optimal for (BP-h), in particular the boundary between sieving and large primes (`criterion.md` §3)? Soundness does not depend on it, only pruning strength.
- Rigorous write-up of the monotonicity argument of `criterion.md` §3, including the c₂p^{−1/4} term and H = ⌊p^α⌋.
- Which ω need a search is now certified (`criterion.md` §7, `scratch/omega_closure.py`): ω = 9–16 at α = 0.661, and ω = 9–17 at α = 0.660. For another α, run `python3 scratch/omega_closure.py N/D`.
