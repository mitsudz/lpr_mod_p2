# Running the h(p) search on a cluster (Friday)

How to run α = 0.661 for ω = 9–16 with `scripts/submit.sh` and `scripts/slurm/hp.slurm`, and how to check the results. The search itself is described in `hp_search.md`.

## 0. Before submitting

1. **Commit everything.** The job runs an exported copy of a commit (`git archive`), and the commit is compiled into the binary and into every checkpoint's fingerprint. A checkpoint is only resumed by the same commit, unless `--resume-any-commit` is given.
2. **Check locally:** `make test` (and once with GCC: `make BUILD=build/gcc CXX=g++-15 test`, because GCC's libstdc++ is stricter than clang's about `unsigned __int128`) (all programs pass), `make test-hp-checkpoint` (interrupt/resume chains of the real binary), `make core-standalone`.
3. **On the login node:** get that commit into a clone (fetch / pull yourself; the scripts never pull or push). `scripts/slurm/hp.slurm` defaults to partition `general` (1-day limit), 28 CPUs and 4 h. Friday's default partition, `debug`, has a 1 h limit. Override any of these after `--` (below). sbatch rejects placeholder values in `#SBATCH` lines even when they are overridden, so the job file has none.

## 1. A first, short job

```bash
scripts/submit.sh -n check -a "--omega 16 --alpha 0.661" --test -- --cpus-per-task=8 --time=00:30:00
```

- `--test` runs `make test` with the node's compiler before building, which takes a few minutes. A compiler that miscompiles the arithmetic would invalidate everything, so do this once per compiler or node type.
- The job builds `build/release/hp` with `-march=native` (`scripts/slurm/build_hp.sh`: clang++ first, then g++).
- It writes `hp_<jobid>.out` and `.err` in the run directory, `$HP_RUN_ROOT` (default `~/hp_runs`)`/check_<date>_<commit>/`.
- ω = 16 takes under a second. Its output must match the table in section 3.

## 2. The runs

One job per ω:

```bash
for w in 9 10 11 12 13 14 15 16; do
    scripts/submit.sh -n a661_w$w -a "--omega $w --alpha 0.661" -- --cpus-per-task=<C> --time=<T>
done
```

**Cost**, from the local dry runs and searches (M2 laptop, 8 threads). Verification costs about 2 µs per candidate per thread for p < 2⁶³ (ω = 9–12) and about 3.5 µs above (ω = 13–16). The DFS cost is the dry-run time.

| ω | candidates | verification (core-hours) | DFS (core-hours) | total, roughly |
|---|---|---|---|---|
| 9 | 5.1·10⁸ | 0.3 | 0.02 | 0.3 |
| 10 | 2.55·10¹⁰ | 14 | 0.6 | 15 |
| 11 | 3.64·10¹⁰ | 20 | 3 | 23 |
| 12 | 9.9·10⁹ | 5.5 | 1.8 | 7 |
| 13 | 1.4·10⁹ | 1.4 | 0.5 | 2 |
| 14 | 1.1·10⁸ | 0.1 | 0.07 | 0.2 |
| 15, 16 | 3.7·10⁶ | — | — | < 0.01 |

**Total: about 50 core-hours.**
- ω = 10 and 11 on a 32–48-core node take about 30–60 min each; ω = 12 about 15 min; the others a few minutes.
- A `--time` of 2–4 h is ample. If a job does hit its limit, it checkpoints 5 minutes before (`--signal=TERM@300`) and requeues itself.

**Checkpoints:**
- `hp.ckpt` in the run directory, every 10 min (`HP_CHECKPOINT_INTERVAL`), at a stop signal, and at the end (marked `complete 1`).
- **Requeueing:** a job stopped with exit 4 requeues itself, up to `HP_MAX_RUNS` (default 20) runs. With `HP_REQUEUE=0`, or after that, run `resubmit.sh` in the run directory. Extra sbatch options can be passed to it, e.g. `./resubmit.sh --time=08:00:00`.
- Resuming works with any thread count, so a resubmission may ask for a different node size.

**Progress:** a `progress:` line in `hp_<jobid>.err` every 5 min (`HP_PROGRESS`), with candidates, primes, unresolved and failures so far.

## 3. Checking the results

A run has **proven its ω** when all of these hold:
- the job printed `RESULT: every candidate verified: h(p) < p^alpha for every p with omega(p - 1) = ω above the floor` and hp exited 0;
- `unresolved 0` and `failures 0`;
- `supports`, `candidates` and `checksum` are exactly the values below.

Those values come from the local dry runs. The candidate set and the DFS do not depend on threads, segments, the trial-division range or the root limit, so any difference means something is wrong.

| ω | supports | candidates | checksum |
|---|---|---|---|
| 9 | 391,520,783 | 511,284,587 | `0x74cb0eb6b10361bf` |
| 10 | 10,786,746,887 | 25,473,212,122 | `0xdafbbf50f69dea5a` |
| 11 | 10,744,134,163 | 36,353,584,381 | `0xbff9424279fa728f` |
| 12 | 2,775,567,626 | 9,939,881,043 | `0xd93c225bf734f134` |
| 13 | 437,434,080 | 1,396,276,769 | `0xd2325f011582d53b` |
| 14 | 40,902,485 | 109,842,145 | `0xc9f9198f2fa7d2e6` |
| 15 | 1,831,081 | 3,705,697 | `0xe38ac82e3a31c039` |
| 16 | 13,980 | 18,395 | `0x0917552bf9ec94fb` |

### Results: α = 0.661 is complete (26/11/26)

Every ω = 9–16 has been searched. Each run printed `RESULT: every candidate verified`, matched its expected supports, candidates and checksum exactly, and had 0 unresolved and 0 failures. Every Friday job first ran `make test` on its node (all 9 programs passed) and built with g++ and `-march=native`.

| ω | Where | Job | Commit | Primes verified | Largest h(p) | Time |
|---|---|---|---|---|---|---|
| 9 | Friday biol-0-0, `debug`, 32 CPUs | 1497302 | `7956d4c` | 79,051,480 | 283 | 47 s |
| 10 | Friday biol-0-0, `general`, 32 CPUs | 1497281 | `7956d4c` | 3,786,986,547 | 367 | 36 min |
| 11 | Friday biol-0-0, `general`, 32 CPUs | 1497282 | `7956d4c` | 5,308,103,709 | 355 | 62 min |
| 12 | Friday safs-2-0, `debug`, 32 CPUs | 1497299 | `7956d4c` | 1,464,049,152 | 358 | 21 min |
| 13 | Friday biol-0-0, `debug`, 28 CPUs | 1497273 | test copy (`bee3ee4`, uncommitted) | 207,612,508 | 366 | 4.5 min |
| 14 | Friday biol-0-0, `debug`, 32 CPUs | 1497303 | `7956d4c` | 16,436,194 | 381 | 33 s |
| 15 | Friday biol-0-4, `debug`, 32 CPUs | 1497304 | `7956d4c` | 556,416 | 291 | 2 s |
| 16 | Friday biol-0-5, `debug`, 32 CPUs | 1497305 | `7956d4c` | 2,773 | 137 | 0.1 s |

- **In total, 10,862,798,779 primes were verified, with h(p) = g(p) for every one.** The largest h(p) anywhere is 381, while p^0.661 ≥ 3.8·10¹⁰ in this range.
- **Outputs:** `scratch/friday_runs/a661_w{10,11,12}_20261126_213832_7956d4c7836f/` and `scratch/friday_runs/hp_test_20261126_205629/`. On Friday the run directories are under `~/hp_runs/`.
- **Single commit:** every ω except 13 ran on Friday under `7956d4c`. ω = 9, 14, 15 and 16 were first run on the laptop (identical results), then rerun on Friday (jobs 1497302–1497305). ω = 13 ran from the uncommitted test copy (`bee3ee4`), which differs from `7956d4c` only in the build and job scripts and the 128-bit `countl_zero` fix. Rerunning it under `7956d4c` takes about 5 minutes if wanted.
- **Run directories:** `scratch/friday_runs/a661_w{9,14,15,16}_20261126_235418_7956d4c7836f/` for the reruns.

**Friday throughput.** Per thread it is about the same as the M2 laptop. ω = 11 processed about 9.8·10⁶ candidates per second on 32 CPUs. Friday's default partition `debug` (1 h limit) usually has the most idle CPUs and suits jobs under about 45 minutes. `general` (1 day) can queue for a 32-CPU slot, so 16–28 CPUs spread better there.

**What is proven.** Together with the certified result that no other ω needs a search (`criterion.md` §7) and McGown–Sorenson's exhaustive table below 10¹⁶ (`papers.md`), this gives **h(p) < p^0.661 for every odd prime p, conditional on Chen's Theorem 1.3**, which is exactly the status of McGown–Sorenson's result (`criterion.md` §8). p = 2 is excluded: h(2) = 3.

Below 10¹⁶, McGown–Sorenson's computation covers every p (`papers.md`). ω ≤ 8 and ω ≥ 17 need no search at α = 0.661, certified in `criterion.md` §7.

## Multi-node runs (`hp_mpi`)

`make hp-mpi` builds `build/release/hp_mpi` (needs `mpicxx`). It takes every `hp` option, plus:
- `--mpi`: one search across every MPI rank (one rank per node), `--threads` workers on each;
- `--strategy coordinator|stealing` (`docs/distributed.md` §6–7);
- `--checkpoint` / `--resume`: rank 0 collects a consistent state of all ranks and writes an ordinary checkpoint, which resumes with any number of ranks, or with plain `hp`.

After the summary, `hp_mpi` prints a `per rank:` table and a `worker_utilisation` line (`docs/distributed.md` §8a). The table's columns are seconds, % starved (no work at all), % worker idle, % of nodes visited, tasks in, donated, requests and refused. These depend on timing and are not part of the compared summary.

On Friday: `HP_JOB=scripts/slurm/hp_mpi.slurm scripts/submit.sh -a "--omega 11 --alpha 0.661" -- --nodes=4 --cpus-per-task=16`, with `HP_MPI_MODULE` set if Open MPI comes from a module. The job starts the ranks with `srun`; set `HP_LAUNCH=mpirun` if the cluster's MPI isn't built with Slurm support.

## Exit codes (`hp`, and the job's last line)

| Code | Meaning | What to do |
|---|---|---|
| 0 | Finished. For a search, every candidate was verified | Check section 3 |
| 1 | An error (message in `.err`) | Investigate |
| 2 | Refused: bad arguments, or a checkpoint that does not match (another search, another commit, damaged) | Read `.err`. `--resume-any-commit` accepts a checkpoint from another commit; use it only if the search code did not change |
| 3 | Finished but **not proven**: failures or unresolved candidates, printed in `.err` with p, its support, g and h | Investigate those p |
| 4 | Interrupted, checkpoint written | The job requeues itself, or run `resubmit.sh` |
| 5 | Interrupted, no checkpoint written | Resubmit; it restarts from the last periodic checkpoint, if any |
