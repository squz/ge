#!/usr/bin/env python3
"""Tests for the tracked/local cook-identity split (🎯T187, 🎯T194).

Each test builds a throwaway git repository that looks enough like ge for
tools/write-manifest.py and tools/verify-manifest.py (GE_REPO_ROOT points at
it), commits a consistent cook identity, then breaks it the way a real commit
would and checks the standing check catches it -- and that a clean cook leaves
the tree clean.

Run: python3 tools/test_cook_identity.py     (wired into `make python-test`)

Copyright 2026 Marcelo Cantos
SPDX-License-Identifier: Apache-2.0
"""

from __future__ import annotations

import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

TOOLS = Path(__file__).resolve().parent
VERIFY = TOOLS / "verify-manifest.py"
WRITE = TOOLS / "write-manifest.py"
PLATFORM = "ios-arm64"


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


class Repo:
    def __init__(self, root: Path):
        self.root = root
        self.env = {
            **os.environ,
            "GE_REPO_ROOT": str(root),
            "GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@example.invalid",
            "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@example.invalid",
        }
        self.git("init", "-q", "-b", "master")
        self.write("tools/prebuild.sh", "#!/bin/sh\n")
        self.write("tools/lift-headers.sh", "#!/bin/sh\n")
        self.write("src/a.cpp", "// a v1\n")
        self.write("include/ge/a.h", "// a.h v1\n")
        # A depfile as clang -MMD -MP writes it, from a cook of this tree.
        dep = f"build/prebuilt/{PLATFORM}/ge/a.o.d"
        self.write(
            dep,
            f"build/prebuilt/{PLATFORM}/ge/a.o: src/a.cpp include/ge/a.h \\\n"
            "  /Applications/Xcode.app/some/system/header.h\n"
            "include/ge/a.h:\n/Applications/Xcode.app/some/system/header.h:\n",
        )
        (root / ".gitignore").write_text("build/\nprebuilt/**/cook.json\n")

    def git(self, *args: str) -> str:
        return subprocess.check_output(["git", *args], cwd=self.root, env=self.env, text=True)

    def write(self, rel: str, text: str) -> None:
        p = self.root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text)

    def commit_all(self, msg: str = "c") -> None:
        self.git("add", "-A")
        self.git("commit", "-q", "-m", msg)

    def run(self, script: Path, *args: str) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            [sys.executable, str(script), *args],
            cwd=self.root, env=self.env, capture_output=True, text=True,
        )

    def cook_manifest(self) -> subprocess.CompletedProcess[str]:
        return self.run(WRITE, "--platform", PLATFORM)

    def manifest_path(self) -> Path:
        return self.root / f"prebuilt/{PLATFORM}/manifest.json"


class CookIdentityTests(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.mkdtemp(prefix="ge-cook-identity-")
        self.repo = Repo(Path(self.tmp))
        # The sources are committed first; the cook that the committed identity
        # is from then reads a clean tree.
        self.repo.commit_all("sources")
        r = self.repo.cook_manifest()
        self.assertEqual(r.returncode, 0, r.stderr)
        self.repo.commit_all("base with cook identity")

    def tearDown(self) -> None:
        shutil.rmtree(self.tmp, ignore_errors=True)

    # ── 🎯T187: the tracked half is tree-derived and machine-independent ──

    def test_manifest_holds_only_tree_derived_fields(self) -> None:
        m = json.loads(self.repo.manifest_path().read_text())
        self.assertEqual(m["version"], 3)
        for machine_local in ("toolchain", "prebuilts", "utc", "flags"):
            self.assertNotIn(machine_local, m)
        self.assertEqual(sorted(m["inputs"]), ["include/ge/a.h", "src/a.cpp"])

    def test_recook_of_a_clean_tree_leaves_it_clean(self) -> None:
        before = self.repo.manifest_path().read_bytes()
        r = self.repo.cook_manifest()
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.repo.manifest_path().read_bytes(), before)
        self.assertEqual(self.repo.git("status", "--porcelain"), "")

    def test_bind_cook_writes_only_the_ignored_file(self) -> None:
        cook = self.repo.root / f"prebuilt/{PLATFORM}/cook.json"
        cook.parent.mkdir(parents=True, exist_ok=True)
        cook.write_text(json.dumps({"version": 1, "archives": {}}) + "\n")
        r = self.repo.run(WRITE, "--platform", PLATFORM, "--bind-cook")
        self.assertEqual(r.returncode, 0, r.stderr)
        c = json.loads(cook.read_text())
        self.assertEqual(c["version"], 2)
        self.assertIn("toolchain", c)
        self.assertEqual(c["manifest_sha256"], sha256(self.repo.manifest_path().read_bytes()))
        self.assertEqual(self.repo.git("status", "--porcelain"), "", "cook.json must be ignored")

    # ── --bound: archives answer to this exact manifest ───────────────────

    def test_bound_requires_a_local_cook_record(self) -> None:
        r = self.repo.run(VERIFY, "--platform", PLATFORM, "--bound")
        self.assertEqual(r.returncode, 1)
        self.assertIn("no local cook record", r.stderr)

    def test_bound_accepts_a_matching_cook_and_rejects_a_stale_one(self) -> None:
        cook = self.repo.root / f"prebuilt/{PLATFORM}/cook.json"
        cook.parent.mkdir(parents=True, exist_ok=True)
        good = sha256(self.repo.manifest_path().read_bytes())
        cook.write_text(json.dumps({"manifest_sha256": good, "toolchain": {}}))
        self.assertEqual(self.repo.run(VERIFY, "--platform", PLATFORM, "--bound").returncode, 0)

        cook.write_text(json.dumps({"manifest_sha256": "0" * 64, "toolchain": {}}))
        r = self.repo.run(VERIFY, "--platform", PLATFORM, "--bound")
        self.assertEqual(r.returncode, 1)
        self.assertIn("cooked against a different manifest", r.stderr)

        cook.write_text(json.dumps({"toolchain": {}}))
        r = self.repo.run(VERIFY, "--platform", PLATFORM, "--bound")
        self.assertEqual(r.returncode, 1)
        self.assertIn("predates the cook-identity split", r.stderr)

    def test_android_ndk_pin_is_read_from_the_local_cook(self) -> None:
        # v3 manifests carry no toolchain; the pin is a property of the cook.
        src = self.repo.root / f"build/prebuilt/{PLATFORM}"
        dst = self.repo.root / "build/prebuilt/android-arm64"
        shutil.copytree(src, dst)
        for d in dst.rglob("*.d"):
            d.write_text(d.read_text().replace(f"prebuilt/{PLATFORM}", "prebuilt/android-arm64"))
        r = self.repo.run(WRITE, "--platform", "android-arm64")
        self.assertEqual(r.returncode, 0, r.stderr)
        cook = self.repo.root / "prebuilt/android-arm64/cook.json"
        man_sha = sha256((self.repo.root / "prebuilt/android-arm64/manifest.json").read_bytes())
        for ndk, ok in (("/sdk/ndk/27.3.13750724", True), ("/sdk/ndk/28.0.1", False), ("", False)):
            cook.write_text(json.dumps({"manifest_sha256": man_sha, "toolchain": {"ndk_path": ndk}}))
            r = self.repo.run(VERIFY, "--platform", "android-arm64", "--bound")
            self.assertEqual(r.returncode == 0, ok, f"{ndk!r}: {r.stderr}")
            if not ok:
                self.assertIn("expected r27", r.stderr)

    # ── 🎯T194: the standing check ────────────────────────────────────────

    def test_clean_commit_passes_rev_check(self) -> None:
        r = self.repo.run(VERIFY, "--rev", "HEAD")
        self.assertEqual(r.returncode, 0, r.stderr)

    def test_commit_changing_an_input_without_refresh_fails(self) -> None:
        self.repo.write("src/a.cpp", "// a v2\n")
        self.repo.commit_all("edit input only")
        r = self.repo.run(VERIFY, "--rev", "HEAD")
        self.assertEqual(r.returncode, 1)
        self.assertIn("input changed: src/a.cpp", r.stderr)
        self.assertIn("make cook-identity", r.stderr)

    def test_commit_changing_a_header_without_refresh_fails(self) -> None:
        self.repo.write("include/ge/a.h", "// a.h v2\n")
        self.repo.commit_all()
        r = self.repo.run(VERIFY, "--rev", "HEAD")
        self.assertEqual(r.returncode, 1)
        self.assertIn("input changed: include/ge/a.h", r.stderr)

    def test_commit_changing_the_cook_script_without_refresh_fails(self) -> None:
        self.repo.write("tools/prebuild.sh", "#!/bin/sh\n# changed\n")
        self.repo.commit_all()
        r = self.repo.run(VERIFY, "--rev", "HEAD")
        self.assertEqual(r.returncode, 1)
        self.assertIn("script changed: tools/prebuild.sh", r.stderr)

    def test_refresh_repairs_it(self) -> None:
        self.repo.write("src/a.cpp", "// a v2\n")
        r = self.repo.run(WRITE, "--refresh", "--platform", PLATFORM)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("refreshed", r.stdout)
        self.repo.commit_all("edit input + refresh")
        self.assertEqual(self.repo.run(VERIFY, "--rev", "HEAD").returncode, 0)

    def test_refresh_with_nothing_to_do_is_a_noop(self) -> None:
        r = self.repo.run(WRITE, "--refresh")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("unchanged", r.stdout)
        self.assertEqual(self.repo.git("status", "--porcelain"), "")

    def test_refresh_drops_a_deleted_input_and_reports_it(self) -> None:
        (self.repo.root / "include/ge/a.h").unlink()
        shutil.rmtree(self.repo.root / "build")   # no depfiles to resurrect it
        r = self.repo.run(WRITE, "--refresh", "--platform", PLATFORM)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("dropped (no longer exists): include/ge/a.h", r.stdout)
        self.assertNotIn("include/ge/a.h", json.loads(self.repo.manifest_path().read_text())["inputs"])

    def test_refresh_adds_inputs_named_by_local_depfiles(self) -> None:
        self.repo.write("include/ge/new.h", "// new\n")
        self.repo.git("add", "include/ge/new.h")
        dep = self.repo.root / f"build/prebuilt/{PLATFORM}/ge/a.o.d"
        dep.write_text(dep.read_text().replace(
            "src/a.cpp include/ge/a.h", "src/a.cpp include/ge/a.h include/ge/new.h"))
        r = self.repo.run(WRITE, "--refresh", "--platform", PLATFORM)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("include/ge/new.h", json.loads(self.repo.manifest_path().read_text())["inputs"])

    def test_an_untracked_input_is_refused(self) -> None:
        # A generated or ignored header would make the manifest describe this
        # machine; the writer must refuse rather than commit it.
        self.repo.write("include/ge/generated.h", "// not committed\n")
        dep = self.repo.root / f"build/prebuilt/{PLATFORM}/ge/a.o.d"
        dep.write_text(dep.read_text().replace(
            "src/a.cpp include/ge/a.h", "src/a.cpp include/ge/a.h include/ge/generated.h"))
        r = self.repo.cook_manifest()
        self.assertEqual(r.returncode, 1)
        self.assertIn("include/ge/generated.h", r.stderr)
        self.assertIn("does not track", r.stderr.replace("git does not track", "does not track"))

    # ── the pre-commit flavour: judged on the staged tree ─────────────────

    def test_index_check_blocks_input_staged_without_manifest(self) -> None:
        self.repo.write("src/a.cpp", "// a v2\n")
        self.repo.git("add", "src/a.cpp")
        r = self.repo.run(VERIFY, "--index", "--staged-only")
        self.assertEqual(r.returncode, 1)
        self.assertIn("input changed: src/a.cpp", r.stderr)

    def test_index_check_passes_when_the_refreshed_manifest_rides_along(self) -> None:
        self.repo.write("src/a.cpp", "// a v2\n")
        self.repo.run(WRITE, "--refresh", "--platform", PLATFORM)
        self.repo.git("add", "src/a.cpp", f"prebuilt/{PLATFORM}/manifest.json")
        r = self.repo.run(VERIFY, "--index", "--staged-only")
        self.assertEqual(r.returncode, 0, r.stderr)

    def test_index_check_ignores_a_commit_that_touches_no_cook_input(self) -> None:
        # Even with the committed identity already stale, unrelated work is
        # not blocked: the hook only speaks when the commit touches an input.
        self.repo.write("src/a.cpp", "// a v2\n")
        self.repo.commit_all("stale identity on master")
        self.repo.write("docs/readme.md", "hi\n")
        self.repo.git("add", "docs/readme.md")
        r = self.repo.run(VERIFY, "--index", "--staged-only")
        self.assertEqual(r.returncode, 0, r.stderr)

    def test_index_check_uses_staged_content_not_the_working_tree(self) -> None:
        self.repo.write("src/a.cpp", "// a v2\n")
        self.repo.run(WRITE, "--refresh", "--platform", PLATFORM)
        self.repo.git("add", "src/a.cpp", f"prebuilt/{PLATFORM}/manifest.json")
        self.repo.write("src/a.cpp", "// a v3 (unstaged)\n")   # working tree moves on
        r = self.repo.run(VERIFY, "--index", "--staged-only")
        self.assertEqual(r.returncode, 0, r.stderr)

    # ── submodule pointers are inputs too ─────────────────────────────────

    def test_submodule_pointer_bump_without_refresh_fails(self) -> None:
        sha = "a" * 40
        self.repo.git("update-index", "--add", "--cacheinfo", f"160000,{sha},vendor/dep")
        (self.repo.root / ".gitmodules").write_text(
            '[submodule "vendor/dep"]\n\tpath = vendor/dep\n\turl = https://example.invalid\n')
        self.repo.git("add", ".gitmodules")
        self.repo.git("commit", "-q", "-m", "add submodule pointer")
        r = self.repo.run(VERIFY, "--rev", "HEAD")
        self.assertEqual(r.returncode, 1)
        self.assertIn("submodule not in manifest: vendor/dep", r.stderr)


if __name__ == "__main__":
    unittest.main(verbosity=2)
