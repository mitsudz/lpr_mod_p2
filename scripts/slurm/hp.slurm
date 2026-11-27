#!/bin/bash
# Slurm job for one single-node (shared memory) run of hp: one omega, one alpha.
#
# Submit through scripts/submit.sh (recommended: it exports a fixed commit into a
# fresh run directory and builds there), or by hand from a built checkout:
#
#   sbatch --export=ALL,HP_ARGS="--omega 10 --alpha 0.661" scripts/slurm/hp.slurm
#
# The defaults below (partition general, 28 CPUs, 4 h) suit Friday, whose
# default partition (debug) has a 1 h limit; override them with sbatch options, e.g.
# scripts/submit.sh ... -- --cpus-per-task=48 --time=08:00:00 --partition=... --account=...
# (sbatch rejects unparseable #SBATCH values even when overridden, so no placeholders here).
#
# Threads: SLURM_CPUS_PER_TASK.
#
# Checkpoints (docs/hp_search.md, "Checkpoints and cluster runs"): hp saves its
# progress to hp.ckpt in the run directory every HP_CHECKPOINT_INTERVAL seconds
# (default 600) and when Slurm sends SIGTERM 5 minutes before the time limit
# (--signal), then exits with code 4. If hp.ckpt exists when the job starts, hp
# continues from it. After exit 4 the job requeues itself (HP_REQUEUE=1, the
# default) until the search is complete, at most HP_MAX_RUNS runs (default 20).
# With HP_REQUEUE=0, continue by running resubmit.sh in the run directory.
# Output from every run is appended to hp_<jobid>.out.
#
# Exit codes of hp: 0 finished (search: every candidate verified), 1 error,
# 2 refused, 3 finished but NOT proven (failures / unresolved), 4 interrupted
# with a checkpoint, 5 interrupted without one.

#SBATCH --job-name=hp
#SBATCH --partition=general
#SBATCH --nodes=1
#SBATCH --ntasks=1
#SBATCH --cpus-per-task=28
#SBATCH --mem=4G
#SBATCH --time=04:00:00
#SBATCH --signal=TERM@300
#SBATCH --requeue
#SBATCH --open-mode=append
#SBATCH --output=hp_%j.out
#SBATCH --error=hp_%j.err

set -u

# Load a C++20 compiler if the cluster uses environment modules, e.g.:
# module load gcc

threads=${SLURM_CPUS_PER_TASK:-1}
echo "Job ${SLURM_JOB_ID:-?} on $(hostname) with ${threads} CPUs (run $(( ${SLURM_RESTART_COUNT:-0} + 1 )) of this job, $(date '+%Y-%m-%d %H:%M:%S'))"
lscpu 2>/dev/null | grep -E "^Model name|^CPU\(s\)|^Thread\(s\) per core|^Core\(s\) per socket|^Socket\(s\)" || true

# Build on the compute node (scripts/submit.sh sets HP_BUILD=1 in a run directory
# exported from a fixed commit, which has no .git; HP_COMMIT names that commit).
if [ "${HP_BUILD:-0}" = 1 ]; then
    bash ./scripts/slurm/build_hp.sh || { echo "Build failed on $(hostname)"; exit 1; }
fi
[ -x build/release/hp ] || { echo "build/release/hp is missing: build it (make hp) or set HP_BUILD=1"; exit 1; }

hp_args=${HP_ARGS:?set HP_ARGS, e.g. HP_ARGS="--omega 10 --alpha 0.661"}
checkpoint_args="--checkpoint hp.ckpt --checkpoint-interval ${HP_CHECKPOINT_INTERVAL:-600}"
if [ -f hp.ckpt ]; then
    checkpoint_args="$checkpoint_args --resume hp.ckpt"
    echo "Continuing from hp.ckpt: $(grep -E '^(segments|elapsed_seconds|complete) ' hp.ckpt | tr '\n' ' ')"
fi
echo "Running: build/release/hp ${hp_args} --threads ${threads} ${checkpoint_args} --progress ${HP_PROGRESS:-300}"
srun build/release/hp ${hp_args} --threads "${threads}" ${checkpoint_args} --progress "${HP_PROGRESS:-300}"
status=$?

# The job to requeue: an array task by its own id
requeue_id=${SLURM_JOB_ID:-}
if [ -n "${SLURM_ARRAY_JOB_ID:-}" ] && [ -n "${SLURM_ARRAY_TASK_ID:-}" ]; then
    requeue_id="${SLURM_ARRAY_JOB_ID}_${SLURM_ARRAY_TASK_ID}"
fi
case ${status} in
    0) echo "hp finished (see RESULT above)" ;;
    1) echo "hp failed with an error (see hp_${SLURM_JOB_ID:-}.err)" ;;
    2) echo "hp refused to start: usage error or a checkpoint that does not match (see hp_${SLURM_JOB_ID:-}.err)" ;;
    3) echo "hp finished but the result is NOT PROVEN: failures or unresolved candidates (see hp_${SLURM_JOB_ID:-}.err)" ;;
    5) echo "hp was interrupted and could not write a checkpoint" ;;
    4|143) # 143: SIGTERM before hp had installed its handlers (hp.ckpt, if any, is untouched)
       if [ ${status} = 143 ] && [ ! -f hp.ckpt ]; then
           echo "hp was killed by SIGTERM before it started; no checkpoint exists"
           exit ${status}
       fi
       runs=$(grep '^segments ' hp.ckpt 2>/dev/null | awk '{print $2}')
       echo "hp was interrupted and saved its progress to hp.ckpt (${runs:-?} runs so far)"
       if [ "${HP_REQUEUE:-1}" = 1 ] && [ "${runs:-0}" -lt "${HP_MAX_RUNS:-20}" ] && [ -n "${requeue_id}" ]; then
           echo "Requeueing job ${requeue_id} to continue"
           scontrol requeue "${requeue_id}" && exit 0
           echo "scontrol requeue failed: continue with resubmit.sh in $(pwd)"
       else
           echo "Not requeueing (HP_REQUEUE=${HP_REQUEUE:-1}, HP_MAX_RUNS=${HP_MAX_RUNS:-20}): continue with resubmit.sh in $(pwd)"
       fi ;;
    *) echo "hp exited with unexpected status ${status}" ;;
esac
exit ${status}
