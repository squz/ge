#!/usr/bin/env bash
#
# matrix-cell.sh — run exactly one matrix cell's sub-checks end-to-end.
#
# Each cell is a combination of platform, runtime, form-factor, and mode.
# Module.mk has one make rule per cell (e.g. cell.desktop-dist) that calls
# this script with the cell name.
#
# For cells that target a mobile device or simulator/emulator, the script
# automatically acquires a spyder reservation before doing any device work
# and releases it on exit. This makes concurrent cell execution safe: two
# cells targeting different devices run in parallel; two cells racing for
# the same device serialize via spyder's reservation queue.
#
# Usage:
#   ge/tools/matrix-cell.sh <cell-name> [options]
#
# Required:
#   <cell-name>       One of the 24 canonical cell names (see list below).
#
# Options:
#   --app <dir>           App root dir (default: current dir).
#   --timeout <s>         Cold-launch timeout override (default 8s).
#   --soak-timeout <s>    Soak phase duration override (default 10s; use 60 for
#                         the long-soak cell).  Debug cells always use 10s
#                         regardless of this value.
#   --capture-refs        Record reference screenshots instead of comparing.
#   --rms <f>             Image-diff RMS threshold (default 0.08).
#   --verbose             Echo sub-command output.
#   --device <alias>      Pin a specific device alias (skip spyder reserve --on).
#                         Normally passed internally by the self-wrap; callers can
#                         also use it to target a known inventory alias directly.
#   --skip-spyder-run     Internal flag. Means this invocation is already running
#                         inside a `spyder run` wrapper — skip the self-wrap.
#
# Canonical cell names:
#   desktop-dist  desktop-player
#   ios-sim-phone-dist  ios-sim-phone-player
#   ios-sim-tablet-dist  ios-sim-tablet-player
#   ios-device-phone-dist  ios-device-phone-player
#   ios-device-tablet-dist  ios-device-tablet-player
#   android-emu-phone-dist  android-emu-phone-player
#   android-emu-tablet-dist  android-emu-tablet-player
#   android-device-phone-dist  android-device-phone-player
#   android-device-tablet-dist  android-device-tablet-player
#   desktop-debug-dist  desktop-debug-player
#   ios-debug-dist  ios-debug-player
#   android-debug-dist  android-debug-player
#
# Parallelism story (🎯T33.2):
#   Cells that need a device are wrapped in `spyder run --device <alias>`.
#   Two cells targeting different devices run concurrently. Two cells
#   targeting the same device serialize — the second one retries up to 3×
#   (10 s backoff) before failing (exit code 13 surfaced as a setup error).
#   Desktop cells never need a reservation and always run concurrently.
#
# Environment variables:
#   GE_IOS_SIM_PHONE_DEVICE   Inventory alias or UDID for the phone iOS sim.
#   GE_IOS_SIM_TABLET_DEVICE  Inventory alias or UDID for the tablet iOS sim.
#   GE_IOS_PHONE_DEVICE       Inventory alias or UDID for physical iOS phone.
#   GE_IOS_TABLET_DEVICE      Inventory alias or UDID for physical iOS tablet.
#   GE_ANDROID_EMU_PHONE_DEVICE  Inventory alias for Android phone emulator.
#   GE_ANDROID_EMU_TABLET_DEVICE Inventory alias for Android tablet emulator.
#   GE_ANDROID_PHONE_DEVICE   Inventory alias for USB-connected Android phone.
#   GE_ANDROID_TABLET_DEVICE  Inventory alias for USB-connected Android tablet.
#
#   When set, these bypass spyder reserve --on selector dispatch and use
#   the given alias directly for that cell's device. Useful for CI where
#   device layout is fixed and you want deterministic pinning.
#
# Exit codes:
#   0 — cell passed all applicable sub-checks
#   1 — one or more sub-checks failed
#   2 — setup error (cell name invalid, APP_ID auto-detect failed, prereq missing)
#   13 — reservation conflict: another cell holds this device (all retries exhausted)
#   50 — cell sub-checks passed but post-run device_power_state was display_off or
#        asleep — the soak result is unreliable (device may have been sleeping most
#        of the run). Distinct from 1 so CI can flag "device fell asleep" separately
#        from "cell logic failed". spyder exit codes 10–42 are reserved; 50 is safe.

set -euo pipefail

# ── Locate self / ge ────────────────────────────────────────────────

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
GE_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

# ── Visual regression helpers ────────────────────────────────────────
# Source visual-regression.sh so visual_regression_check / visual_regression_update
# are available to cell runners. The file is optional (graceful no-op if absent).
# shellcheck source=tools/visual-regression.sh
if [[ -f "$SCRIPT_DIR/visual-regression.sh" ]]; then
    # shellcheck disable=SC1090
    source "$SCRIPT_DIR/visual-regression.sh"
fi

# Resolve VR_ARTIFACTS_DIR to the cell's artifact directory once it is set up.
# The actual assignment happens after ARTIFACTS is defined (see "Artifacts dir" block).

# ── Parse args ──────────────────────────────────────────────────────

CELL=""
APP_DIR="$(pwd)"
COLD_LAUNCH_TIMEOUT=8
SOAK_TIMEOUT=10
DEBUG_SOAK_TIMEOUT=10
CAPTURE_REFS=0
RMS=0.08
VERBOSE=0
STREAM_PORT=3030
PLAYER_BUNDLE_ID="com.spyder.player"
PLAYER_ANDROID_PKG="com.spyder.player"
PLAYER_ANDROID_ACTIVITY="com.spyder.player/.PlayerActivity"
# Pinned device alias (set by self-wrap; can also be passed by caller).
PINNED_DEVICE=""
# Skip the spyder-run self-wrap (we're already inside one).
SKIP_SPYDER_RUN=0

if [[ $# -eq 0 ]]; then
    sed -n '2,/^$/{ s/^# \{0,1\}//; p; }' "$0"
    exit 2
fi

CELL="$1"; shift

while [[ $# -gt 0 ]]; do
    case "$1" in
        --app)             APP_DIR="$(cd "$2" && pwd)"; shift 2 ;;
        --timeout)         COLD_LAUNCH_TIMEOUT="$2"; shift 2 ;;
        --soak-timeout)    SOAK_TIMEOUT="$2"; shift 2 ;;
        --capture-refs)    CAPTURE_REFS=1; shift ;;
        --rms)             RMS="$2"; shift 2 ;;
        --verbose)         VERBOSE=1; shift ;;
        --device)          PINNED_DEVICE="$2"; shift 2 ;;
        --skip-spyder-run) SKIP_SPYDER_RUN=1; shift ;;
        -h|--help)
            sed -n '2,/^$/{ s/^# \{0,1\}//; p; }' "$0"
            exit 0
            ;;
        *) echo "Unknown option: $1" >&2; exit 2 ;;
    esac
done

# ── Validate cell name ───────────────────────────────────────────────

ALL_CELLS=(
    desktop-dist desktop-player
    ios-sim-phone-dist ios-sim-phone-player
    ios-sim-tablet-dist ios-sim-tablet-player
    ios-device-phone-dist ios-device-phone-player
    ios-device-tablet-dist ios-device-tablet-player
    android-emu-phone-dist android-emu-phone-player
    android-emu-tablet-dist android-emu-tablet-player
    android-device-phone-dist android-device-phone-player
    android-device-tablet-dist android-device-tablet-player
    desktop-debug-dist desktop-debug-player
    ios-debug-dist ios-debug-player
    android-debug-dist android-debug-player
)
valid_cell=0
for c in "${ALL_CELLS[@]}"; do [[ "$c" == "$CELL" ]] && { valid_cell=1; break; }; done
if [[ $valid_cell -eq 0 ]]; then
    echo "Unknown cell: $CELL" >&2
    echo "Valid cells: ${ALL_CELLS[*]}" >&2
    exit 2
fi

# ── Decompose cell name ──────────────────────────────────────────────
# Fields: PLATFORM, RUNTIME, FORM_FACTOR, MODE
# desktop-dist          → platform=desktop runtime=- ff=- mode=dist
# desktop-player        → platform=desktop runtime=- ff=- mode=player
# ios-sim-phone-dist    → platform=ios runtime=sim ff=phone mode=dist
# android-debug-player  → platform=android runtime=debug ff=- mode=player
# desktop-debug-dist    → platform=desktop runtime=debug ff=- mode=dist

PLATFORM=""
RUNTIME=""
FORM_FACTOR=""
MODE=""

case "$CELL" in
    desktop-dist)         PLATFORM=desktop;  RUNTIME=release; FORM_FACTOR=none; MODE=dist   ;;
    desktop-player)       PLATFORM=desktop;  RUNTIME=release; FORM_FACTOR=none; MODE=player ;;
    desktop-debug-dist)   PLATFORM=desktop;  RUNTIME=debug;   FORM_FACTOR=none; MODE=dist   ;;
    desktop-debug-player) PLATFORM=desktop;  RUNTIME=debug;   FORM_FACTOR=none; MODE=player ;;
    ios-sim-phone-dist)   PLATFORM=ios;      RUNTIME=sim;     FORM_FACTOR=phone; MODE=dist   ;;
    ios-sim-phone-player) PLATFORM=ios;      RUNTIME=sim;     FORM_FACTOR=phone; MODE=player ;;
    ios-sim-tablet-dist)  PLATFORM=ios;      RUNTIME=sim;     FORM_FACTOR=tablet; MODE=dist  ;;
    ios-sim-tablet-player)PLATFORM=ios;      RUNTIME=sim;     FORM_FACTOR=tablet; MODE=player;;
    ios-device-phone-dist)   PLATFORM=ios;   RUNTIME=device;  FORM_FACTOR=phone; MODE=dist   ;;
    ios-device-phone-player) PLATFORM=ios;   RUNTIME=device;  FORM_FACTOR=phone; MODE=player ;;
    ios-device-tablet-dist)  PLATFORM=ios;   RUNTIME=device;  FORM_FACTOR=tablet; MODE=dist  ;;
    ios-device-tablet-player)PLATFORM=ios;   RUNTIME=device;  FORM_FACTOR=tablet; MODE=player;;
    ios-debug-dist)       PLATFORM=ios;      RUNTIME=debug;   FORM_FACTOR=none; MODE=dist   ;;
    ios-debug-player)     PLATFORM=ios;      RUNTIME=debug;   FORM_FACTOR=none; MODE=player ;;
    android-emu-phone-dist)   PLATFORM=android; RUNTIME=emu;  FORM_FACTOR=phone; MODE=dist   ;;
    android-emu-phone-player) PLATFORM=android; RUNTIME=emu;  FORM_FACTOR=phone; MODE=player ;;
    android-emu-tablet-dist)  PLATFORM=android; RUNTIME=emu;  FORM_FACTOR=tablet; MODE=dist  ;;
    android-emu-tablet-player)PLATFORM=android; RUNTIME=emu;  FORM_FACTOR=tablet; MODE=player;;
    android-device-phone-dist)   PLATFORM=android; RUNTIME=device; FORM_FACTOR=phone; MODE=dist   ;;
    android-device-phone-player) PLATFORM=android; RUNTIME=device; FORM_FACTOR=phone; MODE=player ;;
    android-device-tablet-dist)  PLATFORM=android; RUNTIME=device; FORM_FACTOR=tablet; MODE=dist  ;;
    android-device-tablet-player)PLATFORM=android; RUNTIME=device; FORM_FACTOR=tablet; MODE=player;;
    android-debug-dist)   PLATFORM=android;  RUNTIME=debug;   FORM_FACTOR=none; MODE=dist   ;;
    android-debug-player) PLATFORM=android;  RUNTIME=debug;   FORM_FACTOR=none; MODE=player ;;
esac

IS_DEBUG=0; [[ "$RUNTIME" == "debug" ]] && IS_DEBUG=1
IS_SIM=0;   [[ "$RUNTIME" == "sim" ]]   && IS_SIM=1
IS_EMU=0;   [[ "$RUNTIME" == "emu" ]]   && IS_EMU=1
IS_DEVICE=0;[[ "$RUNTIME" == "device" ]] && IS_DEVICE=1
IS_MOBILE=0; [[ "$PLATFORM" == "ios" || "$PLATFORM" == "android" ]] && IS_MOBILE=1
IS_PLAYER=0; [[ "$MODE" == "player" ]] && IS_PLAYER=1

SOAK_TIME=$SOAK_TIMEOUT
[[ $IS_DEBUG -eq 1 ]] && SOAK_TIME=$DEBUG_SOAK_TIMEOUT

# ── Spyder: cell device selector ────────────────────────────────────
#
# Each mobile/sim/emu cell maps to a spyder selector (for reserve --on)
# and an optional env-var that lets callers pin a specific alias.
#
# Desktop cells never need a device reservation. They set CELL_SELECTOR=""
# to indicate "no reservation required".
#
# Returns:
#   CELL_SELECTOR  — spyder reserve --on predicate (empty for desktop)
#   CELL_PIN_VAR   — name of the env var that pins a specific alias

CELL_SELECTOR=""
CELL_PIN_VAR=""

case "$CELL" in
    ios-sim-phone-dist|ios-sim-phone-player|ios-debug-dist|ios-debug-player)
        CELL_SELECTOR="platform=ios-sim,model=iphone"
        CELL_PIN_VAR="GE_IOS_SIM_PHONE_DEVICE"
        ;;
    ios-sim-tablet-dist|ios-sim-tablet-player)
        CELL_SELECTOR="platform=ios-sim,model=ipad"
        CELL_PIN_VAR="GE_IOS_SIM_TABLET_DEVICE"
        ;;
    ios-device-phone-dist|ios-device-phone-player)
        CELL_SELECTOR="platform=ios,model=iphone"
        CELL_PIN_VAR="GE_IOS_PHONE_DEVICE"
        ;;
    ios-device-tablet-dist|ios-device-tablet-player)
        CELL_SELECTOR="platform=ios,model=ipad"
        CELL_PIN_VAR="GE_IOS_TABLET_DEVICE"
        ;;
    android-emu-phone-dist|android-emu-phone-player)
        CELL_SELECTOR="platform=android-emu,model=phone"
        CELL_PIN_VAR="GE_ANDROID_EMU_PHONE_DEVICE"
        ;;
    android-emu-tablet-dist|android-emu-tablet-player|android-debug-dist|android-debug-player)
        CELL_SELECTOR="platform=android-emu,model=tablet"
        CELL_PIN_VAR="GE_ANDROID_EMU_TABLET_DEVICE"
        ;;
    android-device-phone-dist|android-device-phone-player)
        CELL_SELECTOR="platform=android,model=phone"
        CELL_PIN_VAR="GE_ANDROID_PHONE_DEVICE"
        ;;
    android-device-tablet-dist|android-device-tablet-player)
        CELL_SELECTOR="platform=android,model=tablet"
        CELL_PIN_VAR="GE_ANDROID_TABLET_DEVICE"
        ;;
    desktop-*)
        # Desktop cells never need a device reservation.
        CELL_SELECTOR=""
        CELL_PIN_VAR=""
        ;;
esac

# ── Spyder self-wrap ─────────────────────────────────────────────────
#
# For cells that need a device: if we're not already inside a `spyder run`
# wrapper (SKIP_SPYDER_RUN=0), resolve a device and re-exec under
# `spyder run --device <alias> --as cell-<cell-id>`.
#
# This makes parallel `make cell.*` invocations race-safe: two cells
# targeting different devices run concurrently; two cells racing for the
# same device get exit code 13 from `spyder reserve` and retry.
#
# Re-exec passes --skip-spyder-run so the child knows the reservation is
# already held, and --device <alias> so the resolved alias is available to
# device helpers that previously read GE_IOS_SIM_UDID / GE_ANDROID_EMU_SERIAL.

# retry_spyder_run <alias> <owner>
# Wraps `spyder run --device <alias> --as <owner> -- "$0" [forwarded args]`
# with up to 3 retries on exit code 13 (reservation-conflict), 10 s backoff.
# Exits with the child's exit code on success, or 13 after all retries fail.
retry_spyder_run() {
    local alias="$1"; local owner="$2"; shift 2
    local attempt max_attempts=3 backoff=10
    for attempt in $(seq 1 $max_attempts); do
        spyder run --device "$alias" --as "$owner" -- "$@"
        local rc=$?
        if [[ $rc -eq 13 ]]; then
            if [[ $attempt -lt $max_attempts ]]; then
                echo "[$CELL] reservation conflict for '$alias' (attempt $attempt/$max_attempts); retrying in ${backoff}s …" >&2
                sleep $backoff
            else
                echo "[$CELL] reservation conflict for '$alias': all $max_attempts attempts failed" >&2
                exit 13
            fi
        else
            exit $rc
        fi
    done
}

# resolve_and_wrap: pick a device via `spyder reserve --on <selector>` and
# re-exec under `spyder run`. We acquire-then-release to learn the alias
# spyder selected, then hand that alias to `spyder run` which re-acquires.
# The release→re-acquire window is tiny (~1 ms); in practice parallel cells
# targeting different selectors have no overlap, so this is safe.
resolve_and_wrap() {
    local selector="$1"; local owner="$2"
    # Attempt reserve --on to resolve the alias.
    local reserve_out reserve_rc
    reserve_out=$(spyder reserve --on "$selector" --as "$owner" 2>&1)
    reserve_rc=$?
    case $reserve_rc in
        0)  ;;
        10) echo "[$CELL] spyder daemon unreachable — is 'spyder serve' running?" >&2; exit 2 ;;
        11) echo "[$CELL] no device matched selector '$selector' — check inventory" >&2; exit 2 ;;
        12) echo "[$CELL] device matched selector '$selector' but is not connected" >&2; exit 2 ;;
        13) exit 13 ;;  # conflict; let caller retry
        30) echo "[$CELL] spyder reserve timed out waiting for '$selector'" >&2; exit 2 ;;
        40) echo "[$CELL] iOS trust not granted — accept the trust dialog on the device" >&2; exit 2 ;;
        41) echo "[$CELL] iOS Developer Mode is disabled — enable it in Settings" >&2; exit 2 ;;
        42) echo "[$CELL] device is locked — unlock it before running the matrix" >&2; exit 2 ;;
        *)  echo "[$CELL] spyder reserve failed (exit $reserve_rc): $reserve_out" >&2; exit 2 ;;
    esac
    # Extract the resolved device alias from the JSON output.
    local alias
    alias=$(printf '%s' "$reserve_out" | python3 -c "import sys,json; print(json.load(sys.stdin)['device'])" 2>/dev/null || true)
    if [[ -z "$alias" ]]; then
        echo "[$CELL] could not parse device alias from spyder reserve output" >&2
        echo "$reserve_out" >&2
        exit 2
    fi
    # Release immediately so spyder run can re-acquire.
    spyder release "$alias" --as "$owner" >/dev/null 2>&1 || true
    echo "[$CELL] resolved device '$alias' via selector '$selector'" >&2
    # Re-exec under spyder run with the resolved alias.
    retry_spyder_run "$alias" "$owner" "$0" "$CELL" \
        --app "$APP_DIR" \
        --timeout "$COLD_LAUNCH_TIMEOUT" \
        --soak-timeout "$SOAK_TIMEOUT" \
        --rms "$RMS" \
        --device "$alias" \
        --skip-spyder-run \
        $([ "$CAPTURE_REFS" -eq 1 ] && printf '%s' --capture-refs) \
        $([ "$VERBOSE" -eq 1 ] && printf '%s' --verbose)
}

# Determine if this invocation needs the spyder-run wrapper.
NEEDS_DEVICE=0
[[ -n "$CELL_SELECTOR" ]] && NEEDS_DEVICE=1

if [[ $NEEDS_DEVICE -eq 1 && $SKIP_SPYDER_RUN -eq 0 ]]; then
    owner="cell-$CELL"
    # Check if a device alias is pinned (caller-supplied or env var).
    resolved_alias="${PINNED_DEVICE:-}"
    if [[ -z "$resolved_alias" && -n "$CELL_PIN_VAR" ]]; then
        resolved_alias="${!CELL_PIN_VAR:-}"
    fi
    if [[ -n "$resolved_alias" ]]; then
        # Pinned alias: go straight to spyder run (no reserve --on needed).
        echo "[$CELL] using pinned device '$resolved_alias'" >&2
        retry_spyder_run "$resolved_alias" "$owner" "$0" "$CELL" \
            --app "$APP_DIR" \
            --timeout "$COLD_LAUNCH_TIMEOUT" \
            --soak-timeout "$SOAK_TIMEOUT" \
            --rms "$RMS" \
            --device "$resolved_alias" \
            --skip-spyder-run \
            $([ "$CAPTURE_REFS" -eq 1 ] && printf '%s' --capture-refs) \
            $([ "$VERBOSE" -eq 1 ] && printf '%s' --verbose)
        # retry_spyder_run calls exit internally; unreachable.
    else
        # No pin: use selector dispatch to resolve a device, then wrap.
        resolve_and_wrap "$CELL_SELECTOR" "$owner"
        # resolve_and_wrap calls exit internally; unreachable.
    fi
fi

# ── From here on we either own a spyder reservation (mobile/sim/emu cells)
# ── or are a desktop cell that needs no reservation.
# ── PINNED_DEVICE is the resolved alias available to device helpers below.

# ── Auto-detect app vars ─────────────────────────────────────────────

APP_NAME=""
APP_ID=""
APP_DISPLAY_NAME=""

if [[ -f "$APP_DIR/Makefile" ]]; then
    APP_NAME=$(sed -nE 's/^[[:space:]]*APP_NAME[[:space:]]*:?=[[:space:]]*([^[:space:]#]+).*/\1/p' \
        "$APP_DIR/Makefile" | head -1)
    APP_ID=$(sed -nE 's/^[[:space:]]*APP_ID[[:space:]]*:?=[[:space:]]*([^[:space:]#]+).*/\1/p' \
        "$APP_DIR/Makefile" | head -1)
    APP_DISPLAY_NAME=$(sed -nE 's/^[[:space:]]*APP_DISPLAY_NAME[[:space:]]*:?=[[:space:]]*([^[:space:]#]+).*/\1/p' \
        "$APP_DIR/Makefile" | head -1)
fi

[[ -z "$APP_NAME" ]] && APP_NAME="$(basename "$APP_DIR")"
[[ -z "$APP_DISPLAY_NAME" ]] && APP_DISPLAY_NAME="$APP_NAME"
if [[ -z "$APP_ID" && ("$PLATFORM" == "ios" || "$PLATFORM" == "android") ]]; then
    echo "FAIL [$CELL]: APP_ID not found in Makefile and is required for platform=$PLATFORM" >&2
    exit 2
fi

# 🎯T252 Dev identity. Device and emulator installs here come from
# `make ge/android`, `ge/android-release-dev` and `ge/ios-device-release-dev`.
# Those carry the id APP_ID.dev and so sit beside a Play / App Store install
# of the same game instead of replacing it. The iOS simulator lanes (`make
# ge/ios`, `ge/ios-release`) state GE_IOS_PURPOSE=dev too, so simulator cells
# launch APP_ID.dev like every other lane: one rule, no per-platform exception.
DEV_APP_ID="${APP_ID:+$APP_ID.dev}"

# ── Artifacts dir ───────────────────────────────────────────────────

ARTIFACTS_ROOT="${TMPDIR:-/tmp}/ge-matrix-$$"
ARTIFACTS="$ARTIFACTS_ROOT/$CELL"
mkdir -p "$ARTIFACTS"
REFS_DIR="$APP_DIR/test/refs"
mkdir -p "$REFS_DIR"

# Point visual-regression helpers at the same artifact directory so screenshots
# and diff reports land alongside the rest of the cell's artifacts.
VR_ARTIFACTS_DIR="$ARTIFACTS"

echo "matrix-cell: $CELL  app=$APP_NAME  dir=$APP_DIR"
[[ -n "$PINNED_DEVICE" ]] && echo "device:      $PINNED_DEVICE"
echo "artifacts:   $ARTIFACTS"
echo

# ── Core utilities ───────────────────────────────────────────────────

SUBCHECKS_PASSED=()
SUBCHECKS_FAILED=()

pass_check() {
    local name="$1"; local notes="${2:-}"
    SUBCHECKS_PASSED+=("$name")
    printf "  ✓ %-22s PASS%s\n" "$name" "${notes:+  ($notes)}"
}

fail_check() {
    local name="$1"; local msg="${2:-}"
    SUBCHECKS_FAILED+=("$name")
    printf "  ✗ %-22s FAIL%s\n" "$name" "${msg:+  — $msg}"
}

# warn_check: passes (not counted as a failure) but prints a warning.
# Use when the check itself couldn't run due to infra issues (capture failure,
# missing tool data, etc.) — i.e. absence of evidence, not evidence of absence.
warn_check() {
    local name="$1"; local msg="${2:-}"
    SUBCHECKS_PASSED+=("$name")
    printf "  ~ %-22s WARN%s\n" "$name" "${msg:+  — $msg}"
}

# ── Post-run device power state check (🎯T33.4, 🎯T212) ─────────────
# check_device_awake <spyder-device-id>
#
# Calls `spyder device_power_state <id>` (35s timeout — spyder's recommended
# budget for the DVT-screenshot probe). Interprets the JSON {"state": "..."}.
#
#   awake       → return 0 (pass — device was on during the soak)
#   unknown     → warn and return 0 (tunneld unavailable, dev mode off, etc.;
#                 spyder answered that it cannot tell — no signal, not a failure)
#   display_off → print diagnostic and return 50 (DEVICE_ASLEEP_EXIT)
#   asleep      → print diagnostic and return 50
#
# 🎯T212: anything else means the probe did not observe the device, and that
# FAILS the cell (return 1, subcheck "device-power-probe"): spyder missing,
# `device_power_state` exiting non-zero, an unparseable reply, or a state
# string that is none of the four above. Only `unknown` — spyder's own
# statement that it has no signal — stays a non-failure.
#
# Exit 50 is outside spyder's reserved 10–42 range. It means "cell logic passed
# but the device fell asleep, so the soak result is unreliable."
#
# Call it through post_run_device_power_probe, which skips the probe when the
# cell has already failed and turns return 50 into the cell's exit 50.
DEVICE_ASLEEP_EXIT=50

check_device_awake() {
    local device_id="$1"
    local subcheck="device-power-state"
    local probe_subcheck="device-power-probe"

    if ! command -v spyder >/dev/null 2>&1; then
        fail_check "$probe_subcheck" "spyder not installed — cannot probe device power state"
        return 1
    fi

    local raw
    if ! raw=$(spyder device_power_state "$device_id" --timeout 35 2>/dev/null); then
        fail_check "$probe_subcheck" "spyder device_power_state exited non-zero"
        return 1
    fi

    local state
    if ! state=$(python3 -c "import sys,json; print(json.loads(sys.stdin.read())['state'])" \
            <<< "$raw" 2>/dev/null); then
        fail_check "$probe_subcheck" "device_power_state reply has no parseable state: ${raw:0:120}"
        return 1
    fi

    case "$state" in
        awake)
            pass_check "$subcheck" "device awake post-soak"
            return 0
            ;;
        unknown)
            warn_check "$subcheck" "state=unknown (tunneld unavailable or dev mode off) — no signal"
            return 0
            ;;
        display_off|asleep)
            printf "  ✗ %-22s FAIL  — device state=%s post-soak; soak result is unreliable\n" \
                "$subcheck" "$state"
            SUBCHECKS_FAILED+=("$subcheck")
            return "$DEVICE_ASLEEP_EXIT"
            ;;
        *)
            fail_check "$probe_subcheck" "unrecognized state='$state'"
            return 1
            ;;
    esac
}

# post_run_device_power_probe <spyder-device-id>
# The call every physical-device cell makes last. Skips when the cell already
# failed; exits the cell with 50 when the device fell asleep; any other probe
# failure is already recorded as a failed sub-check by check_device_awake.
post_run_device_power_probe() {
    [[ ${#SUBCHECKS_FAILED[@]} -eq 0 ]] || return 0
    local rc=0
    check_device_awake "$1" || rc=$?
    if [[ $rc -eq $DEVICE_ASLEEP_EXIT ]]; then
        exit "$DEVICE_ASLEEP_EXIT"
    fi
    return 0
}

# Run a command, respecting VERBOSE. Returns exit code.
run() {
    if [[ $VERBOSE -eq 1 ]]; then
        echo "+ $*" >&2
        "$@"
    else
        "$@" >/dev/null 2>&1
    fi
}

# Run and capture stdout; stderr to /dev/null unless verbose.
run_out() {
    if [[ $VERBOSE -eq 1 ]]; then
        echo "+ $*" >&2
        "$@"
    else
        "$@" 2>/dev/null
    fi
}

require_cmd() {
    local cmd="$1"; local msg="${2:-$cmd not found}"
    command -v "$cmd" >/dev/null 2>&1 || { echo "FAIL [$CELL]: $msg" >&2; exit 2; }
}

# ── stream relay lifecycle ────────────────────────────────────────────────────

# Stream relay is spyder (external). Cells never start a local broker.
ensure_stream_relay() {
    if curl -sf --max-time 2 "http://127.0.0.1:$STREAM_PORT/stream/servers" >/dev/null 2>&1; then
        return 0
    fi
    echo "spyder stream relay not reachable at :$STREAM_PORT — start with: brew services start spyder" >&2
    exit 2
}
ensure_ged() { ensure_stream_relay; }

stop_ged() { :; }  # spyder is external — do not kill

# Total player sessions across all registered stream servers (spyder JSON).
current_sessions() {
    curl -sf --max-time 1 "http://127.0.0.1:$STREAM_PORT/stream/servers" 2>/dev/null \
        | python3 -c "
import sys, json
d = json.load(sys.stdin)
print(sum(s.get('sessions', 0) for s in d.get('servers', [])))
" 2>/dev/null || echo 0
}

# Alias — same metric under spyder's /stream/servers shape.
server_attached_sessions() {
    current_sessions
}

wait_for_sessions() {
    local min="$1"
    local deadline=$(($(date +%s) + COLD_LAUNCH_TIMEOUT))
    while [[ $(date +%s) -lt $deadline ]]; do
        local sess
        sess=$(current_sessions)
        if [[ "$sess" -ge "$min" ]]; then return 0; fi
        sleep 0.5
    done
    return 1
}

# Waits until at least $1 sessions are attached to a server (bridged).
# Used for the reconnect sub-check: during a server restart the player stays
# connected to stream relay (session count doesn't change) but sessions temporarily
# lose their server assignment, so current_sessions()/wait_for_sessions()
# would never fire. This polls server_attached_sessions() instead.
wait_for_server_sessions() {
    local min="$1"
    local deadline=$(($(date +%s) + COLD_LAUNCH_TIMEOUT))
    while [[ $(date +%s) -lt $deadline ]]; do
        local sess
        sess=$(server_attached_sessions)
        if [[ "$sess" -ge "$min" ]]; then return 0; fi
        sleep 0.5
    done
    return 1
}

# 🎯T212: waits until fewer than $1 sessions are attached to a server.
wait_for_server_sessions_below() {
    local limit="$1"
    local deadline=$(($(date +%s) + COLD_LAUNCH_TIMEOUT))
    while [[ $(date +%s) -lt $deadline ]]; do
        local sess
        sess=$(server_attached_sessions)
        if [[ "$sess" -lt "$limit" ]]; then return 0; fi
        sleep 0.5
    done
    return 1
}

# ── Process helpers ──────────────────────────────────────────────────

kill_bg() {
    local pid="${1:-}"
    [[ -n "$pid" ]] || return 0
    kill "$pid" 2>/dev/null || true
    local tries=0
    while kill -0 "$pid" 2>/dev/null; do
        sleep 0.2
        tries=$((tries + 1))
        [[ $tries -gt 15 ]] && { kill -9 "$pid" 2>/dev/null || true; break; }
    done
    wait "$pid" 2>/dev/null || true
}

# Screenshot the largest on-screen window owned by $pid.
shot_window_by_pid() {
    local pid="$1"; local out="$2"
    local wid
    wid=$(python3 - "$pid" <<'PY'
import sys, Quartz
pid = int(sys.argv[1])
wins = Quartz.CGWindowListCopyWindowInfo(
    Quartz.kCGWindowListOptionOnScreenOnly, Quartz.kCGNullWindowID)
best = None; best_area = 0
for w in wins:
    if w.get(Quartz.kCGWindowOwnerPID, -1) != pid: continue
    if w.get(Quartz.kCGWindowLayer, 99) != 0: continue
    b = w.get(Quartz.kCGWindowBounds, None)
    if not b: continue
    area = b.get("Width", 0) * b.get("Height", 0)
    if area > best_area:
        best_area = area
        best = w.get(Quartz.kCGWindowNumber, None)
if best is not None:
    print(best)
PY
) 2>/dev/null || true
    if [[ -n "$wid" ]]; then
        screencapture -x -o -l "$wid" "$out" 2>/dev/null
    fi
    # Fall back to full-screen if window-specific capture failed or no window found.
    if [[ ! -s "$out" ]]; then
        screencapture -x "$out" 2>/dev/null
    fi
}

# ── Image diff ───────────────────────────────────────────────────────

imgdiff_compare() {
    local ref="$1"; local shot="$2"
    "$APP_DIR/bin/imgdiff" "$ref" "$shot" --threshold="$RMS" 2>/dev/null
}

check_or_capture_ref() {
    local subcheck="$1"; local shot="$2"; local ref_name="$3"
    local ref="$REFS_DIR/$ref_name"
    if [[ $CAPTURE_REFS -eq 1 ]]; then
        cp "$shot" "$ref"
        pass_check "$subcheck" "ref captured"
        return 0
    fi
    if [[ ! -f "$ref" ]]; then
        # 🎯T212: a missing reference means nothing was compared. That fails
        # the cell; the owner establishes the baseline on purpose with
        # --capture-refs.
        fail_check "$subcheck" "no ref $ref_name (run --capture-refs to establish baseline)"
        return 1
    fi
    local rms
    if rms=$(imgdiff_compare "$ref" "$shot"); then
        pass_check "$subcheck" "rms=$rms"
    else
        fail_check "$subcheck" "image differs from ref (rms=$rms > $RMS)"
        return 1
    fi
}

# ── iOS simulator helpers ────────────────────────────────────────────
#
# When PINNED_DEVICE is set (i.e. we're inside a spyder run wrapper), we
# ask spyder to resolve it to a UDID rather than calling xcrun simctl
# directly. This keeps device discovery going through spyder and avoids
# races with concurrent cells.

# Returns the UDID of the booted iOS sim for this cell.
# Uses PINNED_DEVICE alias via spyder resolve when available;
# falls back to xcrun simctl discovery when not.
ios_sim_get_udid() {
    local ff="${1:-}"

    # If spyder resolved a device alias for us, get the UDID from inventory.
    if [[ -n "$PINNED_DEVICE" ]]; then
        local resolved
        resolved=$(spyder resolve "$PINNED_DEVICE" --json 2>/dev/null \
            | python3 -c "import sys,json; d=json.load(sys.stdin); print(d.get('ios_uuid',''))" \
            2>/dev/null || true)
        if [[ -n "$resolved" ]]; then
            echo "$resolved"
            return 0
        fi
        # Alias doesn't have ios_uuid — treat PINNED_DEVICE as a raw UDID.
        echo "$PINNED_DEVICE"
        return 0
    fi

    local filter=""
    case "$ff" in
        phone)  filter='test("iPhone"; "i")' ;;
        tablet) filter='test("iPad"; "i")' ;;
        *)      filter='true' ;;
    esac

    # Try booted first.
    local udid
    udid=$(xcrun simctl list devices booted -j 2>/dev/null \
        | python3 -c "
import sys, json, re
d = json.load(sys.stdin)
devs = []
for runtime, sims in d.get('devices', {}).items():
    for s in sims:
        if s.get('state','') == 'Booted':
            devs.append(s)
ff_filter = '$ff'
if ff_filter in ('phone', 'tablet'):
    pat = 'iPhone' if ff_filter == 'phone' else 'iPad'
    devs = [s for s in devs if pat in s.get('name','')]
if devs:
    print(devs[0]['udid'])
" 2>/dev/null || true)

    if [[ -n "$udid" ]]; then
        echo "$udid"
        return 0
    fi

    # None booted — boot a canonical sim.
    local canonical
    case "$ff" in
        phone)  canonical="iPhone 16" ;;
        tablet) canonical="iPad Air 11-inch (M4)" ;;
        *)      canonical="iPad Air 11-inch (M4)" ;;
    esac

    local target_udid
    target_udid=$(xcrun simctl list devices available -j 2>/dev/null \
        | python3 -c "
import sys, json
d = json.load(sys.stdin)
name = '$canonical'
for runtime, sims in d.get('devices', {}).items():
    for s in sims:
        if s.get('name','') == name and s.get('isAvailable', False):
            print(s['udid'])
            sys.exit(0)
" 2>/dev/null || true)

    if [[ -z "$target_udid" ]]; then
        echo "No '$canonical' simulator available; install via Xcode → Platforms." >&2
        return 1
    fi

    # Lease it from spyder rather than booting it: spyder shuts down what it
    # booted when the lease is released (cleanup below) or, if this script
    # dies first, when the lease lapses. A simulator booted with simctl has
    # no owner and stays up until someone notices.
    echo "Leasing simulator from spyder: $canonical ($target_udid)" >&2
    local leased
    leased=$(spyder sim acquire "$canonical" --name "$canonical" --ttl "$SIM_LEASE_TTL_S" \
                 --as "$SIM_LEASE_OWNER" --json | jq -r '.udid // empty') || leased=""
    if [[ -z "$leased" ]]; then
        echo "spyder sim acquire '$canonical' failed" >&2
        return 1
    fi
    open -a Simulator >/dev/null 2>&1 || true
    echo "$leased"
}

# ios_sim_app_running with retries, for liveness. iOS briefly drops the app
# from launchctl during orientation-transition suspension windows and
# occasionally during other transitions: 5 looks over ~2s tolerate these gaps.
# Fails when the app was never seen, whether absent or unreadable.
ios_sim_is_running() {
    local udid="$1"; local bundle_id="$2"
    local attempt state
    for attempt in 1 2 3 4 5; do
        state=$(ios_sim_app_running "$udid" "$bundle_id") || state=""
        [[ "$state" == "yes" ]] && return 0
        sleep 0.5
    done
    return 1
}

# The ONE reader of "is <bundle_id> running in this simulator?". One look:
# prints "yes" or "no". Returns 1 when that cannot be established (launchctl
# cannot be asked, or lists nothing at all), which says neither. An
# observation that could not be made is never a result. The id is matched as a
# whole token (dots escaped): a plain substring match reads the id's `.dev`
# sibling as the app itself (🎯T252). The listing is fed to grep without a
# pipe: under pipefail, `grep -q` leaving early can fail the writer and turn a
# match into "no".
ios_sim_app_running() {
    local udid="$1"; local bundle_id="$2"
    local listing re="${bundle_id//./\\.}" rc=0
    listing=$(xcrun simctl spawn "$udid" launchctl list 2>/dev/null) || return 1
    [[ -n "$listing" ]] || return 1
    grep -qE "(^|[^[:alnum:]_.-])${re}([^[:alnum:]_.-]|$)" <<<"$listing" || rc=$?
    case $rc in
        0) echo "yes" ;;
        1) echo "no" ;;
        *) return 1 ;;
    esac
}

# Stop <bundle_id> in a simulator and see it gone, before a launch that must
# start a new process. simctl's status is ignored (it fails when the app is not
# running): the process list is the observation. Returns 1 with the reason in
# APP_STOP_WHAT.
ios_sim_stop_app() {
    local udid="$1"; local bundle_id="$2"
    local attempt state
    xcrun simctl terminate "$udid" "$bundle_id" >/dev/null 2>&1 || true
    for attempt in 1 2 3 4 5; do
        if ! state=$(ios_sim_app_running "$udid" "$bundle_id"); then
            APP_STOP_WHAT="the simulator's process list is unreadable: cannot tell whether an earlier copy of $bundle_id is running"
            return 1
        fi
        [[ "$state" == "no" ]] && return 0
        sleep 0.5
    done
    APP_STOP_WHAT="an earlier copy of $bundle_id is still running after simctl terminate"
    return 1
}

# Crash reports of <bundle_id> in this Mac's folder, where a simulator app's
# land. A report's file name is the process name, so it is matched on the
# bundle id in its first line (JSON metadata), exactly: not its `.dev` sibling
# (🎯T252). Returns 1 when the folder exists and cannot be read.
ios_sim_crash_count() {
    local bundle_id="$1"
    local dir="$HOME/Library/Logs/DiagnosticReports" report line count=0
    if [[ -e "$dir" ]]; then
        ls "$dir" >/dev/null 2>&1 || return 1
        for report in "$dir"/*.ips; do
            [[ -f "$report" ]] || continue
            line=""
            IFS= read -r line 2>/dev/null < "$report" || true
            [[ "$line" == *"\"bundleID\":\"$bundle_id\""* ]] && count=$((count + 1))
        done
    fi
    echo "$count"
}

# ── iOS physical device helpers ──────────────────────────────────────

# Returns the UDID of a connected iOS physical device for this cell.
# Uses PINNED_DEVICE alias via spyder resolve when available.
IOS_DEVICE_UDID=""
ios_device_get_udid() {
    local ff="${1:-}"

    if [[ -n "$PINNED_DEVICE" ]]; then
        local resolved
        resolved=$(spyder resolve "$PINNED_DEVICE" --json 2>/dev/null \
            | python3 -c "import sys,json; d=json.load(sys.stdin); print(d.get('ios_coredevice','') or d.get('ios_uuid',''))" \
            2>/dev/null || true)
        if [[ -n "$resolved" ]]; then
            IOS_DEVICE_UDID="$resolved"
            echo "$resolved"
            return 0
        fi
        IOS_DEVICE_UDID="$PINNED_DEVICE"
        echo "$PINNED_DEVICE"
        return 0
    fi

    # Fallback: discover via devicectl (no spyder pin).
    local pref_device=""
    case "$ff" in
        tablet) pref_device="${GE_IOS_TABLET_DEVICE:-}" ;;
        phone)  pref_device="${GE_IOS_PHONE_DEVICE:-}" ;;
    esac

    local tmpfile
    tmpfile=$(mktemp)
    if ! xcrun devicectl list devices -j "$tmpfile" >/dev/null 2>&1; then
        rm -f "$tmpfile"
        echo "devicectl unavailable — is Xcode installed?" >&2
        return 1
    fi

    local udid
    udid=$(python3 - "$tmpfile" "$ff" "$pref_device" <<'PY'
import sys, json
datafile = sys.argv[1]
ff = sys.argv[2] if len(sys.argv) > 2 else ""
pref = sys.argv[3] if len(sys.argv) > 3 else ""
with open(datafile) as f:
    data = json.load(f)
devices = data.get("result", {}).get("devices", [])
connected = [d for d in devices if d.get("connectionProperties", {}).get("transportType") == "localNetwork"
             or d.get("connectionProperties", {}).get("tunnelState") == "connected"
             or "connected" in str(d.get("connectionProperties", {}))]
if not connected:
    connected = [d for d in devices if d.get("deviceProperties", {}).get("developerModeStatus") == "enabled"
                 or "connected" in str(d.get("connectionProperties", {}).get("pairingState", ""))]
if not ff:
    if connected:
        print(connected[0]["identifier"])
    sys.exit(0)
form_matches = []
for d in connected:
    model = d.get("hardwareProperties", {}).get("deviceType", "")
    if ff == "tablet" and "iPad" in model:
        form_matches.append(d)
    elif ff == "phone" and "iPhone" in model:
        form_matches.append(d)
if not form_matches:
    sys.exit(1)
if pref:
    for d in form_matches:
        name = d.get("deviceProperties", {}).get("name", "")
        udid_val = d.get("identifier", "")
        hw_udid = d.get("hardwareProperties", {}).get("udid", "")
        if pref.lower() in name.lower() or pref.lower() in udid_val.lower() or pref.lower() in hw_udid.lower():
            print(udid_val); sys.exit(0)
print(form_matches[0]["identifier"]); sys.exit(0)
PY
2>/dev/null || true)
    rm -f "$tmpfile"

    if [[ -n "$udid" ]]; then
        IOS_DEVICE_UDID="$udid"
        echo "$udid"
        return 0
    fi

    echo "No connected iOS physical device for form-factor '$ff'." >&2
    return 1
}

# 🎯T252 The ONE place that names a running process on a physical iOS device.
# Print the pids of the processes of the installed app <bundle_id>, one per
# line: nothing when it is not running. Returns 1 when that cannot be
# established: devicectl failed, or its answer is not the JSON this reads (not
# JSON, no result.apps or result.runningProcesses list, a process of the app
# with no pid). The reason goes to stderr. "Unreadable" is not "not running":
# a check whose source is unavailable observed nothing.
#
# The process is found by the installed app's own bundle path (`devicectl
# device info apps --bundle-id`), never by a name guessed from the id. A guess
# from the id's last label is wrong for `.dev` ids ("dev"), and a guess from
# the executable name cannot tell a dev build from the store app of the same
# game, which share the executable name: the store app running would read as
# the dev build running. The two ids have different bundle paths.
ios_device_app_pids() {
    local udid="$1"; local bundle_id="$2"
    local apps_json procs_json rc=0
    apps_json=$(mktemp); procs_json=$(mktemp)
    if ! xcrun devicectl device info apps -d "$udid" --bundle-id "$bundle_id" \
            -j "$apps_json" --quiet >/dev/null 2>&1; then
        echo "devicectl could not list the apps on $udid" >&2
        rc=1
    elif ! xcrun devicectl device info processes -d "$udid" \
            -j "$procs_json" --quiet >/dev/null 2>&1; then
        echo "devicectl could not list the processes on $udid" >&2
        rc=1
    else
        python3 -c '
import json, sys

apps_file, procs_file, bundle_id = sys.argv[1:4]


def listing(path, key):
    with open(path) as f:
        items = json.load(f)["result"][key]
    if not isinstance(items, list):
        raise TypeError(f"result.{key} is not a list")
    return items


try:
    apps = listing(apps_file, "apps")
    procs = listing(procs_file, "runningProcesses")
    roots = [a["url"] for a in apps if a.get("bundleIdentifier") == bundle_id]
    if not all(isinstance(root, str) and root for root in roots):
        raise TypeError("an installed app has no bundle url")
    pids = []
    for p in procs:
        exe = p.get("executable")
        if isinstance(exe, str) and any(exe.startswith(root) for root in roots):
            pid = p["processIdentifier"]
            if isinstance(pid, bool) or not isinstance(pid, int):
                raise TypeError(f"processIdentifier is {pid!r}")
            pids.append(pid)
except (OSError, ValueError, KeyError, TypeError, AttributeError) as e:
    sys.exit(f"the device process list is unreadable: {e!r}")
for pid in pids:
    print(pid)
' "$apps_json" "$procs_json" "$bundle_id" || rc=1
    fi
    rm -f "$apps_json" "$procs_json"
    return "$rc"
}

# The pid of <bundle_id>'s process (the first, if it has several), or nothing.
# Returns as ios_device_app_pids does.
ios_device_app_pid() {
    local pids p
    pids=$(ios_device_app_pids "$1" "$2") || return 1
    for p in $pids; do
        echo "$p"
        return 0
    done
}

# What became of process <pid> of <bundle_id>. Prints "alive", "gone", or
# "replaced:<pid>": the process is gone and the app is running again as
# another process, one this run did not start and must not signal. Returns 1
# when the process list is unreadable.
ios_device_pid_state() {
    local udid="$1"; local bundle_id="$2"; local pid="$3"
    local pids p other=""
    pids=$(ios_device_app_pids "$udid" "$bundle_id") || return 1
    for p in $pids; do
        if [[ "$p" == "$pid" ]]; then
            echo "alive"
            return 0
        fi
        other="${other:-$p}"
    done
    if [[ -n "$other" ]]; then
        echo "replaced:$other"
    else
        echo "gone"
    fi
}

# Check if a bundle is running on a physical iOS device via devicectl.
ios_device_is_running() {
    local udid="$1"; local bundle_id="$2"
    local pid
    pid=$(ios_device_app_pid "$udid" "$bundle_id") || return 1
    [[ -n "$pid" ]]
}

# 🎯T212: crash reports for a PHYSICAL device live on the device, not in this
# Mac's ~/Library/Logs/DiagnosticReports (which only ever sees the simulator's
# and the Mac's own processes). Ask spyder — `spyder crashes` reads them from
# the device — and print the count of reports in the last 24 h. Returns
# non-zero with no output when spyder is missing, the call fails, or the reply
# is not a JSON list: a crash check whose source is unavailable observed
# nothing, so callers fail the sub-check.
ios_device_crash_count() {
    local udid="$1"; local bundle_id="$2"
    command -v spyder >/dev/null 2>&1 || return 1
    local raw
    raw=$(spyder crashes "$udid" --since -24h --bundle-id "$bundle_id" --json 2>/dev/null) || return 1
    python3 -c "
import json, sys
d = json.loads(sys.stdin.read())
if not isinstance(d, list):
    sys.exit(1)
print(len(d))
" <<< "$raw" 2>/dev/null
}

# Resolve the macOS host LAN IP for passing to physical devices.
host_lan_ip() {
    ipconfig getifaddr en0 2>/dev/null \
        || ipconfig getifaddr en1 2>/dev/null \
        || route -n get default 2>/dev/null | awk '/interface:/{print $2}' | xargs ipconfig getifaddr 2>/dev/null \
        || true
}

# ── Android helpers ──────────────────────────────────────────────────

android_get_serial() {
    local ff="${1:-}"

    # If spyder resolved a device alias, use it directly as the adb serial.
    if [[ -n "$PINNED_DEVICE" ]]; then
        local resolved
        resolved=$(spyder resolve "$PINNED_DEVICE" --json 2>/dev/null \
            | python3 -c "import sys,json; d=json.load(sys.stdin); print(d.get('android_serial',''))" \
            2>/dev/null || true)
        if [[ -n "$resolved" ]]; then
            echo "$resolved"
            return 0
        fi
        # No android_serial in inventory — treat PINNED_DEVICE as raw serial.
        echo "$PINNED_DEVICE"
        return 0
    fi

    local serials
    serials=$(adb devices 2>/dev/null \
        | awk 'NR>1 && /emulator-[0-9]+[[:space:]]+device$/ {print $1}')

    if [[ -z "$serials" ]]; then
        echo "No running Android emulator found." >&2
        return 1
    fi

    if [[ -z "$ff" ]]; then
        echo "$serials" | head -1
        return 0
    fi

    if [[ "$ff" == "tablet" && -n "${GE_ANDROID_TABLET_AVD:-}" ]]; then
        while IFS= read -r serial; do
            local avd_name
            avd_name=$(adb -s "$serial" emu avd name 2>/dev/null | head -1 | tr -d '\r' || true)
            if [[ "$avd_name" == "$GE_ANDROID_TABLET_AVD" ]]; then
                echo "$serial"; return 0
            fi
        done <<< "$serials"
    fi

    while IFS= read -r serial; do
        local avd_name
        avd_name=$(adb -s "$serial" emu avd name 2>/dev/null | head -1 | tr -d '\r' || true)
        case "$ff" in
            phone)
                if ! echo "$avd_name" | grep -qi "tablet"; then
                    echo "$serial"; return 0
                fi
                ;;
            tablet)
                if echo "$avd_name" | grep -qi "tablet"; then
                    echo "$serial"; return 0
                fi
                ;;
        esac
    done <<< "$serials"

    echo "No running Android emulator matching form-factor '$ff'." >&2
    echo "Available emulators:" >&2
    while IFS= read -r serial; do
        local avd_name
        avd_name=$(adb -s "$serial" emu avd name 2>/dev/null | head -1 | tr -d '\r' || true)
        echo "  $serial ($avd_name)" >&2
    done <<< "$serials"
    return 1
}

android_device_get_serial() {
    local ff="${1:-}"

    if [[ -n "$PINNED_DEVICE" ]]; then
        local resolved
        resolved=$(spyder resolve "$PINNED_DEVICE" --json 2>/dev/null \
            | python3 -c "import sys,json; d=json.load(sys.stdin); print(d.get('android_serial',''))" \
            2>/dev/null || true)
        if [[ -n "$resolved" ]]; then
            echo "$resolved"
            return 0
        fi
        echo "$PINNED_DEVICE"
        return 0
    fi

    local serials
    serials=$(adb devices 2>/dev/null \
        | awk 'NR>1 && !/emulator-/ && /[[:space:]]+device$/ {print $1}')

    if [[ -z "$serials" ]]; then
        echo "No USB-connected Android device found." >&2
        return 1
    fi

    if [[ -z "$ff" ]]; then
        echo "$serials" | head -1
        return 0
    fi

    while IFS= read -r serial; do
        local size
        size=$(adb -s "$serial" shell wm size 2>/dev/null | grep -oE '[0-9]+x[0-9]+' | head -1 || true)
        local w h
        w=$(echo "$size" | cut -dx -f1)
        h=$(echo "$size" | cut -dx -f2)
        if [[ -n "$w" && -n "$h" && "$w" -gt 0 ]]; then
            local ratio
            ratio=$(python3 -c "print('phone' if max($h,$w)/min($h,$w) > 1.4 else 'tablet')" 2>/dev/null || echo unknown)
            if [[ "$ratio" == "$ff" ]]; then
                echo "$serial"; return 0
            fi
        fi
    done <<< "$serials"

    echo "No USB-connected Android device matching form-factor '$ff'." >&2
    return 1
}

android_get_activity() {
    local pkg="$1"
    local manifest="$APP_DIR/android/app/src/main/AndroidManifest.xml"
    local activity_raw=""
    if [[ -f "$manifest" ]]; then
        activity_raw=$(grep -oE 'android:name="[A-Za-z0-9_.]+Activity"' "$manifest" \
            | head -1 | sed -E 's/.*"([^"]+)".*/\1/' || true)
    fi
    [[ -z "$activity_raw" ]] && activity_raw=".${APP_DISPLAY_NAME}Activity"
    # A relative class name (".Foo") resolves against the manifest namespace,
    # which is the store id. `am start -n pkg/.Foo` would resolve it against
    # the installed package instead, and APP_ID.dev has no such class.
    [[ "$activity_raw" == .* ]] && activity_raw="${APP_ID}${activity_raw}"
    echo "${pkg}/${activity_raw}"
}

android_crash_count() {
    local serial="$1"; local since_epoch="$2"; local pkg="$3"
    local log
    log=$(adb -s "$serial" logcat -b crash -d 2>/dev/null) || return 1
    # "Process: <pkg>, PID: n": the whole id, so `<pkg>.dev` does not count (🎯T252).
    printf '%s\n' "$log" | grep -cE "Process: ${pkg//./\\.}(,|\$)" || true
}

# The ONE reader of "is <pkg> running on this Android device?". One look:
# prints "yes" or "no". Returns 1 when adb cannot say. pidof's own status is
# echoed back as the last line of the output, because "no such process" and
# "adb could not reach the device" both come back as a failed adb with nothing
# printed. Only 0 and 1 are answers: 126, 127 or a signal's status mean pidof
# did not run to a result.
android_app_running() {
    local serial="$1"; local pkg="$2"
    local out
    out=$(adb -s "$serial" shell "pidof $pkg; echo pidof-status=\$?" 2>/dev/null) || return 1
    out="${out//$'\r'/}"
    case "${out##*$'\n'}" in
        pidof-status=0) echo "yes" ;;
        pidof-status=1) echo "no" ;;
        *) return 1 ;;
    esac
}

# android_app_running with retries, for liveness. Fails when the app was never
# seen, whether absent or unreadable.
android_is_running() {
    local serial="$1"; local pkg="$2"
    local attempt state
    for attempt in 1 2 3 4 5; do
        state=$(android_app_running "$serial" "$pkg") || state=""
        [[ "$state" == "yes" ]] && return 0
        sleep 0.5
    done
    return 1
}

# Force-stop <pkg> and see it gone, before a launch that must start a new
# process. Returns 1 with the reason in APP_STOP_WHAT.
android_stop_app() {
    local serial="$1"; local pkg="$2"
    local attempt state
    if ! adb -s "$serial" shell am force-stop "$pkg" >/dev/null 2>&1; then
        APP_STOP_WHAT="am force-stop failed for $pkg"
        return 1
    fi
    for attempt in 1 2 3 4 5; do
        if ! state=$(android_app_running "$serial" "$pkg"); then
            APP_STOP_WHAT="adb cannot say whether an earlier copy of $pkg is running"
            return 1
        fi
        [[ "$state" == "no" ]] && return 0
        sleep 0.5
    done
    APP_STOP_WHAT="an earlier copy of $pkg is still running after am force-stop"
    return 1
}

# Signal process <pid> of <bundle_id> on a physical device and watch what
# becomes of it. $4 is "term" (SIGTERM, a request to quit) or "kill" (SIGKILL,
# how iOS ends an app the user swipes away). The pid is the caller's: it is
# never looked up again here, so a copy of the app that something else starts
# in the meantime is not signalled in its place.
#
# Sending and waiting are separate, so the two failures cannot be confused:
# devicectl's status says only whether the signal was delivered, and the
# process list says whether the process went. Sets
#   IOS_DEVICE_SIGNAL_ERROR  devicectl's own words when delivery failed, else ""
#   IOS_DEVICE_SIGNAL_STATE  alive | gone | replaced:<pid> | unreadable
#   IOS_DEVICE_SIGNAL_WHAT   a sentence for a failure message
# and returns 0 only when the signal was delivered and the process then seen
# gone, with no other copy of the app in its place.
ios_device_signal_pid() {
    local udid="$1"; local bundle_id="$2"; local pid="$3"; local signal="$4"
    local exit_wait_s=5
    local name="SIGTERM" kill_flag=""
    if [[ "$signal" == "kill" ]]; then
        name="SIGKILL"; kill_flag="--kill"
    fi
    IOS_DEVICE_SIGNAL_ERROR=""
    local out
    if ! out=$(xcrun devicectl device process terminate -d "$udid" --pid "$pid" \
            ${kill_flag:+"$kill_flag"} 2>&1); then
        IOS_DEVICE_SIGNAL_ERROR=$(printf '%s' "$out" | tr -s '[:space:]' ' ')
        IOS_DEVICE_SIGNAL_ERROR="${IOS_DEVICE_SIGNAL_ERROR:-devicectl failed and said nothing}"
    fi
    # A delivered signal gets the full wait; an undelivered one is looked at once.
    local waited=0
    while :; do
        IOS_DEVICE_SIGNAL_STATE=$(ios_device_pid_state "$udid" "$bundle_id" "$pid") \
            || IOS_DEVICE_SIGNAL_STATE="unreadable"
        [[ "$IOS_DEVICE_SIGNAL_STATE" == "alive" && -z "$IOS_DEVICE_SIGNAL_ERROR" \
            && "$waited" -lt "$exit_wait_s" ]] || break
        sleep 1
        waited=$((waited + 1))
    done
    local devicectl_said="${IOS_DEVICE_SIGNAL_ERROR:+ (devicectl: $IOS_DEVICE_SIGNAL_ERROR)}"
    case "$IOS_DEVICE_SIGNAL_STATE" in
        gone)
            if [[ -z "$IOS_DEVICE_SIGNAL_ERROR" ]]; then
                IOS_DEVICE_SIGNAL_WHAT="pid $pid exited on $name"
                return 0
            fi
            IOS_DEVICE_SIGNAL_WHAT="$name was not delivered to pid $pid, which is gone: it did not exit on the signal$devicectl_said" ;;
        alive)
            if [[ -z "$IOS_DEVICE_SIGNAL_ERROR" ]]; then
                IOS_DEVICE_SIGNAL_WHAT="pid $pid survived $name for more than ${exit_wait_s}s"
            else
                IOS_DEVICE_SIGNAL_WHAT="$name could not be delivered to pid $pid, which is still running$devicectl_said"
            fi ;;
        replaced:*)
            IOS_DEVICE_SIGNAL_WHAT="pid $pid is gone, but the app is running again as pid ${IOS_DEVICE_SIGNAL_STATE#replaced:}, which this run did not start and has not signalled$devicectl_said" ;;
        *)
            IOS_DEVICE_SIGNAL_STATE="unreadable"
            IOS_DEVICE_SIGNAL_WHAT="the process list is unreadable after $name to pid $pid$devicectl_said" ;;
    esac
    return 1
}

# End process <pid> of <bundle_id>: SIGTERM, then SIGKILL for the same pid if
# it is still running. Returns and reports as ios_device_signal_pid does, for
# whichever signal was sent last.
ios_device_end_pid() {
    local udid="$1"; local bundle_id="$2"; local pid="$3"
    ios_device_signal_pid "$udid" "$bundle_id" "$pid" term && return 0
    [[ "$IOS_DEVICE_SIGNAL_STATE" == "alive" ]] || return 1
    ios_device_signal_pid "$udid" "$bundle_id" "$pid" kill
}

# 🎯T212: terminate <bundle_id> on a physical device and OBSERVE it gone.
# Returns non-zero, with the reason in IOS_DEVICE_SIGNAL_WHAT, when the process
# list is unreadable, there is no process for the bundle (nothing to
# terminate), a signal could not be delivered, or the process is still there
# afterwards. Callers fail the sub-check: a terminate that did not happen must
# not read as a clean exit. SIGTERM first; a process that outlives it is
# SIGKILLed. check_clean_exit_ios_device does not use this: there, outliving
# SIGTERM is the failure.
ios_device_terminate_app() {
    local udid="$1"; local bundle_id="$2"
    local pid
    if ! pid=$(ios_device_app_pid "$udid" "$bundle_id"); then
        IOS_DEVICE_SIGNAL_WHAT="the process list is unreadable"
        return 1
    fi
    if [[ -z "$pid" ]]; then
        IOS_DEVICE_SIGNAL_WHAT="the app is not running: no process to signal"
        return 1
    fi
    ios_device_end_pid "$udid" "$bundle_id" "$pid"
}

# 🎯T212: screen orientation of a booted simulator, read back from its own
# framebuffer: "landscape" when the screenshot is wider than tall, else
# "portrait". Non-zero when the screenshot cannot be taken or measured.
ios_sim_orientation() {
    local udid="$1"
    local shot w h
    shot="$(mktemp "${TMPDIR:-/tmp}/ge-orient.XXXXXX").png"
    xcrun simctl io "$udid" screenshot "$shot" >/dev/null 2>&1 || { rm -f "$shot"; return 1; }
    w=$(sips -g pixelWidth "$shot" 2>/dev/null | awk '/pixelWidth/{print $2}')
    h=$(sips -g pixelHeight "$shot" 2>/dev/null | awk '/pixelHeight/{print $2}')
    rm -f "$shot"
    [[ -n "$w" && -n "$h" ]] || return 1
    if [[ "$w" -gt "$h" ]]; then echo landscape; else echo portrait; fi
}

# 🎯T212: the display rotation (0-3) an Android device reports, from
# `dumpsys input`'s SurfaceOrientation. Non-zero when it cannot be read.
android_display_rotation() {
    local serial="$1" out rot
    out=$(adb -s "$serial" shell dumpsys input 2>/dev/null) || return 1
    rot=$(printf '%s\n' "$out" | sed -n 's/.*SurfaceOrientation: *\([0-3]\).*/\1/p' | head -n 1)
    [[ -n "$rot" ]] || return 1
    echo "$rot"
}

# android_set_rotation <serial> <0-3>: set user_rotation and wait (up to 5 s)
# until the display reports it. Non-zero when the set command fails or the
# read-back never matches.
android_set_rotation() {
    local serial="$1" want="$2" tries=0 got
    adb -s "$serial" shell settings put system user_rotation "$want" >/dev/null 2>&1 || return 1
    while [[ $tries -lt 10 ]]; do
        got=$(android_display_rotation "$serial") || got=""
        [[ "$got" == "$want" ]] && return 0
        sleep 0.5
        tries=$((tries + 1))
    done
    return 1
}

# ── Startup-flash check (mobile only) ────────────────────────────────

# 🎯T212: the magenta sampler. Prints the percentage (one decimal) of a frame's
# pixels that are magenta, or exits non-zero with no output when it could not
# measure (convert failed, printed nothing, or printed a non-number). The old
# inline sampler caught every exception and printed 0.0, so a broken sampler
# looked like a clean frame and the sub-check passed having looked at nothing.
magenta_percent() {
    python3 - "$1" <<'PY'
import subprocess, sys
try:
    r = subprocess.run(
        ['convert', sys.argv[1],
         '-fx', 'r>0.78 && g<0.31 && b>0.78 ? 1 : 0',
         '-format', '%[fx:mean]', 'info:'],
        capture_output=True, text=True, timeout=10)
    if r.returncode != 0 or not r.stdout.strip():
        sys.exit(1)
    print(f'{float(r.stdout.strip())*100:.1f}')
except Exception:
    sys.exit(1)
PY
}

# scan_magenta_frames <dir>: scan <dir>/frame_*.png.
#   0  every frame measured, none magenta
#   1  a magenta flash was seen (prints "<frame> (<pct>%)")
#   2  the sampler failed on a frame (prints which) — nothing was observed
scan_magenta_frames() {
    local dir="$1" f pct
    for f in "$dir"/frame_*.png; do
        if ! pct=$(magenta_percent "$f"); then
            echo "magenta sampler failed on $(basename "$f")"
            return 2
        fi
        if [[ "${pct%.*}" -gt 5 ]]; then
            echo "$(basename "$f") ($pct%)"
            return 1
        fi
    done
    return 0
}

check_startup_flash_ios() {
    local subcheck="startup-flash"
    local udid="$1"; local bundle_id="$2"
    local out_dir="$ARTIFACTS/startup-flash"
    mkdir -p "$out_dir"

    if ! command -v ffmpeg >/dev/null 2>&1; then
        fail_check "$subcheck" "ffmpeg not found; cannot scan for magenta frames"
        return 1
    fi
    if ! command -v convert >/dev/null 2>&1; then
        fail_check "$subcheck" "ImageMagick convert not found; cannot scan frames"
        return 1
    fi

    local video="$out_dir/launch.mov"
    ios_sim_stop_app "$udid" "$bundle_id" \
        || { fail_check "$subcheck" "$APP_STOP_WHAT"; return 1; }
    sleep 0.5

    xcrun simctl io "$udid" recordVideo --codec=h264 --force "$video" &
    local rec_pid=$!
    sleep 0.5
    # 🎯T212: a failed launch records the previous screen, not the app's
    # startup. That is not an observation of the launch.
    local launch_rc=0
    xcrun simctl launch "$udid" "$bundle_id" >/dev/null 2>&1 || launch_rc=$?
    sleep 3
    kill -INT "$rec_pid" 2>/dev/null || true
    wait "$rec_pid" 2>/dev/null || true

    if [[ $launch_rc -ne 0 ]]; then
        fail_check "$subcheck" "simctl launch failed (exit $launch_rc); recording is not of the app's startup"
        return 1
    fi

    if [[ ! -s "$video" ]]; then
        fail_check "$subcheck" "video capture empty"
        return 1
    fi

    local ffmpeg_rc=0
    ffmpeg -y -i "$video" -vf fps=10 "$out_dir/frame_%04d.png" \
        >/dev/null 2>&1 || ffmpeg_rc=$?

    local frame_count
    frame_count=$(ls "$out_dir"/frame_*.png 2>/dev/null | wc -l | tr -d ' ')
    if [[ "$frame_count" -eq 0 ]]; then
        fail_check "$subcheck" "no frames extracted from video (ffmpeg exit $ffmpeg_rc)"
        return 1
    fi

    local scan scan_rc=0
    scan=$(scan_magenta_frames "$out_dir") || scan_rc=$?
    case $scan_rc in
        0) ;;
        1) fail_check "$subcheck" "magenta flash detected in $scan"; return 1 ;;
        *) fail_check "$subcheck" "$scan"; return 1 ;;
    esac
    pass_check "$subcheck" "no magenta flash in $frame_count frames"
}

check_startup_flash_android() {
    local subcheck="startup-flash"
    local serial="$1"
    local pkg="$2"
    local activity="$3"
    local extra_am_args="${4:-}"
    local out_dir="$ARTIFACTS/startup-flash"
    mkdir -p "$out_dir"

    if ! command -v ffmpeg >/dev/null 2>&1; then
        fail_check "$subcheck" "ffmpeg not found; cannot scan for magenta frames"
        return 1
    fi
    if ! command -v convert >/dev/null 2>&1; then
        fail_check "$subcheck" "ImageMagick convert not found; cannot scan frames"
        return 1
    fi

    local video_device="/sdcard/matrix-launch.mp4"
    local video_local="$out_dir/launch.mp4"

    android_stop_app "$serial" "$pkg" \
        || { fail_check "$subcheck" "$APP_STOP_WHAT"; return 1; }
    sleep 0.5

    adb -s "$serial" shell screenrecord --time-limit 3 --bit-rate 2000000 "$video_device" &
    local rec_pid=$!
    sleep 0.5
    # 🎯T212: a failed `am start` leaves the previous screen on the recording.
    local start_rc=0
    # shellcheck disable=SC2086
    adb -s "$serial" shell am start -n "$activity" $extra_am_args >/dev/null 2>&1 || start_rc=$?

    local waited=0
    while kill -0 "$rec_pid" 2>/dev/null && [[ $waited -lt 8 ]]; do
        sleep 1
        (( waited++ )) || true
    done
    kill "$rec_pid" 2>/dev/null || true
    wait "$rec_pid" 2>/dev/null || true
    local pull_rc=0
    adb -s "$serial" pull "$video_device" "$video_local" >/dev/null 2>&1 || pull_rc=$?
    adb -s "$serial" shell rm -f "$video_device" >/dev/null 2>&1 || true

    if [[ $start_rc -ne 0 ]]; then
        fail_check "$subcheck" "am start failed (exit $start_rc); recording is not of the app's startup"
        return 1
    fi

    # 🎯T212: an empty recording, or one with no frames, observed nothing.
    if [[ ! -s "$video_local" ]]; then
        fail_check "$subcheck" "video capture empty (adb pull exit $pull_rc) — screenrecord may have failed"
        return 1
    fi

    local ffmpeg_rc=0
    ffmpeg -y -i "$video_local" -vf fps=10 "$out_dir/frame_%04d.png" \
        >/dev/null 2>&1 || ffmpeg_rc=$?

    local frame_count
    frame_count=$(ls "$out_dir"/frame_*.png 2>/dev/null | wc -l | tr -d ' ')
    if [[ "$frame_count" -eq 0 ]]; then
        fail_check "$subcheck" "no frames extracted from video (ffmpeg exit $ffmpeg_rc)"
        return 1
    fi

    local scan scan_rc=0
    scan=$(scan_magenta_frames "$out_dir") || scan_rc=$?
    case $scan_rc in
        0) ;;
        1) fail_check "$subcheck" "magenta flash detected in $scan"; return 1 ;;
        *) fail_check "$subcheck" "$scan"; return 1 ;;
    esac
    pass_check "$subcheck" "no magenta flash in $frame_count frames"
}

# ── Sub-check: cold-launch ───────────────────────────────────────────

LAUNCH_PID=""    # desktop only; sim/emu/device don't give us a local PID
SIM_UDID=""      # set by ios launch helpers
SIM_LEASE_OWNER="ge-matrix-cell"
# A lease lapses this long after its last use; it bounds how long a
# simulator stays up after this script dies.
SIM_LEASE_TTL_S=3600
ANDROID_SERIAL=""  # set by android launch helpers
DESKTOP_BIN=""   # overridden by debug cells to point at bin/$APP_NAME-debug
SERVER_ARGS=""   # extra args passed to the desktop server; player cells set --brokered

cold_launch_desktop() {
    local subcheck="cold-launch"
    local bin="${DESKTOP_BIN:-$APP_DIR/bin/$APP_NAME}"
    [[ -x "$bin" ]] || { fail_check "$subcheck" "binary not found: $bin"; return 1; }

    "$bin" > "$ARTIFACTS/app.log" 2>&1 &
    LAUNCH_PID=$!

    local deadline=$(($(date +%s) + COLD_LAUNCH_TIMEOUT))
    while [[ $(date +%s) -lt $deadline ]]; do
        if ! kill -0 "$LAUNCH_PID" 2>/dev/null; then
            fail_check "$subcheck" "app exited immediately (log: $ARTIFACTS/app.log)"
            return 1
        fi
        sleep 0.5
    done
    if ! kill -0 "$LAUNCH_PID" 2>/dev/null; then
        fail_check "$subcheck" "app crashed (log: $ARTIFACTS/app.log)"
        return 1
    fi

    local shot="$ARTIFACTS/cold-launch.png"
    shot_window_by_pid "$LAUNCH_PID" "$shot"
    if [[ ! -s "$shot" ]]; then
        fail_check "$subcheck" "screenshot empty"
        return 1
    fi

    check_or_capture_ref "$subcheck" "$shot" "$CELL-cold-launch.png" || return 1
}

cold_launch_player_desktop() {
    local subcheck="cold-launch"
    local player_bin="$APP_DIR/bin/player"
    [[ -x "$player_bin" ]] || { fail_check "$subcheck" "player binary not found: $player_bin"; return 1; }

    "$player_bin" > "$ARTIFACTS/player.log" 2>&1 &
    LAUNCH_PID=$!

    local baseline
    baseline=$(current_sessions)
    sleep 2
    if ! wait_for_sessions $((baseline + 1)); then
        fail_check "$subcheck" "player did not connect to stream relay within ${COLD_LAUNCH_TIMEOUT}s"
        kill_bg "$LAUNCH_PID"
        return 1
    fi

    local shot="$ARTIFACTS/cold-launch.png"
    shot_window_by_pid "$LAUNCH_PID" "$shot"
    if [[ ! -s "$shot" ]]; then
        fail_check "$subcheck" "screenshot empty"
        return 1
    fi
    check_or_capture_ref "$subcheck" "$shot" "$CELL-cold-launch.png" || return 1
}

cold_launch_ios_sim() {
    local subcheck="cold-launch"
    local bundle_id="$1"; local app_path="$2"; local ff="$3"
    local extra_launch_args="${4:-}"

    SIM_UDID=$(ios_sim_get_udid "$ff") || { fail_check "$subcheck" "no booted iOS sim for $ff"; return 1; }

    ios_sim_stop_app "$SIM_UDID" "$bundle_id" \
        || { fail_check "$subcheck" "$APP_STOP_WHAT"; return 1; }
    run xcrun simctl install "$SIM_UDID" "$app_path" \
        || { fail_check "$subcheck" "simctl install failed"; return 1; }
    # shellcheck disable=SC2086
    run xcrun simctl launch "$SIM_UDID" "$bundle_id" $extra_launch_args \
        || { fail_check "$subcheck" "simctl launch failed"; return 1; }

    sleep "$COLD_LAUNCH_TIMEOUT"
    if ! ios_sim_is_running "$SIM_UDID" "$bundle_id"; then
        fail_check "$subcheck" "app not running after launch"
        return 1
    fi

    local shot="$ARTIFACTS/cold-launch.png"
    xcrun simctl io "$SIM_UDID" screenshot "$shot" >/dev/null 2>&1
    if [[ ! -s "$shot" ]]; then
        fail_check "$subcheck" "screenshot empty"
        return 1
    fi
    check_or_capture_ref "$subcheck" "$shot" "$CELL-cold-launch.png" || return 1
}

cold_launch_android_emu() {
    local subcheck="cold-launch"
    local pkg="$1"; local apk="$2"; local ff="$3"; local activity="$4"
    local extra_am_args="${5:-}"

    ANDROID_SERIAL=$(android_get_serial "$ff") \
        || { fail_check "$subcheck" "no Android emulator for $ff"; return 1; }

    android_stop_app "$ANDROID_SERIAL" "$pkg" \
        || { fail_check "$subcheck" "$APP_STOP_WHAT"; return 1; }
    run adb -s "$ANDROID_SERIAL" install -r "$apk" \
        || { fail_check "$subcheck" "adb install failed"; return 1; }
    # shellcheck disable=SC2086
    run adb -s "$ANDROID_SERIAL" shell am start -n "$activity" $extra_am_args \
        || { fail_check "$subcheck" "adb am start failed ($activity)"; return 1; }

    sleep "$COLD_LAUNCH_TIMEOUT"
    if ! android_is_running "$ANDROID_SERIAL" "$pkg"; then
        fail_check "$subcheck" "app not running after launch"
        return 1
    fi

    local shot="$ARTIFACTS/cold-launch.png"
    adb -s "$ANDROID_SERIAL" exec-out screencap -p > "$shot" 2>/dev/null
    if [[ ! -s "$shot" ]]; then
        fail_check "$subcheck" "screenshot empty"
        return 1
    fi
    check_or_capture_ref "$subcheck" "$shot" "$CELL-cold-launch.png" || return 1
}

cold_launch_android_device() {
    local subcheck="cold-launch"
    local pkg="$1"; local apk="$2"; local ff="$3"; local activity="$4"
    local extra_am_args="${5:-}"

    ANDROID_SERIAL=$(android_device_get_serial "$ff") \
        || { fail_check "$subcheck" "no USB-connected Android device for $ff"; return 1; }

    android_stop_app "$ANDROID_SERIAL" "$pkg" \
        || { fail_check "$subcheck" "$APP_STOP_WHAT"; return 1; }
    run adb -s "$ANDROID_SERIAL" install -r "$apk" \
        || { fail_check "$subcheck" "adb install failed"; return 1; }
    # shellcheck disable=SC2086
    run adb -s "$ANDROID_SERIAL" shell am start -n "$activity" $extra_am_args \
        || { fail_check "$subcheck" "adb am start failed ($activity)"; return 1; }

    sleep "$COLD_LAUNCH_TIMEOUT"
    if ! android_is_running "$ANDROID_SERIAL" "$pkg"; then
        fail_check "$subcheck" "app not running after launch"
        return 1
    fi

    local shot="$ARTIFACTS/cold-launch.png"
    adb -s "$ANDROID_SERIAL" exec-out screencap -p > "$shot" 2>/dev/null
    if [[ ! -s "$shot" ]]; then
        fail_check "$subcheck" "screenshot empty"
        return 1
    fi
    check_or_capture_ref "$subcheck" "$shot" "$CELL-cold-launch.png" || return 1
}

cold_launch_ios_device() {
    local subcheck="cold-launch"
    local bundle_id="$1"; local app_path="$2"; local ff="$3"
    local extra_launch_args="${4:-}"

    IOS_DEVICE_UDID=$(ios_device_get_udid "$ff") \
        || { fail_check "$subcheck" "no connected iOS device for $ff"; return 1; }

    # A copy of the app from an earlier run still alive would pass the liveness
    # check below without this launch having started anything.
    # It must be seen gone, or known never to have been there: an unreadable
    # process list settles neither.
    local old_pid
    if ! old_pid=$(ios_device_app_pid "$IOS_DEVICE_UDID" "$bundle_id"); then
        fail_check "$subcheck" "the process list is unreadable: cannot tell whether an earlier copy of the app is running"
        return 1
    fi
    # Gone is enough here, however it went.
    if [[ -n "$old_pid" ]] && ! ios_device_end_pid "$IOS_DEVICE_UDID" "$bundle_id" "$old_pid" \
            && [[ "$IOS_DEVICE_SIGNAL_STATE" != "gone" ]]; then
        fail_check "$subcheck" "an earlier copy of the app could not be ended: $IOS_DEVICE_SIGNAL_WHAT"
        return 1
    fi

    run xcrun devicectl device install app -d "$IOS_DEVICE_UDID" "$app_path" --quiet \
        || { fail_check "$subcheck" "devicectl install failed"; return 1; }

    local launch_tmp launch_err
    launch_tmp=$(mktemp)
    launch_err=$(mktemp)
    # shellcheck disable=SC2086
    if ! xcrun devicectl device process launch -d "$IOS_DEVICE_UDID" \
            -j "$launch_tmp" --quiet "$bundle_id" $extra_launch_args 2>"$launch_err"; then
        local err_msg
        err_msg=$(cat "$launch_err" 2>/dev/null || true)
        rm -f "$launch_tmp" "$launch_err"
        if echo "$err_msg" | grep -qi "locked\|Locked"; then
            fail_check "$subcheck" "device is locked — unlock the device and retry"
        else
            fail_check "$subcheck" "devicectl launch failed"
        fi
        return 1
    fi
    rm -f "$launch_tmp" "$launch_err"

    sleep "$COLD_LAUNCH_TIMEOUT"
    if ! ios_device_is_running "$IOS_DEVICE_UDID" "$bundle_id"; then
        fail_check "$subcheck" "app not running after launch"
        return 1
    fi

    local shot="$ARTIFACTS/cold-launch.png"
    # 🎯T212: spyder first, pymobiledevice3 as the fallback. With neither
    # producing a screenshot the launch was never looked at: that fails
    # (it used to pass "app running (screenshot unavailable)").
    spyder screenshot "$IOS_DEVICE_UDID" --output "$shot" >/dev/null 2>&1 || true
    if [[ ! -s "$shot" ]]; then
        python3 -m pymobiledevice3 screenshot "$shot" 2>/dev/null || true
    fi
    if [[ ! -s "$shot" ]]; then
        fail_check "$subcheck" "screenshot unavailable — device may be locked; launch not observed"
        return 1
    fi
    check_or_capture_ref "$subcheck" "$shot" "$CELL-cold-launch.png" || return 1
}

# ── Sub-check: soak ──────────────────────────────────────────────────

check_soak_desktop() {
    local subcheck="soak"
    local pid="$1"
    echo "  … soak ${SOAK_TIME}s …"
    sleep "$SOAK_TIME"
    if ! kill -0 "$pid" 2>/dev/null; then
        fail_check "$subcheck" "app exited during soak"
        return 1
    fi
    local crashes
    crashes=$(ls ~/Library/Logs/DiagnosticReports/ 2>/dev/null \
        | grep -c "$APP_NAME" || true)
    if [[ "$crashes" -gt 0 ]]; then
        fail_check "$subcheck" "$crashes crash report(s) in ~/Library/Logs/DiagnosticReports/"
        return 1
    fi
    pass_check "$subcheck" "${SOAK_TIME}s — app alive, no crash reports"
}

# check_accelsynth_ios_sim <udid> <bundle_id>
#
# Verifies that AccelSynth is active (no real sensor) and produces non-zero
# sensor output on an iOS Simulator distribution build (🎯T28.3).
#
# Strategy: relaunch the app with GE_ACCELSYNTH_AUTODRIVE=1 via the
# SIMCTL_CHILD_ prefix mechanism. AccelSynth.h's update() method drives a
# synthetic 100 px X-axis tilt for the first 2 seconds when this env var is
# set, gated strictly on TARGET_OS_SIMULATOR. NSLog output from the app is
# captured via `xcrun simctl spawn <udid> log stream` filtered by process
# name. The check asserts:
#   1. The "Shift-mouse accelerometer synthesis enabled" line appears — synth
#      was constructed because no real sensor was found.
#   2. An "AccelSynth: emit g=" line with a non-zero gx value appears —
#      the autodrive actually fired and produced sensor events.
check_accelsynth_ios_sim() {
    local subcheck="accelsynth"
    local udid="$1"; local bundle_id="$2"

    local log_file="$ARTIFACTS/accelsynth-log.txt"

    # Terminate any running instance so we get a clean log window.
    ios_sim_stop_app "$udid" "$bundle_id" \
        || { fail_check "$subcheck" "$APP_STOP_WHAT"; return 1; }
    sleep 0.3

    # Start log stream, capturing all info-level output from the sim.
    # We grep for our AccelSynth strings afterwards — filtering by predicate
    # in the command is fragile due to quoting, and the log volume during a
    # 5 s window is manageable.
    local log_pid
    xcrun simctl spawn "$udid" log stream --level info \
        > "$log_file" 2>/dev/null &
    log_pid=$!

    # Launch with GE_ACCELSYNTH_AUTODRIVE=1. The SIMCTL_CHILD_ prefix injects
    # the variable into the sim process environment.
    local launch_rc=0
    SIMCTL_CHILD_GE_ACCELSYNTH_AUTODRIVE=1 \
        xcrun simctl launch "$udid" "$bundle_id" >/dev/null 2>&1 || launch_rc=$?

    # Wait up to 5 s for the autodrive window plus a margin.
    local waited=0
    while [[ $waited -lt 5 ]]; do
        sleep 1
        waited=$((waited + 1))
        if grep -q "AccelSynth: emit g=" "$log_file" 2>/dev/null; then
            break
        fi
    done

    kill "$log_pid" 2>/dev/null || true
    wait "$log_pid" 2>/dev/null || true

    if [[ $launch_rc -ne 0 ]]; then
        fail_check "$subcheck" "simctl launch failed (exit $launch_rc); autodrive never started"
        return 1
    fi

    # Sub-check 1: synth was enabled (no real sensor found).
    if ! grep -q "accelerometer synthesis enabled" "$log_file" 2>/dev/null; then
        fail_check "$subcheck" "synth-enabled log line not found (real sensor may be present, or NSLog sink not wired)"
        return 1
    fi

    # Sub-check 2: autodrive produced a non-zero emit.
    # The emit line looks like: AccelSynth: emit g=(2.54,0.00)
    # We parse out gx and verify it is not zero.
    if ! grep -q "AccelSynth: emit g=" "$log_file" 2>/dev/null; then
        fail_check "$subcheck" "no AccelSynth emit line found in log"
        return 1
    fi
    local sample_line
    sample_line=$(grep "AccelSynth: emit g=" "$log_file" 2>/dev/null | head -1)
    local gx
    gx=$(echo "$sample_line" | sed -n 's/.*g=(\([^,]*\),.*/\1/p')
    # 🎯T212: an emit line that yields no gx observed nothing about the
    # autodrive; that fails (it used to warn and pass).
    if [[ -z "$gx" ]]; then
        fail_check "$subcheck" "could not parse gx from emit line: $sample_line"
        return 1
    fi
    # Any non-zero float passes. Zero appears as "0" or "0.0..." variants.
    if [[ "$gx" =~ ^-?0(\.0+)?$ ]]; then
        fail_check "$subcheck" "AccelSynth emitted zero gx — autodrive may not have fired (gx=$gx)"
        return 1
    fi
    pass_check "$subcheck" "synth active, non-zero emit confirmed (gx=$gx)"
}

check_soak_ios_sim() {
    local subcheck="soak"
    local udid="$1"; local bundle_id="$2"
    local crash_before
    crash_before=$(ios_sim_crash_count "$bundle_id") \
        || { fail_check "$subcheck" "the crash report folder is unreadable"; return 1; }
    echo "  … soak ${SOAK_TIME}s …"
    sleep "$SOAK_TIME"
    if ! ios_sim_is_running "$udid" "$bundle_id"; then
        fail_check "$subcheck" "app exited during soak"
        return 1
    fi
    local crash_after
    crash_after=$(ios_sim_crash_count "$bundle_id") \
        || { fail_check "$subcheck" "the crash report folder is unreadable"; return 1; }
    if [[ "$crash_after" -gt "$crash_before" ]]; then
        fail_check "$subcheck" "$((crash_after - crash_before)) new crash report(s) during soak"
        return 1
    fi
    pass_check "$subcheck" "${SOAK_TIME}s — app alive, no new crashes"
}

check_soak_ios_device() {
    local subcheck="soak"
    local udid="$1"; local bundle_id="$2"
    local crash_before
    crash_before=$(ios_device_crash_count "$udid" "$bundle_id") \
        || { fail_check "$subcheck" "device crash source unavailable (spyder crashes failed)"; return 1; }
    echo "  … soak ${SOAK_TIME}s …"
    sleep "$SOAK_TIME"
    if ! ios_device_is_running "$udid" "$bundle_id"; then
        fail_check "$subcheck" "app exited during soak"
        return 1
    fi
    local crash_after
    crash_after=$(ios_device_crash_count "$udid" "$bundle_id") \
        || { fail_check "$subcheck" "device crash source unavailable (spyder crashes failed)"; return 1; }
    if [[ "$crash_after" -gt "$crash_before" ]]; then
        fail_check "$subcheck" "$((crash_after - crash_before)) new crash report(s) during soak"
        return 1
    fi
    pass_check "$subcheck" "${SOAK_TIME}s — app alive, no new device crash reports"
}

check_soak_android() {
    local subcheck="soak"
    local serial="$1"; local pkg="$2"
    echo "  … soak ${SOAK_TIME}s …"
    sleep "$SOAK_TIME"
    if ! android_is_running "$serial" "$pkg"; then
        fail_check "$subcheck" "app exited during soak"
        return 1
    fi
    local crashes
    crashes=$(android_crash_count "$serial" 0 "$pkg") \
        || { fail_check "$subcheck" "device crash source unavailable (adb logcat -b crash failed)"; return 1; }
    if [[ "$crashes" -gt 0 ]]; then
        fail_check "$subcheck" "$crashes crash log line(s) for $pkg"
        return 1
    fi
    pass_check "$subcheck" "${SOAK_TIME}s — app alive, no crash log entries"
}

# ── Sub-check: rotation round-trip (sim/emu only) ────────────────────

check_rotation_ios_sim() {
    local subcheck="rotation-round-trip"
    local udid="$1"; local bundle_id="$2"

    osascript -e 'tell application "Simulator" to activate' >/dev/null 2>&1 || true
    sleep 0.5

    # 🎯T212: the check names an observation — the orientation changed and
    # changed back — so each rotate must succeed AND the simulator's own
    # framebuffer must report the new shape. Before, osascript failures were
    # swallowed and survival alone was reported as a round trip.
    local initial rotated restored
    initial=$(ios_sim_orientation "$udid") \
        || { fail_check "$subcheck" "cannot read simulator orientation (screenshot failed)"; return 1; }

    osascript -e 'tell application "System Events" to keystroke (ASCII character 29) using command down' \
        >/dev/null 2>&1 \
        || { fail_check "$subcheck" "rotate-right command failed (osascript)"; return 1; }
    sleep 1
    if ! ios_sim_is_running "$udid" "$bundle_id"; then
        fail_check "$subcheck" "app crashed after rotate-right"
        return 1
    fi
    rotated=$(ios_sim_orientation "$udid") \
        || { fail_check "$subcheck" "cannot read simulator orientation after rotate-right"; return 1; }
    if [[ "$rotated" == "$initial" ]]; then
        fail_check "$subcheck" "orientation unchanged after rotate-right (still $initial)"
        return 1
    fi

    osascript -e 'tell application "System Events" to keystroke (ASCII character 28) using command down' \
        >/dev/null 2>&1 \
        || { fail_check "$subcheck" "rotate-left command failed (osascript)"; return 1; }
    sleep 1
    if ! ios_sim_is_running "$udid" "$bundle_id"; then
        fail_check "$subcheck" "app crashed after rotate-left"
        return 1
    fi
    restored=$(ios_sim_orientation "$udid") \
        || { fail_check "$subcheck" "cannot read simulator orientation after rotate-left"; return 1; }
    if [[ "$restored" != "$initial" ]]; then
        fail_check "$subcheck" "orientation not restored after rotate-left (initial=$initial now=$restored)"
        return 1
    fi

    pass_check "$subcheck" "orientation $initial→$rotated→$restored observed"
}

check_rotation_android_emu() {
    local subcheck="rotation-round-trip"
    local serial="$1"; local pkg="$2"

    adb -s "$serial" shell settings put system accelerometer_rotation 0 >/dev/null 2>&1 \
        || { fail_check "$subcheck" "could not disable auto-rotate (settings put failed)"; return 1; }

    # 🎯T212: start from a known read-back (portrait, 0) so every later step
    # is a real change, then require the display to REPORT each rotation.
    android_set_rotation "$serial" 0 \
        || { fail_check "$subcheck" "display did not report rotation 0 at start"; return 1; }

    android_set_rotation "$serial" 1 \
        || { fail_check "$subcheck" "rotate to landscape failed or the display did not report it"; return 1; }
    if ! android_is_running "$serial" "$pkg"; then
        fail_check "$subcheck" "app crashed after rotate to landscape"
        return 1
    fi

    android_set_rotation "$serial" 3 \
        || { fail_check "$subcheck" "rotate to landscape-right failed or the display did not report it"; return 1; }
    if ! android_is_running "$serial" "$pkg"; then
        fail_check "$subcheck" "app crashed after rotate to landscape-right"
        return 1
    fi

    android_set_rotation "$serial" 0 \
        || { fail_check "$subcheck" "rotate back to portrait failed or the display did not report it"; return 1; }
    if ! android_is_running "$serial" "$pkg"; then
        fail_check "$subcheck" "app crashed after rotate back to portrait"
        return 1
    fi

    pass_check "$subcheck" "display rotation 0→1→3→0 observed"
}

# ── Sub-check: reconnect (player cells only) ─────────────────────────

# 🎯T212: the reconnect observation, shared by every reconnect helper.
#
#   1. a player session must be attached to a server (count >= 1),
#   2. the server is killed and the relay's attached-session count must FALL,
#   3. a new server is started and the count must RISE back to what it was.
#
# Sets RECONNECT_SRV_PID to the new server on success; the caller kills it once
# it has looked at the screen. On failure the sub-check is already recorded and
# the new server (if any) is already stopped. The old helpers slept 5 s, started
# a server and waited for "at least one session" — which a relay that never
# noticed the kill also satisfies.
RECONNECT_SRV_PID=""
observe_server_reconnect() {
    local subcheck="$1"; local srv_pid="$2"; local label="$3"
    RECONNECT_SRV_PID=""

    local before
    before=$(server_attached_sessions)
    if [[ "$before" -lt 1 ]]; then
        fail_check "$subcheck" "$label: no session attached to a server before the restart (count=$before); nothing to reconnect"
        return 1
    fi

    kill_bg "$srv_pid"
    if ! wait_for_server_sessions_below "$before"; then
        fail_check "$subcheck" "$label: relay session count did not fall from $before after the server was killed"
        return 1
    fi

    local serverlog="$ARTIFACTS/server-reconnect.log"
    local srv_bin="${DESKTOP_BIN:-$APP_DIR/bin/$APP_NAME}"
    # shellcheck disable=SC2086
    ( cd "$APP_DIR" && exec "$srv_bin" $SERVER_ARGS > "$serverlog" 2>&1 ) &
    local new_srv_pid=$!

    if ! wait_for_server_sessions "$before"; then
        fail_check "$subcheck" "$label did not reconnect: relay session count never rose back to $before within ${COLD_LAUNCH_TIMEOUT}s"
        kill_bg "$new_srv_pid"
        return 1
    fi
    RECONNECT_SRV_PID="$new_srv_pid"
    return 0
}

check_reconnect_desktop_player() {
    local subcheck="reconnect"
    local srv_pid="$1"; local player_pid="$2"

    observe_server_reconnect "$subcheck" "$srv_pid" "desktop player" || return 1
    local new_srv_pid="$RECONNECT_SRV_PID"

    local shot="$ARTIFACTS/reconnect.png"
    shot_window_by_pid "$player_pid" "$shot"
    kill_bg "$new_srv_pid"

    if [[ ! -s "$shot" ]]; then
        fail_check "$subcheck" "post-reconnect screenshot empty"
        return 1
    fi
    # 🎯T212: a non-empty screenshot alone is not a pass; it must match the
    # committed post-reconnect reference.
    check_or_capture_ref "$subcheck" "$shot" "$CELL-reconnect.png" || return 1
}

check_reconnect_ios_sim_player() {
    local subcheck="reconnect"
    local srv_pid="$1"; local udid="$2"

    observe_server_reconnect "$subcheck" "$srv_pid" "iOS player" || return 1
    local new_srv_pid="$RECONNECT_SRV_PID"

    local shot="$ARTIFACTS/reconnect.png"
    xcrun simctl io "$udid" screenshot "$shot" >/dev/null 2>&1 || true
    kill_bg "$new_srv_pid"

    if [[ ! -s "$shot" ]]; then
        fail_check "$subcheck" "post-reconnect screenshot empty"
        return 1
    fi
    check_or_capture_ref "$subcheck" "$shot" "$CELL-reconnect.png" || return 1
}

check_reconnect_android_player() {
    local subcheck="reconnect"
    local srv_pid="$1"; local serial="$2"

    observe_server_reconnect "$subcheck" "$srv_pid" "Android player" || return 1
    local new_srv_pid="$RECONNECT_SRV_PID"

    local shot="$ARTIFACTS/reconnect.png"
    adb -s "$serial" exec-out screencap -p > "$shot" 2>/dev/null || true
    kill_bg "$new_srv_pid"

    if [[ ! -s "$shot" ]]; then
        fail_check "$subcheck" "post-reconnect screenshot empty"
        return 1
    fi
    check_or_capture_ref "$subcheck" "$shot" "$CELL-reconnect.png" || return 1
}

# Physical-device player cells (🎯T212): the relay observation only — there is
# no committed reference for a physical screen. These replace the
# `warn_check "reconnect" "skipped on physical device"` lines, which recorded a
# PASSED reconnect sub-check without observing anything.
check_reconnect_ios_device_player() {
    local subcheck="reconnect"
    local srv_pid="$1"; local udid="$2"
    observe_server_reconnect "$subcheck" "$srv_pid" "iOS device player" || return 1
    kill_bg "$RECONNECT_SRV_PID"
    pass_check "$subcheck" "iOS device player reconnected (relay count fell and rose)"
}

check_reconnect_android_device_player() {
    local subcheck="reconnect"
    local srv_pid="$1"; local serial="$2"
    observe_server_reconnect "$subcheck" "$srv_pid" "Android device player" || return 1
    kill_bg "$RECONNECT_SRV_PID"
    pass_check "$subcheck" "Android device player reconnected (relay count fell and rose)"
}

# ── Sub-check: bg/fg (mobile only) ──────────────────────────────────

check_bgfg_ios() {
    local subcheck="bg/fg"
    local udid="$1"; local bundle_id="$2"

    # 🎯T212: if the background command fails the app was never backgrounded,
    # and "survived background→foreground" would be a claim about nothing.
    xcrun simctl launch "$udid" com.apple.springboard >/dev/null 2>&1 \
        || { fail_check "$subcheck" "failed to background app (springboard launch failed)"; return 1; }
    sleep 5

    xcrun simctl launch "$udid" "$bundle_id" >/dev/null 2>&1 \
        || { fail_check "$subcheck" "failed to foreground app"; return 1; }
    sleep 2

    if ! ios_sim_is_running "$udid" "$bundle_id"; then
        fail_check "$subcheck" "app not running after foreground"
        return 1
    fi

    local shot="$ARTIFACTS/bgfg.png"
    xcrun simctl io "$udid" screenshot "$shot" >/dev/null 2>&1
    if [[ ! -s "$shot" ]]; then
        fail_check "$subcheck" "screenshot empty after foreground"
        return 1
    fi
    pass_check "$subcheck" "app survived background→foreground"
}

check_bgfg_ios_device() {
    local subcheck="bg/fg"
    local udid="$1"; local bundle_id="$2"

    # 🎯T212: this used to relaunch an app that was already running and call
    # "process exists" a terminate→relaunch. Terminate it, observe it gone,
    # relaunch it, observe it running.
    if ! ios_device_terminate_app "$udid" "$bundle_id"; then
        fail_check "$subcheck" "no terminate observed: $IOS_DEVICE_SIGNAL_WHAT"
        return 1
    fi

    local launch_tmp
    launch_tmp=$(mktemp)
    if ! xcrun devicectl device process launch -d "$udid" \
            -j "$launch_tmp" --quiet "$bundle_id" 2>/dev/null; then
        rm -f "$launch_tmp"
        fail_check "$subcheck" "failed to re-launch app"
        return 1
    fi
    rm -f "$launch_tmp"
    sleep 2

    if ! ios_device_is_running "$udid" "$bundle_id"; then
        fail_check "$subcheck" "app not running after re-launch"
        return 1
    fi
    pass_check "$subcheck" "app terminated (observed) and relaunched"
}

check_bgfg_android() {
    local subcheck="bg/fg"
    local serial="$1"; local pkg="$2"; local activity="$3"

    adb -s "$serial" shell input keyevent KEYCODE_HOME >/dev/null 2>&1 \
        || { fail_check "$subcheck" "failed to background app (KEYCODE_HOME failed)"; return 1; }
    sleep 5

    adb -s "$serial" shell am start -n "$activity" >/dev/null 2>&1 \
        || { fail_check "$subcheck" "failed to foreground app"; return 1; }
    sleep 2

    if ! android_is_running "$serial" "$pkg"; then
        fail_check "$subcheck" "app not running after foreground"
        return 1
    fi

    local shot="$ARTIFACTS/bgfg.png"
    adb -s "$serial" exec-out screencap -p > "$shot" 2>/dev/null
    if [[ ! -s "$shot" ]]; then
        fail_check "$subcheck" "screenshot empty after foreground"
        return 1
    fi
    pass_check "$subcheck" "app survived background→foreground"
}

# ── Sub-check: clean-exit ────────────────────────────────────────────

check_clean_exit_desktop() {
    local subcheck="clean-exit"
    local pid="$1"
    local crash_before
    crash_before=$(ls ~/Library/Logs/DiagnosticReports/ 2>/dev/null \
        | grep -c "$APP_NAME" || true)

    # $pid is this shell's own child. A SIGTERM that cannot be sent means the
    # app had already exited: no exit was observed.
    if ! kill "$pid" 2>/dev/null; then
        wait "$pid" 2>/dev/null || true
        fail_check "$subcheck" "the app had already exited before SIGTERM (pid $pid): no exit observed"
        return 1
    fi
    # The app must end on the request. One that has to be killed did not exit
    # cleanly, whatever the crash folder says.
    local exit_wait_s=5 waited=0
    while kill -0 "$pid" 2>/dev/null && [[ "$waited" -lt $((exit_wait_s * 2)) ]]; do
        sleep 0.5
        waited=$((waited + 1))
    done
    if kill -0 "$pid" 2>/dev/null; then
        local cleanup="cleanup: SIGKILL ended pid $pid"
        kill -9 "$pid" 2>/dev/null || true
        sleep 0.5
        if kill -0 "$pid" 2>/dev/null; then
            cleanup="cleanup FAILED: pid $pid is still running after SIGKILL"
        else
            wait "$pid" 2>/dev/null || true
        fi
        fail_check "$subcheck" "the app survived SIGTERM for ${exit_wait_s}s (pid $pid); $cleanup"
        return 1
    fi
    wait "$pid" 2>/dev/null || true

    local crash_after
    crash_after=$(ls ~/Library/Logs/DiagnosticReports/ 2>/dev/null \
        | grep -c "$APP_NAME" || true)
    if [[ "$crash_after" -gt "$crash_before" ]]; then
        fail_check "$subcheck" "crash report generated on exit"
        return 1
    fi
    pass_check "$subcheck"
}

check_clean_exit_ios_sim() {
    local subcheck="clean-exit"
    local udid="$1"; local bundle_id="$2"
    local crash_before
    crash_before=$(ios_sim_crash_count "$bundle_id") \
        || { fail_check "$subcheck" "the crash report folder is unreadable"; return 1; }

    # An app that is already gone cannot be seen to exit.
    if ! ios_sim_is_running "$udid" "$bundle_id"; then
        fail_check "$subcheck" "$bundle_id is not running before terminate (already exited, or the process list is unreadable): no exit observed"
        return 1
    fi

    # 🎯T212: a terminate that fails (app not running, simctl error) is not a
    # clean exit — it is no exit observed at all.
    if ! xcrun simctl terminate "$udid" "$bundle_id" 2>/dev/null; then
        fail_check "$subcheck" "simctl terminate failed for $bundle_id"
        return 1
    fi
    sleep 1
    # simctl saying it terminated the app is not the app seen gone.
    local running
    if ! running=$(ios_sim_app_running "$udid" "$bundle_id"); then
        fail_check "$subcheck" "the simulator's process list is unreadable after terminate: no exit observed"
        return 1
    fi
    if [[ "$running" == "yes" ]]; then
        fail_check "$subcheck" "$bundle_id is still running after simctl terminate"
        return 1
    fi

    local crash_after
    crash_after=$(ios_sim_crash_count "$bundle_id") \
        || { fail_check "$subcheck" "the crash report folder is unreadable"; return 1; }
    if [[ "$crash_after" -gt "$crash_before" ]]; then
        fail_check "$subcheck" "crash report generated on exit"
        return 1
    fi
    pass_check "$subcheck"
}

check_clean_exit_ios_device() {
    local subcheck="clean-exit"
    local udid="$1"; local bundle_id="$2"
    local crash_before
    crash_before=$(ios_device_crash_count "$udid" "$bundle_id") \
        || { fail_check "$subcheck" "device crash source unavailable (spyder crashes failed); the Mac's DiagnosticReports does not see device crashes"; return 1; }

    # Ask the app to quit (SIGTERM). It is in the foreground here (bg/fg has
    # just relaunched it), so its run loop sees the request at once and ends,
    # and the process must end with it. On iOS SDL keeps the process alive
    # after the app's main returns; an app left like that has no window and
    # shows a black screen until it is swiped away.
    local pid
    if ! pid=$(ios_device_app_pid "$udid" "$bundle_id"); then
        fail_check "$subcheck" "devicectl terminate failed: the process list is unreadable before SIGTERM"
        return 1
    fi
    if [[ -z "$pid" ]]; then
        fail_check "$subcheck" "devicectl terminate failed: the app is not running, so there is no process to signal"
        return 1
    fi
    if ! ios_device_signal_pid "$udid" "$bundle_id" "$pid" term; then
        local what="$IOS_DEVICE_SIGNAL_WHAT" cleanup=""
        if [[ "$IOS_DEVICE_SIGNAL_STATE" == "alive" ]]; then
            [[ -n "$IOS_DEVICE_SIGNAL_ERROR" ]] \
                || what="the process survived SIGTERM (a black screen until the app is swiped away): $what"
            # Leave no windowless process on the device. The same process, by
            # its pid: never whatever is running under the bundle id by now.
            if ios_device_signal_pid "$udid" "$bundle_id" "$pid" kill; then
                cleanup="; cleanup: SIGKILL ended pid $pid"
            else
                cleanup="; cleanup FAILED, the app may still be on the device: $IOS_DEVICE_SIGNAL_WHAT"
            fi
        fi
        fail_check "$subcheck" "$what$cleanup"
        return 1
    fi
    sleep 1

    local crash_after
    crash_after=$(ios_device_crash_count "$udid" "$bundle_id") \
        || { fail_check "$subcheck" "device crash source unavailable (spyder crashes failed)"; return 1; }
    if [[ "$crash_after" -gt "$crash_before" ]]; then
        fail_check "$subcheck" "device crash report generated on exit"
        return 1
    fi
    pass_check "$subcheck"
}

check_clean_exit_android() {
    local subcheck="clean-exit"
    local serial="$1"; local pkg="$2"

    # An app that is already gone cannot be seen to exit.
    if ! android_is_running "$serial" "$pkg"; then
        fail_check "$subcheck" "$pkg is not running before am force-stop (already exited, or adb cannot say): no exit observed"
        return 1
    fi

    # 🎯T212: a force-stop that fails is no exit observed.
    if ! adb -s "$serial" shell am force-stop "$pkg" >/dev/null 2>&1; then
        fail_check "$subcheck" "am force-stop failed for $pkg"
        return 1
    fi
    sleep 1
    # adb saying it stopped the app is not the app seen gone.
    local running
    if ! running=$(android_app_running "$serial" "$pkg"); then
        fail_check "$subcheck" "adb cannot say whether $pkg is running after force-stop: no exit observed"
        return 1
    fi
    if [[ "$running" == "yes" ]]; then
        fail_check "$subcheck" "$pkg is still running after am force-stop"
        return 1
    fi

    local fatals
    fatals=$(android_crash_count "$serial" 0 "$pkg") \
        || { fail_check "$subcheck" "device crash source unavailable (adb logcat -b crash failed)"; return 1; }
    if [[ "$fatals" -gt 0 ]]; then
        fail_check "$subcheck" "$fatals crash entry/entries in logcat"
        return 1
    fi
    pass_check "$subcheck"
}

# ── Build helpers ────────────────────────────────────────────────────

build_desktop() {
    echo "  … building release (make) …"
    ( cd "$APP_DIR" && run make ) || return 1
}

build_desktop_debug() {
    echo "  … building debug (make ge/debug) …"
    ( cd "$APP_DIR" && run make ge/debug ) || return 1
}

build_player_desktop() {
    echo "  … building (make + make ge/player) …"
    ( cd "$APP_DIR" && run make ) || return 1
    ( cd "$APP_DIR" && run make ge/player ) || return 1
}

build_player_desktop_debug() {
    echo "  … building debug server + player (make ge/debug + make ge/player) …"
    ( cd "$APP_DIR" && run make ge/debug ) || return 1
    ( cd "$APP_DIR" && run make ge/player ) || return 1
}

build_ios_sim_debug() {
    echo "  … building iOS debug (make ge/ios) …"
    ( cd "$APP_DIR" && run make ge/ios ) || return 1
}

build_ios_sim_release() {
    echo "  … building iOS release (make ge/ios-release) …"
    ( cd "$APP_DIR" && run make ge/ios-release ) || return 1
}

build_ios_sim() {
    build_ios_sim_release
}

build_android_debug() {
    echo "  … building Android debug (make ge/android) …"
    # Launched by spyder or adb, never by the dial-in: no baked address
    # needed, and none looked for unless GE_SPYDER_DIAL is set.
    ( cd "$APP_DIR" && GE_SPYDER_DIAL="${GE_SPYDER_DIAL-}" run make ge/android ) || return 1
}

# Release flags, dev identity: signed by Gradle with the local debug key, id
# APP_ID.dev (🎯T252). `make ge/android-release` is the store-id APK, which
# no device cell may install.
build_android_release() {
    echo "  … building Android release, dev identity (make ge/android-release-dev) …"
    ( cd "$APP_DIR" && run make ge/android-release-dev ) || return 1
}

build_android() {
    build_android_release
}

find_ios_sim_app_debug() {
    find "$APP_DIR/ios/build" -name "*.app" -path "*Debug-iphonesimulator*" \
        2>/dev/null | head -1
}

find_ios_sim_app_release() {
    find "$APP_DIR/ios/build" -name "*.app" -path "*Release-iphonesimulator*" \
        2>/dev/null | head -1
}

find_ios_sim_app() {
    find_ios_sim_app_release
}

# Release configuration, development signing, id APP_ID.dev (🎯T252).
# `make ge/ios-device-release` is the App Store-signed, store-id build.
build_ios_device_release() {
    echo "  … building iOS device release, dev identity (make ge/ios-device-release-dev) …"
    ( cd "$APP_DIR" && run make ge/ios-device-release-dev ) || return 1
}

build_ios_device_player() {
    echo "  … building ge iOS device player (make ge/player-ios-device) …"
    ( cd "$APP_DIR" && run make ge/player-ios-device ) || return 1
}

find_ios_device_app_release() {
    find "$APP_DIR/ios/build-device-dev/Build/Products" -maxdepth 2 -name "*.app" \
        -path "*Release-iphoneos*" 2>/dev/null | head -1
}

find_ios_device_player_app() {
    find "$GE_ROOT/tools/ios/build/xcode" -name "Player.app" -path "*iphoneos*" \
        2>/dev/null | head -1
}

find_android_apk_debug() {
    echo "$APP_DIR/android/app/build/outputs/apk/debug/app-debug.apk"
}

# The releaseDev build type is the release build signed with the debug key and
# the .dev id (🎯T252), so there is nothing to re-sign: re-signing the store-id
# release APK with the debug key is the collision this replaced.
find_android_apk_release() {
    echo "$APP_DIR/android/app/build/outputs/apk/releaseDev/app-releaseDev.apk"
}

find_android_apk() {
    find_android_apk_release
}

# ── Server management for player cells ──────────────────────────────

SERVER_PID=""

start_server() {
    local logf="$ARTIFACTS/server.log"
    local srv_bin="${DESKTOP_BIN:-$APP_DIR/bin/$APP_NAME}"
    # shellcheck disable=SC2086
    ( cd "$APP_DIR" && exec "$srv_bin" $SERVER_ARGS > "$logf" 2>&1 ) &
    SERVER_PID=$!
    sleep 2
}

stop_server() {
    [[ -n "$SERVER_PID" ]] && kill_bg "$SERVER_PID"
    SERVER_PID=""
}

# ── Global cleanup trap ──────────────────────────────────────────────

cleanup() {
    stop_server 2>/dev/null || true
    stop_stream relay 2>/dev/null || true
    [[ -n "$LAUNCH_PID" ]] && kill_bg "$LAUNCH_PID" 2>/dev/null || true
    # Ends the lease if ios_sim_get_udid took one; refused (harmlessly) for
    # a simulator that was already booted and is not ours.
    [[ -n "$SIM_UDID" ]] && spyder sim release "$SIM_UDID" --as "$SIM_LEASE_OWNER" >/dev/null 2>&1 || true
}
trap cleanup EXIT

# ── Cell runners ─────────────────────────────────────────────────────

run_desktop_dist() {
    build_desktop || { fail_check "cold-launch" "build failed"; return; }
    cold_launch_desktop || return
    check_soak_desktop "$LAUNCH_PID" || true
    check_clean_exit_desktop "$LAUNCH_PID"
    LAUNCH_PID=""
}

run_desktop_player() {
    build_player_desktop || { fail_check "cold-launch" "build failed"; return; }
    ensure_ged
    SERVER_ARGS="--brokered"
    start_server
    cold_launch_player_desktop || { stop_server; return; }
    check_soak_desktop "$LAUNCH_PID" || true
    check_reconnect_desktop_player "$SERVER_PID" "$LAUNCH_PID" || true
    SERVER_PID=""  # reconnect killed old server and started a new one; that new one is local
    check_clean_exit_desktop "$LAUNCH_PID"
    LAUNCH_PID=""
}

run_ios_sim_dist() {
    require_cmd xcrun "xcrun not found — Xcode not installed"
    [[ -d "$APP_DIR/ios" ]] || { fail_check "cold-launch" "no ios/ project (run make ge/ios-init)"; return; }
    build_ios_sim_release || { fail_check "cold-launch" "make ge/ios-release failed"; return; }
    local app_path
    app_path=$(find_ios_sim_app_release)
    [[ -n "$app_path" ]] || { fail_check "cold-launch" ".app not found in ios/build/Release-iphonesimulator"; return; }

    cold_launch_ios_sim "$DEV_APP_ID" "$app_path" "$FORM_FACTOR" || return
    check_startup_flash_ios "$SIM_UDID" "$DEV_APP_ID" || true
    check_soak_ios_sim "$SIM_UDID" "$DEV_APP_ID" || true
    check_rotation_ios_sim "$SIM_UDID" "$DEV_APP_ID" || true
    check_bgfg_ios "$SIM_UDID" "$DEV_APP_ID" || true
    # AccelSynth verification (🎯T28.3): confirm no real sensor → synth
    # constructs, and the GE_ACCELSYNTH_AUTODRIVE path produces non-zero
    # sensor output. Relaunches the app with the autodrive env var via
    # SIMCTL_CHILD_ and reads NSLog output from xcrun simctl spawn log stream.
    check_accelsynth_ios_sim "$SIM_UDID" "$DEV_APP_ID" || true
    # Visual regression: capture at known-stable state (post-soak, post-bg/fg, pre-exit).
    # Uses spyder screenshot + diff against baseline in ~/.spyder/visualdiff/ge-tiltbuggy/<cell>/...
    # On mismatch, exits with code 51 (visual-regression-mismatch).
    # Run 'make update-baselines' in the app directory to refresh baselines.
    visual_regression_check "$SIM_UDID" "$CELL" || exit 51
    check_clean_exit_ios_sim "$SIM_UDID" "$DEV_APP_ID"
}

run_ios_sim_player() {
    require_cmd xcrun "xcrun not found — Xcode not installed"
    echo "  … building ge iOS player …"
    local ios_proj="$GE_ROOT/tools/ios"
    if [[ ! -d "$ios_proj/build/xcode" ]]; then
        ( cd "$APP_DIR" && run make ge/player-ios ) \
            || { fail_check "cold-launch" "make ge/player-ios failed"; return; }
    fi
    if ! ( cd "$ios_proj" && run xcodebuild \
            -project build/xcode/Player.xcodeproj -scheme Player \
            -configuration Debug -destination "generic/platform=iOS Simulator" \
            build ); then
        fail_check "cold-launch" "xcodebuild Player failed"
        return
    fi
    local app_path
    app_path=$(find "$ios_proj/build" -name "Player.app" -path "*iphonesimulator*" 2>/dev/null | head -1)
    [[ -n "$app_path" ]] || { fail_check "cold-launch" "Player.app not found in tools/ios/build"; return; }

    ( cd "$APP_DIR" && run make ) || { fail_check "cold-launch" "build (server) failed"; return; }
    ensure_ged
    SERVER_ARGS="--brokered"
    start_server

    cold_launch_ios_sim "$PLAYER_BUNDLE_ID" "$app_path" "$FORM_FACTOR" \
        "-stream_addr localhost:$STREAM_PORT" || { stop_server; return; }
    check_startup_flash_ios "$SIM_UDID" "$PLAYER_BUNDLE_ID" || true
    check_soak_ios_sim "$SIM_UDID" "$PLAYER_BUNDLE_ID" || true
    check_rotation_ios_sim "$SIM_UDID" "$PLAYER_BUNDLE_ID" || true
    check_bgfg_ios "$SIM_UDID" "$PLAYER_BUNDLE_ID" || true
    check_reconnect_ios_sim_player "$SERVER_PID" "$SIM_UDID" || true
    SERVER_PID=""
    check_clean_exit_ios_sim "$SIM_UDID" "$PLAYER_BUNDLE_ID"
    # Post-run device power state probe (🎯T33.4): verify the device stayed awake.
    # On a sim, spyder returns 'unknown' (no tunneld) — treated as no-signal (warn only).
    post_run_device_power_probe "$SIM_UDID"
}

run_ios_device_dist() {
    require_cmd xcrun "xcrun not found — Xcode not installed"
    [[ -d "$APP_DIR/ios" ]] || { fail_check "cold-launch" "no ios/ project (run make ge/ios-init)"; return; }
    build_ios_device_release || { fail_check "cold-launch" "make ge/ios-device-release-dev failed"; return; }
    local app_path
    app_path=$(find_ios_device_app_release)
    [[ -n "$app_path" ]] || { fail_check "cold-launch" ".app not found in ios/build-device-dev/Build/Products/Release-iphoneos"; return; }

    cold_launch_ios_device "$DEV_APP_ID" "$app_path" "$FORM_FACTOR" || return
    check_soak_ios_device "$IOS_DEVICE_UDID" "$DEV_APP_ID" || true
    check_bgfg_ios_device "$IOS_DEVICE_UDID" "$DEV_APP_ID" || true
    check_clean_exit_ios_device "$IOS_DEVICE_UDID" "$DEV_APP_ID"
    # Post-run device power state probe (🎯T33.4): physical iOS devices can auto-lock.
    post_run_device_power_probe "$IOS_DEVICE_UDID"
}

run_ios_device_player() {
    require_cmd xcrun "xcrun not found — Xcode not installed"
    build_ios_device_player || { fail_check "cold-launch" "make ge/player-ios-device failed"; return; }
    local app_path
    app_path=$(find_ios_device_player_app)
    [[ -n "$app_path" ]] || { fail_check "cold-launch" "Player.app not found in tools/ios/build/*iphoneos*"; return; }

    ( cd "$APP_DIR" && run make ) || { fail_check "cold-launch" "build (server) failed"; return; }
    ensure_ged
    SERVER_ARGS="--brokered"
    start_server

    local host_ip
    host_ip=$(host_lan_ip)
    if [[ -z "$host_ip" ]]; then
        stop_server
        fail_check "cold-launch" "could not determine host LAN IP for device→stream relay connection"
        return
    fi

    cold_launch_ios_device "$PLAYER_BUNDLE_ID" "$app_path" "$FORM_FACTOR" \
        "-stream_addr ${host_ip}:${STREAM_PORT}" || { stop_server; return; }
    check_soak_ios_device "$IOS_DEVICE_UDID" "$PLAYER_BUNDLE_ID" || true
    check_bgfg_ios_device "$IOS_DEVICE_UDID" "$PLAYER_BUNDLE_ID" || true
    # 🎯T212: observe the reconnect on the relay (it was a passing WARN that
    # observed nothing). check_reconnect_* kills and replaces the server.
    check_reconnect_ios_device_player "$SERVER_PID" "$IOS_DEVICE_UDID" || true
    SERVER_PID=""
    check_clean_exit_ios_device "$IOS_DEVICE_UDID" "$PLAYER_BUNDLE_ID"
    # Post-run device power state probe (🎯T33.4): verify the physical device stayed awake.
    # Physical iOS devices can auto-lock during long sessions; this catches that case.
    post_run_device_power_probe "$IOS_DEVICE_UDID"
}

run_android_emu_dist() {
    require_cmd adb "adb not found — install Android SDK platform-tools"
    [[ -d "$APP_DIR/android" ]] || { fail_check "cold-launch" "no android/ project (run make ge/android-init)"; return; }
    build_android_release || { fail_check "cold-launch" "make ge/android-release-dev failed"; return; }
    local apk
    apk=$(find_android_apk_release)
    [[ -f "$apk" ]] || { fail_check "cold-launch" "releaseDev APK not found: $apk"; return; }
    local activity
    activity=$(android_get_activity "$DEV_APP_ID")

    cold_launch_android_emu "$DEV_APP_ID" "$apk" "$FORM_FACTOR" "$activity" || return
    check_startup_flash_android "$ANDROID_SERIAL" "$DEV_APP_ID" "$activity" || true
    check_soak_android "$ANDROID_SERIAL" "$DEV_APP_ID" || true
    check_rotation_android_emu "$ANDROID_SERIAL" "$DEV_APP_ID" || true
    check_bgfg_android "$ANDROID_SERIAL" "$DEV_APP_ID" "$activity" || true
    # Visual regression: capture at known-stable state (post-soak, post-bg/fg, pre-exit).
    # Uses spyder screenshot + diff against baseline in ~/.spyder/visualdiff/ge-tiltbuggy/<cell>/...
    # On mismatch, exits with code 51 (visual-regression-mismatch).
    # Run 'make update-baselines' in the app directory to refresh baselines.
    visual_regression_check "$ANDROID_SERIAL" "$CELL" || exit 51
    check_clean_exit_android "$ANDROID_SERIAL" "$DEV_APP_ID"
    # Post-run device power state probe (🎯T33.4 / 🎯T28.4 AccelSynth cell).
    # Emulators don't auto-lock; spyder returns 'unknown' — treated as no-signal.
    post_run_device_power_probe "$ANDROID_SERIAL"
}

run_android_emu_player() {
    require_cmd adb "adb not found — install Android SDK platform-tools"
    echo "  … building ge Android player …"
    local android_player_dir="$GE_ROOT/tools/android"
    if ! ( cd "$android_player_dir" && run ./gradlew assembleDebug ); then
        fail_check "cold-launch" "gradle assembleDebug failed"
        return
    fi
    local apk="$android_player_dir/app/build/outputs/apk/debug/app-debug.apk"
    [[ -f "$apk" ]] || { fail_check "cold-launch" "player APK not found: $apk"; return; }

    ( cd "$APP_DIR" && run make ) || { fail_check "cold-launch" "build (server) failed"; return; }
    ensure_ged
    SERVER_ARGS="--brokered"
    start_server

    cold_launch_android_emu "$PLAYER_ANDROID_PKG" "$apk" "$FORM_FACTOR" "$PLAYER_ANDROID_ACTIVITY" \
        "--es stream_addr 10.0.2.2:$STREAM_PORT" || { stop_server; return; }
    check_startup_flash_android "$ANDROID_SERIAL" "$PLAYER_ANDROID_PKG" "$PLAYER_ANDROID_ACTIVITY" \
        "--es stream_addr 10.0.2.2:$STREAM_PORT" || true
    check_soak_android "$ANDROID_SERIAL" "$PLAYER_ANDROID_PKG" || true
    check_rotation_android_emu "$ANDROID_SERIAL" "$PLAYER_ANDROID_PKG" || true
    check_bgfg_android "$ANDROID_SERIAL" "$PLAYER_ANDROID_PKG" "$PLAYER_ANDROID_ACTIVITY" || true
    check_reconnect_android_player "$SERVER_PID" "$ANDROID_SERIAL" || true
    SERVER_PID=""
    check_clean_exit_android "$ANDROID_SERIAL" "$PLAYER_ANDROID_PKG"
    # Post-run device power state probe (🎯T33.4): verify the emulator stayed awake.
    # Android emulators don't auto-lock but spyder returns 'unknown' — treated as no-signal.
    post_run_device_power_probe "$ANDROID_SERIAL"
}

run_android_device_dist() {
    require_cmd adb "adb not found — install Android SDK platform-tools"
    [[ -d "$APP_DIR/android" ]] || { fail_check "cold-launch" "no android/ project"; return; }
    build_android || { fail_check "cold-launch" "make ge/android failed"; return; }
    local apk
    apk=$(find_android_apk)
    [[ -f "$apk" ]] || { fail_check "cold-launch" "APK not found: $apk"; return; }
    local activity
    activity=$(android_get_activity "$DEV_APP_ID")

    cold_launch_android_device "$DEV_APP_ID" "$apk" "$FORM_FACTOR" "$activity" || return
    check_startup_flash_android "$ANDROID_SERIAL" "$DEV_APP_ID" "$activity" || true
    check_soak_android "$ANDROID_SERIAL" "$DEV_APP_ID" || true
    check_bgfg_android "$ANDROID_SERIAL" "$DEV_APP_ID" "$activity" || true
    check_clean_exit_android "$ANDROID_SERIAL" "$DEV_APP_ID"
    # Post-run device power state probe (🎯T33.4): physical Android devices can auto-lock.
    post_run_device_power_probe "$ANDROID_SERIAL"
}

run_android_device_player() {
    require_cmd adb "adb not found — install Android SDK platform-tools"
    local android_player_dir="$GE_ROOT/tools/android"
    echo "  … building ge Android player …"
    if ! ( cd "$android_player_dir" && run ./gradlew assembleDebug ); then
        fail_check "cold-launch" "gradle assembleDebug failed"
        return
    fi
    local apk="$android_player_dir/app/build/outputs/apk/debug/app-debug.apk"
    [[ -f "$apk" ]] || { fail_check "cold-launch" "player APK not found: $apk"; return; }

    ( cd "$APP_DIR" && run make ) || { fail_check "cold-launch" "build (server) failed"; return; }
    ensure_ged
    SERVER_ARGS="--brokered"
    start_server

    local host_ip
    host_ip=$(host_lan_ip)
    if [[ -z "$host_ip" ]]; then
        stop_server
        fail_check "cold-launch" "could not determine host LAN IP for device→stream relay connection"
        return
    fi
    cold_launch_android_device "$PLAYER_ANDROID_PKG" "$apk" "$FORM_FACTOR" "$PLAYER_ANDROID_ACTIVITY" \
        "--es stream_addr ${host_ip}:${STREAM_PORT}" || { stop_server; return; }
    check_startup_flash_android "$ANDROID_SERIAL" "$PLAYER_ANDROID_PKG" "$PLAYER_ANDROID_ACTIVITY" \
        "--es stream_addr ${host_ip}:${STREAM_PORT}" || true
    check_soak_android "$ANDROID_SERIAL" "$PLAYER_ANDROID_PKG" || true
    check_bgfg_android "$ANDROID_SERIAL" "$PLAYER_ANDROID_PKG" "$PLAYER_ANDROID_ACTIVITY" || true
    # 🎯T212: observe the reconnect on the relay (it was a passing WARN that
    # observed nothing). check_reconnect_* kills and replaces the server.
    check_reconnect_android_device_player "$SERVER_PID" "$ANDROID_SERIAL" || true
    SERVER_PID=""
    check_clean_exit_android "$ANDROID_SERIAL" "$PLAYER_ANDROID_PKG"
    # Post-run device power state probe (🎯T33.4): physical Android devices can auto-lock.
    post_run_device_power_probe "$ANDROID_SERIAL"
}

run_debug_dist() {
    case "$PLATFORM" in
        desktop)
            build_desktop_debug || { fail_check "cold-launch" "debug build failed"; return; }
            DESKTOP_BIN="$APP_DIR/bin/$APP_NAME-debug"
            cold_launch_desktop || return
            check_soak_desktop "$LAUNCH_PID" || true
            check_clean_exit_desktop "$LAUNCH_PID"
            LAUNCH_PID=""
            DESKTOP_BIN=""
            ;;
        ios)
            require_cmd xcrun "xcrun not found — Xcode not installed"
            [[ -d "$APP_DIR/ios" ]] || { fail_check "cold-launch" "no ios/ project"; return; }
            build_ios_sim_debug || { fail_check "cold-launch" "make ge/ios failed"; return; }
            local app_path
            app_path=$(find_ios_sim_app_debug)
            [[ -n "$app_path" ]] || { fail_check "cold-launch" "debug .app not found in ios/build/Debug-iphonesimulator"; return; }
            cold_launch_ios_sim "$DEV_APP_ID" "$app_path" "phone" || return
            check_soak_ios_sim "$SIM_UDID" "$DEV_APP_ID" || true
            check_clean_exit_ios_sim "$SIM_UDID" "$DEV_APP_ID"
            ;;
        android)
            require_cmd adb "adb not found"
            [[ -d "$APP_DIR/android" ]] || { fail_check "cold-launch" "no android/ project"; return; }
            build_android_debug || { fail_check "cold-launch" "make ge/android failed"; return; }
            local apk
            apk=$(find_android_apk_debug)
            [[ -f "$apk" ]] || { fail_check "cold-launch" "debug APK not found: $apk"; return; }
            local activity
            activity=$(android_get_activity "$DEV_APP_ID")
            cold_launch_android_emu "$DEV_APP_ID" "$apk" "" "$activity" || return
            check_soak_android "$ANDROID_SERIAL" "$DEV_APP_ID" || true
            check_clean_exit_android "$ANDROID_SERIAL" "$DEV_APP_ID"
            ;;
    esac
}

run_debug_player() {
    case "$PLATFORM" in
        desktop)
            build_player_desktop_debug || { fail_check "cold-launch" "debug build failed"; return; }
            DESKTOP_BIN="$APP_DIR/bin/$APP_NAME-debug"
            ensure_ged
            SERVER_ARGS="--brokered"
            start_server
            cold_launch_player_desktop || { stop_server; DESKTOP_BIN=""; return; }
            check_soak_desktop "$LAUNCH_PID" || true
            check_clean_exit_desktop "$LAUNCH_PID"
            LAUNCH_PID=""
            DESKTOP_BIN=""
            ;;
        ios)
            require_cmd xcrun "xcrun not found — Xcode not installed"
            local ios_proj="$GE_ROOT/tools/ios"
            if [[ ! -d "$ios_proj/build/xcode" ]]; then
                ( cd "$APP_DIR" && run make ge/player-ios ) \
                    || { fail_check "cold-launch" "make ge/player-ios failed"; return; }
            fi
            if ! ( cd "$ios_proj" && run xcodebuild \
                    -project build/xcode/Player.xcodeproj -scheme Player \
                    -configuration Debug -destination "generic/platform=iOS Simulator" \
                    build ); then
                fail_check "cold-launch" "xcodebuild Player (Debug) failed"
                return
            fi
            local app_path
            app_path=$(find "$ios_proj/build" -name "Player.app" \
                -path "*Debug-iphonesimulator*" 2>/dev/null | head -1)
            [[ -n "$app_path" ]] || { fail_check "cold-launch" "Player.app not found in tools/ios/build/Debug-iphonesimulator"; return; }
            build_desktop_debug || { fail_check "cold-launch" "debug server build failed"; return; }
            DESKTOP_BIN="$APP_DIR/bin/$APP_NAME-debug"
            ensure_ged
            SERVER_ARGS="--brokered"
            start_server
            cold_launch_ios_sim "$PLAYER_BUNDLE_ID" "$app_path" "phone" \
                "-stream_addr localhost:$STREAM_PORT" || { stop_server; DESKTOP_BIN=""; return; }
            check_soak_ios_sim "$SIM_UDID" "$PLAYER_BUNDLE_ID" || true
            check_clean_exit_ios_sim "$SIM_UDID" "$PLAYER_BUNDLE_ID"
            DESKTOP_BIN=""
            ;;
        android)
            require_cmd adb "adb not found"
            local android_player_dir="$GE_ROOT/tools/android"
            if ! ( cd "$android_player_dir" && run ./gradlew assembleDebug ); then
                fail_check "cold-launch" "gradle assembleDebug (player) failed"
                return
            fi
            local apk="$android_player_dir/app/build/outputs/apk/debug/app-debug.apk"
            [[ -f "$apk" ]] || { fail_check "cold-launch" "player debug APK not found"; return; }
            build_desktop_debug || { fail_check "cold-launch" "debug server build failed"; return; }
            DESKTOP_BIN="$APP_DIR/bin/$APP_NAME-debug"
            ensure_ged
            SERVER_ARGS="--brokered"
            start_server
            cold_launch_android_emu "$PLAYER_ANDROID_PKG" "$apk" "" "$PLAYER_ANDROID_ACTIVITY" \
                "--es stream_addr 10.0.2.2:$STREAM_PORT" || { stop_server; DESKTOP_BIN=""; return; }
            check_soak_android "$ANDROID_SERIAL" "$PLAYER_ANDROID_PKG" || true
            check_clean_exit_android "$ANDROID_SERIAL" "$PLAYER_ANDROID_PKG"
            DESKTOP_BIN=""
            ;;
    esac
}

# ── Pre-flight: imgdiff ──────────────────────────────────────────────

if [[ ! -x "$APP_DIR/bin/imgdiff" ]]; then
    echo "  … building imgdiff …"
    ( cd "$APP_DIR" && run make ge/imgdiff ) \
        || { echo "FAIL [$CELL]: failed to build imgdiff" >&2; exit 2; }
fi

# ── Dispatch ─────────────────────────────────────────────────────────

case "$CELL" in
    desktop-dist)              run_desktop_dist ;;
    desktop-player)            run_desktop_player ;;
    ios-sim-phone-dist)        run_ios_sim_dist ;;
    ios-sim-phone-player)      run_ios_sim_player ;;
    ios-sim-tablet-dist)       run_ios_sim_dist ;;
    ios-sim-tablet-player)     run_ios_sim_player ;;
    ios-device-phone-dist)     run_ios_device_dist ;;
    ios-device-phone-player)   run_ios_device_player ;;
    ios-device-tablet-dist)    run_ios_device_dist ;;
    ios-device-tablet-player)  run_ios_device_player ;;
    android-emu-phone-dist)    run_android_emu_dist ;;
    android-emu-phone-player)  run_android_emu_player ;;
    android-emu-tablet-dist)   run_android_emu_dist ;;
    android-emu-tablet-player) run_android_emu_player ;;
    android-device-phone-dist)    run_android_device_dist ;;
    android-device-phone-player)  run_android_device_player ;;
    android-device-tablet-dist)   run_android_device_dist ;;
    android-device-tablet-player) run_android_device_player ;;
    desktop-debug-dist)        run_debug_dist ;;
    desktop-debug-player)      run_debug_player ;;
    ios-debug-dist)            run_debug_dist ;;
    ios-debug-player)          run_debug_player ;;
    android-debug-dist)        run_debug_dist ;;
    android-debug-player)      run_debug_player ;;
esac

# ── Final summary ────────────────────────────────────────────────────
# Exit-code legend:
#   0  — all sub-checks passed (including device_power_state if applicable)
#   1  — one or more sub-checks failed
#  50  — all other sub-checks passed but device_power_state was display_off/asleep;
#         soak result is unreliable. Distinct from 1 so CI can report it separately.

echo
pass_count=${#SUBCHECKS_PASSED[@]}
fail_count=${#SUBCHECKS_FAILED[@]}
total=$((pass_count + fail_count))

# Detect whether the only failure is the device-power-state sub-check, which
# means the cell logic passed but the device fell asleep during the soak.
device_asleep=0
if [[ $fail_count -eq 1 && "${SUBCHECKS_FAILED[*]-}" == "device-power-state" ]]; then
    device_asleep=1
fi

echo "── $CELL: $pass_count/$total passed ──"
if [[ $fail_count -gt 0 ]]; then
    if [[ $device_asleep -eq 1 ]]; then
        echo "  Failed: ${SUBCHECKS_FAILED[*]-}  (device fell asleep — soak unreliable; exit $DEVICE_ASLEEP_EXIT)"
    else
        echo "  Failed: ${SUBCHECKS_FAILED[*]-}"
    fi
    echo "  Artifacts: $ARTIFACTS"
    if [[ $device_asleep -eq 1 ]]; then
        exit "$DEVICE_ASLEEP_EXIT"
    fi
    exit 1
fi
echo "  Artifacts: $ARTIFACTS"
exit 0
