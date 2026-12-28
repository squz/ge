#!/usr/bin/env bash
#
# fold-cell.sh — 🎯T227 foldable matrix cells. Builds the app in the current
# directory, then runs tools/fold-check.star on a foldable through spyder.
#
#   fold-cell.sh android   Pixel Fold AVD (GE_ANDROID_EMU_FOLD_DEVICE, else
#                          the first running emulator, else boots
#                          $GE_FOLD_AVD, default spyder_fold; ge_fold_10pro
#                          is the Pixel 10 Pro Fold template, make
#                          ge/fold-avd). Folds, unfolds, half-opens and
#                          rotates; checks the app's "layout" slice after each.
#   fold-cell.sh rotate    🎯T231 on the same AVD: tiltbuggy portrait-only
#                          under LargeScreenOrientation::Rotate, driven by
#                          tools/rotate-cell.py (the Pixel Fold as it is;
#                          unfolding while running; a TriFold-aspect inner
#                          screen; the device turned both ways).
#   fold-cell.sh soak      🎯T205.1 tools/fold-soak.star: GE_FOLD_SOAK_CYCLES
#                          (default 20) fold+unfold pairs with the app
#                          running; same pid, a layout pass and fresh
#                          frames after every change, sokol pools stable.
#                          GE_ANDROID_RENDERER=gles runs it on the GLES
#                          backend. Works in any ge app's directory.
#   fold-cell.sh tilt      🎯T232 tools/tilt-cell.py: tiltbuggy's tilt on
#                          the cover and inner screens (GE_TILT_STEPS
#                          overrides the poses).
#   fold-cell.sh ios       iPhone Duo simulator (GE_IOS_SIM_DUO_DEVICE, else
#                          the first "iPhone Duo"). Simulator cannot fold it,
#                          so the cell checks the posture it boots in (the
#                          cover screen, hinge closed) and screenshots both
#                          displays.
#
# The app must publish ge's "layout" state slice (see sample/tiltbuggy).
# Exit status is the check's.
set -euo pipefail

ge="$(cd "$(dirname "$0")/.." && pwd)"
owner="ge-fold-cell-$$"
platform="${1:?usage: fold-cell.sh android|rotate|soak|tilt|ios}"

android_fold_emulator() {
    dev="${GE_ANDROID_EMU_FOLD_DEVICE:-}"
    if [[ -z "$dev" ]]; then
        dev="$(adb devices | awk '/^emulator-/{print $1; exit}')"
    fi
    if [[ -z "$dev" ]]; then
        spyder emu boot "${GE_FOLD_AVD:-spyder_fold}"
        # adb can list the new emulator after the boot call returns: keep
        # looking, or the wait below polls an empty serial forever.
        for _ in $(seq 1 180); do
            dev="$(adb devices | awk '/^emulator-[0-9]+\tdevice/{print $1; exit}')"
            [[ -n "$dev" ]] && break
            sleep 1
        done
        [[ -n "$dev" ]] || { echo "fold-cell: no emulator appeared after booting ${GE_FOLD_AVD:-spyder_fold}" >&2; exit 1; }
    fi
    until adb -s "$dev" shell getprop sys.boot_completed 2>/dev/null | grep -q 1; do sleep 2; done
}

case "$platform" in
soak)
    # Launched by spyder or adb, never by the dial-in: no baked address
    # needed, and none looked for unless GE_SPYDER_DIAL is set.
    make ge/android GE_SPYDER_DIAL="${GE_SPYDER_DIAL-}"
    apk="$PWD/android/app/build/outputs/apk/debug/app-debug.apk"
    android_fold_emulator
    env=""
    [[ -n "${GE_ANDROID_RENDERER:-}" ]] && env="GE_ANDROID_RENDERER=$GE_ANDROID_RENDERER"
    spyder reserve "$dev" --as "$owner" --ttl 3600 --note "ge fold soak" >/dev/null
    trap 'spyder release "$dev" --as "$owner" >/dev/null 2>&1 || true' EXIT
    out="${GE_FOLD_CELL_OUT:-build/fold-cell}"
    mkdir -p "$out"
    # Read from here on; never `logcat -c`, which destroys a shared device's logs.
    since="$(adb -s "$dev" shell date +%s).000"
    rc=0
    spyder run_script --as "$owner" --max-duration-ms 600000 \
        --path "$ge/tools/fold-soak.star" --json \
        --params "{\"device\":\"$dev\",\"path\":\"$apk\",\"owner\":\"$owner\",\"cycles\":\"${GE_FOLD_SOAK_CYCLES:-20}\",\"env\":\"$env\"}" \
        > "$out/fold-soak.json" || rc=$?
    # Which sokol backend the app picked (🎯T107 probe line).
    adb -s "$dev" logcat -d -T "$since" | grep -E "ge_vk_probe|SokolContext: [0-9]+x[0-9]+ (Vulkan|GLES3)" | tail -3 || true
    echo "fold-soak: exit $rc, report $out/fold-soak.json"
    exit $rc
    ;;
tilt)
    make ge/android GE_SPYDER_DIAL="${GE_SPYDER_DIAL-}"
    apk="$PWD/android/app/build/outputs/apk/debug/app-debug.apk"
    android_fold_emulator
    spyder reserve "$dev" --as "$owner" --ttl 1800 --note "ge tilt cell" >/dev/null
    trap 'spyder release "$dev" --as "$owner" >/dev/null 2>&1 || true' EXIT
    steps="${GE_TILT_STEPS:-folded:portrait:portrait,folded:landscape-left:landscape,folded:landscape-right:landscape,unfolded:portrait:landscape,unfolded:landscape-left:landscape,unfolded:portrait:portrait}"
    "$ge/tools/tilt-cell.py" "$dev" "$apk" "$owner" "${GE_FOLD_CELL_OUT:-build/fold-cell}" "$steps"
    exit $?
    ;;
rotate)
    make ge/android GE_SPYDER_DIAL="${GE_SPYDER_DIAL-}"
    apk="$PWD/android/app/build/outputs/apk/debug/app-debug.apk"
    android_fold_emulator
    spyder reserve "$dev" --as "$owner" --ttl 1800 --note "ge rotate cell" >/dev/null
    trap 'spyder release "$dev" --as "$owner" >/dev/null 2>&1 || true' EXIT
    "$ge/tools/rotate-cell.py" "$dev" "$apk" "$owner" "${GE_FOLD_CELL_OUT:-build/fold-cell}"
    exit $?
    ;;
android)
    make ge/android GE_SPYDER_DIAL="${GE_SPYDER_DIAL-}"
    apk="$PWD/android/app/build/outputs/apk/debug/app-debug.apk"
    android_fold_emulator
    params="{\"device\":\"$dev\",\"path\":\"$apk\",\"owner\":\"$owner\",\"expect_large\":\"lock\",\"postures\":\"folded,unfolded,rotate=portrait,half_open,unfolded,rotate=landscape-left,rotate=portrait\"}"
    ;;
ios)
    make ge/ios
    app="$(ls -d "$PWD"/ios/build/Build/Products/Debug-iphonesimulator/*.app | head -1)"
    dev="${GE_IOS_SIM_DUO_DEVICE:-}"
    if [[ -z "$dev" ]]; then
        dev="$(xcrun simctl list devices available | awk -F'[()]' '/iPhone Duo/{print $2; exit}')"
    fi
    [[ -n "$dev" ]] || { echo "fold-cell: no iPhone Duo simulator (needs the iOS 27.2 runtime)"; exit 2; }
    xcrun simctl boot "$dev" 2>/dev/null || true
    xcrun simctl bootstatus "$dev" -b >/dev/null
    # FoldState 3 = Closed: the Duo simulator boots folded.
    params="{\"device\":\"$dev\",\"path\":\"$app\",\"owner\":\"$owner\",\"postures\":\"\",\"expect_fold\":\"3\"}"
    ;;
*)
    echo "usage: fold-cell.sh android|rotate|soak|tilt|ios" >&2
    exit 2
    ;;
esac

spyder reserve "$dev" --as "$owner" --ttl 900 --note "ge fold cell ($platform)" >/dev/null
trap 'spyder release "$dev" --as "$owner" >/dev/null 2>&1 || true' EXIT
spyder run_script --as "$owner" --max-duration-ms 400000 \
    --path "$ge/tools/fold-check.star" --params "$params" --json
