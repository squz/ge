#!/usr/bin/env python3
"""Verify prebuilt/<platform>/manifest.json against a tree.

This is the **staleness oracle**: it answers "were these archives cooked
from the sources that are on disk right now?" It does NOT care whether
archives are committed -- that is `tools/verify-prebuilds.py`'s job, and
after the Phase 1 LFS exit the two questions are genuinely separate.

The manifest is tree-derived and tracked (🎯T187); machine-local facts live
in the gitignored cook.json beside the archives (see tools/cook_identity.py).
So the same manifest can be checked three ways:

  tools/verify-manifest.py                       # working tree (default)
  tools/verify-manifest.py --platform ios-arm64
  tools/verify-manifest.py --bound               # + the local cook record
  tools/verify-manifest.py --rev HEAD            # the committed tree
  tools/verify-manifest.py --index               # the staged tree
  tools/verify-manifest.py --index --staged-only # ... only if the commit
                                                 #     touches a cook input

* Working tree: do the recorded script hashes, submodule SHAs and input
  hashes match the files on disk?
* `--bound` (what ensure-prebuilt.sh asks): additionally, was the local
  archive set cooked against exactly this manifest (cook.json's
  `manifest_sha256`), and does the Android archive set honour the NDK pin?
* `--rev` / `--index`: does the *committed* (or about-to-be-committed)
  manifest describe the committed (staged) tree? This is the standing check
  that fails a commit changing a cook input without refreshing the identity
  (🎯T194): pre-commit hook, CI, and `make cook-identity-check`.

Exit 0 when everything matches. Exit 1 with a per-file diagnostic otherwise,
naming the command that repairs it.

Split out of the pre-Phase-1 `verify-prebuilds.py`, which conflated this
check with "are binaries tracked in git?". Archive integrity (cook.json <->
.a on disk) remains `tools/verify-cook.py`.

Copyright 2026 Marcelo Cantos
SPDX-License-Identifier: Apache-2.0
"""

from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import cook_identity as ci  # noqa: E402

REPO_ROOT = Path(
    os.environ.get("GE_REPO_ROOT") or Path(__file__).resolve().parent.parent
).resolve()

# Android NDK ABI floor (T100). Keep in sync with GE_ANDROID_NDK_MAJOR in
# tools/prebuild.sh. A newer cook NDK bakes in libc++ exception-ABI
# symbols the consumer's older runtime cannot resolve at link time.
ANDROID_NDK_MAJOR_PIN = "27"

REFRESH_HINT = (
    "Refresh the committed identity (no cook needed for a re-hash):\n"
    "    make cook-identity            # or: python3 tools/write-manifest.py --refresh\n"
    "  A NEW include (a header a source did not read before) is only found by\n"
    "  compiling; for that run, per platform:\n"
    "    tools/prebuild.sh --identity-only <platform>"
)


def load_local_cook(prebuilt_dir: Path) -> dict | None:
    cook_path = prebuilt_dir / "cook.json"
    if not cook_path.is_file():
        return None
    try:
        return json.loads(cook_path.read_text())
    except (OSError, json.JSONDecodeError):
        return None


def verify_manifest(
    manifest: dict, manifest_path: Path, tree: ci.TreeSource, *, bound: bool
) -> list[str]:
    if manifest.get("version") not in ci.SUPPORTED_MANIFEST_VERSIONS:
        return [
            f"unsupported manifest version {manifest.get('version')}"
            f" (verifier accepts {sorted(ci.SUPPORTED_MANIFEST_VERSIONS)})"
        ]

    errors = ci.check_manifest(manifest, tree)

    # Legacy (v1/v2) manifests carried the toolchain; v3 keeps it in the
    # local cook record.
    toolchain = manifest.get("toolchain", {})

    if bound:
        cook = load_local_cook(manifest_path.parent)
        if cook is None:
            errors.append(
                f"no local cook record ({manifest_path.parent / 'cook.json'}): "
                "these archives were not cooked on this machine"
            )
        else:
            toolchain = cook.get("toolchain", toolchain)
            want = cook.get("manifest_sha256")
            have = ci.sha256_file(manifest_path)
            if want is None:
                errors.append(
                    "cook.json predates the cook-identity split and does not name "
                    "the manifest it was cooked against"
                )
            elif want != have:
                errors.append(
                    "archives were cooked against a different manifest "
                    "(cook.json manifest_sha256 != sha256 of manifest.json)"
                )

    # Android NDK ABI pin (T100): a property of the local cook's toolchain.
    if manifest_path.parent.name.startswith("android-arm64") and (
        bound or "toolchain" in manifest
    ):
        ndk_path = toolchain.get("ndk_path", "")
        ndk_major = Path(ndk_path).name.split(".", 1)[0] if ndk_path else ""
        if ndk_major != ANDROID_NDK_MAJOR_PIN:
            errors.append(
                f"android prebuilt built with NDK r{ndk_major or '?'}, "
                f"expected r{ANDROID_NDK_MAJOR_PIN} (T100). Rebuild with: "
                f"GE_ANDROID_NDK_MAJOR={ANDROID_NDK_MAJOR_PIN} "
                f"tools/prebuild.sh android-arm64"
            )

    return errors


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n", 1)[0])
    parser.add_argument(
        "--platform",
        default=None,
        help="Scope to one platform dir (e.g. ios-arm64, android-arm64-debug). "
             "Default: every prebuilt/*/manifest.json.",
    )
    parser.add_argument(
        "--bound",
        action="store_true",
        help="Also require the local cook.json to name this exact manifest "
             "(and, for Android, the NDK pin). What ensure-prebuilt.sh asks.",
    )
    src = parser.add_mutually_exclusive_group()
    src.add_argument(
        "--rev",
        metavar="REV",
        help="Check the manifest in git revision REV against REV's own tree "
             "(CI; needs no checkout and no submodules).",
    )
    src.add_argument(
        "--index",
        action="store_true",
        help="Check the staged manifest against the staged tree (pre-commit).",
    )
    parser.add_argument(
        "--staged-only",
        action="store_true",
        help="With --index: succeed without checking unless the staged change "
             "touches a recorded script, input, submodule or manifest.",
    )
    args = parser.parse_args()

    if args.bound and (args.rev or args.index):
        parser.error("--bound reads the local cook; it only makes sense on the working tree")
    if args.staged_only and not args.index:
        parser.error("--staged-only requires --index")

    tree: ci.TreeSource
    if args.rev or args.index:
        tree = ci.GitTree(REPO_ROOT, args.rev)  # rev None => index
    else:
        tree = ci.WorkingTree(REPO_ROOT)

    if args.platform:
        manifest_rels = [f"prebuilt/{args.platform}/manifest.json"]
    elif isinstance(tree, ci.GitTree):
        manifest_rels = sorted(
            p for p in tree.paths()
            if p.startswith("prebuilt/") and p.endswith("/manifest.json")
        )
    else:
        manifest_rels = sorted(
            p.relative_to(REPO_ROOT).as_posix()
            for p in (REPO_ROOT / "prebuilt").glob("*/manifest.json")
        )

    if not manifest_rels:
        print(
            "error: no prebuilt/*/manifest.json found. Run `make prebuild`.",
            file=sys.stderr,
        )
        return 1

    # Where the manifests come from: the same source as the tree they are
    # checked against, so --rev/--index judge the *committed* identity.
    def load(rel: str) -> tuple[dict | None, Path]:
        if isinstance(tree, ci.GitTree):
            data = tree.read(rel)
            return (json.loads(data) if data is not None else None), REPO_ROOT / rel
        p = REPO_ROOT / rel
        return (json.loads(p.read_text()) if p.is_file() else None), p

    if args.staged_only:
        staged = set(
            subprocess.check_output(
                ["git", "diff", "--cached", "--name-only", "-z", "--diff-filter=ACMRD"],
                cwd=REPO_ROOT,
            ).decode().split("\0")
        ) - {""}
        touched: set[str] = set()
        for rel in manifest_rels:
            m, _ = load(rel)
            if m is not None:
                touched |= ci.manifest_touched_paths(m, rel)
        if not (staged & touched):
            return 0

    all_errors: list[tuple[str, str]] = []
    checked: list[str] = []
    for rel in manifest_rels:
        platform = Path(rel).parent.name
        manifest, manifest_path = load(rel)
        if manifest is None:
            all_errors.append((platform, f"manifest missing: {rel}"))
            continue
        checked.append(platform)
        # manifest_path is consulted only for the local-cook lookups, which
        # --rev/--index (never --bound) do not make.
        for e in verify_manifest(manifest, manifest_path, tree, bound=args.bound):
            all_errors.append((platform, e))

    if isinstance(tree, ci.GitTree):
        tree.close()

    if all_errors:
        what = tree.description
        print(
            f"ERROR: prebuilt cook identity is stale vs {what}.", file=sys.stderr
        )
        print("", file=sys.stderr)
        for platform, e in all_errors:
            print(f"  [{platform}] {e}", file=sys.stderr)
        print("", file=sys.stderr)
        if isinstance(tree, ci.GitTree):
            print(
                "A commit changed a cook input (source, header, script or "
                "submodule pointer) without refreshing the committed identity.",
                file=sys.stderr,
            )
            print(REFRESH_HINT, file=sys.stderr)
        else:
            print(
                "Re-cook: make prebuild   (or tools/prebuild.sh <platform>)",
                file=sys.stderr,
            )
        return 1

    print(f"manifest ok: {', '.join(checked)} match {tree.description}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
