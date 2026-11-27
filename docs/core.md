# `src/core`: the reusable search infrastructure

`src/core` is a header-only C++20 library with **no dependencies beyond the standard library** (and POSIX `open`/`fsync` for durable checkpoint writes). It can be copied into another project unchanged (`make core-standalone` checks this). Everything is in `namespace dfscore`. Includes inside it are relative, so the directory can live anywhere.

It provides a domination-pruned depth-first search over increasing tuples of primes, the region splitting and work stealing that parallelise it, and the arithmetic side of the Bagger–Punch modified prime sieve. A problem plugs in through one policy type. Ported and generalised from `../least-primitive-roots-computation` (`lpr`); see `docs/reference_codebase.md`.

## Layout

| File | Contents |
|---|---|
| `policy.hpp` | `SearchPolicy` concept, `Verdict`, `Expansion`, `EmitFor` |
| `task.hpp` | `Task` (a region plus position, as prime values), `tasks_disjoint`, `to_text` / `from_text` |
| `dfs.hpp` | `DfsStack<P>` (`run_region`, `restore`, `task`, `load`, `sibling_fate`), `Region`, `run_single`, `run_tasks` |
| `modified_sieve.hpp` | `SieveNumber` concept, `SplitShape`, `SplitWindow`, `UnknownLarge`, `SplitStrategy` (fixed / window / local), `SplitEvaluator`, `choose_split`, `for_each_positional_split`, `sieve_threshold` |
| `arithmetic_kernel/dyadic.hpp` | `Dyadic` (certified integer-only interval arithmetic), `log2_of_integer`, `log2`, `pi_bounds`, `ln2_bounds`, `integer_root` |
| `arithmetic_kernel/det_math.hpp` | `det::log`, `det::log2`, `det::exp2`, `det::pow` in double, from IEEE basic operations only, so they give the same bits on every machine (for doubles that steer a search) |
| `arithmetic_kernel/montgomery.hpp` | `Montgomery<N>`: fixed-width Montgomery arithmetic mod an odd n < 2^(64N) (CIOS; canonical values; setup without division; `from_small`, `power`, `power_of_two`) |
| `arithmetic_kernel/trial_division.hpp` | `TrialDivision`: trial division of up to 3-limb integers by every prime in a range (Granlund–Montgomery test, chunk remainders by folding; ported from lpr) |
| `arithmetic_kernel/primitive_root.hpp` | `PrimitiveRootSearch` (least primitive root mod n with a known factorisation of n − 1, with a Lucas primality proof; lazy power tree; `euler_base_2` pretest; Miller–Rabin witness), `OddPrimeTree`, `jacobi`, `jacobi_small`, `mod_small` |
| `arithmetic_kernel/smooth.hpp` | `for_each_smooth`, `count_smooth`: the integers in a range built from a given set of primes |
| `arithmetic_kernel/primes.hpp` | `is_prime_u64` (deterministic Miller–Rabin), `primes_up_to`, `PrimeSource`, `PrimeCursor` |
| `parallelism_kernel/split.hpp` | `split_region`, `run_split_test` |
| `parallelism_kernel/scheduler.hpp` | `Scheduler<P, Problem, EmitFactory>` (`run`, `pause`, `remaining_tasks`, `resume`, `abandon`), `SchedulerOptions`, `make_scheduler` |
| `parallelism_kernel/run_control.hpp` | `run_controlled`: a run with periodic checkpoints, progress reports and clean stops on signals; `ControlOptions`, `RunResult`, `RunStatus`, `Progress`, `stop_signals` |
| `misc_tooling/checkpoint.hpp` | `Checkpoint<Problem>` (format, `Fingerprint`, segments, elapsed time, every counter, tasks), `serialize` / `parse` (strict, checksummed), `load`, `write_atomic`, `check_writable`, `fingerprint_differences` |
| `misc_tooling/hash.hpp` | `mix64`, `extend_hash`, `prefix_hash` (checksum; compatible with `lpr`'s support hash) |
| `misc_tooling/counters.hpp` | `CoreCounters`, `CounterSet` concept, `add_fields`, `NoCounters`, `RunStats`, `LocalStats` |
| `mpi_kernel/` | Empty for now (multi-node, if a single node is ever too slow) |

## Writing a policy

```cpp
struct MyPolicy {
    struct Node { /* state of a prefix; copyable, default-constructible, == */ };
    static constexpr std::size_t max_depth = 40;          // stack capacity

    std::size_t depth_limit() const;                      // primes in a complete tuple
    Node root() const;                                    // the empty prefix
    std::uint64_t first_choice(const Node&, std::size_t depth, std::uint64_t previous_prime) const; // usually previous + 1
    std::uint64_t max_choice(const Node&, std::size_t depth) const;  // exclusive bound, or dfscore::UNBOUNDED
    dfscore::Expansion expand(const Node& parent, std::size_t depth, std::uint64_t prime, Node& child) const;
};
```

`expand` is the only place problem logic lives. It returns a `Verdict` and a small `kind` tag (< 16, counted in `CoreCounters::expansions_by_kind`, e.g. "first child reused", "criterion evaluated"):

| Verdict | Meaning |
|---|---|
| `Descend` | Go into this child (not allowed at depth `depth_limit() - 1`) |
| `Emit` | Hand the child to the emit callable and do not descend: a leaf, or a "cut" node handled by the problem |
| `PruneRest` | Neither this child nor any later sibling needs visiting (backtrack) |
| `Skip` | Only this sibling is discarded |

The emit callable is called as `emit(const Node& child, std::span<const std::uint64_t> primes)`.

### Soundness rules (a violation silently loses work)

1. **PruneRest is monotone across siblings.** Once a sibling returns PruneRest, every larger sibling would too. Splitting finds survivors by searching on this.
2. **Prune checks come before skip checks.** A sibling at or after the first PruneRest sibling must return PruneRest, never Skip.
3. **expand is deterministic.** It depends only on its arguments and the policy's immutable configuration. It is called from several threads, and again during replay and splitting.
4. **Node equality must be meaningful.** Replayed frames are compared with live ones to cross-check every handover and snapshot.
5. **Floating point may only decide not to prune.** Certify each prune exactly. The core does not check this; it is the policy's job.

### Performance notes

- `PrimeSource::next_prime_at_least` and `is_prime` are binary searches below the table limit (default 2²⁴), but Miller–Rabin above it. Do not call them per leaf on a level that runs beyond the table: the toy test became about 150× slower that way. Sibling iteration itself uses a segmented-sieve `PrimeCursor` per frame and is cheap (about 20 ns per leaf in the wide toy test).
- `Node` is copied when a region is handed to another worker and when the stack is replayed, but not per node visited. `expand` writes into an existing `child` object, so a policy holding big-number types can reuse their storage.

## Running a search

```cpp
dfscore::PrimeSource source;                 // shared, read-only
MyPolicy policy{/* ... */};

// Single-threaded
dfscore::CoreCounters counters;
MyEmit emit{/* ... */};
dfscore::run_single(policy, source, emit, counters);

// Work stealing
dfscore::RunStats<MyCounters> stats;          // MyCounters satisfies CounterSet
dfscore::SchedulerOptions options;
options.workers = 8;
auto scheduler = dfscore::make_scheduler(policy, source, options,
                                         {dfscore::DfsStack<MyPolicy>::root_task(policy)}, stats,
                                         [](unsigned worker, MyCounters& counters) { return MyEmit{&counters}; });
scheduler->run();
auto [core, mine] = stats.snapshot();
```

The emit factory is called once per worker, with that worker's private problem counters. Workers publish their counters into `RunStats` at most once per `publish_interval`, at every pause, and when they exit.

### Controlled runs: checkpoints, signals, resuming

`run_controlled` wraps the scheduler for production runs. The calling thread coordinates, and the run starts from a `Checkpoint` (the root task for a fresh run, or a loaded file):

```cpp
dfscore::stop_signals::install();                 // SIGTERM / SIGINT / SIGUSR1 request a clean stop

dfscore::Checkpoint<MyCounters> start;
start.format = "my-checkpoint";                   // One word, checked on load
start.fingerprint.set("omega", "10");             // Everything that determines the results
start.tasks = {dfscore::DfsStack<MyPolicy>::root_task(policy)};
// ... or resume: start.format = "my-checkpoint"; dfscore::load("run.ckpt", start, error),
//     then compare dfscore::fingerprint_differences(start.fingerprint, mine)

dfscore::ControlOptions control;
control.scheduler.workers = 32;
control.checkpoint_path = "run.ckpt";             // Empty: no files
control.checkpoint_interval = std::chrono::minutes(10);
control.progress_interval = std::chrono::minutes(5);

auto result = dfscore::run_controlled(policy, source, start, control,
    [](unsigned, MyCounters& c) { return MyEmit{&c}; },
    [](const dfscore::Progress<MyCounters>& p) { /* log p.core, p.problem, p.elapsed_seconds */ });
// result.status: Complete (a final checkpoint marked complete was written),
// Interrupted (a stop request arrived; the checkpoint holds exactly the remaining work),
// or InterruptedUnsaved. result.core / result.problem cover all segments so far.
```

- **Periodic checkpoints.** Pause the workers, collect `remaining_tasks()` (each replayed and cross-checked against the live frames, counted against the live regions, and checked for disjointness), snapshot the statistics, write atomically, resume. A failed write only adds a warning; the previous file stays valid.
- **On a stop request.** The same, then `Scheduler::abandon()`: the workers leave their regions and exit, and the function returns `Interrupted`. If the search is already finishing, it completes normally instead.
- **The file** (`checkpoint.hpp`) is text in a fixed order:
  - the format name and version;
  - the fingerprint (problem-chosen key/value words);
  - segments, elapsed seconds and `complete`;
  - every `CoreCounters` field and every problem counter by name (`for_each_field`);
  - the tasks, as values;
  - an FNV-1a checksum line.

  The parser is strict, so truncated, edited or foreign files are rejected. `write_atomic` writes a temporary file, fsyncs it, reads it back and re-parses it, renames it over the old file, and fsyncs the directory.
- **What resuming guarantees.** Resuming in any mode and with any thread count gives the statistics of an uninterrupted run exactly. `tests/core/test_checkpoint.cpp` checks this with chains of random interrupts.

**Pausing.** From another thread, `pause(timeout)` stops every worker at a safe point. Then `remaining_tasks(tasks, error)` lists the remaining work as `Task`s, each replayed and cross-checked, and checked for disjointness; finally `resume()`. While paused, the `RunStats` cover exactly the work before those tasks. So the stats plus `run_tasks(remaining)` equal the full search. Checkpoint files will be built on this.

## Invariants the tests enforce (`tests/core/`)

- Emitted tuples, the checksum and every DFS counter (`CoreCounters::same_search_as`) are identical to a brute-force enumeration and across these modes:
  - single-threaded;
  - the split test (splitting every 1, 7, 1000 or 100000 iterations, LIFO and FIFO);
  - the scheduler with 1, 2 or 8 workers, with and without steal stress, and with splitting limited to shallow base depths.
- Every search position restores by replay to identical frames, and round-trips through text.
- At every pause, the stats so far plus a single-threaded run of the remaining tasks equal the whole search.
- The modified-sieve quantities equal a direct evaluation of BP Theorem 1. The s₂ = 0 case equals Corollary 8. Unknown large primes behave as stated. A fixed positional split's N/D never increases under domination.
- Checkpoints round-trip exactly. Damaged, truncated, edited or foreign files are refused. Periodic checkpoints do not change results, and the final checkpoint is complete. Six chains of runs stopped at random moments (48 runs, with 1–8 threads) each end with exactly the uninterrupted statistics (`test_checkpoint`).
- `make test-asan` (ASan + UBSan) and `make test-tsan` run clean, and `make core-standalone` compiles every header from a copy outside the project.

## The modified sieve: choosing a split

Every admissible split (s₁ ≥ 1, D > 0) of Bagger–Punch Theorem 1 gives a valid criterion. So the split choice only affects how much is pruned, never soundness, and it need not be exhaustive.

```cpp
dfscore::SplitEvaluator<double> screen;            // reusable: reset() per support, evaluate(shape) is O(1)
screen.reset(support_primes, dfscore::UnknownLarge{/*count*/ 0, /*lower_bound*/ 0});

auto fixed  = dfscore::SplitStrategy::fixed({/*kernel*/ 2, /*large*/ 0});          // 1 evaluation
auto window = dfscore::SplitStrategy::all_in({/*kernel*/ 1, 4, /*large*/ 0, 2});    // every shape in the ranges
auto local  = dfscore::SplitStrategy::local(parent_shape, {0, 6, 0, 3});           // hill-climb from parent_shape

std::size_t evaluations;
auto best = dfscore::choose_split(screen, local, &evaluations);  // minimises N/D; or pass a custom score
// Certify only the chosen shape:
dfscore::SplitEvaluator<dfscore::Dyadic> certify(support_primes);
auto certified = certify.evaluate(best->shape);  // D and N as certified intervals; nullopt unless D is certainly > 0
```

The local search moves one step in kernel size and/or large count (including moving one prime between the kernel and the large set) while the score improves.
- On random supports from (2, 0) with kernel ≤ 6 and large ≤ 3, it found the window's optimum in 92% of trials, using about 15 evaluations instead of about 100.
- It can stop at a local optimum; that costs only pruning strength.
- Seeding it with the parent node's shape should make it cheaper still in a DFS.

## Certified arithmetic: `Dyadic`

A `Dyadic` is an interval [lower, upper] with both ends m / 2⁶⁴, with m a signed 128-bit integer, so magnitudes stay below 2⁶³ and the absolute resolution is 2⁻⁶⁴.
- Every operation rounds its lower end down and its upper end up, so the true value always lies inside.
- `a < b` means *certainly* less (`a.upper < b.lower`), and `certainly_positive()` is lower > 0. A decision taken on Dyadic values is therefore always correct; rounding can only make a test give up.
- Overflow throws `std::overflow_error`. Dividing by an interval that is not certainly positive throws `std::domain_error`.
- It satisfies `SieveNumber`, so the sieve quantities can be computed in it directly.

Also in `dyadic.hpp`:
- `log2_of_integer(n)` for n up to 128 bits, and `log2(x)` for a certainly positive `Dyadic`. Both are computed bit by bit (normalise, square, read off a bit) with directed rounding, and are within a few 2⁻⁶⁴ of the truth.
- `pi_bounds()` and `ln2_bounds()`: one-ulp intervals.
- `integer_root(n, k)` = ⌊n^{1/k}⌋ for 128-bit n.

Costs on an M2 (release build):
- one multiply + add + three integer divisions ≈ 60 ns;
- `log2` of a 54-bit integer ≈ 630 ns;
- resetting a `SplitEvaluator<Dyadic>` for a 16-prime support and evaluating one shape ≈ 0.8 µs, against 0.04 µs in `double`.

Dividing by an exact integer (a prime) has a fast path. Dividing by a general interval uses a 192-bit long division and is much slower, so avoid it in hot paths. The intended pattern is to screen in `double` and certify only decisions.

Tests check every operation's result against exact rationals (`tests/core/exact_rational.hpp`). Floating-point references cannot check 2⁻⁶⁴ intervals: `long double` has only 53 bits on Apple silicon. `log2`, π and ln 2 are checked against 80-digit references (`scratch/dyadic_reference.py`).

## Deterministic doubles (`arithmetic_kernel/det_math.hpp`)

**Why it exists.** When doubles only *steer* a search, for example choosing which point a certified test is tried at, every result stays correct, but two machines whose doubles differ in the last bit certify different points, so they visit or check slightly different things. The C library's `log`/`exp`/`pow` are only accurate to about 1 ulp, and glibc picks FMA or non-FMA code at run time, so this does happen across CPUs. (The sharded ω = 11 run was one candidate short of the single-node run for exactly this reason.)

**What it guarantees.** `det::log`, `det::log2`, `det::exp2` and `det::pow` use only operations IEEE-754 defines exactly (+ − × ÷, `frexp`, `ldexp`, `floor`), in a fixed order with one operation per statement. They give the same bits on every IEEE-754 machine, provided nothing fuses a multiply and an add: the build uses `-ffp-contract=off`, so the code that *uses* the results doesn't fuse either. Accuracy is within 3 ulp (pow: about 1.3 ulp per unit of |y log₂ x|).

**How it's checked.**
- `test_det_math` compares against the C library on 10⁶ random inputs.
- It also checks a golden table of exact output bits. A build that fuses multiply-adds (e.g. `-ffp-contract=fast`) fails it, so a differing machine is caught at build time, including in `scripts/slurm/build_hp.sh`, which runs the tests first.
- `make test` also greps the search path for C-library `log`/`exp`/`pow`.

## Not yet in the core

MPI and pool mode (`mpi_kernel/`), to be added only if a single node is too slow for some run. Logging is left to the problem: `run_controlled` hands it a `Progress` snapshot.

## Arithmetic for verification (`arithmetic_kernel/`)

These are the pieces a "least primitive root over a known factorisation" problem needs (the h(p) search here, and the Grosswald search in `lpr`):

- **`Montgomery<N>`**: N-word Montgomery arithmetic modulo an odd n < 2^(64N).
  - Products use CIOS; a one-word modulus below 2⁶³ has short paths for multiply, add and subtract.
  - Values are kept canonical, so equal residues have equal words.
  - Setup needs no division and no R² mod n: the form of 1 comes from doubling, and `from_small` uses double-and-add from v's top bit.
  - `power` is a left-to-right sliding window over odd powers, with the window size chosen by the exponent's length. `power_of_two` uses doublings instead of multiplications.
  - Measured on an M2: one one-word multiply ≈ 4.5 ns, one 56-bit power ≈ 340 ns.
- **`TrialDivision`**: lpr's table, passed in explicitly instead of held in a global. It tests numbers of up to 3 words using chunk remainders by folding, and the Granlund–Montgomery divisibility test per prime.
- **`PrimitiveRootSearch`**: the least primitive root g of n given every odd prime of n − 1 (an `OddPrimeTree`), proving n prime on the way.
  - Primality is Lucas's test with a base per prime. q = 2 is settled by base 2 when `euler_base_2` gives −1, otherwise by g. The odd q are settled by g, with g^(n−1) = 1 checked from the first leaf.
  - The tree is lpr's lazy power tree: left to right, stopping at the first leaf equal to 1.
  - `accept(g)` can reject a primitive root so the search continues to the next one (h(p) uses it for the mod p² condition).
  - `find_with_cofactor` takes a known (n − 1)/∏q and saves a 128-bit division.
  - `jacobi_small` uses 64-bit steps after one reduction.
  - Every "composite" answer is proven: by Jacobi (g/n) = 0, a failed Euler or Fermat condition, or a Miller–Rabin witness.
- **`for_each_smooth` / `count_smooth`**: the candidates d of a support, by recursion from the largest prime.
