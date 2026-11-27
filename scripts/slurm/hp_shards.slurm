#!/bin/bash
# Slurm array job: one array task per static shard (core distribution_kernel/shards.hpp).
#
# The run directory holds the exported code and shards/shard_NNNN.ckpt, made
# beforehand with the same build and search options:
#
#   hp <search options> --make-shards shards --shards K [--shard-tasks N]
#   sbatch --array=0-$((K - 1)) --export=ALL,HP_ARGS="<search options>",HP_BUILD=1,HP_COMMIT=... \
#          scripts/slurm/hp_shards.slurm
#   ... when every task has finished:
#   hp <search options> --merge-shards shards          (exact: equals one run of the whole search)
#
# Array task i runs shard i with all its CPUs (SLURM_CPUS_PER_TASK), on any
# node: shards are independent ordinary runs, so tasks may land on different
# node types. Each task builds its own binary (build_<task>, with -march=native
# for its node), checkpoints into its shard file every HP_CHECKPOINT_INTERVAL
# seconds and at SIGTERM (5 minutes before the time limit), and on exit 4
# requeues itself (just this array task) until its shard is complete, at most
# HP_MAX_RUNS runs. Output: hp_shards_<arrayjob>_<task>.out / .err.

#SBATCH --job-name=hp_shards
#SBATCH --partition=smp
#SBATCH --nodes=1
#SBATCH --ntasks=1
#SBATCH --cpus-per-task=16
#SBATCH --mem=4G
#SBATCH --time=04:00:00
#SBATCH --signal=TERM@300
#SBATCH --requeue
#SBATCH --open-mode=append
#SBATCH --output=hp_shards_%A_%a.out
#SBATCH --error=hp_shards_%A_%a.err

set -u
task=${SLURM_ARRAY_TASK_ID:?this is an array job: submit with --array=0-<K-1>}
threads=${SLURM_CPUS_PER_TASK:-1}
shard=$(printf "shards/shard_%04d.ckpt" "$task")
echo "Array task ${SLURM_ARRAY_JOB_ID:-?}_${task} on $(hostname) with ${threads} CPUs (run $(( ${SLURM_RESTART_COUNT:-0} + 1 )), $(date '+%Y-%m-%d %H:%M:%S'))"
lscpu 2>/dev/null | grep -E "^Model name|^CPU\(s\)" || true
[ -f "$shard" ] || { echo "missing $shard"; exit 2; }

build="build_${task}"
if [ "${HP_BUILD:-0}" = 1 ]; then
    HP_BUILD_DIR="$build" bash ./scripts/slurm/build_hp.sh || { echo "Build failed on $(hostname)"; exit 1; }
fi
[ -x "$build/release/hp" ] || { echo "$build/release/hp is missing (set HP_BUILD=1)"; exit 1; }

hp_args=${HP_ARGS:?set HP_ARGS to the search options used for --make-shards}
echo "Running: $build/release/hp ${hp_args} --threads ${threads} --resume ${shard} --checkpoint ${shard}"
srun "$build/release/hp" ${hp_args} --threads "${threads}" --resume "${shard}" --checkpoint "${shard}" \
    --checkpoint-interval "${HP_CHECKPOINT_INTERVAL:-600}" --progress "${HP_PROGRESS:-300}"
status=$?

case ${status} in
    0) echo "shard ${task} finished" ;;
    4|143)
       if [ ${status} = 143 ] && ! grep -q '^segments ' "$shard"; then echo "killed before starting"; exit ${status}; fi
       runs=$(grep '^segments ' "$shard" | awk '{print $2}')
       echo "shard ${task} interrupted, progress saved (${runs:-?} runs)"
       if [ "${HP_REQUEUE:-1}" = 1 ] && [ "${runs:-0}" -lt "${HP_MAX_RUNS:-20}" ]; then
           scontrol requeue "${SLURM_ARRAY_JOB_ID}_${task}" && exit 0
           echo "scontrol requeue failed: resubmit this array task by hand"
       fi ;;
    *) echo "hp exited with status ${status} (2 refused, 3 not proven, 5 interrupted unsaved)" ;;
esac
exit ${status}
