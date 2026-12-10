#!/usr/bin/env bash
# Standing check for 🎯T100 / 🎯T182.1 (ENT-001): a changed engine header must
# schedule a rebuild of every engine object that includes it, and a relink of
# libge.a.
#
# Make reads a compiler's -MMD .d file only when the makefile includes it, so a
# Module.mk that drops the `-include` of the engine's .d files leaves stale
# objects behind a changed header (a false-green unit-test binary, or an
# ODR/ABI mismatch against a newer libge.a). This is the regression the audit
# asked for: touch a header, ask Make what it would do, assert the answer.
#
# It asks with `make -n`, so it compiles nothing and changes no file other than
# the header's mtime, which is put back before exit.
#
# Usage: tools/check-incremental-deps.sh [consumer-dir]      (default sample/tiltbuggy)
#
# The consumer's engine objects must already exist (their .d files are what is
# under test): `make unit-test`, or any build, does that. If libge.a is absent
# this builds it first.
#
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0

set -euo pipefail

GE_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
CONSUMER="${1:-$GE_ROOT/sample/tiltbuggy}"
HEADER="$GE_ROOT/include/ge/sprite.h"   # included by src/sprite.cpp and by app code
OBJ="build/ge/src/sprite.o"
LIB="build/libge.a"

cd "$CONSUMER"

if [[ ! -f "$LIB" || ! -f "${OBJ%.o}.d" ]]; then
  echo "check-incremental-deps: building $LIB first (its .d files are the subject)…"
  make "$LIB" >/dev/null
fi

# Keep the header's mtime; the check must leave the tree as it found it.
STAMP="$(mktemp)"
trap 'touch -r "$STAMP" "$HEADER"; rm -f "$STAMP"' EXIT
touch -r "$HEADER" "$STAMP"
touch "$HEADER"

plan="$(make -n "$LIB" 2>&1)" || { echo "$plan" >&2; echo "FAIL: make -n $LIB failed" >&2; exit 1; }

fail=0
if ! grep -q -- "-o $OBJ" <<<"$plan"; then
  echo "FAIL: touching include/ge/sprite.h does not schedule a rebuild of $OBJ" >&2
  fail=1
fi
if ! grep -q "libtool -static -o $LIB" <<<"$plan"; then
  echo "FAIL: touching include/ge/sprite.h does not schedule a relink of $LIB" >&2
  fail=1
fi
if [[ "$fail" -ne 0 ]]; then
  echo "  The engine objects' .d files are not being -included by Module.mk." >&2
  echo "  make -n said:" >&2
  sed 's/^/    /' <<<"$plan" | head -20 >&2
  exit 1
fi

echo "ok: touching include/ge/sprite.h schedules $OBJ and a relink of $LIB"
