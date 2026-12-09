#!/usr/bin/env python3
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""🎯T231 The rotate cell: rotated presentation on a foldable Android emulator.

Drives tiltbuggy (portrait-only under LargeScreenOrientation::Rotate, with its
edge marker) through the cases a portrait game meets on foldables, checking
each with tools/rotate-check.star and the screenshots with
tools/edge-marker-probe.py:

  A  the Pixel Fold as it is: fold, unfold and turn; its 1.2 inner screen
     stays unrotated at the default rotateMinAspect (1.25).
  B  unfolding while the game runs, the case that rotates: with
     rotateMinAspect 1.1 so the Pixel Fold's own inner screen rotates on the
     real fold/unfold path. The emulator's gravity is set directly (adb emu
     sensor) to hold the inner screen landscape, then to turn the device one
     way and the other: each turn must give the side whose frame is upright,
     with the app's gravity straight down its frame, and the two turns must
     give the two sides.
  C  a Galaxy Z TriFold-class screen (no TriFold AVD profile exists): unfold
     at the default 1.25 (unrotated), then resize the inner screen to
     2208x1620 (1.36, the TriFold's 2160x1584 aspect) with the game running,
     which must rotate it, then turn both ways and restore.

The device must be a foldable emulator spyder can fold (spyder_fold). Gravity
values are in the emulator's device frame, which on the Pixel Fold AVD
follows the inner screen: (0, g) holds it in landscape; (±g, 0) are the two
quarter turns from there.

Usage: rotate-cell.py DEVICE APK OWNER OUTDIR
Exit 0 when every run and every screenshot passes.
"""

import json
import os
import subprocess
import sys

G = 9.81
BUNDLE = "com.squz.tiltbuggy"
ENV = "TILTBUGGY_ORIENTATION=portrait;TILTBUGGY_LARGE_SCREEN=rotate;TILTBUGGY_EDGE_MARKER=1"
TRIFOLD_SIZE = "2208x1620"

HERE = os.path.dirname(os.path.abspath(__file__))
CHECK = os.path.join(HERE, "rotate-check.star")
PROBE = os.path.join(HERE, "edge-marker-probe.py")


def main() -> int:
    device, apk, owner, out = sys.argv[1:5]
    os.makedirs(out, exist_ok=True)
    failed = []

    def adb(*args):
        subprocess.run(["adb", "-s", device, *args], check=True, stdout=subprocess.DEVNULL)

    def gravity(x, y, z=0.0):
        adb("emu", "sensor", "set", "acceleration", f"{x}:{y}:{z}")

    def check(name, **params):
        params = {"device": device, "owner": owner, **params}
        path = os.path.join(out, f"{name}.json")
        with open(path, "w") as f:
            rc = subprocess.run(
                ["spyder", "run_script", "--as", owner, "--max-duration-ms", "400000",
                 "--path", CHECK, "--json", "--params", json.dumps(params)],
                stdout=f, stderr=subprocess.STDOUT).returncode
        print(f"{'ok  ' if rc == 0 else 'FAIL'} {name}")
        if rc != 0:
            failed.append(name)
        return path

    def probe(paths, want_sides=False):
        args = [sys.executable, PROBE] + (["--want-sides"] if want_sides else []) + paths
        if subprocess.run(args).returncode != 0:
            failed.append("screenshots: " + " ".join(os.path.basename(p) for p in paths))

    try:
        # A: the Pixel Fold as it is.
        a = check("a-pixel-fold", path=apk, env=ENV)
        probe([a])

        # B: unfold while running, rotation forced on at 1.1.
        env_b = ENV + ";TILTBUGGY_ROTATE_MIN_ASPECT=1.1"
        gravity(0, G)
        b = [check("b-folded", path=apk, env=env_b, keep_pose="1", steps="folded", min_aspect="1.1")]
        b.append(check("b-unfolded", bundle_id=BUNDLE, attach="1", steps="unfolded", min_aspect="1.1"))
        gravity(-G, 0)
        b.append(check("b-turn-a", bundle_id=BUNDLE, attach="1", steps="hold", min_aspect="1.1"))
        gravity(G, 0)
        b.append(check("b-turn-b", bundle_id=BUNDLE, attach="1", steps="hold", min_aspect="1.1"))
        gravity(0, G)
        b.append(check("b-refolded", bundle_id=BUNDLE, attach="1", steps="folded", min_aspect="1.1"))
        probe(b, want_sides=True)

        # C: a TriFold-class inner screen, reached with the game running.
        c = [check("c-folded", path=apk, env=ENV, keep_pose="1", steps="folded")]
        c.append(check("c-unfolded", bundle_id=BUNDLE, attach="1", steps="unfolded"))
        adb("shell", "wm", "size", TRIFOLD_SIZE)
        c.append(check("c-trifold", bundle_id=BUNDLE, attach="1", steps="hold"))
        gravity(-G, 0)
        c.append(check("c-turn-a", bundle_id=BUNDLE, attach="1", steps="hold"))
        gravity(G, 0)
        c.append(check("c-turn-b", bundle_id=BUNDLE, attach="1", steps="hold"))
        adb("shell", "wm", "size", "reset")
        gravity(0, G)
        c.append(check("c-restored", bundle_id=BUNDLE, attach="1", steps="hold"))
        probe(c, want_sides=True)
    finally:
        subprocess.run(["adb", "-s", device, "shell", "wm", "size", "reset"],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        subprocess.run(["adb", "-s", device, "emu", "sensor", "set", "acceleration", f"0:{G}:0"],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    if failed:
        print("rotate-cell: failed:", ", ".join(failed))
        return 1
    print("rotate-cell: all passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
