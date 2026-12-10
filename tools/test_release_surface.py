#!/usr/bin/env python3
"""Fail-closed tests for tools/check-release-surface.sh (🎯T210).

The oracle compiles src/appchannel.cpp (needs clang++ and the vendored
spdlog / asio / SDL headers) and scans symbols with `nm`. These tests put a
stand-in `nm` on PATH that fails where the real one would not, and check the
oracle fails with it. The old `nm ... 2>/dev/null | grep ... || true` form read
an nm failure as "no forbidden symbols".

Separate from tools/test_oracles.py so that file stays runnable on a bare
Python runner.

Run: `python3 tools/test_release_surface.py`
     `make release-surface-oracle-test`   (wired into bullseye)
"""

from __future__ import annotations

import os
import shutil
import subprocess
import textwrap
import unittest
from pathlib import Path

from test_oracles import ROOT, TmpCase, write_exe


class ReleaseSurfaceTests(TmpCase):
    def setUp(self) -> None:
        super().setUp()
        self.bin = self.tmp / "bin"
        self.bin.mkdir()
        real_nm = shutil.which("nm")
        self.assertIsNotNone(real_nm)
        self.real_nm = real_nm
        # Stand-in sample binary: no stream/encode symbols.
        src = self.tmp / "s.c"
        src.write_text("int main(void){return 0;}\n")
        self.sample = self.tmp / "sample-bin"
        subprocess.run(["clang", str(src), "-o", str(self.sample)], check=True)

    def run_script(self, nm_stub: str | None):
        env = {**os.environ, "GE_SAMPLE_BIN": str(self.sample), "TMPDIR": str(self.tmp)}
        if nm_stub is not None:
            write_exe(self.bin / "nm", nm_stub)
            env["PATH"] = f"{self.bin}:{os.environ['PATH']}"
        return subprocess.run(
            ["bash", str(ROOT / "tools/check-release-surface.sh")],
            cwd=ROOT, env=env, capture_output=True, text=True,
        )

    def test_control_with_real_nm_passes(self) -> None:
        r = self.run_script(None)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_nm_failing_on_sample_binary_fails(self) -> None:
        # nm works on the appchannel objects, dies on the sample binary: the
        # old `nm ... 2>/dev/null | grep` form read that as "no forbidden
        # symbols".
        stub = textwrap.dedent(
            f"""\
            #!/bin/sh
            for a in "$@"; do
              if [ "$a" = "-gU" ]; then echo "nm: simulated failure" >&2; exit 1; fi
            done
            exec {self.real_nm} "$@"
            """
        )
        r = self.run_script(stub)
        self.assertNotEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("nm", r.stderr)

    def test_nm_failing_on_release_object_fails(self) -> None:
        # nm fine on the debug object, dies on the release one: the old
        # `|| true` made REL_CH = 0, i.e. "stripped".
        stub = textwrap.dedent(
            f"""\
            #!/bin/sh
            for a in "$@"; do
              case "$a" in *appchannel-release.o) echo "nm: simulated failure" >&2; exit 1;; esac
            done
            exec {self.real_nm} "$@"
            """
        )
        r = self.run_script(stub)
        self.assertNotEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("nm", r.stderr)


if __name__ == "__main__":
    unittest.main(verbosity=2)
