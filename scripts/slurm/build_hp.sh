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
#   HP_MPI        1 to also build $HP_BUILD_DIR/release/hp_mpi (make hp-mpi)
#   HP_MPICXX     the MPI compiler wrapper (default mpicxx)
#
# Every build first runs test_det_math with hp's own flags (a second): if the
# compiler or CPU rounds the screening doubles differently from the golden
# table, that compiler is skipped, since runs would no longer agree bit for bit
# with runs elsewhere.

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
    # Always (about a second): the screening doubles must give the golden bits with
    # exactly the flags hp is built with, or runs would differ between machines
    bdir="${HP_BUILD_DIR:-build}"
    if ! make BUILD="$bdir" "$bdir/release/test_det_math" CXX="$cxx" CXXFLAGS="-O3 $flags" > ${tb}.log 2>&1 \
        || ! "$bdir/release/test_det_math"; then
        log "test_det_math fails with $cxx $flags: its doubles round differently; trying the next compiler"
        continue
    fi
    if make BUILD="$bdir" hp CXX="$cxx" EXTRA_CXXFLAGS="$flags" ${HP_COMMIT:+HP_COMMIT=$HP_COMMIT}; then
        log "built $bdir/release/hp"
        if [ "${HP_MPI:-0}" = 1 ]; then
            # The MPI wrapper compiles with the same compiler (Open MPI: OMPI_CXX, MPICH: MPICH_CXX)
            if OMPI_CXX="$cxx" MPICH_CXX="$cxx" make BUILD="$bdir" hp-mpi MPICXX="${HP_MPICXX:-mpicxx}" \
                EXTRA_CXXFLAGS="$flags" ${HP_COMMIT:+HP_COMMIT=$HP_COMMIT}; then
                log "built $bdir/release/hp_mpi"
            else
                log "building hp_mpi failed (is an MPI module loaded? HP_MPICXX=${HP_MPICXX:-mpicxx})"
                exit 1
            fi
        fi
        rm -f ${tb} ${tb}.cpp ${tb}.log
        exit 0
    fi
    log "building hp with $cxx failed; trying the next compiler"
done
log "no compiler could build hp"
exit 1
