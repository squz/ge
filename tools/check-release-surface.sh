#!/usr/bin/env bash
# 🎯T145 acceptance #2 — release surface oracle.
#
# Class-1 checks that a shipping (NDEBUG, non-server) consumer does not carry
# the dev control-plane or stream-encode surfaces:
#
#   1. App-channel: under -DNDEBUG, appchannel.cpp collapses to empty no-ops —
#      object is tiny and has no live channel/dial implementation.
#   2. Stream / encode: GE_SERVER_BUILD is a separate build variant. A default
#      (direct) link of the sample must not retain ServerSession / VideoEncoder
#      / runServer symbols (static dead-strip of the brokered TUs that only
#      runServer references).
#
# Exit 0 on pass; non-zero with a clear FAIL line otherwise.
set -euo pipefail
# shellcheck source=tools/compile-budget.sh
source "$(dirname "$0")/compile-budget.sh"

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

OUT="${TMPDIR:-/tmp}/ge-release-surface-$$"
mkdir -p "$OUT"
trap 'rm -rf "$OUT"' EXIT

fail() { echo "FAIL: $*" >&2; exit 1; }
pass() { echo "PASS: $*"; }

# 🎯T210: `nm` failing must fail the check. The counts below used to read
# `nm ... 2>/dev/null | grep -c ... || true`, so a missing or broken nm made
# every symbol count 0 — the "NDEBUG object has no Channel symbols" and
# "sample has no stream symbols" passes then held vacuously.
# Usage: nm_to <outfile> <nm args...>
nm_to() {
  local out="$1"; shift
  if ! nm "$@" >"$out" 2>"$out.err"; then
    cat "$out.err" >&2
    fail "nm $* exited non-zero — cannot read symbols"
  fi
}

# ── 1. appchannel under NDEBUG ─────────────────────────────────────
INCLUDES=(
  -std=c++20 -c
  -Iinclude
  -Ivendor/include
  -Ivendor/github.com/gabime/spdlog/include
  -Ivendor/github.com/chriskohlhoff/asio/include
  -Ivendor/github.com/libsdl-org/SDL/include
  -Ivendor/sdl3/include
  -Ivendor/github.com/floooh/sokol        # appchannel gfx_stats (🎯T205.1)
  -Itools/sokol-dispatch/generated
  -DASIO_STANDALONE
)

if ! clang++ "${INCLUDES[@]}" -o "$OUT/appchannel-debug.o" src/appchannel.cpp 2>"$OUT/dbg.err"; then
  cat "$OUT/dbg.err" >&2
  fail "could not compile appchannel.cpp (debug)"
fi
if ! clang++ "${INCLUDES[@]}" -DNDEBUG -o "$OUT/appchannel-release.o" src/appchannel.cpp 2>"$OUT/rel.err"; then
  cat "$OUT/rel.err" >&2
  fail "could not compile appchannel.cpp (-DNDEBUG)"
fi

DBG_SZ=$(wc -c <"$OUT/appchannel-debug.o" | tr -d ' ')
REL_SZ=$(wc -c <"$OUT/appchannel-release.o" | tr -d ' ')
# Local (non-export) Channel class is the live implementation; stubs have none.
nm_to "$OUT/appchannel-debug.syms" "$OUT/appchannel-debug.o"
nm_to "$OUT/appchannel-release.syms" "$OUT/appchannel-release.o"
# grep -c exits 1 on a zero count; that is a legitimate count, nm's exit is
# what was checked above.
DBG_CH=$(grep -c 'appchannel.*Channel' "$OUT/appchannel-debug.syms" || true)
REL_CH=$(grep -c 'appchannel.*Channel' "$OUT/appchannel-release.syms" || true)

# Debug TU is megabytes (full msgpack channel); NDEBUG stubs are a few KB.
if [[ "$DBG_SZ" -lt 100000 ]]; then
  fail "debug appchannel.o unexpectedly small ($DBG_SZ bytes) — compile may have failed open"
fi
if [[ "$REL_SZ" -gt 50000 ]]; then
  fail "NDEBUG appchannel.o still large ($REL_SZ bytes; debug=$DBG_SZ) — feature not stripped"
fi
if [[ "$DBG_CH" -lt 1 ]]; then
  fail "debug appchannel.o missing Channel symbols (oracle needle drifted?)"
fi
if [[ "$REL_CH" -gt 0 ]]; then
  fail "NDEBUG appchannel.o still contains Channel symbols ($REL_CH) — live channel remains"
fi
pass "appchannel is empty under NDEBUG (debug=${DBG_SZ}B/${DBG_CH} Channel → release=${REL_SZ}B/${REL_CH} Channel)"

# ── 2. default (direct) sample link has no stream/encode symbols ───
# GE_SAMPLE_BIN overrides the binary to scan (tools/test_oracles.py feeds it a
# stand-in so the nm-failure path is testable without a sample build).
SAMPLE_BIN="${GE_SAMPLE_BIN:-sample/tiltbuggy/bin/tiltbuggy}"
if [[ -z "${GE_SAMPLE_BIN:-}" && ! -x "$SAMPLE_BIN" ]]; then
  echo "  (building sample/tiltbuggy for symbol scan…)"
  make -C sample/tiltbuggy >/dev/null  # no -j: it would leave the shared jobserver
fi
[[ -x "$SAMPLE_BIN" ]] || fail "no sample binary at $SAMPLE_BIN"

FORBIDDEN_RE='VideoEncoder|ServerSession|runServer'
nm_to "$OUT/sample.syms" -gU "$SAMPLE_BIN"
if grep -E ' [TSDBtsdb] ' "$OUT/sample.syms" | grep -Eq "$FORBIDDEN_RE"; then
  echo "--- defined stream/encode symbols in $SAMPLE_BIN ---" >&2
  grep -E ' [TSDBtsdb] ' "$OUT/sample.syms" | grep -E "$FORBIDDEN_RE" >&2 || true
  fail "default (non-GE_SERVER) binary retains stream/encode symbols"
fi
pass "default sample binary has no defined ServerSession/VideoEncoder/runServer symbols"

if ! grep -q 'GE_SERVER_BUILD' src/SessionHost.mm; then
  fail "SessionHost.mm no longer gates runServer on GE_SERVER_BUILD"
fi
pass "runServer remains compile-gated on GE_SERVER_BUILD"

# ── 3. mobile store builds carry no test-store switch ───────────────
# A store review tool (YourWorld2's check-no-instrumentation.py) fails a
# Release binary that contains the GE_IAP_MODE string: the switch that swaps
# the real store for a test one. Under NDEBUG on iOS and Android the IAP TUs
# must not contain it at all. Each TU is also compiled without NDEBUG, where
# the switch must be present, so a broken scan cannot pass vacuously.
iap_switch_count() {  # <object> → occurrences of the switch name
  local n
  n=$(strings -a "$1" | grep -c 'GE_IAP_MODE' || true)
  echo "${n:-0}"
}
check_iap_tu() {  # <label> <compiler...> -- <source>
  local label="$1"; shift
  local src="${@: -1}"
  local cc=("${@:1:$#-1}")
  local base="$OUT/iap-$label-$(basename "$src")"
  if ! "${cc[@]}" "${INCLUDES[@]}" -o "$base-dev.o" "$src" 2>"$base-dev.err"; then
    cat "$base-dev.err" >&2; fail "could not compile $src for $label (dev)"
  fi
  if ! "${cc[@]}" "${INCLUDES[@]}" -DNDEBUG -o "$base-rel.o" "$src" 2>"$base-rel.err"; then
    cat "$base-rel.err" >&2; fail "could not compile $src for $label (-DNDEBUG)"
  fi
  local dev rel
  dev=$(iap_switch_count "$base-dev.o")
  rel=$(iap_switch_count "$base-rel.o")
  [[ "$dev" -gt 0 ]] || fail "$label $src: dev build has no GE_IAP_MODE — the scan is not seeing strings"
  [[ "$rel" -eq 0 ]] || fail "$label $src: store build (NDEBUG) still contains GE_IAP_MODE ($rel)"
  pass "$label $src: GE_IAP_MODE in dev ($dev), absent under NDEBUG"
}

IOS_SDK="$(xcrun --sdk iphoneos --show-sdk-path 2>/dev/null)" || fail "no iPhoneOS SDK (xcrun --sdk iphoneos)"
IOS_CC=(xcrun --sdk iphoneos clang++ -target arm64-apple-ios16.3 -isysroot "$IOS_SDK")
check_iap_tu ios "${IOS_CC[@]}" src/iap.cpp
check_iap_tu ios "${IOS_CC[@]}" -x objective-c++ -fobjc-arc src/iap_apple.mm

# shellcheck source=tools/android-ndk.sh
source "$ROOT/tools/android-ndk.sh"
NDK_DIR="$(ge_android_ndk_dir "${GE_ANDROID_NDK_MAJOR:-27}")" || fail "no Android NDK r${GE_ANDROID_NDK_MAJOR:-27} for the Android store-build check"
NDK_HOST="$(ge_android_ndk_host "$NDK_DIR")" || fail "NDK at $NDK_DIR has no runnable clang"
ANDROID_CC=("$NDK_DIR/toolchains/llvm/prebuilt/$NDK_HOST/bin/clang++" --target=aarch64-linux-android26)
check_iap_tu android "${ANDROID_CC[@]}" src/iap.cpp
check_iap_tu android "${ANDROID_CC[@]}" src/iap_android.cpp

echo "OK: release surface checks passed (T145 acceptance #2)"
