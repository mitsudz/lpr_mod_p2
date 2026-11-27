#!/bin/bash
# Build build/release/hp in the current directory (a run directory made by
# scripts/submit.sh, or a checkout), on the node that will run it.
#
# Tries compilers in order (HP_CXX if set, else clang++, then g++) until one
# compiles a small C++20 test and then hp itself, adding -march=native when the
# compiler accepts it (the job builds on the node that runs it, so tuning for
# this CPU is safe; a requeued job rebuilds). hp has no dependencies beyond the
# standard library and POSIX.
#
# With HP_TEST=1 it first runs `make test` with the chosen compiler (a few
# minutes): a miscompiling compiler would invalidate the run, so this is
# worth doing once per new cluster or compiler.
#
# Environment (all optional):
#   HP_CXX        compiler to use (default: clang++, then g++)
#   HP_CXXFLAGS   extra flags (an -march/-mcpu here replaces -march=native)
#   HP_NATIVE     0 to build without -march=native
#   HP_COMMIT     commit to compile into the binary (and its checkpoints)
#   HP_TEST       1 to run `make test` with the chosen compiler first
#   HP_BUILD_DIR  build directory (default build); the binary is $HP_BUILD_DIR/release/hp.
#                 Array jobs sharing one run directory give each task its own.

set -euo pipefail
log() { echo "[build_hp] $*"; }
tb=".build_test_$(basename "${HP_BUILD_DIR:-build}")" # Per build directory: array tasks build side by side

native_wanted=1
[ "${HP_NATIVE:-1}" = 0 ] && native_wanted=0
case " ${HP_CXXFLAGS:-} " in *" -march="*|*" -mcpu="*|*" -mtune="*) native_wanted=0 ;; esac

candidates=()
if [ -n "${HP_CXX:-}" ]; then candidates=("$HP_CXX"); else candidates=(clang++ g++); fi

cat > ${tb}.cpp <<'EOF'
#include <atomic>
#include <concepts>
#include <span>
#include <thread>
template <class T> concept C = std::copyable<T>;
int main() {
    static_assert(C<int>);
    __extension__ typedef unsigned __int128 u;
    u x = 3;
    std::thread t([] {});
    t.join();
    return int(x * x % 2) - 1; // 0
}
EOF
for cxx in "${candidates[@]}"; do
    command -v "$cxx" > /dev/null 2>&1 || continue
    flags="${HP_CXXFLAGS:-}"
    if [ "$native_wanted" = 1 ] && echo 'int main() { return 0; }' | "$cxx" -march=native -x c++ - -o /dev/null > /dev/null 2>&1; then
        flags="-march=native $flags"
    fi
    if ! "$cxx" -std=c++20 -O2 $flags ${tb}.cpp -pthread -o ${tb} > ${tb}.log 2>&1 || ! ./${tb}; then
        log "$cxx cannot build C++20 here: $(tail -1 ${tb}.log)"
        continue
    fi
    log "using $cxx ${flags:+with $flags}; commit ${HP_COMMIT:-from git}"
    if [ "${HP_TEST:-0}" = 1 ]; then
        make BUILD="${HP_BUILD_DIR:-build}" test CXX="$cxx" CXXFLAGS="-O2 -g $flags" || { log "tests failed with $cxx"; continue; }
    fi
    if make BUILD="${HP_BUILD_DIR:-build}" hp CXX="$cxx" EXTRA_CXXFLAGS="$flags" ${HP_COMMIT:+HP_COMMIT=$HP_COMMIT}; then
        log "built ${HP_BUILD_DIR:-build}/release/hp"
        rm -f ${tb} ${tb}.cpp ${tb}.log
        exit 0
    fi
    log "building hp with $cxx failed; trying the next compiler"
done
log "no compiler could build hp"
exit 1
