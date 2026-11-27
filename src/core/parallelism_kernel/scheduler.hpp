/**
 * scheduler.hpp: the parallel search on one node, by work stealing.
 *
 * Every thread is a worker: it runs the DFS on its own region of the tree and
 * handles its own emitted nodes inline (through its own emit object, made by
 * the caller's EmitFactory). There is no producer or queue. A worker whose
 * region is finished asks a random other worker for work; that victim splits
 * its own region (split_region) and hands the split-off part over.
 *
 * Protocol (only a worker's own thread ever touches its DfsStack):
 *  - each worker has an atomic `request` slot (a thief's id, or -1) and a
 *    mailbox (a Region plus an atomic state EMPTY / FILLED / REFUSED);
 *  - a victim polls its slot at the top of every DFS iteration; if a thief is
 *    waiting, it takes the request (exchange to -1) and answers: on a split it
 *    increments active_ first, writes the region, then stores FILLED (release);
 *    otherwise it stores REFUSED;
 *  - a thief posts a request with a CAS on the victim's slot and waits for the
 *    answer, answering requests to itself with REFUSED meanwhile (otherwise two
 *    idle workers asking each other would wait forever);
 *  - active_ counts regions that exist: held by a worker, being handed over, or
 *    pending (a task not yet taken). It reaches 0 only when no region exists,
 *    and then every worker exits. A thief waiting when active_ reaches 0
 *    withdraws its request with a CAS; if that fails the victim has already
 *    taken it and will answer.
 *
 * Pausing (for checkpoints and consistent snapshots): pause() asks every worker
 * to stop at a safe point (a busy worker between DFS nodes, an idle one in its
 * steal loop). A stopping worker first publishes its statistics, so while all
 * are stopped the RunStats cover exactly the work before their positions.
 * remaining_tasks() then lists every region as a Task (each verified by replay
 * against the live frames), and resume() lets the workers continue, or
 * abandon() ends the run there (after the tasks are saved, e.g. on a signal).
 *
 * External endpoint (SchedulerOptions::external_endpoint; for moving work
 * between nodes, distribution_kernel/): one non-worker thread may
 *  - add_task(task): a region arriving from elsewhere becomes a pending task
 *    (verified by replay first; counted in active_ before it is visible);
 *  - request_donation() / collect_donation(task) / withdraw_donation_request():
 *    ask one busy worker, through the same request slot and mailbox a local
 *    thief uses (the endpoint is thief id `workers`), to split off a region; the
 *    split is split_region on the victim's own thread. A collected donation
 *    leaves this node: active_ is decremented then;
 *  - no_more_tasks(): from then on the run ends when this node is empty.
 * Until then, idle workers keep waiting (and refusing steal requests) even when
 * active_ is 0, because work may still arrive. The protocol that decides when
 * the whole distributed search is over lives outside the scheduler.
 *
 * Ported from lpr src/work_stealing.hpp; design and invariants in lpr
 * docs/work_stealing.md.
 **/

#pragma once

#include "../dfs.hpp"
#include "../misc_tooling/counters.hpp"
#include "split.hpp"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace dfscore {

struct SchedulerOptions {
    unsigned workers = 1;
    bool stress = false;                          // Idle workers never back off (testing)
    std::size_t max_split_depth = UNBOUNDED;      // Never split regions whose base depth exceeds this
    std::chrono::milliseconds publish_interval{1000}; // How often workers publish statistics
    unsigned max_backoff_us = 1000;               // Longest sleep between failed steal attempts
    // Work may arrive from outside this node (add_task, request_donation): the run
    // then ends only once no_more_tasks() has been called and the node is empty,
    // not as soon as it runs out of work (see "External endpoint" below)
    bool external_endpoint = false;
};

/*
 * EmitFactory: called once per worker as factory(worker_id, problem_counters),
 * where problem_counters is that worker's private Problem counters; returns the
 * worker's emit object (called as emit(node, primes)).
 */
template <SearchPolicy P, CounterSet Problem, class EmitFactory>
class Scheduler {
public:
    using Node = typename P::Node;
    using Stack = DfsStack<P>;

    Scheduler(const P& policy, const PrimeSource& source, SchedulerOptions options, std::vector<Task> tasks,
              RunStats<Problem>& stats, EmitFactory factory)
        : policy_(policy), source_(source), options_(options), stats_(stats), factory_(std::move(factory)),
          pending_(std::move(tasks)), parked_stacks_(options.workers, nullptr) {
        if (options_.workers < 1) {
            throw std::invalid_argument("at least one worker is needed");
        }
        Stack check(policy_, source_);
        for (std::size_t k = 0; k < pending_.size(); ++k) {
            std::string why;
            if (!check.restore(pending_[k], &why)) {
                throw std::invalid_argument("task " + std::to_string(k + 1) + " does not restore: " + why);
            }
        }
        std::string why;
        if (!tasks_disjoint(pending_, &why)) {
            throw std::invalid_argument("tasks overlap: " + why);
        }
        workers_.reserve(options_.workers + 1);
        for (unsigned i = 0; i < options_.workers + (options_.external_endpoint ? 1 : 0); ++i) { // + the endpoint's mailbox
            workers_.push_back(std::make_unique<Worker>());
        }
        active_.store(static_cast<unsigned>(pending_.size()));
    }

    Scheduler(const Scheduler&) = delete;
    Scheduler& operator=(const Scheduler&) = delete;

    // Runs the search with options.workers threads; returns when it is complete
    void run() {
        std::vector<std::thread> threads;
        threads.reserve(options_.workers);
        for (unsigned id = 0; id < options_.workers; ++id) {
            threads.emplace_back([this, id]() { worker_main(id); });
        }
        for (auto& thread : threads) {
            thread.join();
        }
        assert(abandoned() || active_.load() == 0);
        assert(abandoned() || pending_.empty());
    }

    // Regions that currently exist (for progress logs; approximate)
    unsigned active_regions() const { return active_.load(std::memory_order_relaxed); }
    unsigned idle_workers() const { return idle_.load(std::memory_order_relaxed); }

    enum class PauseResult { Paused, SearchFinishing, TimedOut };

    /*
     * Called by one other thread (a monitor). Stops every worker at a safe point
     * and returns Paused with them stopped; then call remaining_tasks(), read
     * the RunStats, and resume(). SearchFinishing: a worker has already exited,
     * so the search is complete and the workers run to the end. TimedOut: not
     * every worker stopped within `timeout`; the workers keep running.
     */
    PauseResult pause(std::chrono::milliseconds timeout) {
        std::unique_lock<std::mutex> lock(pause_mutex_);
        pause_requested_.store(true, std::memory_order_relaxed);
        const bool all = pause_cv_.wait_for(lock, timeout, [this]() { return parked_ + exited_ == options_.workers; });
        if (!all || exited_ > 0) {
            release_locked();
            return all ? PauseResult::SearchFinishing : PauseResult::TimedOut;
        }
        return PauseResult::Paused;
    }

    void resume() {
        std::lock_guard<std::mutex> lock(pause_mutex_);
        release_locked();
    }

    /*
     * While paused (after pause() returned Paused): end the run without
     * finishing it. Every worker leaves its region where it is and exits, so
     * run() returns. The work after the paused positions is not done: call this
     * only after saving remaining_tasks() (e.g. in a checkpoint).
     */
    void abandon() {
        std::lock_guard<std::mutex> lock(pause_mutex_);
        assert(pause_requested_.load() && parked_ == options_.workers);
        abandoned_.store(true, std::memory_order_relaxed);
        release_locked();
    }

    bool abandoned() const { return abandoned_.load(std::memory_order_relaxed); }

    // ---- External endpoint (options.external_endpoint; one non-worker thread) ----

    // A region from elsewhere, verified by replay. False (with a reason) if it does not restore.
    bool add_task(Task task, std::string* error) {
        require_endpoint();
        Stack check(policy_, source_);
        if (!check.restore(task, error)) return false;
        std::lock_guard<std::mutex> lock(pending_mutex_);
        active_.fetch_add(1); // Before it is visible, so active_ never undercounts
        pending_.push_back(std::move(task));
        return true;
    }

    /*
     * Asks one worker to split off a region for the endpoint (tries every worker
     * once, round robin). False if a request is still outstanding or no worker's
     * slot was free. The answer comes through collect_donation.
     */
    bool request_donation() {
        require_endpoint();
        if (endpoint_victim_ >= 0) return false;
        const int endpoint_id = static_cast<int>(options_.workers);
        for (unsigned k = 0; k < options_.workers; ++k) {
            const unsigned v = (next_endpoint_victim_ + k) % options_.workers;
            int expected = -1;
            if (workers_[v]->request.compare_exchange_strong(expected, endpoint_id, std::memory_order_acq_rel,
                                                             std::memory_order_relaxed)) {
                endpoint_victim_ = static_cast<int>(v);
                next_endpoint_victim_ = v + 1;
                return true;
            }
        }
        return false;
    }

    enum class Donation { NoRequest, Waiting, Received, Refused };

    // The state of the outstanding request; on Received, `out` is the donated region (it has left this node)
    Donation collect_donation(Task& out) {
        require_endpoint();
        if (endpoint_victim_ < 0) return Donation::NoRequest;
        Worker& endpoint = *workers_[options_.workers];
        const int state = endpoint.mailbox_state.load(std::memory_order_acquire);
        if (state == EMPTY) return Donation::Waiting;
        endpoint.mailbox_state.store(EMPTY, std::memory_order_relaxed);
        endpoint_victim_ = -1;
        if (state == REFUSED) return Donation::Refused;
        out = endpoint.mailbox.task();
        active_.fetch_sub(1); // The region now belongs to whoever receives it
        return Donation::Received;
    }

    // Takes back an unanswered request. False if the victim has already taken it (it will answer).
    bool withdraw_donation_request() {
        require_endpoint();
        if (endpoint_victim_ < 0) return true;
        int mine = static_cast<int>(options_.workers);
        if (workers_[static_cast<unsigned>(endpoint_victim_)]->request.compare_exchange_strong(
                mine, -1, std::memory_order_acq_rel, std::memory_order_relaxed)) {
            endpoint_victim_ = -1;
            return true;
        }
        return false;
    }

    // No more tasks will be added: the run ends when this node is empty
    void no_more_tasks() {
        require_endpoint();
        closed_.store(true, std::memory_order_release);
    }

    unsigned pending_tasks() {
        std::lock_guard<std::mutex> lock(pending_mutex_);
        return static_cast<unsigned>(pending_.size());
    }

    /*
     * While paused: every region that still exists, as Tasks. Each is checked by
     * replaying it (DfsStack::restore) and comparing with the live frames; their
     * number must equal active_ (none lost) and they must be disjoint (none
     * listed twice). False with a reason if any check fails.
     */
    bool remaining_tasks(std::vector<Task>& out, std::string& error) {
        std::lock_guard<std::mutex> lock(pause_mutex_);
        assert(pause_requested_.load() && parked_ == options_.workers);
        out.clear();
        Stack replay(policy_, source_);
        for (unsigned id = 0; id < options_.workers; ++id) {
            const Stack* stack = parked_stacks_[id];
            const Worker& worker = *workers_[id];
            const int state = worker.mailbox_state.load(std::memory_order_acquire);
            std::string why;
            if (stack != nullptr) { // Busy: its stack is at a safe point
                if (state == FILLED) {
                    error = "worker " + std::to_string(id) + " holds a region and has a filled mailbox";
                    return false;
                }
                Task task = stack->task();
                if (!replay.restore(task, &why)) {
                    error = "worker " + std::to_string(id) + ": position does not replay: " + why;
                    return false;
                }
                if (!replay.same_frames(*stack, task.depth)) {
                    error = "worker " + std::to_string(id) + ": replayed frames differ from the live frames";
                    return false;
                }
                out.push_back(std::move(task));
            } else if (state == FILLED) { // Idle, with a region handed over but not yet loaded
                Task task = worker.mailbox.task();
                if (!replay.restore(task, &why)) {
                    error = "worker " + std::to_string(id) + ": mailbox region does not replay: " + why;
                    return false;
                }
                if (!replay.same_frames(worker.mailbox)) {
                    error = "worker " + std::to_string(id) + ": mailbox frames differ from their replay";
                    return false;
                }
                out.push_back(std::move(task));
            }
        }
        if (options_.external_endpoint && workers_[options_.workers]->mailbox_state.load(std::memory_order_acquire) == FILLED) {
            // A donation for the endpoint, not yet collected: still this node's
            const Worker& endpoint = *workers_[options_.workers];
            Task task = endpoint.mailbox.task();
            std::string why;
            if (!replay.restore(task, &why) || !replay.same_frames(endpoint.mailbox)) {
                error = "endpoint mailbox region does not replay: " + why;
                return false;
            }
            out.push_back(std::move(task));
        }
        {
            std::lock_guard<std::mutex> pending_lock(pending_mutex_);
            out.insert(out.end(), pending_.begin(), pending_.end());
        }
        const unsigned active = active_.load();
        if (out.size() != active) {
            error = "found " + std::to_string(out.size()) + " regions but " + std::to_string(active) + " exist";
            return false;
        }
        std::string why;
        if (!tasks_disjoint(out, &why)) {
            error = "regions overlap: " + why;
            return false;
        }
        return true;
    }

private:
    enum MailboxState : int { EMPTY = 0, FILLED = 1, REFUSED = 2 };

    // One worker's shared state (its DfsStack is private to its thread)
    struct alignas(64) Worker {
        std::atomic<int> request{-1};          // Id of a thief waiting for an answer, or -1
        std::atomic<int> mailbox_state{EMPTY}; // Written by a victim, reset by this worker
        Region<Node> mailbox;                  // Written by a victim before FILLED
    };

    static constexpr std::size_t PUBLISH_CHECK_ITERATIONS = 1024;

    const P& policy_;
    const PrimeSource& source_;
    const SchedulerOptions options_;
    RunStats<Problem>& stats_;
    EmitFactory factory_;
    std::vector<std::unique_ptr<Worker>> workers_;
    std::atomic<unsigned> active_{0};
    std::atomic<unsigned> idle_{0};

    std::mutex pending_mutex_;
    std::vector<Task> pending_; // Tasks not yet taken by a worker (counted in active_)

    // Pausing: guarded by pause_mutex_, except the flag, which workers poll without the lock
    std::atomic<bool> pause_requested_{false};
    std::atomic<bool> abandoned_{false}; // Set while paused; workers then exit (abandon())
    std::atomic<bool> closed_{false};    // External endpoint: no_more_tasks() was called
    int endpoint_victim_ = -1;           // Endpoint thread only: the worker asked to donate, or -1
    unsigned next_endpoint_victim_ = 0;  // Endpoint thread only: round robin

    void require_endpoint() const {
        if (!options_.external_endpoint) throw std::logic_error("scheduler: no external endpoint (SchedulerOptions)");
    }

    // The node may stop when it holds nothing: always without an endpoint, else once closed
    bool may_stop_when_empty() const {
        return !options_.external_endpoint || closed_.load(std::memory_order_acquire);
    }
    std::mutex pause_mutex_;
    std::condition_variable pause_cv_;
    unsigned parked_ = 0;
    unsigned exited_ = 0;
    std::uint64_t pause_generation_ = 0;
    std::vector<const Stack*> parked_stacks_;

    void release_locked() {
        pause_requested_.store(false, std::memory_order_relaxed);
        parked_ = 0;
        ++pause_generation_;
        pause_cv_.notify_all();
    }

    bool pause_requested() const { return pause_requested_.load(std::memory_order_relaxed); }

    // Worker side: stops here until the pause ends. stack: this worker's stack, or nullptr if idle.
    void park(unsigned id, const Stack* stack, LocalStats<Problem>& local) {
        local.publish(stats_); // The pause's statistics include all work so far
        std::unique_lock<std::mutex> lock(pause_mutex_);
        if (!pause_requested_.load(std::memory_order_relaxed)) {
            return; // Already ended
        }
        const std::uint64_t generation = pause_generation_;
        parked_stacks_[id] = stack;
        ++parked_;
        pause_cv_.notify_all();
        pause_cv_.wait(lock, [&]() { return pause_generation_ != generation; });
        parked_stacks_[id] = nullptr;
    }

    void worker_main(unsigned id) {
        Worker& self = *workers_[id];
        LocalStats<Problem> local;
        auto emit = factory_(id, local.problem);
        auto stack = std::make_unique<Stack>(policy_, source_);
        std::uint64_t rng = 0x9e3779b97f4a7c15ULL * (id + 1); // Victim choice (xorshift64)
        std::size_t iterations = 0;

        // Between DFS iterations: stop for a pause, answer a waiting thief, publish now and then
        // Returns false once the run is abandoned (the region is then left unfinished)
        auto poll = [&](Stack& st) -> bool {
            if (pause_requested()) {
                park(id, &st, local);
                if (abandoned()) return false;
            }
            if (self.request.load(std::memory_order_relaxed) != -1) {
                answer(self, &st, local);
            }
            if (++iterations == PUBLISH_CHECK_ITERATIONS) {
                iterations = 0;
                local.maybe_publish(stats_, options_.publish_interval);
            }
            return true;
        };

        while (find_work(id, *stack, rng, local)) {
            stack->run_region(emit, poll, local.core);
            if (abandoned()) break;
            active_.fetch_sub(1); // This worker's region is finished
        }
        local.publish(stats_);
        {
            std::lock_guard<std::mutex> lock(pause_mutex_);
            ++exited_;
            pause_cv_.notify_all();
        }
    }

    bool take_pending(Stack& stack) {
        Task task;
        {
            std::lock_guard<std::mutex> lock(pending_mutex_);
            if (pending_.empty()) {
                return false;
            }
            task = std::move(pending_.back());
            pending_.pop_back();
        }
        std::string why;
        if (!stack.restore(task, &why)) { // Checked in the constructor, so this cannot happen
            std::cerr << "Fatal: a pending task does not restore: " << why << std::endl;
            std::abort();
        }
        return true;
    }

    /*
     * Takes the request waiting in `self`'s slot, if any, and answers it: with a
     * region split off `stack` if possible, otherwise REFUSED. stack == nullptr
     * means this worker has no region, so it always refuses.
     */
    void answer(Worker& self, Stack* stack, LocalStats<Problem>& local) {
        const int thief_id = self.request.exchange(-1, std::memory_order_acq_rel);
        if (thief_id < 0) {
            return; // Withdrawn in the meantime
        }
        Worker& thief = *workers_[static_cast<unsigned>(thief_id)];
        if (stack == nullptr) {
            ++local.core.requests_refused_idle;
            thief.mailbox_state.store(REFUSED, std::memory_order_release);
            return;
        }
        const auto split_start = std::chrono::steady_clock::now();
        const bool split = split_region(*stack, options_.max_split_depth, thief.mailbox, local.core);
        local.core.split_ns += elapsed_ns(split_start);
        if (split) {
            active_.fetch_add(1); // Before the handover, so active_ never reaches 0 while a region is in transit
            thief.mailbox_state.store(FILLED, std::memory_order_release);
        } else {
            ++local.core.requests_refused_busy;
            thief.mailbox_state.store(REFUSED, std::memory_order_release);
        }
    }

    static std::uint64_t elapsed_ns(std::chrono::steady_clock::time_point since) {
        return static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - since).count());
    }

    unsigned pick_victim(unsigned id, std::uint64_t& rng) const {
        rng ^= rng << 13;
        rng ^= rng >> 7;
        rng ^= rng << 17;
        const unsigned v = static_cast<unsigned>(rng % (options_.workers - 1));
        return v >= id ? v + 1 : v; // Any worker but this one
    }

    // After a failed attempt: yield, then sleep 1 us doubling up to max_backoff_us
    void back_off(unsigned failures, LocalStats<Problem>& local) const {
        constexpr unsigned YIELDS = 16;
        const auto start = std::chrono::steady_clock::now();
        if (options_.stress || failures < YIELDS) {
            std::this_thread::yield();
        } else {
            const unsigned shift = std::min(failures - YIELDS, 20u);
            const unsigned micros = std::min<unsigned>(1u << shift, options_.max_backoff_us);
            std::this_thread::sleep_for(std::chrono::microseconds(micros));
        }
        local.core.steal_backoff_ns += elapsed_ns(start);
    }

    /*
     * This worker has no region. Takes a pending task if there is one, otherwise
     * asks random other workers until one hands over a region (loaded into
     * `stack`; returns true) or the search is complete (returns false).
     */
    bool find_work(unsigned id, Stack& stack, std::uint64_t& rng, LocalStats<Problem>& local) {
        Worker& self = *workers_[id];
        const auto idle_start = std::chrono::steady_clock::now();
        idle_.fetch_add(1, std::memory_order_relaxed);
        auto finish = [&](bool found) {
            idle_.fetch_sub(1, std::memory_order_relaxed);
            local.core.worker_idle_ns += elapsed_ns(idle_start);
            return found;
        };

        unsigned failures = 0;
        while (true) {
            if (pause_requested()) {
                park(id, nullptr, local);
                if (abandoned()) return finish(false);
            }
            answer(self, nullptr, local); // Nothing to give
            if (take_pending(stack)) {
                return finish(true); // active_ already counts it
            }
            if (active_.load() == 0) {
                if (may_stop_when_empty()) return finish(false);
                back_off(failures++, local); // Work may still arrive from outside
                continue;
            }
            if (options_.workers == 1) {
                if (options_.external_endpoint) { // The region may be a donation awaiting collection
                    back_off(failures++, local);
                    continue;
                }
                // The only worker holds nothing and no task is pending, so no region can
                // exist. Stopping here would silently skip work: abort instead.
                std::cerr << "Fatal: " << active_.load() << " regions exist but none can be found" << std::endl;
                std::abort();
            }
            const unsigned victim_id = pick_victim(id, rng);
            Worker& victim = *workers_[victim_id];
            int expected = -1;
            if (!victim.request.compare_exchange_strong(expected, static_cast<int>(id), std::memory_order_acq_rel,
                                                        std::memory_order_relaxed)) {
                back_off(failures++, local); // Someone else is already asking this victim
                continue;
            }
            ++local.core.steal_requests;

            const auto wait_start = std::chrono::steady_clock::now();
            int state = EMPTY;
            while ((state = self.mailbox_state.load(std::memory_order_acquire)) == EMPTY) {
                if (pause_requested()) {
                    park(id, nullptr, local); // The request stays posted; the victim answers after the pause
                    if (abandoned()) return finish(false);
                }
                answer(self, nullptr, local);
                if (active_.load() == 0 && may_stop_when_empty()) {
                    int mine = static_cast<int>(id);
                    if (victim.request.compare_exchange_strong(mine, -1, std::memory_order_acq_rel,
                                                               std::memory_order_relaxed)) {
                        ++local.core.steal_withdrawals;
                        local.core.steal_wait_ns += elapsed_ns(wait_start);
                        return finish(false); // Nobody will answer: the search is complete
                    }
                    // The victim has taken the request and will answer
                }
                std::this_thread::yield();
            }
            local.core.steal_wait_ns += elapsed_ns(wait_start);
            self.mailbox_state.store(EMPTY, std::memory_order_relaxed);
            if (state == FILLED) {
                stack.load(self.mailbox); // active_ was incremented by the victim
                return finish(true);
            }
            ++local.core.steal_refusals;
            back_off(failures++, local);
        }
    }
};

// Deduction helper: make_scheduler(policy, source, options, tasks, stats, factory)
template <SearchPolicy P, CounterSet Problem, class EmitFactory>
std::unique_ptr<Scheduler<P, Problem, EmitFactory>> make_scheduler(const P& policy, const PrimeSource& source,
                                                                   SchedulerOptions options, std::vector<Task> tasks,
                                                                   RunStats<Problem>& stats, EmitFactory factory) {
    return std::make_unique<Scheduler<P, Problem, EmitFactory>>(policy, source, options, std::move(tasks), stats,
                                                                std::move(factory));
}

} // namespace dfscore
