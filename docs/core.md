# `src/core`: the reusable search infrastructure

`src/core` is a header-only C++20 library with **no dependencies beyond the standard library**. It can be copied into another project unchanged (`make core-standalone` checks this). Everything is in `namespace dfscore`. Includes inside it are relative, so the directory can live anywhere.

It provides a domination-pruned depth-first search over increasing tuples of primes, the region splitting and work stealing that parallelise it, and the arithmetic side of the Bagger–Punch modified prime sieve. A problem plugs in through one policy type. Ported and generalised from `../least-primitive-roots-computation` (`lpr`); see `docs/reference_codebase.md`.

## Layout

| File | Contents |
|---|---|
| `policy.hpp` | `SearchPolicy` concept, `Verdict`, `Expansion`, `EmitFor` |
| `task.hpp` | `Task` (a region plus position, as prime values), `tasks_disjoint`, `to_text` / `from_text` |
| `dfs.hpp` | `DfsStack<P>` (`run_region`, `restore`, `task`, `load`, `sibling_fate`), `Region`, `run_single`, `run_tasks` |
| `modified_sieve.hpp` | `SieveNumber` concept, `SplitShape`, `SplitWindow`, `UnknownLarge`, `SplitStrategy` (fixed / window / local), `SplitEvaluator`, `choose_split`, `for_each_positional_split`, `sieve_threshold` |
| `arithmetic_kernel/dyadic.hpp` | `Dyadic` (certified integer-only interval arithmetic), `log2_of_integer`, `log2`, `pi_bounds`, `ln2_bounds`, `integer_root` |
| `arithmetic_kernel/primes.hpp` | `is_prime_u64` (deterministic Miller–Rabin), `primes_up_to`, `PrimeSource`, `PrimeCursor` |
| `parallelism_kernel/split.hpp` | `split_region`, `run_split_test` |
| `parallelism_kernel/scheduler.hpp` | `Scheduler<P, Problem, EmitFactory>`, `SchedulerOptions`, `make_scheduler` |
| `misc_tooling/hash.hpp` | `mix64`, `extend_hash`, `prefix_hash` (checksum; compatible with `lpr`'s support hash) |
| `misc_tooling/counters.hpp` | `CoreCounters`, `CounterSet` concept, `add_fields`, `NoCounters`, `RunStats`, `LocalStats` |
| `mpi_kernel/` | Empty for now (multi-node, later) |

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

**Pausing.** From another thread, `pause(timeout)` stops every worker at a safe point. Then `remaining_tasks(tasks, error)` lists the remaining work as `Task`s, each replayed and cross-checked, and checked for disjointness; finally `resume()`. While paused, the `RunStats` cover exactly the work before those tasks. So the stats plus `run_tasks(remaining)` equal the full search. Checkpoint files will be built on this.

## Invariants the tests enforce (`tests/core/`)

- Emitted tuples, the checksum and every DFS counter (`CoreCounters::same_search_as`) are identical to a brute-force enumeration and across these modes:
  - single-threaded;
  - the split test (splitting every 1, 7, 1000 or 100000 iterations, LIFO and FIFO);
  - the scheduler with 1, 2 or 8 workers, with and without steal stress, and with splitting limited to shallow base depths.
- Every search position restores by replay to identical frames, and round-trips through text.
- At every pause, the stats so far plus a single-threaded run of the remaining tasks equal the whole search.
- The modified-sieve quantities equal a direct evaluation of BP Theorem 1. The s₂ = 0 case equals Corollary 8. Unknown large primes behave as stated. A fixed positional split's N/D never increases under domination.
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

## Not yet in the core

Checkpoint files, the progress monitor and logging, MPI and pool mode (`mpi_kernel/`), and fixed-width Montgomery arithmetic and trial division (`arithmetic_kernel/`). Each is to be added as needed by the h(p) search.
