// check.hpp: a minimal test harness (no external framework).
// CHECK(cond) records a failure and continues; each test's main returns
// report(), which prints a summary and exits non-zero on any failure.
#pragma once

#include <cstdio>
#include <cstdlib>

namespace check {
inline int failures = 0;
inline int checks = 0;

inline int report(const char* name) {
    if (failures == 0) {
        std::printf("[PASS] %s: %d checks\n", name, checks);
        return EXIT_SUCCESS;
    }
    std::printf("[FAIL] %s: %d of %d checks failed\n", name, failures, checks);
    return EXIT_FAILURE;
}
} // namespace check

#define CHECK(condition)                                                                    \
    do {                                                                                    \
        ++check::checks;                                                                    \
        if (!(condition)) {                                                                 \
            ++check::failures;                                                              \
            std::printf("  check failed: %s  (%s:%d)\n", #condition, __FILE__, __LINE__);   \
        }                                                                                   \
    } while (0)
