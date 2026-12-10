#!/bin/sh
# Prints "yes" when the caller has already chosen build parallelism (-j, --jobs,
# or an outer make's jobserver); prints nothing otherwise. Used by tools/jobs.mk.
#
# GNU Make 3.81 (macOS) hides -j from $(MAKEFLAGS) while makefiles are read, so
# the command line is read from the parent process (make) and the environment
# from $MAKEFLAGS. $PPID is make: this script runs under `$(shell ...)`.
#
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0

# shellcheck disable=SC2046  # word-splitting is the point
for a in ${MAKEFLAGS-} $(ps -o command= -p "$PPID" 2>/dev/null); do
  case "$a" in
    -j*|--jobs*|--jobserver*|-[a-zA-Z]*j|-[a-zA-Z]*j[0-9]*)
      echo yes
      exit 0
      ;;
  esac
done
