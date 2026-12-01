#!/usr/bin/env python3
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
#
# 🎯T128.2.4: Append a GE_SERVER_BUILD-only static constructor to a sokol-shdc
# generated header so every `<prog>_shader_desc(sg_backend)` function in ge or
# any consuming game automatically registers itself with the command-stream
# shader provider table. Zero changes to game source code; compiled out in
# direct/mobile/release builds.
#
# Idempotent: safe to re-run on an already-patched header.

import re
import sys
from pathlib import Path

MARKER = "// GE_CMDSTREAM_SHADER_REG_V1"

def main():
    if len(sys.argv) != 2:
        print("usage: inject-shader-reg.py <generated-shader.h>", file=sys.stderr)
        sys.exit(2)
    path = Path(sys.argv[1])
    text = path.read_text()
    if MARKER in text:
        return
    fns = re.findall(
        r"static\s+inline\s+const\s+sg_shader_desc\s*\*\s*(\w+_shader_desc)\s*\(\s*sg_backend\b",
        text,
    )
    if not fns:
        return
    # Preserve order, deduplicate
    seen = set()
    unique_fns = []
    for fn in fns:
        if fn not in seen:
            seen.add(fn)
            unique_fns.append(fn)

    lines = [
        "",
        MARKER,
        "#ifdef GE_SERVER_BUILD",
        "#ifdef __cplusplus",
        'extern "C"',
        "#endif",
        "void ge_cmdstream_register_shader_provider(const sg_shader_desc* (*fn)(sg_backend));",
    ]
    for fn in unique_fns:
        lines.append(f"static void __attribute__((constructor, used)) _ge_reg_{fn}(void) {{")
        lines.append(f"    ge_cmdstream_register_shader_provider({fn});")
        lines.append("}")
    lines.append("#endif /* GE_SERVER_BUILD */")
    lines.append("")
    path.write_text(text + "\n".join(lines))

if __name__ == "__main__":
    main()
