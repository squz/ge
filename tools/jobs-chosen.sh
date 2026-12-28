#!/bin/sh
# Has make's caller chosen the parallelism (-j, --jobs, an outer make's
# jobserver)? Used by tools/jobs.mk. Prints
#   yes [N]   it has; N if -jN named a number
#   unknown   make's command line cannot be read here, so nobody can say
#   none      it was read, and holds no choice
# Anything else, such as this script failing, also means unknown to jobs.mk.
#
# GNU Make 3.81 (macOS) hides -j from $(MAKEFLAGS) while makefiles are read, and
# never tells -j1 from no -j at all. So the command line is read from the parent
# process (make: this script runs under `$(shell ...)`) and the environment from
# $MAKEFLAGS. A sandbox may deny ps, which is setuid, and still allow pgrep.
#
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0

chosen='' number='' previous=''
command=$(ps -o command= -p "$PPID" 2>/dev/null)
[ -n "$command" ] || [ ! -r "/proc/$PPID/cmdline" ] || command=$(tr '\0' ' ' <"/proc/$PPID/cmdline")
[ -n "$command" ] || command=$(pgrep -alf . 2>/dev/null | sed -n "s/^$PPID //p")
# A shell between make and this script would hide make's command line.
case "$command" in *jobs-chosen.sh*) command='' ;; esac
# shellcheck disable=SC2046  # word-splitting is the point
for a in ${MAKEFLAGS-} $command; do
  case "$previous" in
    -j|--jobs) case "$a" in [1-9]*) number="$a" ;; esac ;;
  esac
  case "$a" in
    -j*|--jobs*|-[a-zA-Z]*j|-[a-zA-Z]*j[0-9]*)
      chosen=yes
      n="${a##*[j=]}"
      case "$a" in --jobserver*) ;; *) case "$n" in [1-9]*) number="$n" ;; esac ;; esac
      ;;
  esac
  previous="$a"
done
# A sub-make of `make -j1` gets no -j to see, only the budget of one job.
if [ -z "$chosen" ] && [ "${GE_COMPILE_BUDGET-}" = 1 ]; then chosen=yes number=1; fi

if [ -n "$command" ]; then
  if [ -n "$chosen" ]; then echo "yes $number"; else echo none; fi
elif [ -n "$chosen" ]; then
  echo yes  # but not N: a -jN on the command line would win over this one
else
  echo unknown
  echo "ge: cannot read make's command line here, so ge adds no -j (serial unless you passed one)." >&2
  echo "    To choose: make -jN, or MAKEFLAGS=-jN in the environment." >&2
fi
