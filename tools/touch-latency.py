#!/usr/bin/env python3
"""Touch-to-glass latency from one streamed tiltbuggy AV_PULSE=tap run (🎯T128.11).

    touch-latency.py <player log> <server log> [--json]

Inputs:
  player log  spyder player run with its touch probe on (launch_player
              touch_probe=true / SPYDER_TOUCH_PROBE=1). Lines used:
                TOUCHPROBE down n=<k> finger=<f> event_us=<device epoch µs> sent_us=<…>
                AVSYNC present seq=<s> server_us=<Mac epoch µs> present_us=<device epoch µs> [rung=cmd|h264]
  server log  tiltbuggy server with AV_PULSE=tap. Lines used:
                AVPULSE pid=<p> n=<i> event_us=<Mac epoch µs> cause=tap

The k-th touch the player sent is the k-th tap pulse the server logged
(one pulse per finger down). The frame that shows the tap is the first
frame presented with server_us >= the pulse's event_us: its server_us is
when the server emitted it, on the same Mac clock as the pulse. Latency is
that frame's present_us minus the touch's event_us, both on the device
clock, so no clock offset between the Mac and the device enters.

present_us is when the player presented (command stream) or uploaded
(H.264) the frame, not when the panel lit it; the display's own scan-out
latency is not included.
"""
import json
import re
import statistics
import sys

TOUCH = re.compile(r"TOUCHPROBE down n=(\d+) .*?event_us=(\d+) sent_us=(\d+)")
PRESENT = re.compile(r"AVSYNC present seq=(\d+) server_us=(\d+) present_us=(\d+)(?: rung=(\w+))?")
PULSE = re.compile(r"AVPULSE pid=(\d+) n=(\d+) event_us=(\d+) cause=tap")


def read(path):
    with open(path, errors="replace") as f:
        return f.read().splitlines()


def main(argv):
    if len(argv) < 3:
        print(__doc__, file=sys.stderr)
        return 2
    player, server = read(argv[1]), read(argv[2])
    touches = [(int(m[2]), int(m[3])) for l in player if (m := TOUCH.search(l))]
    presents = {}
    rungs = set()
    for l in player:
        if m := PRESENT.search(l):
            seq, srv, pres = int(m[1]), int(m[2]), int(m[3])
            presents.setdefault(seq, (srv, pres))  # a seq can be logged twice
            if m[4]:
                rungs.add(m[4])
    frames = sorted(presents.values())
    # Pulses per server pid: the session child that served the glass is the
    # one with as many tap pulses as there were touches (the mother has none).
    by_pid = {}
    for l in server:
        if m := PULSE.search(l):
            by_pid.setdefault(m[1], []).append(int(m[3]))
    if not touches or not by_pid or not frames:
        print(f"touch-latency: need touches ({len(touches)}), tap pulses ({sum(map(len, by_pid.values()))}) "
              f"and presents ({len(frames)})", file=sys.stderr)
        return 1
    pulses = max(by_pid.values(), key=len)
    n = min(len(touches), len(pulses))
    rows = []
    for k in range(n):
        touch_us, sent_us = touches[k]
        pulse_us = pulses[k]
        shown = next(((s, p) for s, p in frames if s >= pulse_us), None)
        if not shown:
            continue
        srv_us, pres_us = shown
        rows.append({
            "touch": k + 1,
            "latency_ms": (pres_us - touch_us) / 1000.0,
            "touch_to_send_ms": (sent_us - touch_us) / 1000.0,
            "pulse_to_emit_ms": (srv_us - pulse_us) / 1000.0,
        })
    if not rows:
        print("touch-latency: no tap matched a presented frame", file=sys.stderr)
        return 1
    lat = [r["latency_ms"] for r in rows]
    summary = {
        "rungs": sorted(rungs) or ["unknown"],
        "touches": len(touches), "pulses": len(pulses), "matched": len(rows),
        "latency_ms": {"median": statistics.median(lat), "mean": statistics.fmean(lat),
                       "min": min(lat), "max": max(lat),
                       "p90": sorted(lat)[max(0, int(round(0.9 * len(lat))) - 1)]},
        "touch_to_send_ms_median": statistics.median(r["touch_to_send_ms"] for r in rows),
        "pulse_to_emit_ms_median": statistics.median(r["pulse_to_emit_ms"] for r in rows),
    }
    if "--json" in argv:
        print(json.dumps({"summary": summary, "rows": rows}, indent=2))
    else:
        L = summary["latency_ms"]
        print(f"rung {','.join(summary['rungs'])}: {len(rows)}/{len(touches)} taps matched; "
              f"touch->glass median {L['median']:.1f} ms, mean {L['mean']:.1f}, p90 {L['p90']:.1f}, "
              f"min {L['min']:.1f}, max {L['max']:.1f}; touch->send median "
              f"{summary['touch_to_send_ms_median']:.1f} ms; server pulse->frame emit median "
              f"{summary['pulse_to_emit_ms_median']:.1f} ms")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
