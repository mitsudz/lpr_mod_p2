// test_checkpoint.cpp: checkpoint files and controlled runs (misc_tooling/checkpoint.hpp,
// parallelism_kernel/run_control.hpp), on the toy problem.
//  - serialize / parse / write_atomic / load round-trip exactly;
//  - damaged, truncated, edited or mismatched files are rejected;
//  - periodic checkpoints do not change a run's results, and the final
//    checkpoint is complete (resuming it returns the same statistics);
//  - chains of runs stopped at random moments and resumed with other thread
//    counts end with exactly the statistics of one uninterrupted run.
#include "check.hpp"
#include "toy_policies.hpp"

#include "core/dfs.hpp"
#include "core/misc_tooling/checkpoint.hpp"
#include "core/parallelism_kernel/run_control.hpp"

#include <chrono>
#include <cstdio>
#include <fstream>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace dfscore;

namespace {

using Ck = Checkpoint<toy::Counters>;

const char* FORMAT = "toy-checkpoint";

std::string scratch_path(const char* name) { return std::string("build/") + name; }

Ck fresh(const toy::ProductTuples& policy) {
    Ck ck;
    ck.format = FORMAT;
    ck.fingerprint.set("k", std::to_string(policy.k));
    ck.fingerprint.set("bound", std::to_string(policy.bound));
    ck.tasks = {DfsStack<toy::ProductTuples>::root_task(policy)};
    return ck;
}

auto collector_factory() {
    return [](unsigned, toy::Counters& counters) { return toy::Collector{&counters}; };
}

ControlOptions options_with(unsigned workers, const std::string& path, int checkpoint_ms) {
    ControlOptions options;
    options.scheduler.workers = workers;
    options.checkpoint_path = path;
    options.checkpoint_interval = std::chrono::milliseconds(checkpoint_ms);
    options.poll_interval = std::chrono::milliseconds(2);
    return options;
}

void check_file_format() {
    Ck ck;
    ck.format = FORMAT;
    ck.fingerprint.set("omega", "9");
    ck.fingerprint.set("alpha", "661/1000");
    ck.segments = 3;
    ck.elapsed_seconds = 1234.5678901234567;
    ck.core.nodes_visited = 12345;
    ck.core.checksum = 0xfedcba9876543210ULL;
    ck.core.expansions_by_kind[3] = 7;
    ck.problem.tuples = 99;
    ck.problem.product_sum = 1ULL << 63;
    ck.tasks = {Task{0, UNBOUNDED, 2, {2, 7, 11}}, Task{1, 1000, 1, {2, 13}}};

    const std::string text = serialize(ck);
    Ck back;
    back.format = FORMAT;
    std::string error;
    CHECK(parse(text, back, error));
    CHECK(serialize(back) == text);
    CHECK(back.fingerprint == ck.fingerprint && back.tasks == ck.tasks && back.problem == ck.problem);
    CHECK(back.core.same_search_as(ck.core) && back.segments == 3 && back.elapsed_seconds == ck.elapsed_seconds);

    // Atomic write and load
    const std::string path = scratch_path("test_checkpoint_format.ckpt");
    CHECK(write_atomic(path, ck, error));
    Ck loaded;
    loaded.format = FORMAT;
    CHECK(load(path, loaded, error));
    CHECK(serialize(loaded) == text);

    // Rejections
    auto rejected = [&](const std::string& bad, const char* expected_format = FORMAT) {
        Ck out;
        out.format = expected_format;
        std::string why;
        return !parse(bad, out, why) && !why.empty();
    };
    CHECK(rejected(text.substr(0, text.size() / 2)));                 // Truncated
    std::string edited = text;
    edited[edited.find("tuples 99") + 7] = '8';                       // An edited counter
    CHECK(rejected(edited));
    CHECK(rejected(text, "other-checkpoint"));                        // Another problem's file
    CHECK(rejected(""));
    {
        Ck inconsistent = ck;
        inconsistent.complete = true;                                 // Complete, but with tasks
        CHECK(rejected(serialize(inconsistent)));
    }
    {
        Ck no_counter = ck;
        std::string t = serialize(no_counter);
        // Remove a counter line and recompute the checksum: still rejected (field missing)
        const std::size_t at = t.find("problem product_sum");
        t.erase(at, t.find('\n', at) - at + 1);
        t = t.substr(0, t.rfind("checksum "));
        t += "checksum " + checkpoint_detail::hex64(checkpoint_detail::fnv1a(t)) + "\n";
        CHECK(rejected(t));
    }
    // Fingerprint differences
    Fingerprint other = ck.fingerprint;
    other.set("alpha", "660/1000");
    other.set("commit", "abc");
    const auto differences = fingerprint_differences(ck.fingerprint, other);
    CHECK(differences.size() == 2);
    CHECK(fingerprint_differences(ck.fingerprint, other, {"alpha", "commit"}).empty());
    // A fingerprint value with a space cannot be written
    Ck spaced = ck;
    spaced.fingerprint.set("note", "two words");
    CHECK(!write_atomic(path, spaced, error));
}

struct Reference {
    CoreCounters core;
    toy::Counters problem;
};

void check_periodic(const toy::ProductTuples& policy, const PrimeSource& source, const Reference& reference) {
    const std::string path = scratch_path("test_checkpoint_periodic.ckpt");
    std::remove(path.c_str());
    const auto result = run_controlled(policy, source, fresh(policy), options_with(8, path, 3), collector_factory(),
                                       [](const auto&) {});
    std::printf("  periodic: %llu checkpoints written\n", (unsigned long long)result.checkpoints_written);
    CHECK(result.status == RunStatus::Complete);
    CHECK(result.checkpoints_written >= 3);
    CHECK(result.warnings.empty());
    CHECK(result.core.same_search_as(reference.core) && result.problem == reference.problem);
    // The final checkpoint is complete; resuming it returns the same statistics
    Ck final_ck;
    final_ck.format = FORMAT;
    std::string error;
    CHECK(load(path, final_ck, error) && final_ck.complete && final_ck.tasks.empty());
    const auto again = run_controlled(policy, source, final_ck, options_with(2, path, 1000), collector_factory(),
                                      [](const auto&) {});
    CHECK(again.status == RunStatus::Complete && again.problem == reference.problem);
    CHECK(again.core.same_search_as(reference.core));
}

void check_interrupt_chains(const toy::ProductTuples& policy, const PrimeSource& source, const Reference& reference) {
    std::mt19937_64 rng(5);
    const std::string path = scratch_path("test_checkpoint_chain.ckpt");
    int chains_exact = 0, total_runs = 0;
    const int CHAINS = 6;
    for (int chain = 0; chain < CHAINS; ++chain) {
        std::remove(path.c_str());
        Ck start = fresh(policy);
        RunResult<toy::Counters> result;
        int runs = 0;
        while (true) {
            ++runs;
            const unsigned workers = std::vector<unsigned>{1, 2, 3, 8}[rng() % 4];
            const int stop_after_ms = runs >= 8 ? 1000000 : static_cast<int>(5 + rng() % 60);
            stop_signals::reset();
            bool done = false;
            std::mutex m;
            std::condition_variable cv;
            std::thread stopper([&]() {
                std::unique_lock<std::mutex> lock(m);
                if (!cv.wait_for(lock, std::chrono::milliseconds(stop_after_ms), [&]() { return done; })) {
                    stop_signals::request();
                }
            });
            result = run_controlled(policy, source, start, options_with(workers, path, 1 + rng() % 20),
                                    collector_factory(), [](const auto&) {});
            {
                std::lock_guard<std::mutex> lock(m);
                done = true;
            }
            cv.notify_all();
            stopper.join();
            if (result.status == RunStatus::Complete) break;
            CHECK(result.status == RunStatus::Interrupted);
            std::string error;
            start = Ck{};
            start.format = FORMAT;
            if (!load(path, start, error)) {
                std::printf("  load failed: %s\n", error.c_str());
                CHECK(false);
                break;
            }
            CHECK(start.segments == static_cast<std::uint64_t>(runs));
            // The saved statistics are what this run reported
            CHECK(start.problem == result.problem && start.core.same_search_as(result.core));
        }
        total_runs += runs;
        stop_signals::reset();
        if (result.status == RunStatus::Complete && result.problem == reference.problem
            && result.core.same_search_as(reference.core)) {
            ++chains_exact;
        }
    }
    std::printf("  interrupt chains: %d of %d exact (%d runs in all)\n", chains_exact, CHAINS, total_runs);
    CHECK(chains_exact == CHAINS);
    CHECK(total_runs > CHAINS); // Some runs were actually interrupted
}

} // namespace

int main() {
    check_file_format();

    const PrimeSource source;
    toy::ProductTuples policy;
    policy.source = &source;
    policy.k = 4;
    policy.bound = 2'000'000'000;
    policy.skip_3_mod_4_at_odd_depths = true;

    Reference reference;
    toy::Collector emit{&reference.problem};
    run_single(policy, source, emit, reference.core);

    check_periodic(policy, source, reference);
    check_interrupt_chains(policy, source, reference);
    return check::report("test_checkpoint");
}
