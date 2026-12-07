#!/usr/bin/env bash
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
#
# 🎯T128.6 proof that running stream-server processes are fully headless:
# for each pid,
#   1. no GPU user client — no AGX / IOGPU / IOAccelerator / IOSurface /
#      framebuffer IOUserClient whose creator is the pid (ioreg);
#   2. no window, hidden or visible (window_owners, CGWindowList);
#   3. no GPU memory — no IOAccelerator / IOSurface regions (vmmap);
#   4. no Metal on any thread — a `sample` of the process contains no
#      Metal / CAMetalLayer / nextDrawable / AGX / IOGPU frame.
# Run it while the servers stream to a glass. Evidence (ioreg rows, vmmap
# summary, sample) is written under the output directory.
#
#   check.sh -w <window_owners binary> -o <evidence dir> [-s seconds] <pid>...
#
# Exit status: 0 when every pid passes every check, 1 otherwise, 2 on usage.
set -euo pipefail

usage() {
    echo "usage: $0 -w <window_owners> -o <evidence dir> [-s seconds] <pid>..." >&2
    exit 2
}

owners=""; out=""; secs=5
while getopts "w:o:s:" opt; do
    case "$opt" in
        w) owners="$OPTARG" ;;
        o) out="$OPTARG" ;;
        s) secs="$OPTARG" ;;
        *) usage ;;
    esac
done
shift $((OPTIND - 1))
[[ -n "$owners" && -n "$out" && $# -gt 0 ]] || usage
[[ -x "$owners" ]] || { echo "check.sh: $owners is not executable" >&2; exit 2; }
mkdir -p "$out"

gpu_classes='AGX|IOGPU|IOAccel|IOSurface|Framebuffer|AppleParavirt'
gpu_frames='Metal|MTL[A-Z]|nextDrawable|CAMetalLayer|AGX|IOGPU|IOAccel'

# All IOUserClients on the machine as "<pid> <class>" rows, read once.
clients="$out/ioreg-clients.txt"
ioreg -l -w0 | LC_ALL=C awk '
    /<class [A-Za-z0-9_]+,/ { match($0, /<class [A-Za-z0-9_]+,/); cls = substr($0, RSTART + 7, RLENGTH - 8) }
    /"IOUserClientCreator" = "pid / { match($0, /"pid [0-9]+,/); print substr($0, RSTART + 5, RLENGTH - 6), cls }
' > "$clients"

fail=0
for pid in "$@"; do
    [[ "$pid" =~ ^[0-9]+$ ]] || { echo "check.sh: bad pid '$pid'" >&2; exit 2; }
    if ! cmd=$(ps -o command= -p "$pid"); then
        echo "FAIL pid $pid: not running"
        fail=1
        continue
    fi
    echo "== pid $pid: $cmd"

    mine=$(LC_ALL=C awk -v p="$pid" '$1 == p { print $2 }' "$clients" | sort | uniq -c)
    gpu=$(printf '%s\n' "$mine" | LC_ALL=C grep -E "$gpu_classes" || true)
    echo "   user clients: $(printf '%s' "$mine" | tr -s ' \n' ' ')"
    if [[ -n "$gpu" ]]; then
        echo "FAIL pid $pid: GPU user clients: $(printf '%s' "$gpu" | tr -s ' \n' ' ')"
        fail=1
    else
        echo "PASS pid $pid: no GPU user clients"
    fi

    wrc=0
    wins=$("$owners" "$pid") || wrc=$?
    if [[ $wrc -eq 0 ]]; then
        echo "PASS pid $pid: owns no windows ($wins)"
    else
        echo "FAIL pid $pid: window_owners exit $wrc ($wins)"
        fail=1
    fi

    vmmap -summary "$pid" > "$out/vmmap-$pid.txt" 2>&1 || true
    regions=$(LC_ALL=C grep -E '^(IOAccelerator|IOSurface)' "$out/vmmap-$pid.txt" || true)
    if [[ -n "$regions" ]]; then
        echo "FAIL pid $pid: GPU memory regions: $(printf '%s' "$regions" | awk '{print $1}' | tr '\n' ' ')"
        fail=1
    else
        echo "PASS pid $pid: no IOAccelerator / IOSurface memory regions"
    fi

    sample "$pid" "$secs" -file "$out/sample-$pid.txt" > /dev/null 2>&1 || true
    if [[ ! -s "$out/sample-$pid.txt" ]]; then
        echo "FAIL pid $pid: sample produced nothing"
        fail=1
    else
        # Stack frames only: the Binary Images list names every linked
        # framework (Metal included) whether or not it ever runs.
        hits=$(LC_ALL=C awk '/^Binary Images:/ { exit } { print }' "$out/sample-$pid.txt" |
               LC_ALL=C grep -c -E "$gpu_frames" || true)
        if [[ "$hits" -ne 0 ]]; then
            echo "FAIL pid $pid: $hits sample lines in Metal / GPU code ($out/sample-$pid.txt)"
            fail=1
        else
            echo "PASS pid $pid: ${secs}s sample has no Metal / nextDrawable / GPU frames"
        fi
    fi
done
exit "$fail"
