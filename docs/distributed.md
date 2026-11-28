# Distribution: one search across many nodes

How `src/core` spreads a search over several machines, and why each piece is correct. The layers are independent of any problem: a problem supplies a `SearchPolicy`, an emit and a `CounterSet`, as for a single-node run, and gets all of this for free. The h(p) search is the test problem; `docs/plan.md` M6 has the milestones.

```
src/core/distribution_kernel/
  partition.hpp        cut a search into N disjoint tasks covering it exactly once
  shards.hpp           static distribution: K shard checkpoints, and their merge
  message.hpp          what ranks send each other (text wire format)
  transport.hpp        the Transport interface; InProcessTransport for tests
  strategies.hpp       how ranks find work and detect the end: coordinator, stealing
  distributed_run.hpp  the driver each rank runs, with coordinated checkpoints
src/core/parallelism_kernel/scheduler.hpp   the external endpoint (below)
src/core/mpi_kernel/mpi_transport.hpp       MpiTransport: the only file that includes <mpi.h>
```

## 0. The one idea underneath: work is a value

A `Task` (`task.hpp`) is a region of the search tree written as plain numbers: a prefix of chosen primes, a base depth, a range of sibling values, and a position. Anyone holding the policy can turn it back into a live DFS stack by **replay** (`DfsStack::restore`), and every replay is cross-checked against the original frames when that's possible.

So work can be written to a file (checkpoints), sent in a message (distribution), or split (`split_region`), all with the same representation. Because the policy is deterministic and the counters are sums (or maxima), running any set of disjoint tasks covering the search, anywhere and in any order, adds up to exactly one single-threaded run. **Every test in this layer checks precisely that:** every DFS counter, the checksum and the problem counters.

## 1. Partition (`partition.hpp`)

**Goal:** about N disjoint tasks that cover the search exactly once.

**Method:** refine regions, shallowest first, until there are enough:
- **Halving:** a region with at least two surviving siblings is cut at the middle value of the surviving block. Survivors are found by binary search, using the policy's guarantee that PruneRest is monotone across siblings.
- **Descending:** a region with exactly one surviving sibling that descends is replaced by that sibling's children.

**Why the counters stay exact:**
- Halving changes nothing about which nodes a run visits.
- Descending removes two visits from every task: the visit to the sibling itself, and the visit that prunes the next sibling. `partition` makes those visits itself and returns them in `Partition::counters`.
- So partition counters + the counters of running every task = one whole run. `test_partition` checks this for targets from 1 to 4,000.

## 2. Static shards (`shards.hpp`)

**What a shard is.** Tasks are dealt round robin into K **shard checkpoints**. These are ordinary checkpoints with zero counters (shard 0 also carries the partition's counters), and two extra fingerprint keys:
- `shard` = `i/K`;
- `shard_set` = a hash of every task of every shard.

**Running.** A shard runs like any interrupted search: `--resume shard_i.ckpt --checkpoint shard_i.ckpt`. That works in any mode, on any node size, with requeueing.

**Merging.** `merge_shards` requires:
- every shard complete;
- the same search (fingerprints equal apart from `shard`);
- one shard set;
- the indices exactly 0..K−1.

Only then does it add the counters.

**The weakness: no rebalancing.** Shards can't share work after they start. The ω = 11 run at α = 0.661, with 16 shards, 2,048 tasks and 16 CPUs each on Friday's `smp` nodes, showed this clearly:
- 11 shards finished within a couple of minutes;
- shard 6 took about 19 minutes and processed about a quarter of all 3.6·10¹⁰ candidates;
- one shard ran for over 25 minutes.

A few tasks near the top of the tree (small primes, huge subtrees) hold most of the work, and round robin can't know that. Hence the dynamic layer below.

## 3. The scheduler's external endpoint

Inside a node, workers steal from each other through per-worker request slots and mailboxes (`scheduler.hpp`). The **external endpoint** (`SchedulerOptions::external_endpoint`) lets one outside thread take part in that protocol:

| Operation | What it does |
|---|---|
| `add_task(task)` | Verifies the task by replay, counts it in the region count `active_`, then makes it visible |
| `request_donation()` | Posts a request in a worker's slot as thief number `workers`; the worker splits its own region on its own thread |
| `collect_donation(task)` | Reads the endpoint's mailbox; a donated region leaves the node, so `active_` goes down then |
| `no_more_tasks()` | Without it, an empty node keeps waiting because work may arrive; after it, the node ends when empty |

**Invariant:** `active_` counts every region on the node: held by a worker, pending, in a worker's mailbox, or in the endpoint's mailbox awaiting collection. Pausing (`remaining_tasks`) lists all of them, including the uncollected donation.

`test_endpoint` runs 2–4 schedulers joined by a mediator thread. Across all configurations, 12,600 pauses found the remaining tasks consistent every time, and every total was exact.

## 4. Messages and transports

A `Message` is a kind, three integers, some `Task`s and some integers, in a text wire format (`encode` / `decode`).

Counters travel as the values of every field (`for_each_field`). So the protocol layer never knows what a problem counts, yet rank 0 can merge every rank's counters with the problem's own `merge`.

**The `Transport` interface** asks for very little:
- `rank()`, `size()`, `send(to, bytes)`, `poll()`;
- messages between one pair of ranks arrive in the order sent, which is MPI's "non-overtaking" rule;
- delays may be arbitrary.

Both protocols' correctness arguments use exactly that guarantee and nothing more.

**`InProcessTransport`** runs every rank as a thread of one process. It can delay each message by a random time while keeping each pair in order. That's how the protocols are tested thoroughly, under ThreadSanitizer, without MPI.

**`MpiTransport`** (`mpi_kernel/mpi_transport.hpp`) is the only code that includes `<mpi.h>`:
- Only the driver thread calls MPI, so `MPI_THREAD_FUNNELED` is enough.
- `send` is `MPI_Isend`, with the buffer kept until `MPI_Test` reports it done; a message to the rank itself goes through a local queue.
- `poll` is `MPI_Iprobe(ANY_SOURCE)` followed by `MPI_Recv`. MPI's non-overtaking rule is exactly the per-pair order the protocols assume.
- Each transport works on its own duplicate of the communicator, so leftovers of one run (a late request) can't reach the next.
- `finish()`, called on every rank at the end, completes its sends while still receiving (a large message only completes once its receiver takes it), then waits at a non-blocking barrier. So no rank finalises MPI while another is still sending to it.

## 5. The driver (`distributed_run.hpp`)

Each rank calls `run_distributed<Counters>(policy, source, transport, initial, options, emit_factory)`:
1. It starts a scheduler with an external endpoint.
2. Its own thread becomes the rank's **driver**: it passes messages to the chosen strategy and calls its `step()` regularly.
3. When the strategy reports the search is over, it closes the scheduler and sends its counters to rank 0 (`FINAL`).
4. Rank 0 adds them all up, plus any starting counters (a resumed run), and returns the whole search's totals.

A strategy sees its node only through two small interfaces: `NodeControl` (the endpoint) and `Messenger` (sending). So strategies know nothing about schedulers' template types or about problems.

## 6. Strategy 1: coordinator

Rank 0 is also a coordinator with a **pool** of tasks.

**Nodes:**
- A node that's short of work sends `WORK_REQUEST` to rank 0. "Short of work" means holding nothing, or having `request_idle` idle workers for `request_delay`; at most one request is outstanding per node.
- A node reports `STATUS` (regions held, tasks received so far, idle workers) on every change, and at least every 50 ms.

**Rank 0:**
- It answers waiting nodes from the pool (`TASKS`).
- When the pool is empty, it sends `DONATE_REQUEST` to the busiest node according to the last statuses. That node splits off a region through its endpoint and sends it back (`DONATION`), or refuses (`DONATION_REFUSED`).

**Termination:** rank 0 sends `STOP` when all of these hold:
1. the pool is empty;
2. no donation is outstanding;
3. for every rank r, r's latest status says "0 regions", and its count of received tasks equals what rank 0 has issued to it.

**Why that's safe:**
- Tasks only ever move through rank 0, so condition 3 rules out tasks on their way to a node.
- A node's `DONATION` is sent before its following `STATUS`. Pairs keep their order, so by the time rank 0 reads a status of "0 regions", any donation sent earlier is already in the pool, and condition 1 catches it.
- Condition 2 covers a donation that has been asked for but not yet sent.

**Trade-off:** simple to reason about, and checkpoints can be coordinated from one place. But rank 0 handles every request, so it can become a bottleneck with very many nodes.

## 7. Strategy 2: decentralised stealing, with Dijkstra–Safra termination

Every rank behaves alike. A node short of work sends `STEAL_REQUEST` to a random other rank. That rank answers `STEAL_REPLY`, with a region split off through its endpoint, or with nothing, in which case the thief backs off for a random time and tries another rank.

**The hard part is knowing when to stop.** No rank sees the whole picture, and work may be in flight. We use the **Dijkstra–Safra token ring**:
- **Only messages carrying tasks count.** Requests and empty replies can't make an idle node busy, so they don't affect termination, and idle nodes may keep asking freely.
- **Each rank keeps a count** of tasks sent minus tasks received, and **turns black** when it receives a task.
- **A token** carrying a running total and a colour travels round the ring 0 → 1 → … → n−1 → 0. A rank passes it on only while **passive**, i.e. holding no region. It adds its count to the total, blackens the token if it's black itself, then turns white.
- **Rank 0** starts a round while passive. When the token comes back white, rank 0 is white, and total + its own count = 0, then every rank was passive when the token passed and no task is in flight. It sends `STOP`. Otherwise it starts another round.

**Why the colour is needed:** the token can pass rank i while i is passive, after which i receives a task and becomes busy again. Its count already included that task as "sent" by somebody, but rank i passed the token before receiving it. The black mark forces another round, in which the now-busy rank holds the token until it's passive again.

**Trade-off:** no central bottleneck, and requests spread evenly. The cost is the token traffic, a few rounds at the end, and a harder correctness argument. That argument is what makes this the more instructive of the two.

## 8. Coordinated checkpoints

**Goal:** one ordinary checkpoint of the whole search, taken while it runs on many ranks, and resumable on any number of ranks, or on one node without MPI.

**The difficulty** is tasks in transit: a task sent by one rank before it paused can arrive at another after that one paused. Neither rank's remaining tasks include it, so a naive snapshot loses it.

**The protocol** (the driver's, in `distributed_run.hpp`; strategies take no part except two small hooks):
1. Rank 0 sends PAUSE to every rank, itself included: every `checkpoint_interval`, or when any rank reports a stop signal.
2. On PAUSE, a rank stops running its strategy, pauses its scheduler and answers PAUSED with:
   - its remaining tasks, plus any its strategy holds outside the scheduler (the coordinator's pool: `held_tasks()`);
   - its counters;
   - for every peer, how many tasks it has sent to it and received from it.

   From then on it sends nothing, and keeps every message that arrives for after the collection.
3. Every message carries its sender's **epoch** (collections finished). A paused rank that receives a message of its own epoch knows it was sent before the sender paused, so its tasks are in transit at the cut. It copies them to rank 0 (LATE). A message of the next epoch was sent after the sender resumed, and is simply kept.
4. Rank 0 knows from the counts exactly how many tasks are in transit (the sum over pairs of sent − received), and waits for that many LATE tasks. Pairs keep their order, so every one arrives.
5. Rank 0 then holds every region exactly once. It checks they're disjoint, saves the state, and sends RESUME (each rank delivers the messages it kept, in order, and carries on) or, after a signal, EXIT.

**Why it's a consistent cut:** no rank sends anything between its pause and its resume, so every task is either in some rank's remaining tasks or in transit, and the in-transit ones are caught by step 3. A rank's counters at its pause cover exactly the work done before its remaining tasks.

**Stopping and collecting must not overlap.** A rank that has stopped never answers PAUSE, and a paused rank keeps a STOP for after the collection. So:
- rank 0 never starts a collection once it has decided to stop (`stop_decided()`);
- once rank 0 has sent PAUSE, it stops stepping its strategy at once, not only when its own PAUSE comes back through the transport. Otherwise it could decide STOP in that window. (ASan's slower timing found this: about 1 run in 5 hung before the fix, and 0 in 20 after it.)

**Hooks:** `held_tasks()` and `stop_decided()`.

**Tested by** `test_distributed`, under random message latency:
- collections every 2 or 7 ms on 2–5 ranks with both strategies, over 100 states per strategy, with tasks caught in transit;
- states resumed on 1 and on 3 ranks, every one exact;
- stop signals ending a run at a collection, then resumed, exact;
- ThreadSanitizer clean (over 3,800 collections).

`tests/mpi/checkpoint_chain_mpi.sh` does the same with the real `hp_mpi` under `mpirun`. It interrupts with SIGUSR1 and resumes with a random number of ranks, a random strategy, or plain `hp`.

## 8a. Balance reports

Rank 0's `DistributedResult::per_rank` has one `RankReport` per rank:
- `run_ns`: the rank's run time, from its start to the end of the search;
- `starved_ns`: the time with no work on the rank at all (every worker idle, nothing pending), sampled once per driver loop outside collections;
- `core`: its counters for this run, so `core.worker_idle_ns` (summed over its workers, including the wait at the end) and `core.nodes_visited` (its share of the work);
- `strategy`: its requests, refusals, donations and tasks received.

`hp_mpi` prints these as a table, plus `worker_utilisation`: busy worker time over workers × run time, over all ranks. They depend on timing, so they're not part of the summary compared between runs. `test_distributed` checks the reports add up to the merged totals.

These replace the planned `estimated_work` hook. Dynamic balancing already corrects for small donations: an idle rank asks again, and `split_region` gives away half the remaining range at the shallowest depth, usually the largest piece. The one imbalance seen (ω = 11: one shard 50 minutes, most under 7) was in static shards. If a multi-node run shows low utilisation, the table shows whether the cause is round trips (many requests and refusals) or uneven pieces.

## 9. Tests so far

| Test | What it checks |
|---|---|
| `test_partition` | partitions exact for 1–4,000 tasks; shards round-trip through files, run with checkpoints, merge exactly; refusals |
| `tests/hp/shards_check.sh` | the `hp` binary: shards with one interrupted and resumed, merged result equal to one run, refusals |
| `test_endpoint` | 2–4 schedulers plus a mediator: exact; pause consistency including uncollected donations; TSan clean |
| `test_distributed` | both strategies, 1–5 ranks, 1–3 workers each, with and without random latency: exact; start counters added; TSan clean |
| `test_hp_distributed` | the real h(p) search through both strategies on 2–4 ranks: exact |
| `test_mpi_transport` (mpirun, 2–4 ranks) | 10⁴ messages per pair, up to 20 KB (eager and rendezvous), complete and in order; consecutive transports isolated |
| `test_mpi_distributed` (mpirun, 2–4 ranks) | the toy search and the h(p) search over MPI, both strategies, 1–3 workers: exact |
| `checkpoint_chain_mpi.sh` | `hp_mpi` interrupted and resumed across rank counts, strategies and plain `hp`: final summary equals one run |

## 10. Next

- **Friday:** ω = 11 with `hp_mpi` on 4 `smp` nodes, both strategies, compared bit for bit with the single-node run (`scripts/slurm/hp_mpi.slurm`).
- **Judge the balance from the Friday run's per-rank table** (§8a) before changing how work is donated.

Note on local timing: the Open MPI in `/usr/local` on the development Mac is an x86-64 build, so `hp_mpi` there runs under Rosetta, about 3.6× slower than the native `hp`. Local MPI runs check correctness only.
