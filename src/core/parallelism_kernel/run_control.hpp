/**
 * run_control.hpp: running a search to completion or to a clean stop, with
 * periodic checkpoints, progress reports, and stop signals.
 *
 * run_controlled(policy, source, start, options, factory, progress) runs the
 * work-stealing scheduler (scheduler.hpp) on the tasks of `start` (a
 * Checkpoint: the root task for a fresh run, or a loaded checkpoint to resume),
 * with its counters as the starting statistics. The calling thread is the
 * coordinator. Every `checkpoint_interval` it pauses the workers, collects the
 * remaining tasks (each replayed and cross-checked by the scheduler), writes a
 * checkpoint atomically (misc_tooling/checkpoint.hpp), and resumes.
 *
 * Stopping: stop_signals::install() makes SIGTERM, SIGINT and SIGUSR1 (Slurm's
 * time-limit signals) request a stop; stop_signals::request() does the same
 * from code. On a stop the coordinator pauses the workers, writes a checkpoint,
 * and abandons the run (Scheduler::abandon), so this function returns with
 * status Interrupted and the checkpoint holds exactly the remaining work. If the
 * search is already finishing when the stop arrives, it completes normally.
 *
 * At completion a final checkpoint with no tasks and `complete 1` is written,
 * so "resume if the file exists" is always safe: resuming a complete checkpoint
 * returns its statistics at once.
 *
 * The statistics of an interrupted run plus those of a resumed run equal those
 * of an uninterrupted run: the checkpoint's counters cover exactly the work
 * before its tasks (the scheduler publishes every worker's counters at the pause).
 **/

#pragma once

#include "../misc_tooling/checkpoint.hpp"
#include "../misc_tooling/counters.hpp"
#include "scheduler.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <tuple>
#include <type_traits>
#include <vector>

namespace dfscore {

namespace stop_signals {

namespace detail {
inline std::atomic<int>& flag() {
    static std::atomic<int> value{0}; // The signal number (or -1 for request()), 0 if none
    return value;
}
extern "C" inline void handler(int signal) { flag().store(signal, std::memory_order_relaxed); }
} // namespace detail

// SIGTERM, SIGINT and SIGUSR1 request a stop
inline void install() {
    std::signal(SIGTERM, detail::handler);
    std::signal(SIGINT, detail::handler);
#ifdef SIGUSR1
    std::signal(SIGUSR1, detail::handler);
#endif
}

inline bool requested() { return detail::flag().load(std::memory_order_relaxed) != 0; }
inline int signal_number() { return detail::flag().load(std::memory_order_relaxed); }
inline void request() { detail::flag().store(-1, std::memory_order_relaxed); }
inline void reset() { detail::flag().store(0, std::memory_order_relaxed); }

} // namespace stop_signals

struct ControlOptions {
    SchedulerOptions scheduler;
    std::string checkpoint_path;                                // Empty: no checkpoint files
    std::chrono::milliseconds checkpoint_interval{600000};      // Periodic checkpoints (when a path is set)
    std::chrono::milliseconds progress_interval{0};             // 0: no progress reports
    std::chrono::milliseconds pause_timeout{120000};            // How long to wait for the workers to stop
    std::chrono::milliseconds poll_interval{50};                // Coordinator wake-up period
};

enum class RunStatus {
    Complete,               // The search finished (final checkpoint written if a path is set)
    Interrupted,            // Stopped by a stop request; a checkpoint holds the remaining work
    InterruptedUnsaved,     // Stopped, but no checkpoint could be written (none configured, or it failed)
};

template <CounterSet Problem>
struct RunResult {
    RunStatus status = RunStatus::Complete;
    CoreCounters core;
    Problem problem;
    std::uint64_t segments = 0;           // Including this run
    double elapsed_seconds = 0;           // Over all segments
    std::uint64_t checkpoints_written = 0;
    std::vector<std::string> warnings;    // Failed periodic checkpoints and the like
};

// What a progress callback sees
template <CounterSet Problem>
struct Progress {
    const CoreCounters& core;
    const Problem& problem;
    double elapsed_seconds; // This run only
    unsigned active_regions;
    unsigned idle_workers;
};

/*
 * Runs the search; see the header comment. factory(worker_id, problem_counters)
 * makes each worker's emit object; progress(const Progress<Problem>&) is called
 * every progress_interval.
 */
template <SearchPolicy P, CounterSet Problem, class EmitFactory, class OnProgress>
RunResult<Problem> run_controlled(const P& policy, const PrimeSource& source, const Checkpoint<Problem>& start,
                                  const ControlOptions& options, EmitFactory factory, OnProgress progress) {
    using clock = std::chrono::steady_clock;
    const auto started = clock::now();
    RunResult<Problem> result;
    result.segments = start.segments + 1;
    auto elapsed = [&]() { return std::chrono::duration<double>(clock::now() - started).count(); };

    if (start.complete) {
        result.core = start.core;
        result.problem = start.problem;
        result.segments = start.segments;
        result.elapsed_seconds = start.elapsed_seconds;
        return result;
    }

    RunStats<Problem> stats;
    {
        CoreCounters core = start.core;
        Problem problem = start.problem;
        stats.add(core, problem);
    }
    auto scheduler = make_scheduler(policy, source, options.scheduler, start.tasks, stats, std::move(factory));
    using PauseResult = typename std::remove_reference_t<decltype(*scheduler)>::PauseResult;

    std::mutex mutex;
    std::condition_variable finished_signal;
    bool finished = false;
    std::thread runner([&]() {
        scheduler->run();
        std::lock_guard<std::mutex> lock(mutex);
        finished = true;
        finished_signal.notify_all();
    });

    auto make_checkpoint = [&](std::vector<Task> tasks, bool complete) {
        Checkpoint<Problem> ck;
        ck.format = start.format;
        ck.fingerprint = start.fingerprint;
        ck.segments = result.segments;
        ck.elapsed_seconds = start.elapsed_seconds + elapsed();
        ck.complete = complete;
        std::tie(ck.core, ck.problem) = stats.snapshot();
        ck.tasks = std::move(tasks);
        return ck;
    };

    // While paused: save the remaining work. False (with a warning) if that fails.
    auto save_paused = [&]() {
        std::vector<Task> tasks;
        std::string error;
        if (!scheduler->remaining_tasks(tasks, error)) {
            result.warnings.push_back("checkpoint skipped: " + error);
            return false;
        }
        if (!write_atomic(options.checkpoint_path, make_checkpoint(std::move(tasks), false), error)) {
            result.warnings.push_back("checkpoint failed: " + error);
            return false;
        }
        ++result.checkpoints_written;
        return true;
    };

    const bool checkpoints = !options.checkpoint_path.empty();
    auto next_checkpoint = clock::now() + options.checkpoint_interval;
    auto next_progress = clock::now() + options.progress_interval;
    bool interrupted = false, saved = false, stop_ignored = false;
    while (true) {
        {
            std::unique_lock<std::mutex> lock(mutex);
            if (finished_signal.wait_for(lock, options.poll_interval, [&]() { return finished; })) break;
        }
        if (stop_signals::requested() && !stop_ignored) {
            const auto pause = scheduler->pause(options.pause_timeout);
            if (pause == PauseResult::Paused) {
                saved = checkpoints && save_paused();
                scheduler->abandon();
                interrupted = true;
                break;
            }
            if (pause == PauseResult::SearchFinishing) stop_ignored = true; // Let it complete
            continue; // TimedOut: try again
        }
        const auto now = clock::now();
        if (checkpoints && now >= next_checkpoint) {
            const auto pause = scheduler->pause(options.pause_timeout);
            if (pause == PauseResult::Paused) {
                save_paused();
                scheduler->resume();
            } else if (pause == PauseResult::TimedOut) {
                result.warnings.push_back("checkpoint skipped: the workers did not stop in time");
            }
            next_checkpoint = clock::now() + options.checkpoint_interval;
        }
        if (options.progress_interval.count() > 0 && now >= next_progress) {
            const auto [core, problem] = stats.snapshot();
            progress(Progress<Problem>{core, problem, elapsed(), scheduler->active_regions(), scheduler->idle_workers()});
            next_progress = now + options.progress_interval;
        }
    }
    runner.join();

    std::tie(result.core, result.problem) = stats.snapshot();
    result.elapsed_seconds = start.elapsed_seconds + elapsed();
    if (interrupted) {
        result.status = saved ? RunStatus::Interrupted : RunStatus::InterruptedUnsaved;
        return result;
    }
    if (checkpoints) {
        std::string error;
        if (write_atomic(options.checkpoint_path, make_checkpoint({}, true), error)) ++result.checkpoints_written;
        else result.warnings.push_back("final checkpoint failed: " + error);
    }
    return result;
}

} // namespace dfscore
