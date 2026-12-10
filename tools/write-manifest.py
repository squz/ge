#!/usr/bin/env python3
"""Write prebuilt/<platform>/manifest.json -- the tree-derived cook identity.

Called at the end of `tools/prebuild.sh <platform>`. Aggregates the `.d`
files clang wrote next to each `.o`, filters paths to the ge repo root
(drops system headers + paths inside submodules), hashes each input, and
writes a JSON manifest that is committed alongside the sources.

The manifest holds only what is a property of the *tree*: controlling
script hashes, submodule pointers and input hashes (🎯T187). Everything
that depends on the machine that cooked -- toolchain, SDK path, flags,
archive hashes, cook time -- lives in the gitignored cook.json beside the
archives. That is what lets a cook on a clean checkout leave the tree clean:
the same tree always produces the same manifest bytes.

Usage:
    python3 tools/write-manifest.py --platform ios-arm64          # from depfiles
    python3 tools/write-manifest.py --platform ios-arm64 --bind-cook
    python3 tools/write-manifest.py --refresh                     # every manifest
    python3 tools/write-manifest.py --refresh --platform web-wasm

`--bind-cook` (prebuild.sh) additionally records `toolchain` and the SHA-256
of the manifest just written into cook.json, so the local archives are tied
to exactly this identity.

`--refresh` re-hashes the recorded inputs, scripts and submodule pointers
without compiling -- the cheap repair after editing a cook input. Inputs the
local depfiles (build/prebuilt/<platform>/, present after any cook or
`prebuild.sh --identity-only`) name that the manifest did not are added; a
header no source read before is only discovered by compiling, so a refresh
of a platform whose depfiles are absent or old cannot find it.

Default platform is `ios-arm64` for backward compatibility with the
original T71 caller.

The manifest's purpose is to let tools/verify-manifest.py detect when the
prebuilts are stale relative to the source tree (locally, on commit via
the pre-commit hook, and in CI) without re-compiling.

Submodule contents are captured by `submodule_shas` (the commit pointer
recorded in the superproject's tree) rather than file hashes — that's
enough to detect bumps, and avoids needing submodule init on CI.

Copyright 2026 Marcelo Cantos
SPDX-License-Identifier: Apache-2.0
"""

from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import cook_identity as ci  # noqa: E402

REPO_ROOT = Path(
    os.environ.get("GE_REPO_ROOT") or Path(__file__).resolve().parent.parent
).resolve()

# Only scripts whose contents can change the *archive bytes* belong here.
# A change to one of these makes every cooked .a suspect, so the manifest
# records their hashes and tools/verify-manifest.py forces a recook.
#
# Deliberately excluded, because editing them cannot alter a cooked
# archive and listing them made "we changed how we describe or check the
# cook" mean "every consumer rebuilds everything":
#   - tools/verify-prebuilds.py  (are binaries tracked in git?)
#   - tools/verify-cook.py       (does cook.json match the .a on disk?)
#   - tools/write-manifest.py    (this file — emits metadata, not archives;
#                                 schema changes are guarded by "version")
SCRIPTS_TO_HASH_COMMON = [
    "tools/lift-headers.sh",
    "tools/prebuild.sh",
]
SUPPORTED_BASE_PLATFORMS = ("ios-arm64", "ios-arm64-simulator", "android-arm64")
# Release trees: prebuilt/<base>/ (plus web-wasm, 🎯T157 — no debug flavor).
# Debug trees: prebuilt/<base>-debug/ (same toolchain; -g archives for
# native stepping).
SUPPORTED_PLATFORMS = (
    SUPPORTED_BASE_PLATFORMS
    + ("web-wasm",)
    + tuple(f"{p}-debug" for p in SUPPORTED_BASE_PLATFORMS)
)


sha256_file = ci.sha256_file


def parse_depfile(path: Path) -> list[str]:
    """Parse a Make-format dependency file. Returns dependency paths.

    Clang's `-MP` adds phony "header.h:" rules (one per included header,
    with no dependencies) so make doesn't choke if a header is later
    deleted. Skip any line that has its own `:` — that's a rule head,
    not a dependency. Only collect tokens between the FIRST rule's `:`
    and the next rule head."""
    deps: list[str] = []
    text = path.read_text()
    # Collapse line continuations so each logical Make line is one Python line.
    logical = text.replace("\\\n", " ")
    # First line is the real rule: "build/.../foo.o: src/foo.cpp <header>...".
    # Subsequent lines (from -MP) are "<header>:" with nothing after.
    seen_first_rule = False
    for line in logical.split("\n"):
        if ":" in line:
            if not seen_first_rule:
                seen_first_rule = True
                _, _, after = line.partition(":")
                for tok in after.split():
                    if tok and tok != "\\":
                        deps.append(tok)
            # All other ":" lines are -MP phony rules — skip.
        else:
            # Pure continuation-only line (rare) or empty.
            for tok in line.split():
                if tok and tok != "\\":
                    deps.append(tok)
    return deps


def aggregate_depfile_paths(depfile_root: Path) -> set[Path]:
    """Walk all .d files under build/prebuilt/<platform>/, parse, return
    the union of dependency paths as absolute paths."""
    paths: set[Path] = set()
    for d in depfile_root.rglob("*.d"):
        for tok in parse_depfile(d):
            paths.add(Path(tok).resolve())
    return paths


def is_submodule_path(rel: str, submodule_paths: list[str]) -> bool:
    for sm in submodule_paths:
        if rel == sm or rel.startswith(sm + "/"):
            return True
    return False


def get_submodule_info() -> tuple[dict[str, str], list[str]]:
    """Returns ({submodule_path: committed_sha}, [submodule_paths])."""
    out = subprocess.check_output(
        ["git", "submodule", "status"], cwd=REPO_ROOT, text=True
    )
    shas: dict[str, str] = {}
    paths: list[str] = []
    for line in out.splitlines():
        # Format: " <sha> <path> (<describe>)" — leading char varies (-/+/U/space).
        m = re.match(r"^[ \-+U]([0-9a-f]+)\s+(\S+)", line)
        if not m:
            continue
        sha, path = m.group(1), m.group(2)
        shas[path] = sha
        paths.append(path)
    return shas, paths


def get_toolchain_ios(platform: str) -> dict[str, str]:
    """iOS xcode/SDK/clang versions for diagnostic clarity. Not a
    fail-stop in the verifier; just recorded."""
    def run(cmd: list[str]) -> str:
        try:
            return subprocess.check_output(cmd, text=True, stderr=subprocess.DEVNULL).strip()
        except Exception:
            return "<unavailable>"

    sdk = "iphonesimulator" if platform == "ios-arm64-simulator" else "iphoneos"
    clang_full = run(["xcrun", "--sdk", sdk, "clang", "--version"])
    clang_line = clang_full.split("\n", 1)[0] if clang_full else "<unavailable>"
    return {
        "clang": clang_line,
        "sdk": sdk,
        "sdk_path": run(["xcrun", "--sdk", sdk, "--show-sdk-path"]),
        "sdk_version": run(["xcrun", "--sdk", sdk, "--show-sdk-version"]),
    }


def get_toolchain_android() -> dict[str, str]:
    """Android NDK clang version + NDK path. Reads $ANDROID_NDK_HOME or
    auto-detects under ~/Library/Android/sdk/ndk/."""
    def run(cmd: list[str]) -> str:
        try:
            return subprocess.check_output(cmd, text=True, stderr=subprocess.DEVNULL).strip()
        except Exception:
            return "<unavailable>"

    ndk = os.environ.get("ANDROID_NDK_HOME", "")
    if not ndk:
        ndk_dir = Path.home() / "Library/Android/sdk/ndk"
        if ndk_dir.is_dir():
            cands = sorted(ndk_dir.iterdir())
            if cands:
                ndk = str(cands[-1])
    if not ndk or not Path(ndk).is_dir():
        return {"clang": "<unavailable>", "ndk_path": "<unavailable>"}

    # Find the host triple (darwin-x86_64 / linux-x86_64).
    host_dir = Path(ndk) / "toolchains/llvm/prebuilt"
    if host_dir.is_dir():
        hosts = list(host_dir.iterdir())
        if hosts:
            clang = hosts[0] / "bin/clang"
            full = run([str(clang), "--version"])
            clang_line = full.split("\n", 1)[0] if full else "<unavailable>"
            return {"clang": clang_line, "ndk_path": ndk}
    return {"clang": "<unavailable>", "ndk_path": ndk}


def get_toolchain_web() -> dict[str, str]:
    """Emscripten version (🎯T157). emcc from PATH, same resolution as
    tools/prebuild.sh's web-wasm case."""
    try:
        full = subprocess.check_output(
            ["emcc", "--version"], text=True, stderr=subprocess.DEVNULL
        ).strip()
        emcc_line = full.split("\n", 1)[0] if full else "<unavailable>"
    except Exception:
        emcc_line = "<unavailable>"
    return {"emcc": emcc_line}


def discover_inputs(
    depfile_root: Path, submodule_paths: list[str]
) -> tuple[dict[str, str], dict[str, int]]:
    """Hash every repo-internal, non-submodule, non-generated file the
    compiler read, per the depfiles under depfile_root."""
    inputs: dict[str, str] = {}
    skipped = {"system": 0, "submodule": 0, "generated": 0}
    for abs_p in sorted(aggregate_depfile_paths(depfile_root)):
        try:
            rel = abs_p.relative_to(REPO_ROOT).as_posix()
        except ValueError:
            skipped["system"] += 1
            continue
        if is_submodule_path(rel, submodule_paths):
            skipped["submodule"] += 1
            continue
        # Anything under build/ is a build-time intermediate that won't
        # exist on a fresh clone, so it would fail the verifier there.
        if rel.startswith("build/"):
            skipped["generated"] += 1
            continue
        if not abs_p.exists():
            print(f"warning: depfile referenced missing file: {rel}", file=sys.stderr)
            continue
        inputs[rel] = sha256_file(abs_p)
    return inputs, skipped


def require_tracked(inputs: dict[str, str]) -> None:
    """The manifest is committed, so every input in it must be a committed
    file. An untracked or ignored input (a generated header under vendor/, say)
    is a function of this machine, not of the tree: the committed identity
    could never be reproduced elsewhere and CI would report it missing."""
    out = subprocess.check_output(["git", "ls-files", "-z"], cwd=REPO_ROOT)
    tracked = {p.decode() for p in out.split(b"\0") if p}
    bad = sorted(rel for rel in inputs if rel not in tracked)
    if bad:
        print(
            "error: cook inputs that git does not track -- the manifest would "
            "describe this machine, not the tree:",
            file=sys.stderr,
        )
        for rel in bad:
            print(f"  {rel}", file=sys.stderr)
        print(
            "Track them (git add), or have the cook generate them under build/.",
            file=sys.stderr,
        )
        raise SystemExit(1)


def hash_scripts() -> dict[str, str]:
    # After tools/prebuild.sh consolidation there is a single unified script
    # driving every platform — a change to it invalidates every platform's
    # manifest, which is the right behaviour given the case-statement inside.
    scripts: dict[str, str] = {}
    for script_rel in SCRIPTS_TO_HASH_COMMON:
        script_path = REPO_ROOT / script_rel
        if script_path.exists():
            scripts[script_rel] = sha256_file(script_path)
    return dict(sorted(scripts.items()))


def build_manifest(platform: str, inputs: dict[str, str], submodule_shas: dict[str, str]) -> dict:
    base_platform = platform.removesuffix("-debug")
    return {
        "version": ci.MANIFEST_VERSION,
        "platform": platform,
        "base_platform": base_platform,
        "config": "debug" if platform.endswith("-debug") else "release",
        "scripts": hash_scripts(),
        "submodule_shas": dict(sorted(submodule_shas.items())),
        "inputs": dict(sorted(inputs.items())),
    }


def write_json(path: Path, doc: dict) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with open(path, "w") as f:
        json.dump(doc, f, indent=2)
        f.write("\n")


def bind_cook(prebuilt_dir: Path, manifest_path: Path, platform: str) -> None:
    """Record the machine-local half of the identity in cook.json: the
    toolchain, and the hash of the manifest these archives answer to."""
    cook_path = prebuilt_dir / "cook.json"
    if not cook_path.is_file():
        print(f"error: --bind-cook needs {cook_path} (written by prebuild.sh)", file=sys.stderr)
        raise SystemExit(1)
    cook = json.loads(cook_path.read_text())
    base_platform = platform.removesuffix("-debug")
    if base_platform.startswith("ios-"):
        toolchain = get_toolchain_ios(base_platform)
    elif base_platform == "web-wasm":
        toolchain = get_toolchain_web()
    else:
        toolchain = get_toolchain_android()
    cook["version"] = ci.COOK_VERSION
    cook["toolchain"] = toolchain
    cook["manifest_sha256"] = sha256_file(manifest_path)
    write_json(cook_path, cook)


def cook_manifest(platform: str, merge_existing: bool, bind: bool) -> int:
    depfile_root = REPO_ROOT / f"build/prebuilt/{platform}"
    prebuilt_dir = REPO_ROOT / f"prebuilt/{platform}"
    manifest_path = prebuilt_dir / "manifest.json"

    if not depfile_root.exists():
        print(
            f"error: {depfile_root} doesn't exist. Run "
            f"`make prebuild-{platform}` first.",
            file=sys.stderr,
        )
        return 1

    submodule_shas, submodule_paths = get_submodule_info()
    inputs, skipped = discover_inputs(depfile_root, submodule_paths)

    if merge_existing and manifest_path.exists():
        with open(manifest_path) as f:
            old_manifest = json.load(f)
        for rel, expected in old_manifest.get("inputs", {}).items():
            inputs.setdefault(rel, expected)

    require_tracked(inputs)
    manifest = build_manifest(platform, inputs, submodule_shas)
    write_json(manifest_path, manifest)
    if bind:
        bind_cook(prebuilt_dir, manifest_path, platform)

    print(f"wrote {manifest_path.relative_to(REPO_ROOT)}")
    print(f"  scripts:        {len(manifest['scripts']):4d}")
    print(f"  submodules:     {len(submodule_shas):4d}")
    print(f"  inputs:         {len(inputs):4d}")
    print(
        f"  filtered:       {skipped['system']} system, "
        f"{skipped['submodule']} submodule, {skipped['generated']} generated"
    )
    return 0


def refresh_manifest(platform: str) -> int:
    """Re-hash the recorded identity against the working tree, no compile."""
    manifest_path = REPO_ROOT / f"prebuilt/{platform}/manifest.json"
    old = json.loads(manifest_path.read_text()) if manifest_path.is_file() else {}
    submodule_shas, submodule_paths = get_submodule_info()

    names = set(old.get("inputs", {}))
    depfile_root = REPO_ROOT / f"build/prebuilt/{platform}"
    discovered = 0
    if depfile_root.exists():
        found, _ = discover_inputs(depfile_root, submodule_paths)
        discovered = len(set(found) - names)
        names |= set(found)

    inputs: dict[str, str] = {}
    dropped = []
    for rel in sorted(names):
        p = REPO_ROOT / rel
        if p.is_file():
            inputs[rel] = sha256_file(p)
        else:
            dropped.append(rel)

    require_tracked(inputs)
    manifest = build_manifest(platform, inputs, submodule_shas)
    if manifest == old:
        print(f"unchanged {manifest_path.relative_to(REPO_ROOT)}")
        return 0
    write_json(manifest_path, manifest)
    changed = sum(1 for k, v in inputs.items() if old.get("inputs", {}).get(k) != v)
    print(
        f"refreshed {manifest_path.relative_to(REPO_ROOT)}: "
        f"{changed} input(s) re-hashed/added ({discovered} newly discovered from "
        f"local depfiles), {len(dropped)} dropped"
    )
    for rel in dropped:
        print(f"  dropped (no longer exists): {rel}")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n", 1)[0])
    parser.add_argument(
        "--platform",
        default=None,
        choices=SUPPORTED_PLATFORMS,
        help="Platform directory under prebuilt/ to manifest "
             "(default: ios-arm64; with --refresh, every platform that has a manifest).",
    )
    parser.add_argument(
        "--bind-cook",
        action="store_true",
        help="Also record toolchain + manifest hash in the local cook.json.",
    )
    parser.add_argument(
        "--refresh",
        action="store_true",
        help="Re-hash the recorded identity against the tree instead of "
             "reading depfiles. No compile.",
    )
    parser.add_argument(
        "--merge-existing-inputs",
        action="store_true",
        help=(
            "Preserve input hashes from an existing manifest when this run did "
            "not emit depfiles for them. Used by libge-only prebuilds so "
            "unchanged vendor archive inputs remain verified without rebuilding "
            "vendor libraries."
        ),
    )
    args = parser.parse_args()

    if args.refresh:
        if args.bind_cook:
            parser.error("--refresh does not cook; there is nothing to bind")
        if args.platform:
            platforms = [args.platform]
        else:
            platforms = sorted(
                d.parent.name for d in (REPO_ROOT / "prebuilt").glob("*/manifest.json")
            )
        rc = 0
        for plat in platforms:
            rc |= refresh_manifest(plat)
        return rc

    return cook_manifest(args.platform or "ios-arm64", args.merge_existing_inputs, args.bind_cook)


if __name__ == "__main__":
    sys.exit(main())
