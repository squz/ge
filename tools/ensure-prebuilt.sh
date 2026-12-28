#!/usr/bin/env bash
# Phase 1 LFS exit: archives are local-only — cook here; do not git add prebuilt/**/*.a.
# Ensure prebuilt/<platform>/ (or prebuilt/<platform>-debug/) matches the
# working tree before a mobile or web link.
#
# Usage:
#   tools/ensure-prebuilt.sh [--debug] <platform>
#
# platform: ios-arm64 | ios-arm64-simulator | android-arm64 | web-wasm
# --debug / GE_PREBUILD_DEBUG=1 → prebuilt/<platform>-debug/
#
# If the platform's manifest is already fresh (tools/verify-manifest.py),
# exit 0. Otherwise run a *full* prebuild of every archive in the tree.
# Partial (--libge-only) cooks are gone: they left libge ahead of vendor
# libs and caused the 2026-07 Android sqldeep SIGSEGV.
#
# Wired from Module.mk into `make ge/ios`, `ge/ios-device`, `ge/android`,
# etc.
#
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0

set -euo pipefail

DEBUG=0
ARGS=()
while [[ $# -gt 0 ]]; do
  case "$1" in
    --debug) DEBUG=1; shift ;;
    -*)
      echo "error: unknown option: $1" >&2
      exit 1
      ;;
    *) ARGS+=("$1"); shift ;;
  esac
done

if [[ ${#ARGS[@]} -ne 1 ]]; then
  echo "usage: $0 [--debug] <platform>" >&2
  echo "  platform: ios-arm64 | ios-arm64-simulator | android-arm64 | web-wasm" >&2
  exit 1
fi
PLATFORM="${ARGS[0]}"
if [[ "${GE_PREBUILD_DEBUG:-}" == "1" ]]; then
  DEBUG=1
fi

case "$PLATFORM" in
  ios-arm64|ios-arm64-simulator|android-arm64) ;;
  web-wasm)
    if [[ "$DEBUG" -eq 1 ]]; then
      echo "error: web-wasm has no debug prebuild" >&2
      exit 1
    fi
    ;;
  *)
    echo "error: unknown platform '$PLATFORM'" >&2
    exit 1
    ;;
esac

if [[ "$DEBUG" -eq 1 ]]; then
  PREBUILT_KEY="${PLATFORM}-debug"
  PREBUILD_FLAGS=(--debug)
else
  PREBUILT_KEY="$PLATFORM"
  PREBUILD_FLAGS=()
fi

GE_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$GE_ROOT"

# Staleness oracle: "were these archives cooked from the sources on disk
# now?" NOT tools/verify-prebuilds.py, which after the Phase 1 LFS exit
# answers the unrelated "are binaries tracked in git?" and takes no
# arguments -- passing --platform to it made this gate a silent no-op.
# --bound also demands that the local cook.json names this exact manifest, so
# archives cooked before a manifest change (a pull, a branch switch) are stale
# even when no individual input moved (🎯T187).
VERIFY=(python3 "$GE_ROOT/tools/verify-manifest.py" --platform "$PREBUILT_KEY" --bound)

if "${VERIFY[@]}" >/dev/null 2>&1 \
   && python3 "$GE_ROOT/tools/verify-cook.py" "prebuilt/$PREBUILT_KEY" >/dev/null 2>&1; then
  echo "ge: prebuilt/$PREBUILT_KEY is fresh (manifest + cook)"
  exit 0
fi
if "${VERIFY[@]}" >/dev/null 2>&1; then
  echo "ge: prebuilt/$PREBUILT_KEY cook.json does not match archives — full recook"
fi

# Cooking compiles vendor sources, so ge's own submodules must be
# initialised. A consumer CI that checks ge out with `submodules: true`
# (NOT recursive) has ge but none of its vendor trees -- that was the
# whole point of shipping prebuilt archives (T71). Since Phase 1 no
# longer commits archives, and the source-only doctrine rules out ever
# publishing them, a non-recursive checkout simply cannot build: there
# is nothing to fetch and nothing to cook from. Say so plainly instead
# of dying inside prebuild.sh on the first missing source.
# `git submodule status` prefixes an uninitialised entry with '-'.
if git -C "$GE_ROOT" submodule status --recursive 2>/dev/null \
   | grep -q '^-'; then
  {
    echo "error: cannot cook prebuilt/$PREBUILT_KEY — ge's vendor submodules are not initialised."
    echo ""
    echo "Archives are no longer committed (Phase 1 LFS exit), so they have to be"
    echo "cooked from vendor sources. Pick one:"
    echo ""
    echo "  # Full checkout (developer / co-dev):"
    echo "  git -C $GE_ROOT submodule update --init --recursive"
    echo ""
    echo "  # Consumer CI: check ge out recursively too —"
    echo "  #   actions/checkout with submodules: recursive"
    echo "  # ge prebuilts are cooked from source, never downloaded."
    echo ""
    echo "See docs/vendor-prebuilds.md."
  } >&2
  exit 1
fi

# From here this script is a recipe with compiles under it, so it has a holder.
GE_SELF="$GE_ROOT/tools/ensure-prebuilt.sh"
# shellcheck source=tools/compile-budget.sh
source "$GE_ROOT/tools/compile-budget.sh" ${PREBUILD_FLAGS[@]+"${PREBUILD_FLAGS[@]}"} "$PLATFORM"

echo "ge: prebuilt/$PREBUILT_KEY is stale — full prebuild of every archive…"
tools/prebuild.sh ${PREBUILD_FLAGS[@]+"${PREBUILD_FLAGS[@]}"} "$PLATFORM"

if ! "${VERIFY[@]}"; then
  echo "error: prebuilt/$PREBUILT_KEY still stale after full rebuild." >&2
  exit 1
fi
if ! python3 "$GE_ROOT/tools/verify-cook.py" "prebuilt/$PREBUILT_KEY"; then
  echo "error: prebuilt/$PREBUILT_KEY cook check failed after full rebuild." >&2
  exit 1
fi
echo "ge: prebuilt/$PREBUILT_KEY refreshed (full cook)"

# The cook rewrites the tracked manifest from the tree it just compiled. On a
# clean checkout that is byte-identical (nothing to commit). If it is not, the
# committed identity did not describe this tree: say so rather than leave a
# silent modification behind (🎯T187 / 🎯T194).
if ! git -C "$GE_ROOT" diff --quiet -- "prebuilt/$PREBUILT_KEY/manifest.json" 2>/dev/null; then
  echo "ge: note: prebuilt/$PREBUILT_KEY/manifest.json changed — the committed cook" >&2
  echo "    identity did not match this tree. Commit it with the change that caused it" >&2
  echo "    (make cook-identity re-hashes every platform without a cook)." >&2
fi
exit 0
