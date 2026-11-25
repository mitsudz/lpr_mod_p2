# The reference code: `../least-primitive-roots-computation` (`lpr`)

Read-only reference (CLAUDE.md). C++17 + GMP, header-only apart from `main.cpp`, `primality.cpp`, `corollary4.cpp`. It verifies Grosswald's conjecture (g(p) + 2)² < p for all p with ω(p − 1) = OMEGA, following Bagger's *A Note on Least Primitive Roots*. ω = 31, 32, 33 are done (ω = 31: 12.6 days on 4 Friday nodes). Its own docs: `docs/current_method.md` (full method), `docs/work_stealing.md`, `docs/checkpointing.md`, `docs/mpi.md`, `docs/elastic_pool.md`, `docs/optimisation_notes.md` (dated log), and `tex/algorithm_summary.md` (a general "hybrid sieves with domination" framework note, very relevant here).

## Pipeline

1. **Prime list** up to ⌊B / p_{ω−1}#⌋ (sieved at runtime; `MAX_PRIME_LIMIT` caps it).
2. **Support DFS** (`src/generate_supports.hpp`): iterative DFS over increasing ω-tuples of primes containing 2, lexicographic. Each frame stores the prefix product, incremental elementary symmetric polynomials of the δ-window (`delta_Q`, `delta_sop`), a bound `cor4_bound` on Qd for every leaf below, and an incremental hash. Per node:
   - minimal completion (prefix + next consecutive primes);
   - prune if its product > parent's bound (no Cor 4 evaluation);
   - else (deep enough) evaluate Cor 4 β at the minimal completion, prune if product > β;
   - store min(parent bound, β); **first child** (next consecutive prime) reuses the parent's bound with no work;
   - a prune **backtracks** (skips later siblings), since minimal completions only grow across siblings.
   - Leaves emit `LPRJob{support, Q, d_max = ⌊bound/Q⌋}`.
3. **Corollary 4** (`src/corollary4.cpp`): exact integer form, c·F^{16} with c = 4218, fixed window s (default ω − 3). Returns the largest uncovered Qd.
4. **Per support** (`src/process_support.hpp`): loop d = 1..d_max, keep d with rad(d) | Q (by dividing out support primes), p = Qd + 1, then trial division (`src/trial_division.hpp`, folded chunk remainders + Granlund–Montgomery divisibility), base-2 Fermat, least primitive root (`src/primality.cpp`: Jacobi filter for ℓ = 2, perfect-power skip, lazy power tree over the odd support primes, templated on a GMP or 3-limb Montgomery backend `src/mont3.hpp`), then the Grosswald check.
5. **Parallelism**: work stealing over **regions** (`src/work_stealing.hpp`): a region is a fixed prefix plus a sibling range [cur, base_limit) at a base depth. An idle worker posts a request in a victim's atomic slot; the victim, polling at the top of each DFS iteration, splits off the upper half of its untouched base-level siblings that survive the first checks (`split_region` + `sibling_fate`, binary search since survival is monotone in the sibling index), stepping its base depth down when needed. Termination by an atomic count of live regions. Output is bit-identical to single-threaded (DFS counters and the supports checksum).
6. **Checkpoints** (`src/checkpoint.hpp`): pause all workers at safe points, save every region as a `Task` (index path), rebuild on resume by replaying the path (`DfsStack::restore`, which re-runs the same checks). **MPI** (`src/mpi_comm.hpp`): one rank per node, rank 0 holds a task pool, coordinated checkpoints. **Pool mode** (`src/pool.hpp`): independent jobs sharing a directory of tasks with leases.
7. **Stats** (`src/stats.hpp`): thread-local `Counters` merged into a master copy; every field must be in `merge` and `for_each_field` (checkpoints). The supports checksum (sum of splitmix-style hashes) is the regression signature.

## What is problem-independent already

- `DfsStack` mechanics (`push`/`advance`/`backtrack`, regions, `Task`/`restore` by path replay, `tasks_disjoint`).
- The work-stealing protocol (`Scheduler`: request slot, mailbox, active-region count, pause/resume), checkpoint file handling, MPI and pool layers: they move index paths and never look at the mathematics, *except* through `run_region`/`split_region`/`sibling_fate`/`restore`.
- Trial division tables, 3-limb Montgomery arithmetic, Fermat test, the primitive-root power tree.
- Logging, CLI patterns, the counters + checksum regression discipline.

## Where Grosswald is hard-wired (what must be abstracted)

| Place | Coupling |
|---|---|
| `StackFrame` | Fields `delta_Q`, `delta_sop`, `cor4_bound` are Cor 4–specific. Needs a problem-defined per-node state. |
| `run_region`, `sibling_fate`, `DfsStack::restore` | The same pruning logic is written **three times** (Cor 4 window update, minimal completion loop, inherited-bound prune, Cor 4 prune, first-child reuse). Restore and split must reproduce exactly what the DFS does, so this belongs in one problem policy that all three call. |
| `config::delta_start_depth()` | Fixed window s; a dynamic split per node replaces this. |
| `corollary4_qd_bound` | Exact integer criterion returning largest uncovered Qd. Replace by a policy "largest uncovered p for this minimal completion". |
| `LPRJob` / `process_support` | Emits (support, Q, d_max) and loops d = 1..d_max. Fine for Grosswald (d_max ≤ ~35,000); **too slow here** where d_max reaches 10⁸ (see `landscape.md`): needs an S-smooth d generator. |
| `find_least_primitive_root` + Grosswald check | Verification step; we need h(p) (extra mod p² test) and the check h < p^α. |
| Leaf = depth ω − 1 | Fixed ω, full depth. We may need **cut nodes** (stop at a prefix and sieve p in an arithmetic progression, as McGown–Sorenson do) — the framework note's "depth dial". |
| `Counters` | Grosswald counters mixed with generic DFS/scheduler counters. Split into generic + problem parts. |
| Prime list limit ⌊B / p_{ω−1}#⌋ | Assumes the last prime is small enough to list; here it can be ~10⁹ (see `landscape.md`). |

The framework note (`tex/algorithm_summary.md`, "Implementation") already sketches the shape: a compile-time `Problem` policy (analytic inverse, sieve bound per node, verify), with the DFS, scheduling and certification layers unchanged and templated on it. Its soundness checklist applies here too.

## Practical notes

- Build: portable Makefile (Homebrew GMP on macOS), `-O3 -DNDEBUG` release and an asserting debug build; tools `--split-test N`, `--steal-stress`, `--dry-run` exist specifically to test region splitting and must keep counters identical.
- Hot paths reuse `static thread_local mpz_class` scratch to avoid GMP allocations.
- No test suite: correctness = comparing printed summaries/checksums across modes and thread counts. We should do better here (unit tests for the policy, the criterion evaluator and splitting).
