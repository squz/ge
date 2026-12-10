#!/usr/bin/env python3
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""Structural proof that the shipped iOS orientation path covers the SDL glass.

SDL_uikitviewcontroller overrides supportedInterfaceOrientations; a
UIViewController-only swizzle never runs on the real glass. iPadOS 26 also
requires TN3192 freeze *after* the interface adopts the requested mask
(freezing too early freezes portrait and letterboxes).

This script asserts the source contracts. Runtime metrics (UIScreen.bounds
landscape, window fill, Sokol W>H) are recorded under goal scratch when
exercising M5 with chassis portrait.
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

# 🎯T210: these used to be bare substring tests over the whole file, so the
# class name in a comment, or the "freeze ON" text in the timeout fallback's
# log, satisfied them. Now the swizzle target is looked for in code (comments
# stripped) as an argument of a geSwizzleOrientationMethods call, and the
# matched-freeze log must sit in geTryFreezeIfMatched, the function that only
# freezes once the interface matches the mask.
SWIZZLE_FN = "geSwizzleOrientationMethods"
FREEZE_FN = "geTryFreezeIfMatched"


def strip_comments(src: str) -> str:
    """Remove // and /* */ comments, leaving string literals intact."""
    out: list[str] = []
    i, n = 0, len(src)
    while i < n:
        c = src[i]
        nxt = src[i + 1] if i + 1 < n else ""
        if c == '"':
            j = i + 1
            while j < n and src[j] != '"':
                j += 2 if src[j] == "\\" else 1
            out.append(src[i : j + 1])
            i = j + 1
        elif c == "/" and nxt == "/":
            while i < n and src[i] != "\n":
                i += 1
        elif c == "/" and nxt == "*":
            end = src.find("*/", i + 2)
            i = n if end < 0 else end + 2
            out.append(" ")
        else:
            out.append(c)
            i += 1
    return "".join(out)


def function_body(code: str, name: str) -> str | None:
    """Body text of the function *defined* as `name(...) { ... }`, or None."""
    for m in re.finditer(rf"\b{re.escape(name)}\s*\([^;{{}}]*\)\s*\{{", code):
        depth, i = 1, m.end()
        while i < len(code) and depth:
            depth += {"{": 1, "}": -1}.get(code[i], 0)
            i += 1
        if depth == 0:
            return code[m.end() : i - 1]
    return None


def check(mm: str, sh: str) -> list[tuple[str, bool]]:
    code = strip_comments(mm)
    swizzles_sdl_class = re.search(
        rf'{SWIZZLE_FN}\s*\(\s*NSClassFromString\s*\(\s*@"SDL_uikitviewcontroller"\s*\)',
        code,
    ) is not None
    freeze_body = function_body(code, FREEZE_FN)
    freeze_logged_on_match = (
        freeze_body is not None and re.search(r'"[^"]*freeze ON', freeze_body) is not None
    )
    return [
        ("swizzle SDL_uikitviewcontroller by name (as a swizzle-call argument, in code)",
         swizzles_sdl_class),
        ("separate g_supportedOrientation mask", "g_supportedOrientation" in code),
        ("separate g_freezeOrientation TN3192", "g_freezeOrientation" in code),
        ("request geometry while freeze can be off",
         "requestGeometryUpdateWithPreferences" in code),
        (f"log freeze ON inside {FREEZE_FN} (the interface-matches path, not only the timeout)",
         freeze_logged_on_match),
        ("SessionHost arms before DirectRenderHost",
         "playerForceOrientation(config.orientation)" in sh
         and sh.find("playerForceOrientation(config.orientation)")
         < sh.find("DirectRenderHost host(config)")),
        ("SDL_HINT_ORIENTATIONS armed early", "SDL_HINT_ORIENTATIONS" in sh),
    ]


def main() -> int:
    mm = (ROOT / "tools/player_orientation_ios.mm").read_text()
    sh = (ROOT / "src/SessionHost.mm").read_text()
    ok = True
    for name, passed in check(mm, sh):
        print(f"{'PASS' if passed else 'FAIL'}: {name}")
        ok = ok and passed
    print("OVERALL", "PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
