# shellcheck shell=bash
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
#
# Parallel jobs for a tool script, inside the one shared compile budget.
# Source it, then:  run_job cmd args...  (repeat)  wait_jobs
#             or:  ge_cmake_build <build dir>
#
# Sourcing it starts the script again under a holder (tools/compile_budget.py,
# which says why), so source it first, before any work, any `shift` and any `cd`.
# A script with a cheap way out may take that first; it then sources with
# GE_SELF=<its own absolute path> and its arguments.
#
# Under make the slots are make's jobserver, shared with every compile make runs
# itself; the recipe that runs the script must carry `$(ge/JOBSERVER)` or make
# closes the pipe. With no reachable jobserver (run by hand, or through gradle or
# xcodebuild) the holder makes one of GE_COMPILE_BUDGET slots.
# Set JOB_CAP before sourcing to use fewer; it never raises the budget.
#
# Uses descriptors 17 (a job's lease), 18 and 19 (to the broker).

if [[ "${GE_HOLDER-}" != "$PPID "* ]]; then
  exec python3 "$(dirname "${BASH_SOURCE[0]}")/compile_budget.py" hold "${JOB_CAP:-}" "$BASH" "${GE_SELF:-$0}" "$@"
fi
JOB_CAP="${GE_HOLDER#* }"

# For any cmake the script configures: under a jobserver only a Makefile build
# can share slots one by one. A build directory that exists keeps its generator.
export CMAKE_GENERATOR="Unix Makefiles"

# One request; its answer goes to _ge_answer (ok, or a slot count) and _ge_lease.
_ge_ask() {
  printf %s "$1" >&19
  if ! IFS=' ' read -r _ge_answer _ge_lease <&18; then
    echo "error: the compile budget broker died" >&2
    exit 1
  fi
}

# A script that only waits (on a lock, say) lends its recipe's slot to whoever
# can use it, and takes one back before it carries on. If it dies first, the
# broker takes the slot back.
ge_lend_slot() { _ge_ask l; }
ge_reclaim_slot() { _ge_ask r; }

JOB_PIDS=()

run_job() {
  _ge_ask j
  exec 17<>"$_ge_lease"
  printf . >&17
  "$@" 18<&- 19>&- &
  JOB_PIDS+=("$!")
  exec 17>&-
}

wait_jobs() {
  local pid failed=0
  for pid in ${JOB_PIDS[@]+"${JOB_PIDS[@]}"}; do
    wait "$pid" || failed=1
  done
  JOB_PIDS=()
  if [[ "$failed" -ne 0 ]]; then
    echo "error: one or more compile jobs failed" >&2
    exit 1
  fi
}

# Build a configured cmake directory. `cmake --build` closes make's jobserver, so
# a Makefile build runs make itself, in one slot, and make takes the others. Any
# other build tool sizes its own pool: it gets the slots that are free now, and
# holds them until it ends.
ge_cmake_build() {
  local request=b build=(cmake --build "$1") status=0
  if [[ -f "$1/Makefile" ]]; then
    request=j build=(make -C "$1")
  fi
  _ge_ask "$request"
  [[ "$request" == j ]] || build+=("-j$_ge_answer")
  exec 17<>"$_ge_lease"
  printf . >&17
  "${build[@]}" 18<&- 19>&- || status=$?
  exec 17>&-
  return "$status"
}
