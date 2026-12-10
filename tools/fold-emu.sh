#!/usr/bin/env bash
#
# fold-emu.sh — 🎯T204.6 bring up a foldable Android emulator in a posture
# and print its adb serial.
#
#   fold-emu.sh [folded|unfolded|half_open]     (default unfolded)
#
# Uses a foldable emulator that is already running (one that reports fold
# states), else boots one: from spyder's pool when the android-fold template
# is configured (`make pool-init`), else `spyder emu boot $GE_FOLD_AVD`
# (default ge_fold_10pro, from `make ge/fold-avd`; spyder_fold is the
# original Pixel Fold). Then sets the posture through spyder, which drives
# the emulator console (`adb emu fold` / `unfold`) and waits for the
# displays to settle. Every emulator boots unfolded (hinge at 180°), so
# "boot folded" is this fold before anything is launched.
#
# Timing goes to stderr: boot-to-ready seconds and the posture switch.
set -euo pipefail

want="${1:-unfolded}"
avd="${GE_FOLD_AVD:-ge_fold_10pro}"

foldable_emulator() {
    local s
    for s in $(adb devices | awk '/^emulator-[0-9]+\tdevice/{print $1}'); do
        if spyder posture "$s" --json 2>/dev/null | grep -q '"foldable": *true'; then
            echo "$s"
            return 0
        fi
    done
    return 1
}

t0=$(date +%s)
dev="$(foldable_emulator || true)"
if [[ -z "$dev" ]]; then
    if spyder pool list 2>/dev/null | grep -q 'android-fold'; then
        spyder pool warm android-fold --count 1 >&2
    else
        spyder emu boot "$avd" >&2
    fi
    for _ in $(seq 1 180); do
        dev="$(foldable_emulator || true)"
        [[ -n "$dev" ]] && break
        sleep 1
    done
    [[ -n "$dev" ]] || { echo "fold-emu: no foldable emulator came up" >&2; exit 1; }
fi
until adb -s "$dev" shell getprop sys.boot_completed 2>/dev/null | grep -q 1; do sleep 1; done
t1=$(date +%s)
echo "fold-emu: $dev ready after $((t1 - t0)) s" >&2

spyder posture "$dev" "$want" --json >&2
echo "fold-emu: $dev $want after $(( $(date +%s) - t1 )) s" >&2
echo "$dev"
