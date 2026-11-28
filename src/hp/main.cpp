// hp: the h(p) < p^alpha support search for one omega (docs/plan.md, docs/hp_search.md).
//
//   hp --omega N [--alpha 0.661] [--floor 1e16] [--threads T] [--dry-run]
//      [--count-candidates] [--exact-leaf-bounds] [--leaf-grid G]
//      [--kernel-max K] [--large-max L] [--trial-max P] [--root-limit G]
//      [--checkpoint FILE] [--checkpoint-interval SECONDS] [--resume FILE] [--resume-any-commit]
//      [--mode parallel|single|split-test] [--split-interval I] [--progress SECONDS]
//
// Without --dry-run, every candidate p = Qd + 1 of every support that needs
// work is verified: proven composite, or proven prime with h(p) < sqrt(p) <=
// p^alpha. With --dry-run, only supports (and optionally candidates) are
// counted. The DFS counters, checksum and problem counters agree across modes,
// thread counts and checkpoint segments.
//
// Checkpoints (core misc_tooling/checkpoint.hpp, parallelism_kernel/run_control.hpp):
// written every --checkpoint-interval seconds, on SIGTERM / SIGINT / SIGUSR1,
// and at the end (marked complete). --resume continues one, in any mode and
// with any thread count; it is refused if anything that determines the results
// differs (the fingerprint), including the build commit unless
// --resume-any-commit.
//
// Static shards (core distribution_kernel/): --make-shards DIR --shards K cuts
// the search into about --shard-tasks tasks (default 32 K) and writes K shard
// checkpoints DIR/shard_NNNN.ckpt; each runs as an ordinary job with
// `--resume DIR/shard_i.ckpt --checkpoint DIR/shard_i.ckpt`; --merge-shards DIR
// checks the finished set and prints the whole search's summary and RESULT.
// All three take the same search options (the fingerprint must match).
//
// Multi-node (build with `make hp-mpi`): --mpi runs one search across every
// MPI rank (mpirun / srun, one rank per node), --threads workers on each, with
// --strategy coordinator (default) or stealing (core distribution_kernel/).
// Rank 0 prints the results. --checkpoint / --resume work as above: rank 0
// collects a consistent state of every rank (core distributed_run.hpp) and
// writes an ordinary checkpoint, which resumes with any number of ranks.
//
// Exit codes: 0 finished (a search: every candidate verified), 1 error,
// 2 refused (usage, checkpoint mismatch or damage), 3 finished but not proven
// (failures or unresolved candidates), 4 interrupted with a checkpoint written,
// 5 interrupted without one.
#include "hp/dry_run.hpp"
#include "hp/policy.hpp"
#include "hp/search.hpp"
#include "hp/verify.hpp"

#include "core/dfs.hpp"
#include "core/misc_tooling/checkpoint.hpp"
#include "core/parallelism_kernel/run_control.hpp"
#include "core/parallelism_kernel/split.hpp"
#include "core/distribution_kernel/partition.hpp"
#include "core/distribution_kernel/shards.hpp"
#ifdef HP_MPI
#include "core/distribution_kernel/distributed_run.hpp"
#include "core/mpi_kernel/mpi_transport.hpp"
#endif

#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <algorithm>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <cstring>
#include <unistd.h>

#ifndef HP_COMMIT
#define HP_COMMIT "unknown"
#endif

namespace {

constexpr const char* CHECKPOINT_FORMAT = "hp-checkpoint";

enum Exit : int { OK = 0, ERROR = 1, REFUSED = 2, NOT_PROVEN = 3, INTERRUPTED = 4, INTERRUPTED_UNSAVED = 5 };

std::string decimal(hp::UInt128 n) {
    if (n == 0) return "0";
    std::string s;
    while (n > 0) {
        s.insert(s.begin(), char('0' + int(n % 10)));
        n /= 10;
    }
    return s;
}

// "10000000000000000", "1e16" or "10^16"
hp::UInt128 parse_integer(const std::string& text) {
    auto digits_value = [&](std::size_t from, std::size_t to) {
        if (from >= to) throw std::invalid_argument("bad number: " + text);
        hp::UInt128 n = 0;
        for (std::size_t i = from; i < to; ++i) {
            if (!std::isdigit(static_cast<unsigned char>(text[i]))) throw std::invalid_argument("bad number: " + text);
            n = n * 10 + hp::UInt128(text[i] - '0');
        }
        return n;
    };
    auto exponent_of = [&](std::size_t from) {
        const hp::UInt128 e = digits_value(from, text.size());
        if (e > 37) throw std::invalid_argument("bad exponent: " + text);
        return static_cast<int>(e);
    };
    hp::UInt128 mantissa;
    int exponent = 0;
    if (auto e = text.find('e'); e != std::string::npos) {
        mantissa = digits_value(0, e);
        exponent = exponent_of(e + 1);
    } else if (auto c = text.find('^'); c != std::string::npos) {
        if (text.substr(0, c) != "10") throw std::invalid_argument("bad number: " + text);
        mantissa = 1;
        exponent = exponent_of(c + 1);
    } else {
        mantissa = digits_value(0, text.size());
    }
    for (int i = 0; i < exponent; ++i) mantissa *= 10;
    return mantissa;
}

void usage() {
    std::cerr << "usage: hp --omega N [--alpha 0.661] [--floor 1e16] [--n2 chen|elementary] [--threads T] [--dry-run]\n"
                 "          [--count-candidates] [--exact-leaf-bounds] [--leaf-grid G]\n"
                 "          [--kernel-max K] [--large-max L] [--trial-max P] [--root-limit G]\n"
                 "          [--checkpoint FILE] [--checkpoint-interval SECONDS] [--resume FILE] [--resume-any-commit]\n"
                 "          [--mode parallel|single|split-test] [--split-interval I] [--progress SECONDS]\n"
                 "       hp <search options> --make-shards DIR --shards K [--shard-tasks N]\n"
                 "       hp <search options> --merge-shards DIR\n"
                 "       mpirun hp_mpi <search options> --mpi [--strategy coordinator|stealing] [--checkpoint FILE] [--resume FILE]\n";
}

void print_core(const dfscore::CoreCounters& core) {
    std::printf("nodes_visited             %llu\n", (unsigned long long)core.nodes_visited);
    std::printf("expansions                minimal_completion %llu, first_child_reused %llu, leaf %llu\n",
                (unsigned long long)core.expansions_by_kind[hp::HpPolicy::MINIMAL_COMPLETION],
                (unsigned long long)core.expansions_by_kind[hp::HpPolicy::FIRST_CHILD_REUSED],
                (unsigned long long)core.expansions_by_kind[hp::HpPolicy::LEAF]);
    std::printf("checksum                  0x%016llx\n", (unsigned long long)core.checksum);
}

void print_problem(const hp::DryRunCounters& problem) {
    const hp::UInt128 largest = problem.largest_bound();
    std::printf("supports                  %llu\n", (unsigned long long)problem.supports);
    std::printf("supports_empty            %llu\n", (unsigned long long)problem.supports_empty);
    std::printf("candidates                %llu\n", (unsigned long long)problem.candidates);
    std::printf("largest_bound             %s (10^%.3f)\n", decimal(largest).c_str(),
                largest > 0 ? std::log10(hp::to_double(largest)) : 0.0);
    std::printf("largest_last_prime        %llu\n", (unsigned long long)problem.largest_last_prime);
}

void print_problem(const hp::SearchCounters& c) {
    auto line = [](const char* name, std::uint64_t v) { std::printf("%-25s %llu\n", name, (unsigned long long)v); };
    line("supports", c.supports);
    line("supports_empty", c.supports_empty);
    line("candidates", c.candidates);
    line("composite_trial_division", c.composite_trial_division);
    line("composite_base_2", c.composite_base_2);
    line("composite_proven", c.composite_proven);
    line("primes", c.primes);
    line("h_differs_from_g", c.h_differs_from_g);
    line("largest_g", c.largest_g);
    line("largest_h", c.largest_h);
    std::printf("%-25s %s\n", "largest_prime", decimal(c.largest_prime()).c_str());
    std::printf("%-25s", "h_histogram");
    for (std::size_t h = 0; h < hp::H_HISTOGRAM_SIZE; ++h) {
        if (c.h_histogram[h]) {
            std::printf(" %zu%s:%llu", h, h + 1 == hp::H_HISTOGRAM_SIZE ? "+" : "", (unsigned long long)c.h_histogram[h]);
        }
    }
    std::printf("\n");
    line("unresolved", c.unresolved);
    line("failures", c.failures);
}

std::string progress_extra(const hp::DryRunCounters&) { return ""; }
std::string progress_extra(const hp::SearchCounters& c) {
    return ", primes " + std::to_string(c.primes) + ", unresolved " + std::to_string(c.unresolved) + ", failures "
           + std::to_string(c.failures);
}

struct Settings {
    hp::PolicyConfig config;
    hp::DryRunOptions dry_options;
    hp::SearchOptions search_options;
    bool dry_run = false;
    unsigned threads = std::max(1u, std::thread::hardware_concurrency());
    std::string mode;
    std::size_t split_interval = 1000;
    double progress_seconds = 0;
    std::uint32_t trial_max = 300;
    std::uint64_t root_limit = 1 << 16;
    std::string checkpoint_path;
    double checkpoint_seconds = 600;
    std::string resume_path;
    bool resume_any_commit = false;
    std::string make_shards_dir;   // --make-shards DIR
    std::size_t shard_count = 0;   // --shards K
    std::size_t shard_tasks = 0;   // --shard-tasks N (default 32 K)
    std::string merge_shards_dir;  // --merge-shards DIR
    bool mpi = false;              // --mpi (hp_mpi builds only)
    std::string strategy = "coordinator"; // --strategy
};

// Everything that determines the results (not threads, mode or intervals)
dfscore::Fingerprint fingerprint_of(const Settings& s) {
    dfscore::Fingerprint f;
    const auto& c = s.config;
    f.set("commit", HP_COMMIT);
    f.set("run", s.dry_run ? "dry-run" : "search");
    f.set("omega", std::to_string(c.omega));
    f.set("alpha", std::to_string(c.criterion.alpha.numerator) + "/" + std::to_string(c.criterion.alpha.denominator));
    f.set("floor", decimal(c.criterion.floor));
    f.set("n2", hp::n2_bound_name(c.criterion.n2));
    f.set("kernel_range", std::to_string(c.window.kernel_min) + ".." + std::to_string(c.window.kernel_max));
    f.set("large_range", std::to_string(c.window.large_min) + ".." + std::to_string(c.window.large_max));
    f.set("leaf_grid", std::to_string(c.leaf_grid));
    f.set("exact_leaf_bounds", s.dry_options.exact_leaf_bounds ? "1" : "0");
    if (s.dry_run) {
        f.set("count_candidates", s.dry_options.count_candidates ? "1" : "0");
    } else {
        f.set("trial_division", "3.." + std::to_string(s.trial_max));
        f.set("root_limit", std::to_string(s.root_limit));
    }
    return f;
}

// The RESULT line (searches only) and the exit code of a finished search
template <class Counters>
int finished_status(const Counters& problem, std::size_t omega) {
    if constexpr (std::is_same_v<Counters, hp::SearchCounters>) {
        if (problem.failures != 0 || problem.unresolved != 0) {
            std::printf("RESULT: NOT PROVEN (%llu failures, %llu unresolved)\n", (unsigned long long)problem.failures,
                        (unsigned long long)problem.unresolved);
            return NOT_PROVEN;
        }
        std::printf("RESULT: every candidate verified: h(p) < p^alpha for every p with omega(p - 1) = %zu above the floor\n",
                    omega);
    }
    return OK;
}

std::string shard_path(const std::string& dir, std::size_t i) {
    char name[32];
    std::snprintf(name, sizeof name, "shard_%04zu.ckpt", i);
    return dir + "/" + name;
}

/*
 * --make-shards: partition the search into about shard_tasks tasks and write K
 * shard checkpoints (core distribution_kernel/shards.hpp). Each is then run as
 * `hp ... --resume DIR/shard_i.ckpt --checkpoint DIR/shard_i.ckpt`.
 */
template <class Counters>
int make_shards_command(const Settings& s, const hp::HpPolicy& policy, const dfscore::PrimeSource& source) {
    const std::string& dir = s.make_shards_dir;
    std::filesystem::create_directories(dir);
    if (std::filesystem::exists(shard_path(dir, 0))) {
        std::cerr << "hp: '" << dir << "' already holds shards\n";
        return REFUSED;
    }
    const std::size_t target = s.shard_tasks ? s.shard_tasks : 32 * s.shard_count;
    const auto t0 = std::chrono::steady_clock::now();
    const dfscore::Partition part = dfscore::partition(policy, source, target);
    dfscore::Checkpoint<Counters> prototype;
    prototype.format = CHECKPOINT_FORMAT;
    prototype.fingerprint = fingerprint_of(s);
    const auto shards = dfscore::make_shards(part, s.shard_count, prototype);
    std::size_t smallest = SIZE_MAX, largest = 0;
    for (std::size_t i = 0; i < shards.size(); ++i) {
        std::string error;
        if (!dfscore::write_atomic(shard_path(dir, i), shards[i], error)) {
            std::cerr << "hp: " << error << "\n";
            return ERROR;
        }
        smallest = std::min(smallest, shards[i].tasks.size());
        largest = std::max(largest, shards[i].tasks.size());
    }
    std::printf("shards: %zu tasks (partition visited %llu nodes, %.2f s) dealt into %zu shards of %zu..%zu tasks\n",
                part.tasks.size(), (unsigned long long)part.counters.nodes_visited,
                std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), shards.size(), smallest,
                largest);
    std::printf("shard set %s in %s/shard_*.ckpt\n", shards[0].fingerprint.find(dfscore::SHARD_SET_KEY)->c_str(), dir.c_str());
    return OK;
}

/*
 * --merge-shards: load every DIR/shard_*.ckpt, check the set is complete and
 * consistent, add the statistics, and report the whole search.
 */
template <class Counters>
int merge_shards_command(const Settings& s) {
    const std::string& dir = s.merge_shards_dir;
    std::vector<std::string> paths;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        const std::string name = entry.path().filename().string();
        if (name.rfind("shard_", 0) == 0 && name.size() > 5 && name.substr(name.size() - 5) == ".ckpt") paths.push_back(entry.path().string());
    }
    std::sort(paths.begin(), paths.end());
    std::vector<dfscore::Checkpoint<Counters>> shards;
    for (const auto& path : paths) {
        dfscore::Checkpoint<Counters> ck;
        ck.format = CHECKPOINT_FORMAT;
        std::string error;
        if (!dfscore::load(path, ck, error)) {
            std::cerr << "hp: " << error << "\n";
            return REFUSED;
        }
        shards.push_back(std::move(ck));
    }
    std::string error;
    const auto merged = dfscore::merge_shards(shards, error);
    if (!merged) {
        std::cerr << "hp: cannot merge '" << dir << "': " << error << "\n";
        return REFUSED;
    }
    std::vector<std::string> ignored;
    if (s.resume_any_commit) ignored.push_back("commit");
    const auto differences = dfscore::fingerprint_differences(merged->fingerprint, fingerprint_of(s), ignored);
    if (!differences.empty()) {
        std::cerr << "hp: the shards in '" << dir << "' are of a different search:\n";
        for (const auto& d : differences) std::cerr << "  " << d << "\n";
        return REFUSED;
    }
    std::printf("merged %zu shards (%llu runs in all, %.0f s of run time summed over shards)\n", shards.size(),
                (unsigned long long)merged->segments, merged->elapsed_seconds);
    print_problem(merged->problem);
    print_core(merged->core);
    return finished_status(merged->problem, s.config.omega);
}

constexpr int CONTINUE = -1;

/*
 * The starting point of a run: a fresh search (the root task), or the checkpoint
 * --resume names, if its fingerprint matches. CONTINUE, or the exit code.
 */
template <class Counters>
int load_begin(const Settings& s, const hp::HpPolicy& policy, dfscore::Checkpoint<Counters>& begin) {
    begin.format = CHECKPOINT_FORMAT;
    begin.fingerprint = fingerprint_of(s);
    if (!s.resume_path.empty()) {
        dfscore::Checkpoint<Counters> saved;
        saved.format = CHECKPOINT_FORMAT;
        std::string error;
        if (!dfscore::load(s.resume_path, saved, error)) {
            std::cerr << "hp: cannot resume: " << error << "\n";
            return REFUSED;
        }
        std::vector<std::string> ignored = {dfscore::SHARD_KEY, dfscore::SHARD_SET_KEY}; // A shard: kept below
        if (s.resume_any_commit) ignored.push_back("commit");
        const auto differences = dfscore::fingerprint_differences(saved.fingerprint, begin.fingerprint, ignored);
        if (!differences.empty()) {
            std::cerr << "hp: cannot resume '" << s.resume_path << "': it was written by a different search:\n";
            for (const auto& d : differences) std::cerr << "  " << d << "\n";
            const std::string* commit = saved.fingerprint.find("commit");
            if (!s.resume_any_commit && commit && *commit != HP_COMMIT && differences.size() == 1) {
                std::cerr << "(only the build commit differs: --resume-any-commit accepts it)\n";
            }
            return REFUSED;
        }
        if (const std::string* commit = saved.fingerprint.find("commit"); commit && *commit != HP_COMMIT) {
            std::printf("warning: resuming a checkpoint written by commit %s (this build: %s)\n", commit->c_str(), HP_COMMIT);
        }
        // Carry this build's commit forward, and a shard's identity
        for (const char* key : {dfscore::SHARD_KEY, dfscore::SHARD_SET_KEY}) {
            if (const std::string* v = saved.fingerprint.find(key)) begin.fingerprint.set(key, *v);
        }
        if (const std::string* shard = saved.fingerprint.find(dfscore::SHARD_KEY)) std::printf("shard %s\n", shard->c_str());
        saved.fingerprint = begin.fingerprint;
        begin = std::move(saved);
        std::printf("resumed from: %s (run %llu; %zu tasks; %llu supports and %llu candidates already done; %.0f s "
                    "in earlier runs)%s\n",
                    s.resume_path.c_str(), (unsigned long long)(begin.segments + 1), begin.tasks.size(),
                    (unsigned long long)begin.problem.supports, (unsigned long long)begin.problem.candidates,
                    begin.elapsed_seconds, begin.complete ? " [complete]" : "");
    } else {
        begin.tasks = {dfscore::DfsStack<hp::HpPolicy>::root_task(policy)};
    }
    return CONTINUE;
}

/*
 * Runs the search (dry run or full) and prints the summary. Returns the exit code.
 */
template <class Counters, class MakeEmit>
int run(const Settings& s, const hp::HpPolicy& policy, const dfscore::PrimeSource& source, MakeEmit make_emit,
        std::chrono::steady_clock::time_point start) {
    if (s.mode == "split-test") {
        dfscore::CoreCounters core;
        Counters problem;
        auto emit = make_emit(problem);
        dfscore::run_split_test(policy, source, emit, core, s.split_interval, false);
        print_problem(problem);
        print_core(core);
        std::printf("seconds                   %.2f\n",
                    std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
        return OK;
    }

    dfscore::Checkpoint<Counters> begin;
    if (const int code = load_begin(s, policy, begin); code != CONTINUE) return code;
    if (!s.checkpoint_path.empty()) std::printf("checkpoint: %s every %.0f s\n", s.checkpoint_path.c_str(), s.checkpoint_seconds);
    std::fflush(stdout);

    dfscore::ControlOptions control;
    control.scheduler.workers = s.mode == "single" ? 1 : s.threads;
    control.checkpoint_path = s.checkpoint_path;
    control.checkpoint_interval = std::chrono::milliseconds(static_cast<long long>(s.checkpoint_seconds * 1000));
    control.progress_interval = std::chrono::milliseconds(static_cast<long long>(s.progress_seconds * 1000));

    dfscore::RunResult<Counters> result;
    try {
        result = dfscore::run_controlled(
            policy, source, begin, control, [&](unsigned, Counters& counters) { return make_emit(counters); },
            [&](const dfscore::Progress<Counters>& p) {
                std::fprintf(stderr, "progress: %.0f s, supports %llu, candidates %llu%s, nodes %llu, regions %u, idle %u\n",
                             p.elapsed_seconds, (unsigned long long)p.problem.supports,
                             (unsigned long long)p.problem.candidates, progress_extra(p.problem).c_str(),
                             (unsigned long long)p.core.nodes_visited, p.active_regions, p.idle_workers);
            });
    } catch (const std::invalid_argument& e) { // A checkpoint's tasks do not replay or overlap
        std::cerr << "hp: cannot resume: " << e.what() << "\n";
        return REFUSED;
    }
    for (const auto& w : result.warnings) std::fprintf(stderr, "hp: warning: %s\n", w.c_str());

    if (result.status != dfscore::RunStatus::Complete) {
        const bool saved = result.status == dfscore::RunStatus::Interrupted;
        std::printf("INTERRUPTED (signal %d): %s\n", dfscore::stop_signals::signal_number(),
                    saved ? ("checkpoint written to " + s.checkpoint_path).c_str() : "no checkpoint written");
        std::printf("saved so far:\n");
        print_problem(result.problem);
        print_core(result.core);
        return saved ? INTERRUPTED : INTERRUPTED_UNSAVED;
    }
    print_problem(result.problem);
    print_core(result.core);
    if (result.checkpoints_written > 0) {
        std::printf("checkpoints_written       %llu\n", (unsigned long long)result.checkpoints_written);
    }
    std::printf("seconds                   %.2f\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
    if (result.segments > 1) {
        std::printf("seconds_all_runs          %.2f (%llu runs)\n", result.elapsed_seconds, (unsigned long long)result.segments);
    }

    return finished_status(result.problem, s.config.omega);
}

#ifdef HP_MPI
/*
 * --mpi: one search across every MPI rank (core distribution_kernel/ and
 * mpi_kernel/), --threads workers per rank, --strategy coordinator|stealing.
 * Rank 0 reads any --resume checkpoint, prints everything and returns the
 * search's exit code; the others print only errors. An exception on any rank
 * aborts every rank (exit code ERROR), so none is left waiting.
 *
 * Checkpoints: rank 0 collects the whole search's state (core
 * distributed_run.hpp) every --checkpoint-interval seconds, on a stop signal
 * reaching any rank (then every rank stops: exit 4), and at the end (complete),
 * and writes it to --checkpoint as an ordinary checkpoint: it resumes with any
 * number of ranks, or without MPI.
 */
template <class Counters, class MakeEmit>
int run_mpi(const Settings& s, const hp::HpPolicy& policy, const dfscore::PrimeSource& source, MakeEmit make_emit,
            std::chrono::steady_clock::time_point start) {
    constexpr int ALREADY_COMPLETE = -2;
    dfscore::MpiTransport transport;
    const bool root = transport.rank() == 0;
    dfscore::Checkpoint<Counters> begin;
    int code = root ? load_begin(s, policy, begin) : CONTINUE;
    if (root && code == CONTINUE && begin.complete) code = ALREADY_COMPLETE;
    MPI_Bcast(&code, 1, MPI_INT, 0, MPI_COMM_WORLD); // Every rank stops if rank 0 refuses
    if (code == ALREADY_COMPLETE) {
        if (!root) return OK;
        print_problem(begin.problem);
        print_core(begin.core);
        return finished_status(begin.problem, s.config.omega);
    }
    if (code != CONTINUE) return code;
    if (root) {
        if (!s.checkpoint_path.empty()) std::printf("checkpoint: %s every %.0f s (collected across ranks)\n", s.checkpoint_path.c_str(), s.checkpoint_seconds);
        std::fflush(stdout);
    }

    dfscore::DistributedOptions options;
    options.scheduler.workers = s.threads;
    options.strategy = s.strategy == "stealing" ? dfscore::StrategyKind::Stealing : dfscore::StrategyKind::Coordinator;
    options.strategy_options.seed = 0x9e3779b97f4a7c15ULL;

    dfscore::DistributedControl<Counters> control;
    std::uint64_t written = 0;
    if (!s.checkpoint_path.empty()) {
        control.checkpoint_interval = std::chrono::milliseconds(static_cast<long long>(s.checkpoint_seconds * 1000));
    }
    control.save_final = !s.checkpoint_path.empty(); // Without a path, save only reports "not saved" (on a signal)
    control.save = [&](const dfscore::CollectedState<Counters>& state, std::string& error) {
        if (s.checkpoint_path.empty()) {
            error = "no --checkpoint path";
            return false;
        }
        dfscore::Checkpoint<Counters> ck;
        ck.format = CHECKPOINT_FORMAT;
        ck.fingerprint = begin.fingerprint;
        ck.segments = begin.segments + 1;
        ck.elapsed_seconds = begin.elapsed_seconds + std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        ck.complete = state.complete;
        ck.core = state.core;
        ck.problem = state.problem;
        ck.tasks = state.tasks;
        if (!dfscore::write_atomic(s.checkpoint_path, ck, error)) return false;
        ++written;
        return true;
    };

    dfscore::DistributedResult<Counters> result;
    try {
        result = dfscore::run_distributed<Counters>(policy, source, transport, root ? begin.tasks : std::vector<dfscore::Task>{},
                                                    options, [&](unsigned, Counters& c) { return make_emit(c); },
                                                    begin.core, begin.problem, control);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "hp: rank %d: %s\n", transport.rank(), e.what());
        std::fflush(stderr);
        transport.abort(ERROR);
    }
    transport.finish();
    if (!root) return result.status == dfscore::RunStatus::Complete ? OK : INTERRUPTED;
    for (const auto& w : result.warnings) std::fprintf(stderr, "hp: warning: %s\n", w.c_str());

    if (result.status != dfscore::RunStatus::Complete) {
        const bool saved = result.status == dfscore::RunStatus::Interrupted;
        std::printf("INTERRUPTED (signal): %s\n", saved ? ("checkpoint written to " + s.checkpoint_path).c_str() : "no checkpoint written");
        std::printf("saved so far:\n");
        print_problem(result.problem);
        print_core(result.core);
        return saved ? INTERRUPTED : INTERRUPTED_UNSAVED;
    }
    print_problem(result.problem);
    print_core(result.core);
    std::printf("ranks                     %d (%u workers each, %s)\n", result.ranks, s.threads, s.strategy.c_str());
    std::printf("tasks_moved               %llu (requests %llu, donations %llu, refusals %llu%s)\n",
                (unsigned long long)result.strategy.tasks_received, (unsigned long long)result.strategy.requests,
                (unsigned long long)result.strategy.donations, (unsigned long long)result.strategy.refusals,
                s.strategy == "stealing" ? (", token rounds " + std::to_string(result.strategy.token_rounds)).c_str() : "");
    // Balance: how each rank spent this run (timing-dependent, so not part of the summary)
    {
        double capacity = 0, busy = 0;
        std::uint64_t visited = 0;
        for (const auto& r : result.per_rank) visited += r.core.nodes_visited;
        std::printf("per rank:  rank  seconds  starved%%  worker_idle%%  nodes%%  tasks_in  donated  requests  refused\n");
        for (std::size_t k = 0; k < result.per_rank.size(); ++k) {
            const auto& r = result.per_rank[k];
            const double run = double(r.run_ns), worker_time = run * r.workers;
            capacity += worker_time;
            busy += worker_time - double(r.core.worker_idle_ns);
            std::printf("           %4zu  %7.2f  %8.1f  %12.1f  %6.1f  %8llu  %7llu  %8llu  %7llu\n", k, run * 1e-9,
                        run > 0 ? 100 * r.starved_ns / run : 0.0,
                        worker_time > 0 ? 100 * double(r.core.worker_idle_ns) / worker_time : 0.0,
                        visited ? 100.0 * double(r.core.nodes_visited) / double(visited) : 0.0,
                        (unsigned long long)r.strategy.tasks_received, (unsigned long long)r.strategy.donations,
                        (unsigned long long)r.strategy.requests, (unsigned long long)r.strategy.refusals);
        }
        std::printf("worker_utilisation        %.1f%% (busy worker time / workers x run time, over all ranks)\n",
                    capacity > 0 ? 100 * busy / capacity : 0.0);
    }
    if (written > 0) {
        std::printf("checkpoints_written       %llu (%llu tasks caught in transit)\n", (unsigned long long)written,
                    (unsigned long long)result.late_tasks);
    }
    std::printf("seconds                   %.2f\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
    return finished_status(result.problem, s.config.omega);
}
#endif

} // namespace

int main(int argc, char** argv) {
    dfscore::stop_signals::install(); // First, so an early signal is not fatal
#ifdef HP_MPI
    // MPI starts before anything else, and only for --mpi (hp_mpi also runs on its own)
    std::optional<dfscore::MpiSession> mpi_session;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--mpi") == 0) {
            mpi_session.emplace(argc, argv);
            int rank = 0;
            MPI_Comm_rank(MPI_COMM_WORLD, &rank);
            if (rank != 0 && !std::freopen("/dev/null", "w", stdout)) return ERROR; // Rank 0 alone reports
            break;
        }
    }
#endif
    Settings s;
    s.config.omega = 0;
    try {
        for (int i = 1; i < argc; ++i) {
            const std::string arg = argv[i];
            auto value = [&]() -> std::string {
                if (i + 1 >= argc) throw std::invalid_argument(arg + " needs a value");
                return argv[++i];
            };
            if (arg == "--omega") s.config.omega = std::stoul(value());
            else if (arg == "--alpha") s.config.criterion.alpha = hp::Alpha::parse(value());
            else if (arg == "--floor") s.config.criterion.floor = parse_integer(value());
            else if (arg == "--n2") s.config.criterion.n2 = hp::parse_n2_bound(value());
            else if (arg == "--threads") s.threads = static_cast<unsigned>(std::stoul(value()));
            else if (arg == "--dry-run") s.dry_run = true;
            else if (arg == "--count-candidates") s.dry_options.count_candidates = true;
            else if (arg == "--exact-leaf-bounds") s.dry_options.exact_leaf_bounds = s.search_options.exact_leaf_bounds = true;
            else if (arg == "--leaf-grid") s.config.leaf_grid = std::stoul(value());
            else if (arg == "--kernel-max") s.config.window.kernel_max = std::stoul(value());
            else if (arg == "--large-max") s.config.window.large_max = std::stoul(value());
            else if (arg == "--trial-max") s.trial_max = static_cast<std::uint32_t>(std::stoul(value()));
            else if (arg == "--root-limit") s.root_limit = std::stoull(value());
            else if (arg == "--checkpoint") s.checkpoint_path = value();
            else if (arg == "--checkpoint-interval") s.checkpoint_seconds = std::stod(value());
            else if (arg == "--resume") s.resume_path = value();
            else if (arg == "--resume-any-commit") s.resume_any_commit = true;
            else if (arg == "--make-shards") s.make_shards_dir = value();
            else if (arg == "--shards") s.shard_count = std::stoul(value());
            else if (arg == "--shard-tasks") s.shard_tasks = std::stoul(value());
            else if (arg == "--merge-shards") s.merge_shards_dir = value();
            else if (arg == "--mpi") s.mpi = true;
            else if (arg == "--strategy") s.strategy = value();
            else if (arg == "--mode") s.mode = value();
            else if (arg == "--split-interval") s.split_interval = std::stoul(value());
            else if (arg == "--progress") s.progress_seconds = std::stod(value());
            else if (arg == "--help") { usage(); return OK; }
            else throw std::invalid_argument("unknown option " + arg);
        }
        if (s.config.omega == 0) throw std::invalid_argument("--omega is required");
        if (s.threads < 1) throw std::invalid_argument("--threads must be at least 1");
        if (s.mode.empty()) s.mode = s.threads > 1 ? "parallel" : "single";
        if (s.mode != "parallel" && s.mode != "single" && s.mode != "split-test") throw std::invalid_argument("bad --mode");
        if (s.trial_max < 3) throw std::invalid_argument("--trial-max must be at least 3");
        const bool shard_command = !s.make_shards_dir.empty() || !s.merge_shards_dir.empty();
        if (!s.make_shards_dir.empty() && !s.merge_shards_dir.empty()) throw std::invalid_argument("--make-shards or --merge-shards, not both");
        if (!s.make_shards_dir.empty() && s.shard_count == 0) throw std::invalid_argument("--make-shards needs --shards K");
        if (shard_command && (!s.checkpoint_path.empty() || !s.resume_path.empty())) {
            throw std::invalid_argument("--make-shards / --merge-shards do not take --checkpoint or --resume");
        }
        if (s.checkpoint_seconds <= 0) throw std::invalid_argument("--checkpoint-interval must be positive");
        if (s.strategy != "coordinator" && s.strategy != "stealing") throw std::invalid_argument("bad --strategy");
        if (s.mpi) {
#ifndef HP_MPI
            throw std::invalid_argument("--mpi needs the MPI build (make hp-mpi)");
#endif
            if (shard_command || (s.mode != "parallel" && s.mode != "single")) {
                throw std::invalid_argument("--mpi does not take --make-shards, --merge-shards or --mode split-test");
            }
        }
        if (s.mode == "split-test" && (!s.checkpoint_path.empty() || !s.resume_path.empty())) {
            throw std::invalid_argument("--mode split-test does not checkpoint");
        }
        if (!s.checkpoint_path.empty() && s.resume_path != s.checkpoint_path && ::access(s.checkpoint_path.c_str(), F_OK) == 0) {
            throw std::invalid_argument("'" + s.checkpoint_path + "' exists: resume it with --resume " + s.checkpoint_path
                                        + " or remove it");
        }
        if (!s.checkpoint_path.empty()) {
            std::string error;
            if (!dfscore::check_writable(s.checkpoint_path, error)) throw std::invalid_argument(error);
        }
    } catch (const std::exception& e) {
        std::cerr << "hp: " << e.what() << "\n";
        usage();
        return REFUSED;
    }

    try {
        if (!s.merge_shards_dir.empty()) {
            return s.dry_run ? merge_shards_command<hp::DryRunCounters>(s) : merge_shards_command<hp::SearchCounters>(s);
        }
        const auto start = std::chrono::steady_clock::now();
        dfscore::PrimeSource source;
        const hp::HpPolicy policy(s.config, source);
        const auto& c = s.config;
        std::printf("hp %s: omega %zu, alpha %llu/%llu, floor %s, N2 bound %s, mode %s", s.dry_run ? "dry run" : "search",
                    c.omega, (unsigned long long)c.criterion.alpha.numerator,
                    (unsigned long long)c.criterion.alpha.denominator, decimal(c.criterion.floor).c_str(),
                    hp::n2_bound_name(c.criterion.n2), s.mode.c_str());
        if (s.mode == "parallel") std::printf(", %u threads", s.threads);
        if (s.mpi) std::printf(" per rank, MPI, %s", s.strategy.c_str());
        if (s.mode == "split-test") std::printf(", split every %zu", s.split_interval);
        std::printf(", commit %s\n", HP_COMMIT);
        std::printf("splits: kernel %zu..%zu, large %zu..%zu; leaf bounds: %s (grid %zu)", c.window.kernel_min,
                    c.window.kernel_max, c.window.large_min, c.window.large_max,
                    s.dry_options.exact_leaf_bounds ? "exact" : "grid", c.leaf_grid);
        if (s.dry_run) std::printf("; candidates %s\n", s.dry_options.count_candidates ? "counted" : "not counted");
        else std::printf("; trial division 3..%u, roots up to %llu\n", s.trial_max, (unsigned long long)s.root_limit);
        const hp::UInt128 root_bound = policy.root().bound;
        std::printf("root bound (first %zu primes): %s (10^%.3f)\n", c.omega, decimal(root_bound).c_str(),
                    std::log10(hp::to_double(root_bound)));
        std::fflush(stdout);

        if (!s.make_shards_dir.empty()) {
            return s.dry_run ? make_shards_command<hp::DryRunCounters>(s, policy, source)
                             : make_shards_command<hp::SearchCounters>(s, policy, source);
        }
#ifdef HP_MPI
        if (s.mpi) {
            if (s.dry_run) {
                return run_mpi<hp::DryRunCounters>(
                    s, policy, source,
                    [&](hp::DryRunCounters& counters) { return hp::DryRunEmit(policy, s.dry_options, counters); }, start);
            }
            const dfscore::TrialDivision trial(3, s.trial_max);
            const hp::Verifier verifier(&trial, s.root_limit);
            return run_mpi<hp::SearchCounters>(
                s, policy, source,
                [&](hp::SearchCounters& counters) { return hp::SearchEmit(policy, verifier, s.search_options, counters); },
                start);
        }
#endif
        if (s.dry_run) {
            return run<hp::DryRunCounters>(
                s, policy, source,
                [&](hp::DryRunCounters& counters) { return hp::DryRunEmit(policy, s.dry_options, counters); }, start);
        }
        const dfscore::TrialDivision trial(3, s.trial_max);
        const hp::Verifier verifier(&trial, s.root_limit);
        return run<hp::SearchCounters>(
            s, policy, source,
            [&](hp::SearchCounters& counters) { return hp::SearchEmit(policy, verifier, s.search_options, counters); },
            start);
    } catch (const std::exception& e) {
        std::cerr << "hp: " << e.what() << "\n";
        return ERROR;
    }
}
