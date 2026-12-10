#!/usr/bin/env python3
"""Unit tests for tools/verify-cook.py.

Run: `python3 tools/test_verify_cook.py`

Copyright 2026 Marcelo Cantos
SPDX-License-Identifier: Apache-2.0
"""

from __future__ import annotations

import hashlib
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

VERIFIER = Path(__file__).resolve().parent / "verify-cook.py"
REQUIRED_STEMS = (
    "ge",
    "box2d",
    "lunasvg_ge",
    "plutovg_ge",
    "sqlite3_ge",
    "lz4_ge",
    "liteparser",
)


def _write_tree(root: Path, corrupt: str | None = None) -> None:
    archives = {}
    for stem in REQUIRED_STEMS:
        path = root / f"lib{stem}.a"
        good = f"payload-for-{stem}".encode()
        path.write_bytes(b"CORRUPT-" + good if corrupt == stem else good)
        archives[stem] = hashlib.sha256(good).hexdigest()
    (root / "cook.json").write_text(
        json.dumps({"version": 1, "archives": archives}, indent=2) + "\n"
    )


def run_verify(root: Path) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [sys.executable, str(VERIFIER), str(root)],
        capture_output=True,
        text=True,
    )


class VerifyCookTests(unittest.TestCase):
    def test_ok(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            _write_tree(root)
            r = run_verify(root)
            self.assertEqual(r.returncode, 0, r.stderr)

    def test_missing_cook(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            (root / "libge.a").write_bytes(b"x")
            r = run_verify(root)
            self.assertEqual(r.returncode, 1)
            self.assertIn("cook.json", r.stderr)

    def test_mismatch(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            _write_tree(root, corrupt="liteparser")
            r = run_verify(root)
            self.assertEqual(r.returncode, 1)
            self.assertIn("liteparser", r.stderr)
            self.assertIn("does not match", r.stderr)

    def test_orphan_archive(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            _write_tree(root)
            (root / "libextra.a").write_bytes(b"extra")
            r = run_verify(root)
            self.assertEqual(r.returncode, 1)
            self.assertIn("libextra.a", r.stderr)

    # 🎯T187: the cook must answer to the manifest.json beside it.

    def _bind(self, root: Path, manifest: bytes, recorded: str | None) -> None:
        (root / "manifest.json").write_bytes(manifest)
        cook = json.loads((root / "cook.json").read_text())
        if recorded is not None:
            cook["manifest_sha256"] = recorded
        (root / "cook.json").write_text(json.dumps(cook))

    def test_bound_to_current_manifest_ok(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            _write_tree(root)
            m = b'{"version": 3}\n'
            self._bind(root, m, hashlib.sha256(m).hexdigest())
            self.assertEqual(run_verify(root).returncode, 0)

    def test_bound_to_a_different_manifest_fails(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            _write_tree(root)
            self._bind(root, b'{"version": 3, "x": 1}\n', hashlib.sha256(b"old").hexdigest())
            r = run_verify(root)
            self.assertEqual(r.returncode, 1)
            self.assertIn("different manifest.json", r.stderr)
            self.assertIn("ensure-prebuilt.sh", r.stderr)

    def test_cook_without_binding_is_left_to_ensure_prebuilt(self) -> None:
        # A record written before the split names no manifest; verify-cook
        # (link time) checks integrity only, and verify-manifest --bound is
        # what turns such a record away.
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            _write_tree(root)
            (root / "manifest.json").write_text("{}")
            self.assertEqual(run_verify(root).returncode, 0)


if __name__ == "__main__":
    unittest.main()
