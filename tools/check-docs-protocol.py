#!/usr/bin/env python3
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""🎯T182.2 (ENT-002): the agent-facing docs agree with include/ge/Protocol.h.

Fails (exit 1) when:
  * a doc states a `kProtocolVersion` number other than the header's;
  * a magic-constant table row in AGENTS.md or STABILITY.md disagrees with the
    header's value, or a header magic has no row in either table;
  * a doc names a deleted path / product that an agent would act on (the stream
    player is spyder's, not ge's).

Usage: tools/check-docs-protocol.py [--root DIR]
"""
import argparse
import re
import sys
from pathlib import Path

DOCS_VERSION = ["AGENTS.md", "STABILITY.md", "agents-guide.md", "docs/device-api.md"]
DOCS_TABLES = ["AGENTS.md", "STABILITY.md"]

# Things that do not exist and must not be instructed. Word-bounded so
# `tools/ios-template/` and `ge/player-` style tombstones are judged separately.
FORBIDDEN = [
    (r"ge/PLAYER\b", "ge/PLAYER (the player is built in the spyder repo)"),
    (r"tools/player\.cpp", "tools/player.cpp (does not exist)"),
    (r"\bplayer\.cpp\b", "player.cpp (does not exist; the player is spyder's)"),
    (r"tools/ios/", "tools/ios/ (no ge player project; spyder owns it)"),
    (r"tools/android/", "tools/android/ (no ge player project; spyder owns it)"),
    (r"PlayerWireBridge|PlayerRender\b", "PlayerWireBridge / PlayerRender (not in ge)"),
    (r"ServerWireBridge", "ServerWireBridge (not in ge; see ServerSession)"),
    (r"make ge/player\b", "make ge/player (exits 1 by design)"),
    (r"vendor/github\.com/bkaradzic", "bkaradzic/bgfx tree (absent)"),
]


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", default=str(Path(__file__).resolve().parents[1]))
    root = Path(ap.parse_args().root)
    hdr = (root / "include/ge/Protocol.h").read_text()
    version = re.search(r"kProtocolVersion\s*=\s*(\d+)\s*;", hdr)
    if not version:
        print("error: kProtocolVersion not found in Protocol.h", file=sys.stderr)
        return 2
    version = version.group(1)
    magics = dict(re.findall(r"constexpr uint32_t (k\w+Magic)\s*=\s*(0x[0-9A-Fa-f]+)\s*;", hdr))
    if not magics:
        print("error: no magics parsed from Protocol.h", file=sys.stderr)
        return 2

    errs = []
    for rel in DOCS_VERSION:
        text = (root / rel).read_text()
        for m in re.finditer(r"kProtocolVersion`?\s*(?:=|\|)\s*(\d+)", text):
            if m.group(1) != version:
                line = text.count("\n", 0, m.start()) + 1
                errs.append(f"{rel}:{line}: kProtocolVersion {m.group(1)} != header {version}")
        for pat, why in FORBIDDEN:
            for m in re.finditer(pat, text):
                line = text.count("\n", 0, m.start()) + 1
                errs.append(f"{rel}:{line}: names {why}")

    for rel in DOCS_TABLES:
        text = (root / rel).read_text()
        seen = {}
        for m in re.finditer(r"^\|\s*`(k\w+Magic)`\s*\|\s*`?(0x[0-9A-Fa-f]+)`?", text, re.M):
            name, val = m.groups()
            seen[name] = val
            if name not in magics:
                errs.append(f"{rel}: table row {name} is not in Protocol.h")
            elif magics[name].lower() != val.lower():
                errs.append(f"{rel}: {name} = {val}, header says {magics[name]}")
        for name in magics:
            if name not in seen:
                errs.append(f"{rel}: magic table is missing {name}")

    if errs:
        print("docs-protocol: FAIL")
        for e in errs:
            print("  " + e)
        return 1
    print(f"docs-protocol: ok (kProtocolVersion {version}, {len(magics)} magics, "
          f"{len(DOCS_VERSION)} docs)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
