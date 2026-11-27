#!/usr/bin/env bash
# shards_check.sh HP: static shards end to end with the hp binary.
#
# A small search and a small dry run (alpha = 3/4, floor 10^8) are cut into
# shards (--make-shards), every shard is run with a different thread count (one
# is interrupted by SIGTERM and resumed), and the merge (--merge-shards) must
# print exactly the summary of one uninterrupted single-threaded run: every
# counter, the checksum, and the RESULT line. Refusals: merging with a shard
# missing or unfinished, making shards into a directory that holds some,
# merging under different search options.
#
# Works in build/shard_check/ (only its own files are replaced).
set -u
HP=${1:-build/release/hp}
DIR=build/shard_check
mkdir -p "$DIR"
failures=0
fail() { echo "  FAIL: $*"; failures=$((failures + 1)); }
summary() { grep -E '^(supports|supports_empty|candidates|composite_|primes|h_differs|largest_|h_histogram|unresolved|failures|nodes_visited|expansions|checksum|RESULT)' "$1"; }

check() { # name, number of shards, tasks, hp arguments...
    local name=$1 shards=$2 tasks=$3
    shift 3
    local d="$DIR/$name"
    mkdir -p "$d"
    rm -f "$d"/shard_*.ckpt "$d"/shard_*.ckpt.tmp
    "$HP" "$@" --threads 1 > "$d/reference.out" 2>&1 || { fail "$name: reference run failed"; return; }
    "$HP" "$@" --make-shards "$d" --shards "$shards" --shard-tasks "$tasks" > "$d/make.out" 2>&1 \
        || { fail "$name: --make-shards failed"; cat "$d/make.out"; return; }
    grep "^shards:" "$d/make.out" | sed 's/^/  /'
    # A merge before running must be refused
    "$HP" "$@" --merge-shards "$d" > /dev/null 2>&1; [ $? -eq 2 ] || fail "$name: merging unfinished shards was not refused"
    local i f status
    for ((i = 0; i < shards; i++)); do
        f=$(printf "%s/shard_%04d.ckpt" "$d" "$i")
        "$HP" "$@" --threads $(( i % 4 + 1 )) --resume "$f" --checkpoint "$f" --checkpoint-interval 0.2 > "$d/run_$i.out" 2>&1 &
        local pid=$!
        if [ "$i" -eq 1 ]; then sleep 0.3; kill -TERM "$pid" 2>/dev/null; fi
        wait "$pid"
        status=$?
        while [ "$status" -eq 4 ]; do # Interrupted: resume it
            "$HP" "$@" --threads 2 --resume "$f" --checkpoint "$f" > "$d/run_${i}b.out" 2>&1
            status=$?
        done
        [ "$status" -eq 0 ] || fail "$name: shard $i exited $status"
    done
    "$HP" "$@" --merge-shards "$d" > "$d/merged.out" 2>&1 || fail "$name: --merge-shards exited $?"
    if diff <(summary "$d/reference.out") <(summary "$d/merged.out") > "$d/diff.out"; then
        echo "  $name: merged $shards shards == one single-threaded run (every counter, checksum, RESULT)"
    else
        fail "$name: merged summary differs"
        head -5 "$d/diff.out" | sed 's/^/    /'
    fi
    # Refusals
    "$HP" "$@" --make-shards "$d" --shards "$shards" > /dev/null 2>&1; [ $? -eq 2 ] || fail "$name: overwriting shards was not refused"
    "$HP" --omega 6 --alpha 0.76 --floor 1e8 ${DRY_FLAG:-} --merge-shards "$d" > /dev/null 2>&1; [ $? -eq 2 ] || fail "$name: merging under other options was not refused"
    mv "$(printf "%s/shard_%04d.ckpt" "$d" 0)" "$d/held_back.ckpt"
    "$HP" "$@" --merge-shards "$d" > /dev/null 2>&1; [ $? -eq 2 ] || fail "$name: merging with a shard missing was not refused"
    mv "$d/held_back.ckpt" "$(printf "%s/shard_%04d.ckpt" "$d" 0)"
}

check search 4 60 --omega 6 --alpha 3/4 --floor 1e8
DRY_FLAG="--dry-run --count-candidates" check dry 3 40 --omega 7 --alpha 3/4 --floor 1e8 --dry-run --count-candidates

if [ "$failures" -eq 0 ]; then
    echo "[PASS] shards_check"
else
    echo "[FAIL] shards_check: $failures failures"
    exit 1
fi
