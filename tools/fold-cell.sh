#!/usr/bin/env bash
#
# fold-cell.sh — 🎯T227 foldable matrix cells. Builds the app in the current
# directory, then runs tools/fold-check.star on a foldable through spyder.
#
#   fold-cell.sh android   Pixel Fold AVD (GE_ANDROID_EMU_FOLD_DEVICE, else
#                          the first running emulator, else boots the
#                          spyder_fold AVD). Folds, unfolds, half-opens and
#                          rotates; checks the app's "layout" slice after each.
#   fold-cell.sh rotate    🎯T231 on the same AVD: tiltbuggy portrait-only
#                          under LargeScreenOrientation::Rotate, driven by
#                          tools/rotate-cell.py (the Pixel Fold as it is;
#                          unfolding while running; a TriFold-aspect inner
#                          screen; the device turned both ways).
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
platform="${1:?usage: fold-cell.sh android|rotate|ios}"

android_fold_emulator() {
    dev="${GE_ANDROID_EMU_FOLD_DEVICE:-}"
    if [[ -z "$dev" ]]; then
        dev="$(adb devices | awk '/^emulator-/{print $1; exit}')"
    fi
    if [[ -z "$dev" ]]; then
        spyder emu boot spyder_fold
        dev="$(adb devices | awk '/^emulator-/{print $1; exit}')"
    fi
    until adb -s "$dev" shell getprop sys.boot_completed 2>/dev/null | grep -q 1; do sleep 2; done
}

case "$platform" in
rotate)
    make ge/android
    apk="$PWD/android/app/build/outputs/apk/debug/app-debug.apk"
    android_fold_emulator
    spyder reserve "$dev" --as "$owner" --ttl 1800 --note "ge rotate cell" >/dev/null
    trap 'spyder release "$dev" --as "$owner" >/dev/null 2>&1 || true' EXIT
    "$ge/tools/rotate-cell.py" "$dev" "$apk" "$owner" "${GE_FOLD_CELL_OUT:-build/fold-cell}"
    exit $?
    ;;
android)
    make ge/android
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
    echo "usage: fold-cell.sh android|rotate|ios" >&2
    exit 2
    ;;
esac

spyder reserve "$dev" --as "$owner" --ttl 900 --note "ge fold cell ($platform)" >/dev/null
trap 'spyder release "$dev" --as "$owner" >/dev/null 2>&1 || true' EXIT
spyder run_script --as "$owner" --max-duration-ms 400000 \
    --path "$ge/tools/fold-check.star" --params "$params" --json
