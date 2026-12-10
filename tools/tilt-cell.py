#!/usr/bin/env python3
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""🎯T232 Tilt cell: does a ge app's tilt read true on every screen?

Runs tiltbuggy (or any ge debug app publishing the "scene" slice with gravity
in its frame, world y up) and reads ge's engine slice "sensor_frame" (the
accelerometer as the device reported it, the display rotation ge framed it
by, and what the app was told) in a list of poses.

The reference is Android's own idea of how the device is held:

  - On an emulator, spyder `rotate` turns the virtual device and Android
    turns the display to match when the app's lock allows; a step where the
    display rotation equals the requested one is a device held upright in
    that screen's orientation.
  - On hardware with auto-rotate on, the display rotation Android chose from
    the same accelerometer is how the device is held.

When the app's frame is upright that way (display rotation == pose, no
rotated presentation), its gravity must point straight down the frame
(within 30°). Every step also checks ge applied Android's documented rule:
the app's reading is the device's reading turned by Display.getRotation().

Steps: comma list of  posture:rotation:lock
  posture   folded | unfolded | half_open | - (leave as is; hardware)
  rotation  portrait | landscape-left | landscape-right |
            portrait-upside-down | - (leave as is; hardware)
  lock      landscape (tiltbuggy's default, any landscape) | portrait
A change of lock relaunches the app.

Usage: tilt-cell.py DEVICE APK OWNER OUTDIR STEPS
Exit 0 when every judged step passes. Writes OUTDIR/tilt-cell.json.
"""

import json
import math
import os
import subprocess
import sys
import time

BUNDLE = "com.squz.tiltbuggy"
COS30 = math.cos(math.radians(30))
ROT_NAMES = {"portrait": 0, "landscape-left": 1, "portrait-upside-down": 2, "landscape-right": 3}


def run(args, check=True):
    p = subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if check and p.returncode != 0:
        raise RuntimeError(f"{' '.join(args)}: {p.stderr.strip() or p.stdout.strip()}")
    return p.stdout


def spyder_json(*args):
    out = run(["spyder", *args, "--json"])
    return json.loads(out)


def unwrap(r, key):
    if isinstance(r, dict) and key not in r:
        for k in ("state", "result", "value", "slice"):
            if isinstance(r.get(k), dict):
                return unwrap(r[k], key)
    return r


def screen_from_device(dev, rotation):
    """Android's rule: sensor axes are the natural orientation's; a display
    turned by `rotation` quarter turns sees them turned back (the same
    mapping as SensorManager.remapCoordinateSystem for getRotation())."""
    x, y, z = dev
    return {0: (x, y, z), 1: (-y, x, z), 2: (-x, -y, z), 3: (y, -x, z)}[rotation % 4]


def main() -> int:
    device, apk, owner, out, steps_arg = sys.argv[1:6]
    apk = os.path.abspath(apk)  # spyder resolves paths in its own cwd
    os.makedirs(out, exist_ok=True)
    steps = [s.split(":") for s in steps_arg.split(",") if s]
    emulator = device.startswith("emulator-")
    results, failures = [], []
    lock = None

    def launch(lk):
        env = {"TILTBUGGY_ORIENTATION": "portrait"} if lk == "portrait" else {}
        params = {"device": device, "path": apk, "owner": owner}
        if env:
            params["env"] = env
        run(["spyder", "deploy_app", "--as", owner, "--args", json.dumps(params)])
        for _ in range(60):
            try:
                s = unwrap(spyder_json("app_state", "--device", device, "--bundle-id", BUNDLE,
                                       "--slice", "sensor_frame"), "samples")
                if s.get("samples", 0) > 0:
                    return
            except (RuntimeError, json.JSONDecodeError):
                pass
            time.sleep(0.5)
        raise RuntimeError("app never reported a sensor sample (debug build on the app channel?)")

    for posture, rot, lk in steps:
        if lk != lock:
            launch(lk)
            lock = lk
        if posture != "-":
            run(["spyder", "posture", device, posture, "--as", owner])
        if rot != "-":
            run(["spyder", "rotate", device, "--to", rot, "--as", owner])
        time.sleep(3.0)
        sf = unwrap(spyder_json("app_state", "--device", device, "--bundle-id", BUNDLE,
                                "--slice", "sensor_frame"), "samples")
        sc = unwrap(spyder_json("app_state", "--device", device, "--bundle-id", BUNDLE,
                                "--slice", "scene"), "gravity")
        d = sf.get("displayRotation", -1)
        pr = sf.get("presentRotation", 0)
        dev = sf.get("device", [0, 0, 0])
        scr = sf.get("screen", [0, 0, 0])
        g = sc.get("gravity", {})
        gx, gy = g.get("x", 0.0), g.get("y", 0.0)
        probs = []

        # ge applies Android's documented rule.
        want = screen_from_device(dev, d)
        if d >= 0 and any(abs(a - b) > 0.05 for a, b in zip(want, scr)):
            probs.append(f"framing: device {fmt(dev)} at rotation {d} gave {fmt(scr)}, rule says {fmt(want)}")

        # The pose Android says the device is in, relative to this screen.
        pose = ROT_NAMES.get(rot) if emulator and rot != "-" else (d if not emulator else None)
        # A device lying flat has no up/down in its screen plane: gravity is
        # along z, so "upright for this screen" cannot be judged.
        planar = math.hypot(dev[0], dev[1])
        flat = planar < 0.5 * math.hypot(*dev) if any(dev) else True
        judged = pose is not None and d == pose and pr == 0 and not flat
        gm = math.hypot(gx, gy)
        upright = gm > 1.0 and gy < 0 and abs(gy) >= COS30 * gm
        if judged and not upright:
            probs.append(f"held upright for this screen (rotation {d}) but the app's gravity is "
                         f"({gx:.1f}, {gy:.1f}), not down its frame")

        shot = os.path.join(os.path.abspath(out), f"tilt-{len(results):02d}-{posture}-{rot}.png")
        run(["spyder", "screenshot", device, "--output", shot, "--as", owner])
        row = {"posture": posture, "rotation": rot, "lock": lk, "displayRotation": d,
               "presentRotation": pr, "device": dev, "screen": scr, "appGravity": [gx, gy],
               "judged": judged, "upright": upright, "screenshot": shot, "problems": probs}
        results.append(row)
        tag = "FAIL" if probs else ("ok  " if judged else "info")
        print(f"{tag} {posture}:{rot}:{lk} rot={d} device={fmt(dev)} app_g=({gx:.1f},{gy:.1f})"
              + ("" if not probs else "  " + "; ".join(probs)))
        failures += [f"{posture}:{rot}:{lk}: {p}" for p in probs]

    with open(os.path.join(out, "tilt-cell.json"), "w") as f:
        json.dump({"device": device, "steps": results, "failures": failures}, f, indent=1)
    judged = sum(1 for r in results if r["judged"])
    print(f"tilt-cell: {len(results)} steps, {judged} judged, {len(failures)} problem(s)")
    return 1 if failures or judged == 0 else 0


def fmt(v):
    return "(" + ", ".join(f"{a:.2f}" for a in v) + ")"


if __name__ == "__main__":
    sys.exit(main())
