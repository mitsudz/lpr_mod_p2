# Running the h(p) search on a cluster (Friday)

How to run α = 0.661 for ω = 9–16 with `scripts/submit.sh` and `scripts/slurm/hp.slurm`, and how to check the results. The search itself is described in `hp_search.md`.

## 0. Before submitting

1. **Commit everything.** The job runs an exported copy of a commit (`git archive`), and the commit is compiled into the binary and into every checkpoint's fingerprint. A checkpoint is only resumed by the same commit, unless `--resume-any-commit` is given.
2. **Check locally:** `make test` (and once with GCC: `make BUILD=build/gcc CXX=g++-15 test`, because GCC's libstdc++ is stricter than clang's about `unsigned __int128`) (all programs pass), `make test-hp-checkpoint` (interrupt/resume chains of the real binary), `make core-standalone`.
3. **On the login node:** get that commit into a clone (fetch / pull yourself; the scripts never pull or push). `scripts/slurm/hp.slurm` defaults to 28 CPUs, 4 h, and the cluster's default partition and account, which works on Friday. Override any of these after `--` (below). sbatch rejects placeholder values in `#SBATCH` lines even when they are overridden, so the job file has none.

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

Already verified:
- **locally** (search, 8 threads): ω = 9, 14, 15 and 16, with largest h(p) of 283, 381, 291 and 137;
- **on Friday**, job 1497273 (26/11/26, node biol-0-0, Xeon Gold 6226R, 28 CPUs, g++ with `-march=native`, `make test` passed on the node): ω = 13. All three values match the table, 207,612,508 primes, largest h(p) 366, 0 unresolved, 0 failures, in 270 s. Output: `scratch/friday_runs/hp_test_20261126_205629/`.

In every case h = g for every prime.

**Friday throughput.** Per thread it is about the same as the M2 laptop: ω = 13 took 7,400 thread-seconds against about 6,600 estimated from the laptop. So on 28 CPUs expect roughly 30 min for ω = 10, 50 min for ω = 11 and 15 min for ω = 12.

Below 10¹⁶, McGown–Sorenson's computation covers every p (`papers.md`); ω ≤ 8 and ω ≥ 17 have no gap at α = 0.661 (`landscape.md`).

## Exit codes (`hp`, and the job's last line)

| Code | Meaning | What to do |
|---|---|---|
| 0 | Finished. For a search, every candidate was verified | Check section 3 |
| 1 | An error (message in `.err`) | Investigate |
| 2 | Refused: bad arguments, or a checkpoint that does not match (another search, another commit, damaged) | Read `.err`. `--resume-any-commit` accepts a checkpoint from another commit; use it only if the search code did not change |
| 3 | Finished but **not proven**: failures or unresolved candidates, printed in `.err` with p, its support, g and h | Investigate those p |
| 4 | Interrupted, checkpoint written | The job requeues itself, or run `resubmit.sh` |
| 5 | Interrupted, no checkpoint written | Resubmit; it restarts from the last periodic checkpoint, if any |
