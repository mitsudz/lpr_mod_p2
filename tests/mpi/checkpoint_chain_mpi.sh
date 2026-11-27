#!/usr/bin/env bash
# checkpoint_chain_mpi.sh HP HP_MPI: interrupt / resume chains of hp --mpi.
#
# A small dry run (omega 15, alpha 0.661, candidates counted). Each chain runs
# hp_mpi under mpirun with a random number of ranks (1-3), a random strategy
# and --checkpoint (collected across ranks every 0.3 s), sends SIGUSR1 (which
# mpirun forwards to every rank) after a random delay, and resumes, until a run
# finishes. Some links of each chain resume with plain hp (no MPI) instead, so
# the collected checkpoints are checked to be ordinary ones. The final summary
# (every counter and the checksum) must equal an uninterrupted hp run's.
#
# Works in build/hp_mpi_chain/.
set -u
HP=${1:-build/release/hp}
HP_MPI=${2:-build/release/hp_mpi}
MPIRUN=${MPIRUN:-mpirun}
DIR=build/hp_mpi_chain
mkdir -p "$DIR"
ARGS=(--omega 15 --alpha 0.661 --dry-run --count-candidates)
failures=0
fail() { echo "  FAIL: $*"; failures=$((failures + 1)); }
summary() { grep -E '^(supports|supports_empty|candidates|largest_|nodes_visited|expansions|checksum)' "$1"; }

"$HP" "${ARGS[@]}" --threads 4 > "$DIR/reference.out" 2>&1 || { echo "reference run failed"; exit 1; }
summary "$DIR/reference.out" > "$DIR/reference.sum"

chains=${CHAINS:-4}
exact=0 interrupted=0 plain=0
for ((c = 1; c <= chains; c++)); do
    rm -f "$DIR/run.ckpt" "$DIR/run.ckpt.tmp"
    status=4 runs=0
    resume=()
    while [ "$status" -ne 0 ]; do
        runs=$((runs + 1))
        if [ "$runs" -gt 12 ]; then fail "chain $c: no end after 12 runs"; break; fi
        if [ "$runs" -gt 1 ] && [ $((RANDOM % 3)) = 0 ]; then
            # Resume with plain hp, uninterrupted unless early in the chain
            plain=$((plain + 1))
            "$HP" "${ARGS[@]}" --threads 3 --checkpoint "$DIR/run.ckpt" --checkpoint-interval 0.3 ${resume[@]+"${resume[@]}"} \
                > "$DIR/run.out" 2>&1 &
        else
            ranks=$((RANDOM % 3 + 1))
            strategy=$([ $((RANDOM % 2)) = 0 ] && echo coordinator || echo stealing)
            "$MPIRUN" -np "$ranks" --oversubscribe --bind-to none "$HP_MPI" "${ARGS[@]}" --threads 2 --mpi \
                --strategy "$strategy" --checkpoint "$DIR/run.ckpt" --checkpoint-interval 0.3 ${resume[@]+"${resume[@]}"} \
                > "$DIR/run.out" 2>&1 &
        fi
        pid=$!
        if [ "$runs" -lt 5 ]; then
            sleep "$(awk -v r=$RANDOM 'BEGIN { printf "%.2f", 1 + (r % 300) / 100 }')"
            kill -USR1 "$pid" 2> /dev/null
        fi
        wait "$pid"
        status=$?
        case $status in
            0) ;;
            4) interrupted=$((interrupted + 1)); resume=(--resume "$DIR/run.ckpt") ;;
            *) fail "chain $c run $runs: exit $status"; tail -5 "$DIR/run.out"; break ;;
        esac
    done
    if [ "$status" -eq 0 ]; then
        summary "$DIR/run.out" > "$DIR/run.sum"
        if diff -q "$DIR/reference.sum" "$DIR/run.sum" > /dev/null; then
            exact=$((exact + 1))
        else
            fail "chain $c: summary differs"
            diff "$DIR/reference.sum" "$DIR/run.sum" | head
        fi
    fi
done
echo "  $chains chains, $interrupted interruptions, $plain links resumed without MPI: $exact exact"
[ "$interrupted" -gt 0 ] || fail "no run was interrupted"
if [ "$failures" -eq 0 ]; then echo "[PASS] checkpoint_chain_mpi"; else echo "[FAIL] checkpoint_chain_mpi: $failures"; exit 1; fi
