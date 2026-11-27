# Docs index

Project notes. Start with `plan.md` (what we are doing and in what order); the rest is background and reference.

| File | Contents |
|---|---|
| [`plan.md`](plan.md) | **Plan of record**: decisions taken, milestones (M1–M4 done; M5: α = 0.661 verified on Friday, conditional on Chen's Theorem 1.3), open questions. |
| [`distributed.md`](distributed.md) | **Distribution across nodes**: partition, static shards, the scheduler's external endpoint, transports, and the coordinator and work-stealing protocols (with why they're correct). |
| [`running.md`](running.md) | **How to run on the cluster (Friday)**: submitting, resources, checkpoints and requeueing, exit codes, and the exact expected counts and checksums per ω. |
| [`hp_search.md`](hp_search.md) | The h(p) search policy (`src/hp/policy.hpp`), the dry run and the `hp` binary: what a node stores, why it is sound, tests, measured support and candidate counts. |
| [`core.md`](core.md) | The reusable search library in `src/core`: layout, how to write a policy, how to run a search, soundness rules, test invariants. |
| [`papers.md`](papers.md) | What each paper in `papers/` gives us: Chen (inequality (2.5)), McGown–Sorenson (how they proved α = 0.661), Bagger–Punch (the modified prime sieve, Theorem 1). Exact statements, constants, and points to watch. |
| [`criterion.md`](criterion.md) | The combined criterion for h(p): Bagger–Punch Theorem 1 applied to Chen's setting, how it compares with (2.5), its monotonicity (what licenses pruning), and what "exact" evaluation means when the bound contains p^α and log p. |
| [`reference_codebase.md`](reference_codebase.md) | What `../least-primitive-roots-computation` (the Grosswald code, `lpr`) contains, which parts are problem-independent, which are tied to Grosswald / Corollary 4, and what has to change for this problem. |
| [`landscape.md`](landscape.md) | Rough floating-point numbers (scripts in `scratch/`): which ω need computation at a given α, how large p and the support primes get, and the questions these numbers raise for planning. |

## Vocabulary used throughout

- **h(p)**: the least primitive root modulo p². **g(p)**: the least primitive root modulo p.
- **Support** of p − 1: the set of distinct primes dividing p − 1, i.e. rad(p − 1). ω = ω(p − 1) is its size. Q = rad(p − 1), and p − 1 = Q·d with rad(d) | Q.
- **Split** of a support (Bagger–Punch Theorem 1): rad(p − 1) = k · p₁⋯p_{s₁} · l₁⋯l_{s₂}.
  - **Kernel** k: the small primes (Chen's e; W(k) = 2^{ω(k)}, ρ(k) = φ(k)/k).
  - **Sieving primes** pᵢ (the medium primes), giving δ = 1 − Σ 1/pᵢ.
  - **Large primes** lⱼ, giving ε = Σ 1/lⱼ. Theorem 1 needs δρ(k) > ε.
- **Domination**: S′ dominates S if, both sorted, each prime of S′ is at most the matching prime of S. The **minimal completion** of a DFS prefix is the prefix extended by the next consecutive primes; it dominates every completion.
