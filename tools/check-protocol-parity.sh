#!/usr/bin/env bash
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
#
# 🎯T128.9.1: Verify ge/include/ge/Protocol.h and spyder's
# player/include/wire/Protocol.h define the exact same wire magics,
# protocol version, capability bits, and struct layouts.
#
# Skips cleanly (exit 0 with notice) only when no sibling spyder checkout
# exists (e.g. standalone CI runner without spyder). Fails non-zero on any drift.
set -euo pipefail

GE_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
GE_PROTO="$GE_ROOT/include/ge/Protocol.h"

SPYDER_PROTO="${SPYDER_PROTOCOL_H:-}"
if [ -z "$SPYDER_PROTO" ]; then
    for cand in \
        "$GE_ROOT/../../marcelocantos/spyder/player/include/wire/Protocol.h" \
        "$HOME/work/github.com/marcelocantos/spyder/player/include/wire/Protocol.h"; do
        if [ -f "$cand" ]; then
            SPYDER_PROTO="$cand"
            break
        fi
    done
fi

if [ -z "$SPYDER_PROTO" ] || [ ! -f "$SPYDER_PROTO" ]; then
    echo "ℹ protocol-parity: sibling spyder checkout not found — skipped"
    exit 0
fi

python3 - "$GE_PROTO" "$SPYDER_PROTO" <<'PY'
import re
import sys
from pathlib import Path

def extract_wire_contract(path: Path):
    text = path.read_text()
    # Strip line comments and block comments so comment wording doesn't trigger false drift,
    # while keeping every constexpr, struct, field, type, and initializer exact.
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    text = re.sub(r"//.*", "", text)
    # Grab the namespace wire { ... } body
    m = re.search(r"namespace\s+wire\s*\{(.*)\}", text, flags=re.S)
    if not m:
        raise SystemExit(f"error: no namespace wire in {path}")
    body = m.group(1)
    # Remove static_assert lines (spyder validates those in check-wire-layout.cpp)
    body = re.sub(r"static_assert\s*\([^;]*\)\s*;", "", body, flags=re.S)
    # Normalize whitespace for canonical comparison
    lines = [" ".join(line.split()) for line in body.splitlines()]
    lines = [l for l in lines if l]
    return "\n".join(lines)

ge_p, sp_p = Path(sys.argv[1]), Path(sys.argv[2])
ge_c = extract_wire_contract(ge_p)
sp_c = extract_wire_contract(sp_p)

if ge_c != sp_c:
    import difflib
    print(f"✗ protocol-parity FAIL: {ge_p} and {sp_p} have drifted!", file=sys.stderr)
    diff = difflib.unified_diff(
        ge_c.splitlines(), sp_c.splitlines(),
        fromfile=str(ge_p), tofile=str(sp_p), lineterm=""
    )
    for line in diff:
        print(line, file=sys.stderr)
    sys.exit(1)

print(f"✓ protocol-parity OK ({ge_p.name} == spyder {sp_p.name})")
PY
