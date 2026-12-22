#!/usr/bin/env bash
#
# Smoke test for ge mobile/desktop deployments.
#
# Verifies that the full stack is healthy before asking a human to check
# visual output. Designed to be called by Claude Code after building and
# deploying to a device/simulator. Uses the spyder CLI for all device-side
# operations (discovery, install, launch, log retrieval).
#
# Usage:
#   ge/tools/smoke-test.sh [options]
#
# Options:
#   --device <selector>  Target device. Accepts any spyder selector:
#                          - An inventory alias:  Pippa
#                          - A selector predicate: platform=ios-sim,model=ipad
#                          - A raw UDID/serial
#                        Omit to use the sole connected device (errors if
#                        multiple are present).
#   --install <path>    Build artifact to deploy before testing. Performs an
#                       atomic terminate → install → launch → verify-pid via
#                       `spyder deploy`. Without --install, the script checks
#                       passively (is the app installed? is it running?).
#                         iOS:     path to .app bundle
#                         Android: path to .apk file
#   --bundle-id <id>    App bundle identifier / package name. With --install it
#                       is read from the artifact; a --bundle-id that disagrees
#                       fails. Required without --install.
#   --store-id <id>     The game's store id (default: APP_ID from ./Makefile).
#                       --install refuses an artifact with this id, and any
#                       device-built iOS .app without a .dev id: a store-id
#                       build would replace the Play / App Store app on the
#                       device (🎯T252). Install a dev build instead
#                       (`make ge/android`, `make ge/ios-device`).
#   --stream-port <port>   stream-relay port (spyder serve; default: 3030)
#   --timeout <secs>    Max seconds to wait for player connection (default: 15)
#   --server-pid <pid>  Game server PID to verify is running
#   --platform <p>      Retained for backwards compatibility; ignored. Device
#                       discovery is now handled by spyder regardless of
#                       platform type.
#
# Exit codes:
#   0  All checks passed
#   1  One or more checks failed (details in output)
#
# Spyder exit codes used for branching:
#   10  daemon-unreachable
#   11  device-not-found
#   12  device-not-connected
#   20  app-not-installed
#   21  install-failed
#   22  launch-failed
#   24  pid-verification-failed
#   30  timeout
#   40  trust-not-granted
#   41  developer-mode-disabled
#   42  device-locked

set -euo pipefail

# Defaults
DEVICE=""
INSTALL=""
BUNDLE_ID=""
STORE_ID=""
STREAM_PORT=3030
TIMEOUT=15
SERVER_PID=""
PLATFORM=""  # accepted but ignored; kept for backwards compat

# Parse arguments
while [[ $# -gt 0 ]]; do
    case "$1" in
        --device)      DEVICE="$2"; shift 2 ;;
        --install)     INSTALL="$2"; shift 2 ;;
        --bundle-id)   BUNDLE_ID="$2"; shift 2 ;;
        --package)     BUNDLE_ID="$2"; shift 2 ;;  # Android alias
        --store-id)    STORE_ID="$2"; shift 2 ;;
        --stream-port)    STREAM_PORT="$2"; shift 2 ;;
        --timeout)     TIMEOUT="$2"; shift 2 ;;
        --server-pid)  SERVER_PID="$2"; shift 2 ;;
        --platform)    PLATFORM="$2"; shift 2 ;;  # accepted, ignored
        -h|--help)
            sed -n '2,/^$/{ s/^# \{0,1\}//; p; }' "$0"
            exit 0
            ;;
        *) echo "Unknown option: $1"; exit 1 ;;
    esac
done

# ── Output helpers ──────────────────────────────────────────────────

PASS=0
FAIL=0
WARN=0

pass() { echo "  PASS  $1"; PASS=$((PASS + 1)); }
fail() { echo "  FAIL  $1"; FAIL=$((FAIL + 1)); }
warn() { echo "  WARN  $1"; WARN=$((WARN + 1)); }
info() { echo "  ....  $1"; }

# ── Spyder availability check ───────────────────────────────────────

if ! command -v spyder &>/dev/null; then
    echo "Error: spyder CLI not found in PATH"
    echo "Install spyder from https://github.com/marcelocantos/spyder"
    exit 1
fi

# ── Identity of what we install (🎯T252) ─────────────────────────────

# Print the app id baked into a .apk or .app. Read from the artifact, never
# from a variable, so a mislabelled build cannot slip through.
artifact_bundle_id() {
    local artifact="$1"
    case "$artifact" in
        *.apk)
            local sdk="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-$HOME/Library/Android/sdk}}"
            local aapt2="" candidate
            for candidate in "$sdk"/build-tools/*/aapt2; do
                [[ -x "$candidate" ]] && aapt2="$candidate"   # glob sorts; keep the newest
            done
            [[ -n "$aapt2" ]] || aapt2=$(command -v aapt2 || true)
            [[ -n "$aapt2" ]] || return 1
            "$aapt2" dump badging "$artifact" 2>/dev/null \
                | sed -nE "s/^package: name='([^']+)'.*/\1/p" | head -1
            ;;
        *.app|*.app/)
            /usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "${artifact%/}/Info.plist" 2>/dev/null
            ;;
        *) return 1 ;;
    esac
}

if [[ -n "$INSTALL" ]]; then
    if [[ ! -e "$INSTALL" ]]; then
        echo "Error: build artifact not found: $INSTALL"
        exit 1
    fi
    ARTIFACT_ID=$(artifact_bundle_id "$INSTALL" || true)
    if [[ -z "$ARTIFACT_ID" ]]; then
        echo "Error: cannot read the app id from $INSTALL (need a .apk with aapt2, or a .app)"
        exit 1
    fi
    if [[ -z "$STORE_ID" && -f Makefile ]]; then
        STORE_ID=$(sed -nE 's/^[[:space:]]*APP_ID[[:space:]]*:?=[[:space:]]*([^[:space:]#]+).*/\1/p' Makefile | head -1)
    fi
    ARTIFACT_PLATFORM=""
    if [[ "$INSTALL" == *.app || "$INSTALL" == *.app/ ]]; then
        ARTIFACT_PLATFORM=$(/usr/libexec/PlistBuddy -c 'Print :DTPlatformName' "${INSTALL%/}/Info.plist" 2>/dev/null || true)
    fi
    if [[ ( -n "$STORE_ID" && "$ARTIFACT_ID" == "$STORE_ID" ) \
          || ( "$ARTIFACT_PLATFORM" == "iphoneos" && "$ARTIFACT_ID" != *.dev ) ]]; then
        echo "Error: $INSTALL has the store id '$ARTIFACT_ID'; installing it would replace the"
        echo "       Play / App Store app on the device. Install a dev build instead:"
        echo "       make ge/android (debug APK) or make ge/ios-device (development-signed .app)."
        exit 1
    fi
    if [[ -n "$BUNDLE_ID" && "$BUNDLE_ID" != "$ARTIFACT_ID" ]]; then
        echo "Error: --bundle-id '$BUNDLE_ID' does not match the artifact's id '$ARTIFACT_ID'."
        echo "       A dev build is '<store id>.dev'; pass that, or omit --bundle-id."
        exit 1
    fi
    BUNDLE_ID="$ARTIFACT_ID"
elif [[ -z "$BUNDLE_ID" ]]; then
    echo "Error: --bundle-id is required without --install"
    exit 1
fi

# ── Check: stream relay reachable ────────────────────────────────────────────

check_stream_relay() {
    echo "── stream relay / spyder (port $STREAM_PORT) ──"

    # Is anything listening on the port?
    if ! lsof -iTCP:"$STREAM_PORT" -sTCP:LISTEN -P -n >/dev/null 2>&1; then
        fail "Nothing listening on port $STREAM_PORT — is spyder serve running?"
        return
    fi
    pass "Port $STREAM_PORT is listening"

    # Spyder stream relay: GET /stream/servers (JSON list of connected servers).
    local response
    if ! response=$(curl -sf --max-time 3 "http://127.0.0.1:$STREAM_PORT/stream/servers" 2>/dev/null); then
        fail "spyder /stream/servers unreachable (curl failed) — is this spyder, not something else?"
        return
    fi
    pass "spyder /stream/servers responded"

    local count
    count=$(echo "$response" | jq -r '(.servers // []) | length' 2>/dev/null || echo 0)

    if [[ "$count" -gt 0 ]]; then
        pass "Game server(s) registered with stream relay ($count)"
    else
        fail "No game server registered with stream relay (empty /stream/servers)"
    fi

    info "Servers:"
    echo "$response" | jq -r '
        (.servers // [])[]? |
        "  ....  Server: \(.name // "unknown") sessions=\(.sessions // 0)"
    ' 2>/dev/null || true
}

# ── Check: game server process ──────────────────────────────────────

check_server() {
    echo "── Game server ──"

    if [[ -n "$SERVER_PID" ]]; then
        if kill -0 "$SERVER_PID" 2>/dev/null; then
            pass "Server process $SERVER_PID is running"
        else
            fail "Server process $SERVER_PID is not running"
        fi
    else
        info "No --server-pid given, skipping process check"
    fi
}

# ── Check: device reachable via spyder ─────────────────────────────
#
# Uses `spyder devices --json` to list all known devices, then resolves
# DEVICE (if given) via `spyder resolve`. Branches on spyder exit codes:
#   11  device-not-found
#   12  device-not-connected
#   10  daemon-unreachable

RESOLVED_DEVICE=""  # canonical alias or selector to pass to subsequent spyder calls

check_device() {
    echo "── Device ──"

    if [[ -z "$DEVICE" ]]; then
        # No selector — require exactly one connected device
        local devices_json rc=0
        devices_json=$(spyder devices --json 2>/dev/null) || rc=$?
        case $rc in
            0) ;;
            10)
                fail "spyder daemon unreachable — is spyder serve running?"
                return
                ;;
            *)
                fail "spyder devices failed (exit $rc)"
                return
                ;;
        esac

        local count
        count=$(echo "$devices_json" | jq 'if type == "array" then length else (.devices // [] | length) end' 2>/dev/null || echo 0)

        if [[ "$count" -eq 0 ]]; then
            fail "No devices known to spyder"
            return
        elif [[ "$count" -gt 1 ]]; then
            fail "Multiple devices known — specify --device <selector>:"
            echo "$devices_json" | jq -r '
                (if type == "array" then . else .devices end) // [] |
                .[] | "  ....  \(.name) — \(.model // "unknown") (\(.uuid)) [\(.platform)]"
            ' 2>/dev/null || true
            return
        fi

        # Exactly one device
        local device_name device_uuid
        device_name=$(echo "$devices_json" | jq -r '(if type == "array" then . else .devices end)[0].name' 2>/dev/null)
        device_uuid=$(echo "$devices_json" | jq -r '(if type == "array" then . else .devices end)[0].uuid' 2>/dev/null)
        info "$device_name ($device_uuid)"
        RESOLVED_DEVICE="$device_name"
        pass "Device found: $device_name"
        return
    fi

    # Selector given — try to resolve it
    local resolve_out rc=0
    resolve_out=$(spyder resolve "$DEVICE" 2>&1) || rc=$?
    case $rc in
        0)
            local alias
            alias=$(echo "$resolve_out" | jq -r '.alias // empty' 2>/dev/null || echo "$DEVICE")
            RESOLVED_DEVICE="${alias:-$DEVICE}"
            info "Resolved '$DEVICE' → $RESOLVED_DEVICE"
            pass "Device '$DEVICE' found"
            ;;
        10)
            fail "spyder daemon unreachable — is spyder serve running?"
            ;;
        11)
            fail "Device '$DEVICE' not found in spyder inventory"
            # List available devices to help the user
            local devices_json
            devices_json=$(spyder devices --json 2>/dev/null) || true
            if [[ -n "$devices_json" ]]; then
                echo "$devices_json" | jq -r '
                    (if type == "array" then . else .devices end) // [] |
                    .[] | "  ....  \(.name) — \(.model // "unknown") (\(.uuid)) [\(.platform)]"
                ' 2>/dev/null || true
            fi
            ;;
        12)
            fail "Device '$DEVICE' is known but not connected"
            ;;
        *)
            # 🎯T212: any other exit code means resolve did not answer. The old
            # code used the selector as-is and passed "Device selector set",
            # which observed nothing about the device.
            fail "spyder resolve '$DEVICE' exited $rc (expected 0, 10, 11 or 12): $resolve_out"
            ;;
    esac
}

# ── Check: app deployed and running ────────────────────────────────
#
# With --install:  `spyder deploy <device> <path>` (atomic terminate→install→
#                  launch→verify-pid). Branches on exit codes 20–24, 30, 40–42.
# Without --install: `spyder list-apps` to confirm installation, then
#                    `spyder device-state` for foreground app check.

check_app() {
    echo "── App ($BUNDLE_ID) ──"

    if [[ -z "$RESOLVED_DEVICE" ]]; then
        fail "No device resolved — cannot check app"
        return
    fi

    if [[ -n "$INSTALL" ]]; then
        if [[ ! -e "$INSTALL" ]]; then
            fail "Build artifact not found: $INSTALL"
            return
        fi

        info "Deploying $INSTALL to $RESOLVED_DEVICE..."
        local deploy_out rc=0
        deploy_out=$(spyder deploy "$RESOLVED_DEVICE" "$INSTALL" --bundle-id "$BUNDLE_ID" 2>&1) || rc=$?
        case $rc in
            0)
                local pid
                pid=$(echo "$deploy_out" | jq -r '.pid // empty' 2>/dev/null || true)
                # 🎯T212: deploy's contract is install→launch→VERIFY PID. Exit 0
                # with no pid is a deploy that did not verify the app is running.
                if [[ -n "$pid" ]]; then
                    pass "App deployed and launched (pid $pid)"
                else
                    fail "spyder deploy exited 0 but reported no pid — launch not verified: $deploy_out"
                fi
                ;;
            10) fail "spyder daemon unreachable during deploy" ;;
            11) fail "Device '$RESOLVED_DEVICE' not found during deploy" ;;
            12) fail "Device '$RESOLVED_DEVICE' not connected during deploy" ;;
            20) fail "App not installed after deploy (bundle id mismatch?)" ;;
            21) fail "Install failed — check signing/profile (spyder exit 21)" ;;
            22) fail "Launch failed after install (spyder exit 22)" ;;
            24) fail "PID verification failed — app may have crashed at startup (spyder exit 24)" ;;
            30) fail "Deploy timed out (spyder exit 30)" ;;
            40) fail "Trust not granted — accept the pairing dialog on the device (spyder exit 40)" ;;
            41) fail "Developer Mode is disabled on the device (spyder exit 41)" ;;
            42) fail "Device is locked — unlock it and retry (spyder exit 42)" ;;
            *)  fail "Deploy failed (spyder exit $rc): $deploy_out" ;;
        esac
        return
    fi

    # Passive check: confirm the app is installed
    local apps_out rc=0
    apps_out=$(spyder list-apps "$RESOLVED_DEVICE" --json 2>&1) || rc=$?
    case $rc in
        0)
            local installed
            installed=$(echo "$apps_out" | jq --arg b "$BUNDLE_ID" \
                'map(select(.bundle_id == $b)) | length' 2>/dev/null || echo 0)
            if [[ "$installed" -gt 0 ]]; then
                pass "App is installed"
            else
                fail "App ($BUNDLE_ID) not installed on device"
                return
            fi
            ;;
        10) fail "spyder daemon unreachable when checking app list"; return ;;
        11) fail "Device not found when checking app list"; return ;;
        12) fail "Device not connected when checking app list"; return ;;
        40) fail "Trust not granted — accept pairing dialog (spyder exit 40)"; return ;;
        41) fail "Developer Mode disabled (spyder exit 41)"; return ;;
        42) fail "Device locked (spyder exit 42)"; return ;;
        *)
            # 🎯T212: the probe did not run; that is a failure, not a warning.
            fail "Could not list apps (spyder list-apps exit $rc): $apps_out"
            return
            ;;
    esac

    # Passive check: foreground app via device-state
    local state_out state_rc=0
    state_out=$(spyder device-state "$RESOLVED_DEVICE" --json 2>&1) || state_rc=$?
    if [[ $state_rc -eq 0 ]]; then
        local fg_app
        fg_app=$(echo "$state_out" | jq -r '.foreground_app // empty' 2>/dev/null || true)
        if [[ -n "$fg_app" ]]; then
            if [[ "$fg_app" == *"$BUNDLE_ID"* ]]; then
                pass "App is in the foreground ($fg_app)"
            else
                fail "Foreground app is '$fg_app', expected '$BUNDLE_ID'"
            fi
        else
            # 🎯T212: no foreground observation was made.
            fail "device-state reported no foreground app — cannot confirm '$BUNDLE_ID' is running"
        fi
    else
        fail "device-state unavailable (spyder exit $state_rc) — cannot confirm '$BUNDLE_ID' is running"
    fi
}

# ── Check: player connection (wait with timeout) ───────────────────

check_player_connection() {
    echo "── Player connection ──"

    local elapsed=0
    local interval=2

    while [[ $elapsed -lt $TIMEOUT ]]; do
        local response
        response=$(curl -sf --max-time 2 "http://localhost:$STREAM_PORT/stream/servers" 2>/dev/null) || {
            sleep "$interval"
            elapsed=$((elapsed + interval))
            continue
        }

        local sessions
        sessions=$(echo "$response" | jq -r '[(.servers // [])[].sessions // 0] | add // 0' 2>/dev/null || echo 0)

        if [[ "$sessions" -gt 0 ]]; then
            pass "Player connected ($sessions active session(s))"
            return
        fi

        sleep "$interval"
        elapsed=$((elapsed + interval))
    done

    fail "No player connected after ${TIMEOUT}s — check player logs"
}

# ── Check: player-side logs for errors ──────────────────────────────
#
# Uses `spyder log <device>` for mobile devices; scans DiagnosticReports
# for crash files on iOS (crash reports are written locally by Xcode/iOS).
# Desktop logs go to stderr — nothing to check programmatically.

check_player_logs() {
    echo "── Player logs (recent errors) ──"

    if [[ -z "$RESOLVED_DEVICE" ]] || [[ "$PLATFORM" == "desktop" ]]; then
        if [[ "$PLATFORM" == "desktop" ]]; then
            info "Desktop player logs go to stderr — check the terminal"
        else
            info "No device resolved — skipping log check"
        fi
        return
    fi

    # Use spyder log to retrieve recent device logs filtered to error level.
    #
    # 🎯T212: every path that did not read the device's logs FAILS. This
    # check used to skip on exit 10/11/12, and on any other error fall back to
    # scanning this Mac's ~/Library/Logs/DiagnosticReports — which never holds a
    # physical device's crashes — and print "No recent crash reports".
    local log_out rc=0
    log_out=$(spyder log "$RESOLVED_DEVICE" --process "$BUNDLE_ID" --json 2>/dev/null) || rc=$?
    case $rc in
        0)
            # The payload must be JSON (a list of entries). jq failing on it
            # means we read nothing.
            if ! echo "$log_out" | jq -e 'type == "array"' >/dev/null 2>&1; then
                fail "spyder log payload is not a JSON list — device logs not read: ${log_out:0:120}"
                return
            fi
            local errors
            errors=$(echo "$log_out" | jq -r \
                '[.[] | select(.level? and (.level | test("error|fatal|crash"; "i")))] | .[-5:] | .[].message') \
                || { fail "could not parse spyder log entries"; return; }
            if [[ -n "$errors" ]]; then
                fail "Errors in device logs:"
                while IFS= read -r line; do
                    info "  $line"
                done <<< "$errors"
            else
                pass "No recent errors in device logs"
            fi
            ;;
        10) fail "spyder daemon unreachable — device logs not read" ;;
        11) fail "Device not found — device logs not read" ;;
        12) fail "Device not connected — device logs not read" ;;
        *)  fail "spyder log failed (exit $rc) — device logs not read" ;;
    esac
}

# ── Run checks ──────────────────────────────────────────────────────

echo "ge smoke test${DEVICE:+ — device: $DEVICE}"
echo

check_stream_relay
check_server

if [[ "$PLATFORM" == "desktop" ]]; then
    info "Desktop player — no device checks needed"
else
    check_device
    check_app
fi

check_player_connection
check_player_logs

# ── Summary ─────────────────────────────────────────────────────────

echo
echo "── Summary ──"
echo "  $PASS passed, $FAIL failed, $WARN warnings"

if [[ $FAIL -gt 0 ]]; then
    echo
    echo "Fix the failures above before asking the user about visual output."
    exit 1
fi

if [[ $WARN -gt 0 ]]; then
    echo
    echo "Warnings present — investigate if visual output is unexpected."
fi

echo
echo "All critical checks passed. If visual verification is still needed,"
echo "ask the user what they see — but state what you already verified."
exit 0
