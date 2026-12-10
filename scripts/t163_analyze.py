#!/usr/bin/env python3
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""Analysis half of scripts/t163-oracle (🎯T163, hardened by 🎯T210).

Usage: scripts/t163_analyze.py <evidence-dir>

Writes <evidence-dir>/summary.json and exits 0 only when two child traces
show opposite worlds, both fed, survivor independent, two children spawned.

🎯T210: a trace with more than MAX_TORN_LINES unparseable JSON lines fails
the oracle (the same cap scripts/t156_compare.py applies). Before, every
unparseable line was skipped silently, so a trace of garbage looked like a
trace with no sensor events — or, worse, a trace whose parseable lines
happened to satisfy the checks.
"""
import glob, json, sys

MAX_TORN_LINES = 2  # teardown can tear the final line of a trace

ev = sys.argv[1]

class TornTrace(Exception):
    pass

def load(path):
    sensors, tilts, torn = [], [], 0
    with open(path) as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            try:
                j = json.loads(line)
            except json.JSONDecodeError:
                torn += 1
                continue
            if j["k"] == "sensor":
                sensors.append(j)
            elif j["k"] == "tilt":
                tilts.append(j)
    if torn > MAX_TORN_LINES:
        raise TornTrace(f"{path}: {torn} unparseable lines (max {MAX_TORN_LINES})")
    return sensors, tilts

traces = sorted(glob.glob(f"{ev}/s[0-9]*.trace"))
r = {"child_traces": [t.split("/")[-1] for t in traces]}
ok = len(traces) == 2
r["two_children"] = ok

if ok:
    worlds = []
    r["torn_trace_errors"] = []
    for t in traces:
        try:
            sensors, _ = load(t)
        except TornTrace as e:
            print(f"FAIL: {e}", file=sys.stderr)
            r["torn_trace_errors"].append(str(e))
            sensors = []
        gxs = [s["gx"] for s in sensors if abs(s["gx"]) > 1.0]
        worlds.append({
            "trace": t.split("/")[-1],
            "sensor_events": len(sensors),
            "dominant_gx": (sorted(gxs)[len(gxs)//2] if gxs else 0.0),
            "last_t_ms": sensors[-1]["t_ms"] if sensors else 0,
        })
    r["worlds"] = worlds
    signs = sorted(w["dominant_gx"] for w in worlds)
    # The trace records RAW sensor samples at the game boundary (±3.0);
    # the gravity gain is applied inside the game. Opposite dominant signs
    # prove two independent worlds fed by their own glasses.
    r["opposite_worlds"] = bool(signs[0] < -2.0 and signs[1] > 2.0)
    ok = ok and r["opposite_worlds"]
    ok = ok and not r["torn_trace_errors"]
    r["both_fed"] = all(w["sensor_events"] >= 3 for w in worlds)
    ok = ok and r["both_fed"]
    # Survivor independence: the long-lived world's trace extends well past
    # the short one's end (B exits ~5 s before A).
    ts = sorted(w["last_t_ms"] for w in worlds)
    r["survivor_outlived_ms"] = ts[1] - ts[0]
    r["survivor_independent"] = r["survivor_outlived_ms"] > 2000
    ok = ok and r["survivor_independent"]

with open(f"{ev}/mother.log") as f:
    log = f.read()
r["children_spawned"] = log.count("spawned child")
ok = ok and r["children_spawned"] == 2
r["ok"] = bool(ok)

with open(f"{ev}/summary.json", "w") as f:
    json.dump(r, f, indent=2)
print(json.dumps(r, indent=2))
sys.exit(0 if ok else 1)
