#!/usr/bin/env bash
# checkpoint_chain.sh HP: interrupt / resume chains of the hp binary.
#
# For a small full search and a small dry run (alpha = 3/4, floor 10^8), each
# chain runs hp with --checkpoint, sends SIGTERM, SIGINT or SIGUSR1 after a
# random delay, and resumes with a random thread count, until a run finishes.
# The final summary (every counter and the checksum) must equal an
# uninterrupted single-threaded run's, and resuming the complete checkpoint
# must print it again. Also checks the refusals (exit 2): an existing
# checkpoint without --resume, a different alpha, a dry run resuming a search,
# an edited file, a truncated file.
#
# Works in build/hp_chain/ (created if needed; only its own files are replaced).
set -u
HP=${1:-build/release/hp}
DIR=build/hp_chain
mkdir -p "$DIR"
failures=0
fail() { echo "  FAIL: $*"; failures=$((failures + 1)); }

# The lines that must agree (not timings, splits or checkpoint counts)
summary() { grep -E '^(supports|supports_empty|candidates|composite_|primes|h_differs|largest_|h_histogram|unresolved|failures|nodes_visited|expansions|checksum)' "$1"; }

chain() { # name, number of chains, hp arguments...
    local name=$1 chains=$2
    shift 2
    "$HP" "$@" --threads 1 > "$DIR/reference.out" 2>&1 || { fail "$name: reference run failed"; return; }
    summary "$DIR/reference.out" > "$DIR/reference.sum"
    local exact=0 runs_total=0 c
    for ((c = 1; c <= chains; c++)); do
        rm -f "$DIR/run.ckpt" "$DIR/run.ckpt.tmp"
        local runs=0 status=4
        local resume=()
        while [ "$status" -ne 0 ]; do
            runs=$((runs + 1))
            local threads=$(( (RANDOM % 4) * 2 + 1 ))
            "$HP" "$@" --threads "$threads" --checkpoint "$DIR/run.ckpt" --checkpoint-interval 0.2 ${resume[@]+"${resume[@]}"} \
                > "$DIR/run.out" 2>&1 &
            local pid=$!
            if [ "$runs" -lt 6 ]; then
                sleep "0.$(( RANDOM % 9 + 1 ))"
                local signals=(TERM INT USR1)
                kill -"${signals[RANDOM % 3]}" "$pid" 2>/dev/null
            fi
            wait "$pid"
            status=$?
            if [ "$status" -ne 0 ] && [ "$status" -ne 4 ]; then
                fail "$name chain $c run $runs: exit $status"
                tail -5 "$DIR/run.out" | sed 's/^/    /'
                break
            fi
            resume=(--resume "$DIR/run.ckpt")
        done
        runs_total=$((runs_total + runs))
        summary "$DIR/run.out" > "$DIR/final.sum"
        if cmp -s "$DIR/final.sum" "$DIR/reference.sum"; then
            exact=$((exact + 1))
        else
            fail "$name chain $c: final summary differs"
            diff "$DIR/reference.sum" "$DIR/final.sum" | head -5 | sed 's/^/    /'
        fi
        # Resuming the complete checkpoint prints the same summary
        "$HP" "$@" --resume "$DIR/run.ckpt" > "$DIR/again.out" 2>&1 || fail "$name: resuming the complete checkpoint failed"
        summary "$DIR/again.out" | cmp -s - "$DIR/reference.sum" || fail "$name: complete checkpoint summary differs"
    done
    echo "  $name: $exact of $chains chains exact ($runs_total runs)"
}

SEARCH=(--omega 6 --alpha 3/4 --floor 1e8)
DRY=(--omega 7 --alpha 3/4 --floor 1e8 --dry-run --count-candidates)
chain "search omega 6" 5 "${SEARCH[@]}"
chain "dry run omega 7" 3 "${DRY[@]}"

# Refusals (exit 2)
rm -f "$DIR/r.ckpt" "$DIR/r.ckpt.tmp"
"$HP" "${SEARCH[@]}" --checkpoint "$DIR/r.ckpt" > /dev/null 2>&1 || fail "refusals: setup run failed"
"$HP" "${SEARCH[@]}" --checkpoint "$DIR/r.ckpt" > /dev/null 2>&1; [ $? -eq 2 ] || fail "overwriting a checkpoint was not refused"
"$HP" --omega 6 --alpha 0.76 --floor 1e8 --resume "$DIR/r.ckpt" > /dev/null 2>&1; [ $? -eq 2 ] || fail "a different alpha was not refused"
"$HP" "${DRY[@]}" --resume "$DIR/r.ckpt" > /dev/null 2>&1; [ $? -eq 2 ] || fail "a dry run resuming a search was not refused"
sed 's/^problem primes [0-9]*/problem primes 1/' "$DIR/r.ckpt" > "$DIR/edited.ckpt"
"$HP" "${SEARCH[@]}" --resume "$DIR/edited.ckpt" > /dev/null 2>&1; [ $? -eq 2 ] || fail "an edited checkpoint was not refused"
head -c 200 "$DIR/r.ckpt" > "$DIR/truncated.ckpt"
"$HP" "${SEARCH[@]}" --resume "$DIR/truncated.ckpt" > /dev/null 2>&1; [ $? -eq 2 ] || fail "a truncated checkpoint was not refused"

if [ "$failures" -eq 0 ]; then
    echo "[PASS] checkpoint_chain"
else
    echo "[FAIL] checkpoint_chain: $failures failures"
    exit 1
fi
