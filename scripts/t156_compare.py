#!/usr/bin/env python3
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""Comparison half of scripts/t156-oracle (🎯T156.6, hardened by 🎯T210).

Usage: scripts/t156_compare.py <evidence-dir>

Reads <name>-direct.trace, <name>-stream.trace and <name>-player.trace for
name in shift / finger / accel, writes <evidence-dir>/summary.json and exits
0 only when every scenario passes.

🎯T210 — what changed from the version that lived inside the shell script:

* The comparison is two hosts against each other, so two hosts that are both
  wrong in the same way agree. Each scenario is now also held to a frozen
  expectation written below as a literal: the accel scenario's deduped
  sequence must equal the scripted one, and the shift / finger peaks must
  match literals. The literals are source constants, not computed from either
  host and not written by an oracle run.
* A zero peak on either host fails (it is the signature of "the gesture never
  reached the game", which two hosts can share).
* The existing 2% direct-vs-stream cross-check stays.

Run directly from tools/test_oracles.py against frozen evidence.
"""

import json
import sys

TOL = 1e-3          # value tolerance (float formatting in traces)
PEAK_TOL = 0.02     # 2% on peak magnitudes
LATENCY_MS_MAX = 250
MAX_TORN_LINES = 2  # teardown can tear the final line of a trace

# Frozen expectations (🎯T210). Provenance: the gesture scripts in
# scripts/t156-oracle against the shipped tiltbuggy, identical in every green
# run committed under verdicts/T156.6/ (20260718T130828Z, 230836Z, 235908Z):
# shift peak gx 2.52196 / tilt 0.26, finger peak gx 4.98026 / tilt 0.53248.
# Change them only by a deliberate commit that explains the gameplay change.
EXPECTED_PEAK_GX = {"shift": 2.52196, "finger": 4.98026}
EXPECTED_PEAK_TILT = {"shift": 0.26, "finger": 0.53248}
# gesture-accel.txt, deduped: SENSOR -3.0 0.5 / -1.0 0.2 / 0.0 0.0.
EXPECTED_ACCEL_SEQ = [(-3.0, 0.5), (-1.0, 0.2), (0.0, 0.0)]


def load(path):
    # The stream server is SIGTERM'd after the player exits, which can tear
    # the final trace line mid-write — that is process teardown, not
    # semantics. Skip unparseable lines but count them (must stay tiny).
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
    assert torn <= MAX_TORN_LINES, f"{path}: {torn} unparseable lines"
    return sensors, tilts


def plateaus(sensors, min_run=3):
    """Runs of >=min_run identical (gx,gy) — the armed/hold re-emit values.
    Normalization documented in the T156 contract: frame counts and ease
    decay are wall-clock dependent; plateau VALUES and their order are not."""
    out, run, prev = [], 0, None
    for s in sensors:
        v = (round(s["gx"], 3), round(s["gy"], 3))
        if prev is not None and abs(v[0] - prev[0]) < TOL and abs(v[1] - prev[1]) < TOL:
            run += 1
        else:
            if prev is not None and run >= min_run:
                if not out or abs(out[-1][0] - prev[0]) > TOL or abs(out[-1][1] - prev[1]) > TOL:
                    out.append(prev)
            prev, run = v, 1
    if prev is not None and run >= min_run:
        if not out or abs(out[-1][0] - prev[0]) > TOL or abs(out[-1][1] - prev[1]) > TOL:
            out.append(prev)
    return out


def peak(vals):
    return max((abs(v) for v in vals), default=0.0)


def near(value, literal):
    return abs(value - literal) <= PEAK_TOL * literal


def seq_of(sensors):
    out = []
    for s in sensors:
        v = (round(s["gx"], 3), round(s["gy"], 3))
        if not out or out[-1] != v:
            out.append(v)
    return out


def seq_matches_script(seq):
    return (len(seq) == len(EXPECTED_ACCEL_SEQ)
            and all(abs(a[0] - b[0]) < TOL and abs(a[1] - b[1]) < TOL
                    for a, b in zip(seq, EXPECTED_ACCEL_SEQ)))


def compare(ev):
    results, ok_all = {}, True
    for name in ("shift", "finger", "accel"):
        r = {}
        ds, dt = load(f"{ev}/{name}-direct.trace")
        ss, st = load(f"{ev}/{name}-stream.trace")
        r["direct_sensor_events"] = len(ds)
        r["stream_sensor_events"] = len(ss)

        if name == "accel":
            # Sensor-authority scenario: the game must see exactly the
            # scripted values, in order, in both modes (dedup consecutive
            # repeats). Two hosts that agree on the wrong sequence fail
            # against EXPECTED_ACCEL_SEQ.
            a, b = seq_of(ds), seq_of(ss)
            r["direct_seq"], r["stream_seq"] = a, b
            r["expected_seq"] = EXPECTED_ACCEL_SEQ
            r["sequence_equal"] = a == b
            r["direct_matches_script"] = seq_matches_script(a)
            r["stream_matches_script"] = seq_matches_script(b)
            ok = (r["sequence_equal"] and r["direct_matches_script"]
                  and r["stream_matches_script"])
            # No synth interference: stream tilt must stay zero (no synth
            # constructed for a real-accel seat).
            r["stream_peak_tilt"] = peak([t["x"] for t in st])
            ok = ok and r["stream_peak_tilt"] < 1e-6
        else:
            a, b = plateaus(ds), plateaus(ss)
            r["direct_plateaus"], r["stream_plateaus"] = a, b
            r["plateaus_equal"] = a == b
            gd, gs = [s["gx"] for s in ds], [s["gx"] for s in ss]
            r["direct_peak_gx"], r["stream_peak_gx"] = peak(gd), peak(gs)
            # A zero peak on either host: the gesture never reached the game.
            r["peaks_nonzero"] = r["direct_peak_gx"] > 0 and r["stream_peak_gx"] > 0
            peaks_ok = (r["peaks_nonzero"]
                        and abs(r["direct_peak_gx"] - r["stream_peak_gx"])
                        <= PEAK_TOL * r["direct_peak_gx"])
            r["peaks_within_2pct"] = peaks_ok
            # Frozen literal: each host's peak must match it, independently
            # of the other host.
            lit = EXPECTED_PEAK_GX[name]
            r["expected_peak_gx"] = lit
            r["peaks_match_literal"] = (near(r["direct_peak_gx"], lit)
                                        and near(r["stream_peak_gx"], lit))
            # Left-hold must never reverse in either mode (gx stays >= 0:
            # left drag → positive gx under the emit convention).
            r["direct_no_reversal"] = all(v >= -TOL for v in gd)
            r["stream_no_reversal"] = all(v >= -TOL for v in gs)
            # Ease-back returns to ~0 in both.
            r["direct_final_gx"] = gd[-1] if gd else None
            r["stream_final_gx"] = gs[-1] if gs else None
            ease_ok = bool(gd and gs and abs(gd[-1]) < 0.15 and abs(gs[-1]) < 0.15)
            r["ease_returns_to_zero"] = ease_ok
            # Presentation-tilt peaks match (rad), non-zero, and match the
            # frozen literal.
            r["direct_peak_tilt"] = peak([t["x"] for t in dt])
            r["stream_peak_tilt"] = peak([t["x"] for t in st])
            tlit = EXPECTED_PEAK_TILT[name]
            r["expected_peak_tilt"] = tlit
            tilt_ok = (r["direct_peak_tilt"] > 0 and r["stream_peak_tilt"] > 0
                       and abs(r["direct_peak_tilt"] - r["stream_peak_tilt"])
                       <= PEAK_TOL * r["direct_peak_tilt"]
                       and near(r["direct_peak_tilt"], tlit)
                       and near(r["stream_peak_tilt"], tlit))
            r["tilt_peaks_ok"] = tilt_ok
            ok = (r["plateaus_equal"] and peaks_ok and r["peaks_match_literal"]
                  and ease_ok and tilt_ok
                  and r["direct_no_reversal"] and r["stream_no_reversal"]
                  and len(a) > 0)

        # 🎯T158: server-owned arm state observed on the glass. Gesture
        # scenarios must see armed=1 then armed=0 (Shift/finger press+release);
        # the real-accel scenario has no synth, so no SP2A traffic at all.
        arms = []
        try:
            with open(f"{ev}/{name}-player.trace") as f:
                arms = [json.loads(l)["armed"] for l in f if '"armstate"' in l]
        except FileNotFoundError:
            pass
        if name == "accel":
            # A synth-less seat may receive one authoritative initial disarm
            # (sent per attach); the invariant is that it is NEVER armed.
            r["armstate_events"] = arms
            r["armstate_ok"] = 1 not in arms
        else:
            r["armstate_events"] = arms
            r["armstate_ok"] = (1 in arms) and arms[-1] == 0 if arms else False
        ok = ok and r["armstate_ok"]

        # 🎯T159: absolute emit→receipt latency (same host ⇒ same clock).
        # Documented tolerance: median <= 150 ms (docs/device-api.md).
        lats = []
        try:
            with open(f"{ev}/{name}-player.trace") as f:
                for l in f:
                    if '"frame_meta"' in l:
                        j = json.loads(l)
                        lats.append((j["recv_us"] - j["server_us"]) / 1000.0)
        except FileNotFoundError:
            pass
        if lats:
            lats.sort()
            r["emit_to_receipt_median_ms"] = lats[len(lats) // 2]
            r["emit_latency_ok"] = r["emit_to_receipt_median_ms"] <= 150.0
        else:
            r["emit_to_receipt_median_ms"] = None
            r["emit_latency_ok"] = False
        ok = ok and r["emit_latency_ok"]

        # Latency: first player inject epoch → first game-boundary sensor
        # with a non-baseline value on the server.
        lat = None
        try:
            with open(f"{ev}/{name}-player.trace") as f:
                injects = [json.loads(l) for l in f if '"inject"' in l]
            first_inject = next(j["e_us"] for j in injects)
            first_sense = next(s["e_us"] for s in ss
                               if abs(s["gx"]) > TOL or abs(s["gy"]) > TOL)
            lat = (first_sense - first_inject) / 1000.0
        except (StopIteration, FileNotFoundError, KeyError):
            pass
        r["gesture_to_gravity_ms"] = lat
        r["latency_ok"] = lat is not None and 0 <= lat <= LATENCY_MS_MAX
        ok = ok and r["latency_ok"]

        r["ok"] = bool(ok)
        ok_all = ok_all and ok
        results[name] = r

    return {
        "oracle": "T156.6 direct vs headless-player-loopback trace equality",
        "normalization": (f"plateau values (hold re-emit runs >=3) exact; peaks "
                          f"within 2 pct of each other AND of the frozen literals "
                          f"in scripts/t156_compare.py; ease endpoint <0.15; accel "
                          f"scenario exact dedup sequence equal to the scripted one; "
                          f"latency <= {LATENCY_MS_MAX} ms"),
        "scenarios": results,
        "ok": ok_all,
    }


def main(argv):
    if len(argv) != 2:
        print("usage: t156_compare.py <evidence-dir>", file=sys.stderr)
        return 2
    ev = argv[1]
    summary = compare(ev)
    with open(f"{ev}/summary.json", "w") as f:
        json.dump(summary, f, indent=2)
    print(json.dumps(summary, indent=2))
    return 0 if summary["ok"] else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
