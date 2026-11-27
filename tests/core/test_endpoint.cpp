// test_endpoint.cpp: the scheduler's external endpoint (parallelism_kernel/scheduler.hpp),
// with several schedulers ("nodes") in one process joined by a simple mediator
// thread that moves work from busy nodes to idle ones:
//  - the merged statistics equal one single-threaded run exactly (every DFS
//    counter, the checksum, the problem counters), for 2-4 nodes with 1-3
//    workers each, with and without random delays in the mediator;
//  - work actually moves (donations happen), and refusals are handled;
//  - a node paused while a donation waits in its endpoint mailbox lists that
//    donation among its remaining tasks (the region count still matches).
#include "check.hpp"
#include "toy_policies.hpp"

#include "core/dfs.hpp"
#include "core/parallelism_kernel/scheduler.hpp"

#include <chrono>
#include <cstdio>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace dfscore;

namespace {

auto collector_factory() {
    return [](unsigned, toy::Counters& counters) { return toy::Collector{&counters}; };
}
using Node = std::remove_reference_t<decltype(*make_scheduler(std::declval<const toy::ProductTuples&>(),
                                                              std::declval<const PrimeSource&>(), SchedulerOptions{},
                                                              std::vector<Task>{}, std::declval<RunStats<toy::Counters>&>(),
                                                              collector_factory()))>;

struct Outcome {
    CoreCounters core;
    toy::Counters problem;
    unsigned donations = 0, refusals = 0, pause_checks = 0, pause_failures = 0;
};

Outcome run_nodes(const toy::ProductTuples& policy, const PrimeSource& source, std::vector<unsigned> workers,
                  bool delays, std::uint64_t seed) {
    const std::size_t n = workers.size();
    std::vector<RunStats<toy::Counters>> stats(n);
    std::vector<std::unique_ptr<Node>> nodes;
    for (std::size_t i = 0; i < n; ++i) {
        SchedulerOptions options;
        options.workers = workers[i];
        options.external_endpoint = true;
        std::vector<Task> tasks;
        if (i == 0) tasks.push_back(DfsStack<toy::ProductTuples>::root_task(policy));
        nodes.push_back(make_scheduler(policy, source, options, tasks, stats[i], collector_factory()));
    }
    std::vector<std::thread> threads;
    for (auto& node : nodes) threads.emplace_back([&node]() { node->run(); });

    Outcome outcome;
    std::mt19937_64 rng(seed);
    std::vector<int> asked(n, -1); // asked[d] = the hungry node a request at donor d is for
    while (true) {
        bool all_empty = true;
        for (std::size_t d = 0; d < n; ++d) {
            // Collect answers
            if (asked[d] >= 0) {
                Task task;
                const auto status = nodes[d]->collect_donation(task);
                if (status == Node::Donation::Received) {
                    std::string why;
                    if (!nodes[static_cast<std::size_t>(asked[d])]->add_task(std::move(task), &why)) {
                        std::printf("  add_task failed: %s\n", why.c_str());
                        std::abort();
                    }
                    ++outcome.donations;
                    asked[d] = -1;
                } else if (status == Node::Donation::Refused) {
                    ++outcome.refusals;
                    asked[d] = -1;
                }
            }
        }
        for (std::size_t h = 0; h < n; ++h) {
            const bool hungry = nodes[h]->active_regions() == 0;
            const bool awaited = std::find(asked.begin(), asked.end(), static_cast<int>(h)) != asked.end();
            if (!hungry || awaited) continue;
            // Ask a random busy donor without an outstanding request
            const std::size_t d = rng() % n;
            if (d != h && asked[d] < 0 && nodes[d]->active_regions() > 0 && nodes[d]->request_donation()) {
                asked[d] = static_cast<int>(h);
            }
        }
        // Now and then: pause one node and check its remaining tasks are consistent
        if (rng() % 64 == 0) {
            const std::size_t d = rng() % n;
            if (nodes[d]->pause(std::chrono::milliseconds(5000)) == Node::PauseResult::Paused) {
                std::vector<Task> remaining;
                std::string error;
                ++outcome.pause_checks;
                if (!nodes[d]->remaining_tasks(remaining, error)) {
                    ++outcome.pause_failures;
                    std::printf("  pause check: %s\n", error.c_str());
                }
                nodes[d]->resume();
            }
        }
        for (std::size_t i = 0; i < n; ++i) {
            if (nodes[i]->active_regions() != 0 || asked[i] >= 0) all_empty = false;
        }
        if (all_empty) {
            // Every node is empty and nothing is in transit (the mediator moves tasks synchronously)
            for (auto& node : nodes) node->no_more_tasks();
            break;
        }
        if (delays) std::this_thread::sleep_for(std::chrono::microseconds(rng() % 200));
        else std::this_thread::yield();
    }
    for (auto& t : threads) t.join();
    for (auto& s : stats) {
        auto [core, problem] = s.snapshot();
        outcome.core.merge(core);
        outcome.problem.merge(problem);
    }
    return outcome;
}

} // namespace

int main() {
    const PrimeSource source;
    toy::ProductTuples policy;
    policy.source = &source;
    policy.k = 4;
    policy.bound = 300'000'000;
    policy.skip_3_mod_4_at_odd_depths = true;

    CoreCounters reference_core;
    toy::Counters reference;
    toy::Collector emit{&reference};
    run_single(policy, source, emit, reference_core);

    unsigned total_donations = 0, total_pause_checks = 0;
    int config = 0;
    for (const std::vector<unsigned>& workers :
         {std::vector<unsigned>{1, 1}, {2, 1}, {1, 3}, {2, 2, 2}, {3, 1, 2, 1}, {1, 1, 1, 1}}) {
        for (bool delays : {false, true}) {
            const Outcome o = run_nodes(policy, source, workers, delays, 17 + config++);
            CHECK(o.core.same_search_as(reference_core));
            CHECK(o.problem == reference);
            CHECK(o.pause_failures == 0);
            total_donations += o.donations;
            total_pause_checks += o.pause_checks;
            std::printf("  %zu nodes, workers", workers.size());
            for (unsigned w : workers) std::printf(" %u", w);
            std::printf("%s: %u donations, %u refusals, %u pause checks\n", delays ? " (delays)" : "", o.donations,
                        o.refusals, o.pause_checks);
        }
    }
    CHECK(total_donations > 0);
    CHECK(total_pause_checks > 0);
    return check::report("test_endpoint");
}
