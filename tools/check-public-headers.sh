#!/usr/bin/env bash
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
#
# 🎯T182.6 (ENT-006): every public header under include/ge/ must be
# self-contained and compile on its own (-fsyntax-only, C++20). A header that
# includes a type the library no longer builds (the bgfx-era Model.h included a
# <ge/Mesh.h> that did not exist) fails here instead of in a consumer.
#
# Usage: tools/check-public-headers.sh
set -euo pipefail
# shellcheck source=tools/compile-budget.sh
source "$(dirname "$0")/compile-budget.sh"
cd "$(dirname "$0")/.."

flags=(
  -std=c++20 -fsyntax-only -Wno-pragma-once-outside-header -x c++
  -Iinclude -Ivendor/include
  -Ivendor/github.com/gabime/spdlog/include
  -Ivendor/github.com/libsdl-org/SDL/include
  -Ivendor/github.com/erincatto/box2d/include
  -Ivendor/github.com/chriskohlhoff/asio/include
  -Ivendor/github.com/sammycage/lunasvg/include
  -Ivendor/github.com/floooh/sokol
  -Itools/sokol-dispatch/generated
  -DSQLITE_ENABLE_SESSION -DLUNASVG_BUILD_STATIC
)

compile_header() {
  clang++ "${flags[@]}" "$1" >"$log/$(basename "$1").log" 2>&1 || touch "$log/$(basename "$1").fail"
}

fail=0
log="$(mktemp -d)"
trap 'rm -rf "${log:?}"' EXIT
n=0
for h in include/ge/*.h; do
  n=$((n + 1))
  # Run in parallel, one log per header; collect failures afterwards.
  run_job compile_header "$h"
done
wait_jobs

for f in "$log"/*.fail; do
  [ -e "$f" ] || continue
  fail=1
  h="$(basename "$f" .fail)"
  echo "FAIL: include/ge/${h%.log}" >&2
  grep -m3 "error" "$log/${h}.log" >&2 || true
done
if [ "$fail" -ne 0 ]; then
  echo "public-headers: FAIL" >&2
  exit 1
fi
echo "public-headers: ok ($n headers compile standalone)"
