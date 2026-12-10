#!/usr/bin/env bash
# Build the ge Vulkan capability probe as a standalone arm64 Android CLI and
# (optionally) run it on connected devices. The probe's decision logic
# (ge_vk_probe in ge_vkprobe.c) is the same code that becomes libgevkprobe.so
# for GeActivity to dlopen before getLibraries() (🎯T107).
#
# Usage:
#   tools/vkprobe/build-cli.sh            # build only -> build/ge-vkprobe-arm64
#   tools/vkprobe/build-cli.sh --run      # build, then run on every adb device
#
# --run exit status (🎯T213): 0 when every device's probe exited 0 (accept) or 1
# (reject — a decision, not a failure). Non-zero when no device is connected,
# when adb could not run the probe, or when the probe exited any other way
# (crash, signal death shows as 128+N, missing binary). All devices are still
# tried before the script fails.
#
# Only vkGetInstanceProcAddr is linked (Vulkan 1.0, API 24); all 1.1+ entry
# points are resolved dynamically, so the binary runs at low minSdk and simply
# rejects devices whose loader lacks a 1.1 entry point.
#
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
set -euo pipefail

GE_ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$GE_ROOT"

# shellcheck source=tools/android-ndk.sh
source "$GE_ROOT/tools/android-ndk.sh"

# Pin the same NDK major the consumer fleet links with (🎯T103).
GE_ANDROID_NDK_MAJOR="${GE_ANDROID_NDK_MAJOR:-27}"
if [[ -n "${ANDROID_NDK_HOME:-}" ]]; then
  NDK="$ANDROID_NDK_HOME"
else
  NDK="$(ge_android_ndk_dir "$GE_ANDROID_NDK_MAJOR" || true)"
fi
[[ -n "${NDK:-}" ]] || { echo "error: no Android NDK r$GE_ANDROID_NDK_MAJOR is installed" >&2; exit 1; }
[[ -d "$NDK" ]] || { ge_android_ndk_explain_unusable "Android NDK r$GE_ANDROID_NDK_MAJOR" "$NDK"; exit 1; }
HOST="$(ge_android_ndk_host "$NDK" || true)"
[[ -n "$HOST" ]] || { echo "error: NDK at $NDK has no usable llvm toolchain" >&2; exit 1; }
CC="$NDK/toolchains/llvm/prebuilt/$HOST/bin/clang"
SYSROOT="$NDK/toolchains/llvm/prebuilt/$HOST/sysroot"

OUT="build/ge-vkprobe-arm64"
mkdir -p build
"$CC" --target=aarch64-linux-android24 --sysroot="$SYSROOT" \
  -DGE_VKPROBE_CLI -O2 -Wall -Wextra tools/vkprobe/ge_vkprobe.c -lvulkan -o "$OUT"
echo "built $OUT"

[[ "${1:-}" == "--run" ]] || exit 0

devices="$(adb devices | awk 'NR>1 && $2=="device"{print $1}')"
if [[ -z "$devices" ]]; then
  echo "error: --run needs a connected adb device; none found" >&2
  exit 1
fi

failures=0
for dev in $devices; do
  model="$(adb -s "$dev" shell getprop ro.product.model | tr -d '\r')"
  echo "── $model ($dev) ──"
  adb -s "$dev" push "$OUT" /data/local/tmp/ge-vkprobe >/dev/null
  adb -s "$dev" shell chmod 755 /data/local/tmp/ge-vkprobe
  # The probe's own status travels back in-band: older adb shells report 0 for
  # any remote command, and a signal death only shows as the shell's $? (128+N).
  raw="$(adb -s "$dev" shell '/data/local/tmp/ge-vkprobe; echo "ge-vkprobe-exit=$?"' | tr -d '\r')" || raw=""
  printf '%s\n' "$raw" | sed '/^ge-vkprobe-exit=/d'
  rc="$(printf '%s\n' "$raw" | sed -n 's/^ge-vkprobe-exit=//p' | tail -n 1)"
  case "$rc" in
    0) echo "→ accept (exit 0)" ;;
    1) echo "→ reject (exit 1): ge falls back to GLES3 on this device" ;;
    *)
      echo "error: probe on $model ($dev) did not run to a decision (exit '${rc:-none}')" >&2
      failures=$((failures + 1))
      ;;
  esac
  echo
done
if (( failures > 0 )); then
  echo "error: $failures device(s) failed to run the probe" >&2
  exit 1
fi
