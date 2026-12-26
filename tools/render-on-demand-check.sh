#!/usr/bin/env bash
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
#
# 🎯T131.5 Render-on-demand verification.
#
# Proves that a render-on-demand consumer (sample/tiltbuggy with
# GE_RENDER_ON_DEMAND=1) stops presenting frames when its scene goes static, and
# resumes on input. The buggy is a box2d body that sleeps when settled; the
# box2d-awake render trigger then lets the run loop idle on its event source at
# ~0% CPU (Context::framesPresented() stops advancing), and a tilt / touch wakes
# it again.
#
# 🎯T212: both arms fail closed — an arm that did not observe what it names
# exits non-zero.
#
# Two backends:
#   desktop  — launch bin/tiltbuggy locally; assert the render loop goes idle
#              (no new render ticks over a window) and CPU drops to ~0%. This is
#              the portable, hardware-free check this script runs by default.
#   <device> — a spyder selector (e.g. platform=ios, model=ipad, or an inventory
#              alias). Deploys the app with GE_RENDER_ON_DEMAND=1, reads
#              frames_presented via `spyder app_perf_get` across a settle window
#              (assert flat), injects input via `spyder app_input` (assert it
#              advances), then quits. Requires `spyder serve` and a connected
#              device — the iOS/Android arms of the T131.5 matrix.
#
# Usage:
#   tools/render-on-demand-check.sh                 # desktop (default)
#   tools/render-on-demand-check.sh --device Jevons # a spyder-managed device
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SAMPLE="$ROOT/sample/tiltbuggy"
DEVICE=""
STARTUP_TIMEOUT_S=30
SETTLE_S=2
WINDOW_S=3

# Script-scope so the EXIT trap can clean up regardless of where we are.
APP_PID=""
APP_LOG=""
cleanup() {
    [[ -n "$APP_PID" ]] && kill "$APP_PID" 2>/dev/null || true
    [[ -n "$APP_LOG" ]] && rm -f "$APP_LOG" || true
}
trap cleanup EXIT

while [[ $# -gt 0 ]]; do
    case "$1" in
        --device) DEVICE="$2"; shift 2 ;;
        --settle) SETTLE_S="$2"; shift 2 ;;
        --window) WINDOW_S="$2"; shift 2 ;;
        *) echo "unknown arg: $1" >&2; exit 2 ;;
    esac
done

# ── desktop: idle = no new render ticks + ~0% CPU ──────────────────
desktop_check() {
    local app="$SAMPLE/bin/tiltbuggy"
    [[ -x "$app" ]] || { echo "FAIL: $app not built (run: cd sample/tiltbuggy && make)"; exit 1; }

    APP_LOG="$(mktemp)"
    GE_RENDER_ON_DEMAND=1 "$app" >"$APP_LOG" 2>&1 &
    APP_PID=$!
    local log="$APP_LOG" pid="$APP_PID"

    # Startup and settling are separate. Under load the child may not have
    # started by the time a fixed settle interval elapses.
    local startup_deadline=$((SECONDS + STARTUP_TIMEOUT_S))
    until grep -q 'render-on-demand ON' "$log"; do
        if ! kill -0 "$pid" 2>/dev/null; then
            echo "FAIL: app exited before entering render-on-demand mode — see log:"
            tail -5 "$log"
            exit 1
        fi
        if (( SECONDS >= startup_deadline )); then
            echo "FAIL: app did not enter render-on-demand mode within ${STARTUP_TIMEOUT_S}s — see log:"
            tail -5 "$log"
            exit 1
        fi
        sleep 0.1
    done

    sleep "$SETTLE_S"                                  # let the buggy settle to sleep
    if ! ps -p "$pid" >/dev/null 2>&1; then
        echo "FAIL: app exited during settle — see log:"; tail -5 "$log"; exit 1
    fi

    # tiltbuggy logs a 'tick:' line every 60 *rendered* frames; while idle the
    # game thread isn't stepping, so the count must not move across the window.
    local before after cpu
    before=$(grep -c 'tick:' "$log" || true)
    sleep "$WINDOW_S"
    after=$(grep -c 'tick:' "$log" || true)
    cpu=$(ps -o %cpu= -p "$pid" 2>/dev/null | tr -d ' ') || cpu=""

    echo "desktop: render ticks ${before}→${after} over ${WINDOW_S}s idle window; cpu=${cpu:-?}%"
    # 🎯T212: "no tick: line" means the idle observation is vacuous — 0 == 0
    # holds for an app that never rendered, or whose tick log was renamed.
    if [[ "$after" -eq 0 ]]; then
        echo "FAIL: no 'tick:' line in the log — nothing was observed, so 'flat' proves nothing"; exit 1
    fi
    if [[ "$before" != "$after" ]]; then
        echo "FAIL: render loop kept presenting while static (not idle)"; exit 1
    fi
    # 🎯T212: the 15% line is a failure, not a warning, and an unreadable CPU
    # reading is a failure too (it used to default to 0).
    if [[ -z "$cpu" ]]; then
        echo "FAIL: could not read the app's CPU usage (ps)"; exit 1
    fi
    if awk "BEGIN{exit !(${cpu} > 15)}" 2>/dev/null; then
        echo "FAIL: idle CPU ${cpu}% exceeds 15% — the loop is not idle"; exit 1
    fi
    echo "PASS: static screen idled (presents flat, ~0% CPU)"
}

# ── device: frames_presented flat then resumes, via spyder ─────────
#
# 🎯T212. The app must already be running on the device with
# GE_RENDER_ON_DEMAND=1 and its app-channel connected to spyder (launch it with
# `app_spawn(device, bundle_id, env={GE_RENDER_ON_DEMAND: "1"})`). Then:
#   1. sample frames_presented, wait --settle, sample again, wait --window,
#      sample a third time: the last two samples must be EQUAL (idle);
#   2. tap the screen (OS-level, `spyder input-tap`), wait, sample again:
#      the counter must have ADVANCED past the idle value.
# Every `spyder app-perf-get` that fails, or reports no frames_presented,
# fails the check. This arm used to print instructions and `exit 0`.
DEVICE_TAP_X="${DEVICE_TAP_X:-200}"
DEVICE_TAP_Y="${DEVICE_TAP_Y:-400}"
WAKE_S="${WAKE_S:-2}"

# Prints the latest frames_presented value from `spyder app-perf-get --json`,
# or returns non-zero when the call fails or no such counter is reported.
sample_frames_presented() {
    local raw
    raw=$(spyder app-perf-get --json 2>/dev/null) || return 1
    python3 -c "
import json, sys
latest = None
def walk(o):
    global latest
    if isinstance(o, dict):
        if 'frames_presented' in o and isinstance(o['frames_presented'], (int, float)):
            latest = o['frames_presented']
        if o.get('name') == 'frames_presented' and isinstance(o.get('value'), (int, float)):
            latest = o['value']
        for v in o.values():
            walk(v)
    elif isinstance(o, list):
        for v in o:
            walk(v)
walk(json.loads(sys.stdin.read()))
if latest is None:
    sys.exit(1)
print(int(latest))
" <<< "$raw" 2>/dev/null
}

device_check() {
    command -v spyder >/dev/null || { echo "FAIL: spyder not on PATH (needed for --device)"; exit 1; }

    local first idle_a idle_b woke
    first=$(sample_frames_presented) \
        || { echo "FAIL: could not sample frames_presented (spyder app-perf-get failed or reported no counter)"; exit 1; }
    sleep "$SETTLE_S"
    idle_a=$(sample_frames_presented) \
        || { echo "FAIL: could not sample frames_presented after settle"; exit 1; }
    sleep "$WINDOW_S"
    idle_b=$(sample_frames_presented) \
        || { echo "FAIL: could not sample frames_presented after idle window"; exit 1; }
    echo "device: frames_presented ${first} → ${idle_a} → ${idle_b} (idle window ${WINDOW_S}s)"
    if [[ "$idle_a" != "$idle_b" ]]; then
        echo "FAIL: frames_presented advanced while the screen was static (${idle_a}→${idle_b})"; exit 1
    fi

    spyder input-tap "$DEVICE" --x "$DEVICE_TAP_X" --y "$DEVICE_TAP_Y" >/dev/null 2>&1 \
        || { echo "FAIL: input-tap failed — cannot test that input resumes rendering"; exit 1; }
    sleep "$WAKE_S"
    woke=$(sample_frames_presented) \
        || { echo "FAIL: could not sample frames_presented after input"; exit 1; }
    echo "device: frames_presented after input ${woke} (idle was ${idle_b})"
    if [[ "$woke" -le "$idle_b" ]]; then
        echo "FAIL: frames_presented did not advance after input (${idle_b}→${woke})"; exit 1
    fi
    echo "PASS: device idled (frames_presented flat) and resumed on input"
}

if [[ -n "$DEVICE" ]]; then device_check; else desktop_check; fi
