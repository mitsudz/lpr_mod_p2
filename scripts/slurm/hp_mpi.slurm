#!/bin/bash
# Slurm job for one multi-node run of hp: one omega, one alpha, one MPI rank per
# node, SLURM_CPUS_PER_TASK worker threads on each (docs/distributed.md).
#
# Submit through scripts/submit.sh with this job script:
#
#   HP_JOB=scripts/slurm/hp_mpi.slurm scripts/submit.sh -a "--omega 11 --alpha 0.661" \
#       -- --nodes=4 --cpus-per-task=16
#
# The run directory is exported from a fixed commit; the job builds hp and
# hp_mpi on its first node (HP_BUILD=1, HP_MPI=1), which every node then runs
# (all nodes must be alike enough for that build: -march=native is dropped
# unless HP_NATIVE=1, since the nodes may differ).
#
# Environment (all optional):
#   HP_ARGS           hp arguments (required), e.g. "--omega 11 --alpha 0.661"
#   HP_STRATEGY       coordinator (default) or stealing
#   HP_MPI_MODULE     environment module to load first (default: none), e.g. openmpi
#   HP_LAUNCH         how to start the ranks: srun (default) or mpirun
#   HP_PROGRESS       (unused yet with --mpi)
#
# Checkpoints across ranks are not written yet: a run that hits its time limit
# is lost, so give it enough time.
#
# Exit codes as hp.slurm.

#SBATCH --job-name=hp_mpi
#SBATCH --partition=smp
#SBATCH --nodes=2
#SBATCH --ntasks-per-node=1
#SBATCH --cpus-per-task=16
#SBATCH --mem=4G
#SBATCH --time=01:00:00
#SBATCH --open-mode=append
#SBATCH --output=hp_%j.out
#SBATCH --error=hp_%j.err

set -u

if [ -n "${HP_MPI_MODULE:-}" ]; then
    module load "${HP_MPI_MODULE}" || { echo "module load ${HP_MPI_MODULE} failed"; exit 1; }
fi

threads=${SLURM_CPUS_PER_TASK:-1}
echo "Job ${SLURM_JOB_ID:-?}: ${SLURM_JOB_NUM_NODES:-?} nodes (${SLURM_JOB_NODELIST:-?}), ${threads} CPUs each, $(date '+%Y-%m-%d %H:%M:%S')"
srun --ntasks-per-node=1 bash -c 'echo "  $(hostname): $(lscpu 2>/dev/null | grep "^Model name" | sed "s/Model name: *//")"' 2>/dev/null || true

if [ "${HP_BUILD:-0}" = 1 ]; then
    HP_MPI=1 HP_NATIVE=${HP_NATIVE:-0} bash ./scripts/slurm/build_hp.sh || { echo "Build failed on $(hostname)"; exit 1; }
fi
[ -x build/release/hp_mpi ] || { echo "build/release/hp_mpi is missing: build it (make hp-mpi) or set HP_BUILD=1"; exit 1; }

hp_args=${HP_ARGS:?set HP_ARGS, e.g. HP_ARGS="--omega 11 --alpha 0.661"}
strategy=${HP_STRATEGY:-coordinator}
command=(build/release/hp_mpi ${hp_args} --threads "${threads}" --mpi --strategy "${strategy}")
case "${HP_LAUNCH:-srun}" in
    srun)   launcher=(srun --ntasks-per-node=1 --cpus-per-task="${threads}") ;;
    mpirun) launcher=(mpirun --map-by ppr:1:node --bind-to none) ;;
    *)      echo "HP_LAUNCH must be srun or mpirun"; exit 2 ;;
esac
echo "Running: ${launcher[*]} ${command[*]}"
"${launcher[@]}" "${command[@]}"
status=$?
case ${status} in
    0) echo "hp finished (see RESULT above)" ;;
    1) echo "hp failed with an error (see hp_${SLURM_JOB_ID:-}.err)" ;;
    2) echo "hp refused to start (see hp_${SLURM_JOB_ID:-}.err)" ;;
    3) echo "hp finished but the result is NOT PROVEN (see hp_${SLURM_JOB_ID:-}.err)" ;;
    *) echo "hp exited with status ${status}" ;;
esac
exit ${status}
