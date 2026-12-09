#!/usr/bin/env python3
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""🎯T231 Probe the edge marker in rotate-check screenshots.

tools/rotate-check.star records, for every step, a device screenshot and the
screen edge the app's frame bottom should be on (bottom, right or left). With
TILTBUGGY_EDGE_MARKER=1 tiltbuggy paints its frame's bottom edge red and its
top edge blue, so the screenshot shows where ge actually put them: this is
the check that the frame was turned the way ge says, on the real GPU path.

Usage: edge-marker-probe.py [--want-sides] OUTPUT...
  OUTPUT        spyder run_script --json output (stdout and stderr)
  --want-sides  also require both rotated sides (PresentRotation 1 and 2)
                among the steps whose gravity was checked: the device was
                turned both ways and the frame came out upright each time.
Exit 0 when every step's red bar is on the expected edge and blue on the
opposite one (and, with --want-sides, both sides were seen); 1 otherwise.
"""

import json
import sys

from PIL import Image

OPPOSITE = {"bottom": "top", "top": "bottom", "left": "right", "right": "left"}


def find_result(node):
    """The emitted rotate-check result, wherever the run_script JSON nests it."""
    if isinstance(node, dict):
        if node.get("recipe") == "ge rotate-check":
            return node
        children = node.values()
    elif isinstance(node, list):
        children = node
    else:
        return None
    for child in children:
        found = find_result(child)
        if found is not None:
            return found
    return None


def strip(img, edge, inset, span=40):
    w, h = img.size
    if edge == "bottom":
        return [(w // 2 + d, h - 1 - inset) for d in range(-span, span)]
    if edge == "top":
        return [(w // 2 + d, inset) for d in range(-span, span)]
    if edge == "left":
        return [(inset, h // 2 + d) for d in range(-span, span)]
    return [(w - 1 - inset, h // 2 + d) for d in range(-span, span)]


def edge_colour(img, edge):
    """'red', 'blue' or 'other' for the first non-black strip inside the
    middle of an edge (a display cutout or the system can blank the outer
    pixels)."""
    limit = min(img.size) // 6
    for inset in range(2, limit, 3):
        pts = strip(img, edge, inset)
        px = [img.getpixel(p)[:3] for p in pts]
        if sum(1 for r, g, b in px if r + g + b < 30) > len(px) // 2:
            continue  # blank: keep looking inward
        reds = sum(1 for r, g, b in px if r > 200 and g < 60 and b < 60)
        blues = sum(1 for r, g, b in px if b > 200 and r < 60 and g < 60)
        if reds > len(px) * 0.8:
            return "red"
        if blues > len(px) * 0.8:
            return "blue"
        return "other"
    return "other"


def load(path):
    """spyder prints the emitted result on stdout when the run passes and
    with its error output when it fails; take the first line that parses."""
    with open(path) as f:
        for line in f:
            line = line.strip()
            if not line.startswith("{"):
                continue
            try:
                result = find_result(json.loads(line))
            except json.JSONDecodeError:
                continue
            if result is not None:
                return result
    return None


def main() -> int:
    args = sys.argv[1:]
    want_sides = "--want-sides" in args
    paths = [a for a in args if a != "--want-sides"]
    steps = []
    bad = 0
    for path in paths:
        result = load(path)
        if result is None:
            print("edge-marker-probe: no rotate-check result in", path)
            bad += 1
            continue
        steps += result.get("steps", [])
    sides = set()
    for step in steps:
        if step.get("gravity_checked") and step.get("presentRotation") in (1, 2):
            sides.add(step["presentRotation"])
        shot = step.get("screenshot")
        want = step.get("expect_bottom_edge")
        if not shot or not want:
            continue
        img = Image.open(shot).convert("RGB")
        got_bottom = edge_colour(img, want)
        got_top = edge_colour(img, OPPOSITE[want])
        ok = got_bottom == "red" and got_top == "blue"
        bad += not ok
        print(f"{'ok  ' if ok else 'FAIL'} {step['step']:<24} rotation={step.get('presentRotation')} "
              f"frame bottom on {want}: {got_bottom}, top on {OPPOSITE[want]}: {got_top}  {shot}")
    if want_sides:
        for side in (1, 2):
            if side not in sides:
                print(f"FAIL never saw rotated side {side} with the device turned to read it")
                bad += 1
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
