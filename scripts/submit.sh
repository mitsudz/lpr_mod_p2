#!/bin/bash
# Submit an hp run from a fixed commit (run on the cluster's login node).
#
#   scripts/submit.sh -a "HP ARGUMENTS" [options] [-- sbatch options...]
#
# Steps:
#   1. export the chosen commit (git archive) into a new run directory
#      $HP_RUN_ROOT/[<name>_]<date>_<commit>, so later edits cannot change a
#      queued or running job;
#   2. record the commit, arguments and submission details in RUN_INFO there;
#   3. write resubmit.sh there (the same submission again; extra sbatch options
#      may be given to it, e.g. resubmit.sh --time=12:00:00);
#   4. submit scripts/slurm/hp.slurm with the run directory as the working
#      directory and HP_BUILD=1, so hp is built on the compute node that runs it,
#      with the commit compiled in (it goes into every checkpoint's fingerprint).
# The job checkpoints to hp.ckpt in the run directory and requeues itself at the
# time limit until the search is complete (scripts/slurm/hp.slurm).
#
# The repository is never pulled or pushed by this script: check out or fetch
# the commit you want first.
#
# Options:
#   -a, --hp-args "A"   hp arguments (required), e.g. "--omega 10 --alpha 0.661"
#                       (--threads, --checkpoint and --resume are added by the job)
#   -c, --commit REF    commit to run (default HEAD); must be committed: an
#                       uncommitted change is not in the export
#   -n, --name LABEL    label at the start of the run directory name
#       --cxx NAME      compiler for the job's build (default: clang++, then g++)
#       --cxxflags "F"  extra compiler flags, e.g. "-march=znver3"
#       --test          run `make test` in the job before building hp (a few minutes)
#       --dry-run       do everything except sbatch, and print the sbatch command
#   -h, --help          show this help
# Everything after "--" goes to sbatch and overrides the #SBATCH lines of
# hp.slurm, e.g.  scripts/submit.sh -a "--omega 11" -- --cpus-per-task=48 --time=1-00:00:00
#
# Environment:
#   HP_RUN_ROOT   where run directories are created (default $HOME/hp_runs); must be
#                 storage every compute node sees and that outlives jobs
#   HP_JOB        job script (default scripts/slurm/hp.slurm of the exported commit)

set -euo pipefail
usage() { sed -n '2,/^$/p' "$0" | sed 's/^# \{0,1\}//'; }

repo=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
run_root=${HP_RUN_ROOT:-$HOME/hp_runs}
commit=HEAD name="" hp_args="" cxx="" cxxflags="" run_tests=0 dry_run=0
sbatch_args=()
while [ $# -gt 0 ]; do
    case "$1" in
        -a|--hp-args) hp_args=${2:?--hp-args needs arguments}; shift 2 ;;
        -c|--commit)  commit=${2:?--commit needs a revision}; shift 2 ;;
        -n|--name)    name=${2:?--name needs a label}; shift 2 ;;
        --cxx)        cxx=${2:?--cxx needs a compiler}; shift 2 ;;
        --cxxflags)   cxxflags=${2:?--cxxflags needs flags}; shift 2 ;;
        --test)       run_tests=1; shift ;;
        --dry-run)    dry_run=1; shift ;;
        -h|--help)    usage; exit 0 ;;
        --)           shift; sbatch_args=("$@"); break ;;
        *)            echo "unknown option $1"; usage; exit 2 ;;
    esac
done
[ -n "$hp_args" ] || { echo "-a/--hp-args is required (e.g. -a \"--omega 10 --alpha 0.661\")"; exit 2; }
if [ -n "${SLURM_JOB_ID:-}" ]; then
    echo "refusing to submit from inside a Slurm job (run this on the login node)"; exit 2
fi

full=$(git -C "$repo" rev-parse --verify "$commit^{commit}")
short=$(git -C "$repo" rev-parse --short=12 "$full")
if [ "$commit" = HEAD ] && [ -n "$(git -C "$repo" status --porcelain -- src scripts Makefile)" ]; then
    echo "warning: uncommitted changes in src/, scripts/ or the Makefile are NOT part of this run (commit $short)"
fi
stamp=$(date '+%Y%m%d_%H%M%S')
run_dir="$run_root/${name:+${name}_}${stamp}_${short}"
mkdir -p "$run_dir"
git -C "$repo" archive "$full" | tar -x -C "$run_dir"

{
    echo "commit $full"
    echo "hp_args $hp_args"
    echo "submitted $(date '+%Y-%m-%d %H:%M:%S') by ${USER:-?} on $(hostname)"
    echo "sbatch_args ${sbatch_args[*]:-}"
    echo "cxx ${cxx:-default} cxxflags ${cxxflags:-none} test $run_tests"
} > "$run_dir/RUN_INFO"

exports="ALL,HP_BUILD=1,HP_COMMIT=$short,HP_ARGS=$hp_args,HP_TEST=$run_tests"
[ -n "$cxx" ] && exports="$exports,HP_CXX=$cxx"
[ -n "$cxxflags" ] && exports="$exports,HP_CXXFLAGS=$cxxflags"
job=${HP_JOB:-$run_dir/scripts/slurm/hp.slurm}
cmd=(sbatch --chdir="$run_dir" --export="$exports" "${sbatch_args[@]+"${sbatch_args[@]}"}" "$job")

# resubmit.sh: the same submission, plus any extra sbatch options given to it
{
    echo '#!/bin/bash'
    echo "# Resubmit this run (continues from hp.ckpt). Extra sbatch options may follow."
    printf 'cd %q || exit 1\n' "$run_dir"
    printf 'exec sbatch --chdir=%q --export=%q' "$run_dir" "$exports"
    for a in "${sbatch_args[@]+"${sbatch_args[@]}"}"; do printf ' %q' "$a"; done
    printf ' "$@" %q\n' "$job"
} > "$run_dir/resubmit.sh"
chmod +x "$run_dir/resubmit.sh"

echo "run directory: $run_dir (commit $short)"
if [ "$dry_run" = 1 ]; then
    printf 'would run:'; printf ' %q' "${cmd[@]}"; echo
else
    "${cmd[@]}"
fi
