#!/usr/bin/env python3
"""Shared helpers for ge's prebuilt cook identity (🎯T187, 🎯T194).

Two records describe a cook, and they are kept apart on purpose:

  prebuilt/<key>/manifest.json   TRACKED. Tree-derived and machine-independent:
                                 the controlling scripts, the submodule
                                 pointers and the hash of every source input
                                 the compiler read. A pure function of the
                                 tree, so a cook on a clean checkout rewrites
                                 it byte-for-byte and the tree stays clean.

  prebuilt/<key>/cook.json       GITIGNORED, beside the archives. Machine-local:
                                 compiler flags and SDK path, toolchain, the
                                 SHA-256 of every archive, the cook time, and
                                 `manifest_sha256` binding the archives to the
                                 exact manifest they were cooked against.

The staleness question is "were these archives cooked from the sources on
disk now?" -- answered by the manifest against the tree (tools/verify-
manifest.py), plus the binding recorded in cook.json. The repo-hygiene
question is "does the committed manifest describe the committed tree?" --
answered by the same verifier reading a git revision (--rev / --index)
instead of the working tree, and enforced on every commit and in CI.

This module holds what the verifier, the writer and the refresher share:
hashing, the tree abstraction (working tree, a commit, or the index) and the
comparison itself.

Copyright 2026 Marcelo Cantos
SPDX-License-Identifier: Apache-2.0
"""

from __future__ import annotations

import hashlib
import re
import subprocess
from pathlib import Path

# v3 dropped everything machine-local (toolchain, archive hashes) from the
# tracked manifest. v1/v2 are still readable so an old checkout's manifest
# fails with "stale", not with a parse error.
MANIFEST_VERSION = 3
SUPPORTED_MANIFEST_VERSIONS = {1, 2, 3}
COOK_VERSION = 2

# git tree-entry mode of a submodule pointer.
GITLINK_MODE = "160000"


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


class TreeSource:
    """Where the tree-derived facts come from."""

    description = "tree"

    def read(self, rel: str) -> bytes | None:
        """File content, or None if the path is not a file in this tree."""
        raise NotImplementedError

    def submodules(self) -> dict[str, str]:
        """{submodule path: commit sha}."""
        raise NotImplementedError

    def paths(self) -> set[str]:
        """Every file path in the tree. Used only for --staged-only."""
        raise NotImplementedError


class WorkingTree(TreeSource):
    """The files on disk now, and the submodule commits checked out now."""

    description = "the working tree"

    def __init__(self, root: Path):
        self.root = root

    def read(self, rel: str) -> bytes | None:
        p = self.root / rel
        return p.read_bytes() if p.is_file() else None

    def submodules(self) -> dict[str, str]:
        # `git submodule status` reads the superproject only -- submodules
        # need not be initialised. The leading character varies
        # (' ' ok, '-' uninitialised, '+' moved, 'U' conflicted).
        out = subprocess.check_output(
            ["git", "submodule", "status"], cwd=self.root, text=True
        )
        shas: dict[str, str] = {}
        for line in out.splitlines():
            m = re.match(r"^[ \-+U]([0-9a-f]+)\s+(\S+)", line)
            if m:
                shas[m.group(2)] = m.group(1)
        return shas

    def paths(self) -> set[str]:
        raise NotImplementedError("use GitTree for staged-path queries")


class GitTree(TreeSource):
    """A committed tree (`rev`) or the index (`rev` is None).

    Reads blobs through `git cat-file`, so it needs neither a checkout nor
    initialised submodules -- which is what CI (checkout with
    `submodules: false`) and a pre-commit hook on a half-staged tree need.
    """

    def __init__(self, root: Path, rev: str | None):
        self.root = root
        self.rev = rev
        self.description = (
            f"the committed tree at {rev}" if rev else "the staged tree (index)"
        )
        self._entries: dict[str, tuple[str, str]] = {}  # path -> (mode, blob sha)
        self._load()
        self._batch: subprocess.Popen[bytes] | None = None

    def _load(self) -> None:
        if self.rev:
            out = subprocess.check_output(
                ["git", "ls-tree", "-r", "-z", self.rev], cwd=self.root
            )
            # "<mode> SP <type> SP <sha> TAB <path>"
            for rec in out.split(b"\0"):
                if not rec:
                    continue
                meta, _, path = rec.partition(b"\t")
                mode, _type, sha = meta.decode().split(" ")
                self._entries[path.decode()] = (mode, sha)
        else:
            out = subprocess.check_output(
                ["git", "ls-files", "-s", "-z"], cwd=self.root
            )
            # "<mode> SP <sha> SP <stage> TAB <path>"
            for rec in out.split(b"\0"):
                if not rec:
                    continue
                meta, _, path = rec.partition(b"\t")
                mode, sha, _stage = meta.decode().split(" ")
                self._entries[path.decode()] = (mode, sha)

    def read(self, rel: str) -> bytes | None:
        ent = self._entries.get(rel)
        if ent is None or ent[0] == GITLINK_MODE:
            return None
        return self._blob(ent[1])

    def _blob(self, sha: str) -> bytes:
        if self._batch is None:
            self._batch = subprocess.Popen(
                ["git", "cat-file", "--batch"],
                cwd=self.root,
                stdin=subprocess.PIPE,
                stdout=subprocess.PIPE,
            )
        assert self._batch.stdin and self._batch.stdout
        self._batch.stdin.write(sha.encode() + b"\n")
        self._batch.stdin.flush()
        header = self._batch.stdout.readline().split()
        if len(header) != 3 or header[1] != b"blob":
            raise RuntimeError(f"git cat-file: unexpected reply for {sha}: {header!r}")
        size = int(header[2])
        data = self._batch.stdout.read(size)
        self._batch.stdout.read(1)  # trailing LF
        return data

    def submodules(self) -> dict[str, str]:
        return {p: sha for p, (mode, sha) in self._entries.items() if mode == GITLINK_MODE}

    def paths(self) -> set[str]:
        return set(self._entries)

    def close(self) -> None:
        if self._batch is not None:
            assert self._batch.stdin
            self._batch.stdin.close()
            self._batch.wait()
            self._batch = None


def check_manifest(manifest: dict, tree: TreeSource) -> list[str]:
    """Compare a manifest against a tree. Returns error strings (empty = ok).

    Wording is stable: tests and the diagnostics people grep for depend on
    it ("input changed: <path>", "script changed: <path>", ...).
    """
    errors: list[str] = []

    # 0) 🎯T210: an empty or absent `scripts` / `inputs` table checks
    # nothing, so a manifest with neither would pass whatever the working
    # tree holds. Fail closed: both tables must be non-empty objects.
    for table in ("scripts", "inputs"):
        entries = manifest.get(table)
        if not isinstance(entries, dict) or not entries:
            errors.append(
                f"manifest has no `{table}` entries (missing or empty): "
                f"nothing would be verified. Re-cook with tools/prebuild.sh."
            )

    # 1) Controlling shell + python scripts.
    for rel, expected in (manifest.get("scripts") or {}).items():
        data = tree.read(rel)
        if data is None:
            errors.append(f"missing script: {rel}")
        elif sha256_bytes(data) != expected:
            errors.append(f"script changed: {rel}")

    # 2) Submodule SHAs, two-way (🎯T78): the manifest must reference every
    # submodule in the tree, and every submodule it references must still
    # exist. Without the converse, swapping a submodule and forgetting to
    # refresh the manifest would pass silently.
    actual_shas = tree.submodules()
    manifest_shas = manifest.get("submodule_shas", {})
    for rel, expected in manifest_shas.items():
        actual = actual_shas.get(rel)
        if actual is None:
            errors.append(f"submodule not configured: {rel}")
        elif actual != expected:
            errors.append(
                f"submodule SHA changed: {rel}\n"
                f"    expected {expected[:12]}\n"
                f"    actual   {actual[:12]}"
            )
    for rel in actual_shas:
        if rel not in manifest_shas:
            errors.append(f"submodule not in manifest: {rel}")

    # 3) Source inputs.
    for rel, expected in (manifest.get("inputs") or {}).items():
        data = tree.read(rel)
        if data is None:
            errors.append(f"missing input: {rel}")
        elif sha256_bytes(data) != expected:
            errors.append(f"input changed: {rel}")

    return errors


def manifest_touched_paths(manifest: dict, manifest_rel: str) -> set[str]:
    """Paths whose change obliges a refresh of this manifest."""
    return (
        set(manifest.get("scripts") or {})
        | set(manifest.get("inputs") or {})
        | set(manifest.get("submodule_shas", {}))
        | {manifest_rel}
    )
