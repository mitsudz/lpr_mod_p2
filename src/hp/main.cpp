// hp: the h(p) < p^alpha support search for one omega (docs/plan.md, M3).
//
//   hp --omega N [--alpha 0.661] [--floor 1e16] [--threads T] --dry-run
//      [--count-candidates] [--exact-leaf-bounds] [--leaf-grid G]
//      [--kernel-max K] [--large-max L] [--mode parallel|single|split-test]
//      [--split-interval I] [--progress SECONDS]
//
// Only the dry run exists so far: it runs the DFS, counts the supports that
// need work (and optionally their candidates p = Qd + 1), and prints a summary
// whose DFS counters and checksum must agree across modes and thread counts.
#include "hp/dry_run.hpp"
#include "hp/policy.hpp"

#include "core/dfs.hpp"
#include "core/parallelism_kernel/scheduler.hpp"
#include "core/parallelism_kernel/split.hpp"

#include <atomic>
#include <chrono>
#include <cctype>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>

namespace {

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
    auto power = [&](std::size_t at, std::size_t skip) {
        hp::UInt128 mantissa = 0;
        for (std::size_t i = 0; i < at; ++i) {
            if (!std::isdigit(static_cast<unsigned char>(text[i]))) throw std::invalid_argument("bad number: " + text);
            mantissa = mantissa * 10 + hp::UInt128(text[i] - '0');
        }
        const int exponent = std::stoi(text.substr(at + skip));
        if (exponent < 0 || exponent > 37) throw std::invalid_argument("bad exponent: " + text);
        for (int i = 0; i < exponent; ++i) mantissa *= 10;
        return mantissa;
    };
    if (auto e = text.find('e'); e != std::string::npos) return power(e, 1);
    if (auto c = text.find('^'); c != std::string::npos) {
        if (text.substr(0, c) != "10") throw std::invalid_argument("bad number: " + text);
        hp::UInt128 n = 1;
        const int exponent = std::stoi(text.substr(c + 1));
        if (exponent < 0 || exponent > 37) throw std::invalid_argument("bad exponent: " + text);
        for (int i = 0; i < exponent; ++i) n *= 10;
        return n;
    }
    hp::UInt128 n = 0;
    if (text.empty()) throw std::invalid_argument("bad number: empty");
    for (char c : text) {
        if (!std::isdigit(static_cast<unsigned char>(c))) throw std::invalid_argument("bad number: " + text);
        n = n * 10 + hp::UInt128(c - '0');
    }
    return n;
}

void usage() {
    std::cerr << "usage: hp --omega N [--alpha 0.661] [--floor 1e16] [--threads T] --dry-run\n"
                 "          [--count-candidates] [--exact-leaf-bounds] [--leaf-grid G]\n"
                 "          [--kernel-max K] [--large-max L] [--mode parallel|single|split-test]\n"
                 "          [--split-interval I] [--progress SECONDS]\n";
}

void print_summary(const dfscore::CoreCounters& core, const hp::DryRunCounters& problem, double seconds) {
    const hp::UInt128 largest = problem.largest_bound();
    std::printf("supports            %llu\n", (unsigned long long)problem.supports);
    std::printf("supports_empty      %llu\n", (unsigned long long)problem.supports_empty);
    std::printf("candidates          %llu\n", (unsigned long long)problem.candidates);
    std::printf("largest_bound       %s (10^%.3f)\n", decimal(largest).c_str(),
                largest > 0 ? std::log10(hp::to_double(largest)) : 0.0);
    std::printf("largest_last_prime  %llu\n", (unsigned long long)problem.largest_last_prime);
    std::printf("nodes_visited       %llu\n", (unsigned long long)core.nodes_visited);
    std::printf("expansions          minimal_completion %llu, first_child_reused %llu, leaf %llu\n",
                (unsigned long long)core.expansions_by_kind[hp::HpPolicy::MINIMAL_COMPLETION],
                (unsigned long long)core.expansions_by_kind[hp::HpPolicy::FIRST_CHILD_REUSED],
                (unsigned long long)core.expansions_by_kind[hp::HpPolicy::LEAF]);
    std::printf("checksum            0x%016llx\n", (unsigned long long)core.checksum);
    std::printf("regions_split       %llu\n", (unsigned long long)core.regions_split);
    std::printf("seconds             %.2f\n", seconds);
}

} // namespace

int main(int argc, char** argv) {
    hp::PolicyConfig config;
    config.omega = 0;
    hp::DryRunOptions options;
    bool dry_run = false;
    unsigned threads = std::max(1u, std::thread::hardware_concurrency());
    std::string mode;
    std::size_t split_interval = 1000;
    double progress_seconds = 0;
    try {
        for (int i = 1; i < argc; ++i) {
            const std::string arg = argv[i];
            auto value = [&]() -> std::string {
                if (i + 1 >= argc) throw std::invalid_argument(arg + " needs a value");
                return argv[++i];
            };
            if (arg == "--omega") config.omega = std::stoul(value());
            else if (arg == "--alpha") config.criterion.alpha = hp::Alpha::parse(value());
            else if (arg == "--floor") config.criterion.floor = parse_integer(value());
            else if (arg == "--threads") threads = static_cast<unsigned>(std::stoul(value()));
            else if (arg == "--dry-run") dry_run = true;
            else if (arg == "--count-candidates") options.count_candidates = true;
            else if (arg == "--exact-leaf-bounds") options.exact_leaf_bounds = true;
            else if (arg == "--leaf-grid") config.leaf_grid = std::stoul(value());
            else if (arg == "--kernel-max") config.window.kernel_max = std::stoul(value());
            else if (arg == "--large-max") config.window.large_max = std::stoul(value());
            else if (arg == "--mode") mode = value();
            else if (arg == "--split-interval") split_interval = std::stoul(value());
            else if (arg == "--progress") progress_seconds = std::stod(value());
            else if (arg == "--help") { usage(); return 0; }
            else throw std::invalid_argument("unknown option " + arg);
        }
        if (config.omega == 0) throw std::invalid_argument("--omega is required");
        if (!dry_run) throw std::invalid_argument("only --dry-run is implemented so far");
        if (mode.empty()) mode = threads > 1 ? "parallel" : "single";
        if (mode != "parallel" && mode != "single" && mode != "split-test") throw std::invalid_argument("bad --mode");
    } catch (const std::exception& e) {
        std::cerr << "hp: " << e.what() << "\n";
        usage();
        return 2;
    }

    try {
        const auto start = std::chrono::steady_clock::now();
        dfscore::PrimeSource source;
        const hp::HpPolicy policy(config, source);
        std::printf("hp dry run: omega %zu, alpha %llu/%llu, floor %s, mode %s", config.omega,
                    (unsigned long long)config.criterion.alpha.numerator,
                    (unsigned long long)config.criterion.alpha.denominator, decimal(config.criterion.floor).c_str(),
                    mode.c_str());
        if (mode == "parallel") std::printf(", %u threads", threads);
        if (mode == "split-test") std::printf(", split every %zu", split_interval);
        std::printf("\nsplits: kernel <= %zu, large <= %zu; leaf bounds: %s (grid %zu); candidates %s\n",
                    config.window.kernel_max, config.window.large_max,
                    options.exact_leaf_bounds ? "exact" : "grid", config.leaf_grid,
                    options.count_candidates ? "counted" : "not counted");
        const hp::UInt128 root_bound = policy.root().bound;
        std::printf("root bound (first %zu primes): %s (10^%.3f)\n", config.omega, decimal(root_bound).c_str(),
                    std::log10(hp::to_double(root_bound)));
        std::fflush(stdout);

        dfscore::CoreCounters core;
        hp::DryRunCounters problem;
        if (mode == "single" || mode == "split-test") {
            hp::DryRunEmit emit(policy, options, problem);
            if (mode == "single") dfscore::run_single(policy, source, emit, core);
            else dfscore::run_split_test(policy, source, emit, core, split_interval, false);
        } else {
            dfscore::RunStats<hp::DryRunCounters> stats;
            dfscore::SchedulerOptions scheduler_options;
            scheduler_options.workers = threads;
            auto scheduler = dfscore::make_scheduler(
                policy, source, scheduler_options, {dfscore::DfsStack<hp::HpPolicy>::root_task(policy)}, stats,
                [&](unsigned, hp::DryRunCounters& counters) { return hp::DryRunEmit(policy, options, counters); });
            std::mutex mutex;
            std::condition_variable done_signal;
            bool done = false;
            std::thread monitor;
            if (progress_seconds > 0) {
                monitor = std::thread([&]() {
                    std::unique_lock<std::mutex> lock(mutex);
                    while (!done_signal.wait_for(lock, std::chrono::duration<double>(progress_seconds),
                                                 [&]() { return done; })) {
                        const auto [c, p] = stats.snapshot();
                        const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
                        std::fprintf(stderr, "progress: %.0f s, supports %llu, candidates %llu, nodes %llu, regions %u\n", t,
                                     (unsigned long long)p.supports, (unsigned long long)p.candidates,
                                     (unsigned long long)c.nodes_visited, scheduler->active_regions());
                    }
                });
            }
            scheduler->run();
            {
                std::lock_guard<std::mutex> lock(mutex);
                done = true;
            }
            done_signal.notify_all();
            if (monitor.joinable()) monitor.join();
            std::tie(core, problem) = stats.snapshot();
        }
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        print_summary(core, problem, seconds);
    } catch (const std::exception& e) {
        std::cerr << "hp: " << e.what() << "\n";
        return 1;
    }
    return 0;
}
