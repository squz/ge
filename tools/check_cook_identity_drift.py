#!/usr/bin/env python3
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""Fail when a committed cook identity does not match what the compiler reads.

tools/verify-manifest.py (make cook-identity-check) re-hashes the inputs a
manifest already lists. It cannot see an input the manifest does not list: a
source added to the cook, or a header a source newly includes, is found only by
compiling. So 0b44176 had to refresh ios-arm64 and ios-arm64-simulator after
the dev self-update merge added src/devupdate*, and every iOS cook until then
rewrote the tracked manifest and dirtied the consuming game's tree.

This check does what a cook does to the manifest, without the cook: for every
committed prebuilt/*/manifest.json it runs tools/prebuild.sh --identity-only
(every compile in -fsyntax-only mode, then write-manifest.py), compares the
result with the manifest as found, and puts the original back. The tree is
unchanged when it returns. Any difference is drift; the repair is the command
printed next to it.

web-wasm needs Emscripten (em++ on PATH); each platform needs its own
SDK or NDK. A missing toolchain is a failure, not a skip: a manifest nobody can
re-derive is a manifest nobody checks.
"""

import argparse
import concurrent.futures
import difflib
import json
import os
import subprocess
import sys

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
sys.path.insert(0, TOOLS)
import compile_budget  # noqa: E402

DEBUG_SUFFIX = '-debug'


def committed_keys(root=ROOT):
    prebuilt = os.path.join(root, 'prebuilt')
    return sorted(k for k in os.listdir(prebuilt) if os.path.isfile(os.path.join(prebuilt, k, 'manifest.json')))


def prebuild_args(key):
    """Arguments that re-derive prebuilt/<key>: the key names the platform and the config."""
    if key.endswith(DEBUG_SUFFIX):
        return ['--debug', key[:-len(DEBUG_SUFFIX)]]
    return [key]


def describe_difference(key, before, after):
    """Human lines for what a re-derivation changed in a manifest."""
    try:
        old, new = json.loads(before), json.loads(after)
    except ValueError:
        return [f'{key}: the manifest is not valid JSON']
    lines = []
    for section in sorted(set(old) | set(new)):
        a, b = old.get(section), new.get(section)
        if a == b:
            continue
        if isinstance(a, dict) and isinstance(b, dict):
            lines += [f'{key}: {section}: +{name}' for name in sorted(set(b) - set(a))]
            lines += [f'{key}: {section}: -{name}' for name in sorted(set(a) - set(b))]
            lines += [f'{key}: {section}: ~{name}' for name in sorted(n for n in set(a) & set(b) if a[n] != b[n])]
        else:
            lines.append(f'{key}: {section}: {a!r} -> {b!r}')
    return lines or [f'{key}: bytes differ'] + list(difflib.unified_diff(
        before.splitlines(), after.splitlines(), 'committed', 're-derived', lineterm='', n=0))[:20]


def check_key(key, root=ROOT, prebuild=None):
    """(key, problem lines). Leaves manifest.json as it found it."""
    prebuild = prebuild or [os.path.join(root, 'tools', 'prebuild.sh')]
    path = os.path.join(root, 'prebuilt', key, 'manifest.json')
    with open(path, 'rb') as f:
        original = f.read()
    try:
        proc = compile_budget.run(prebuild + ['--identity-only'] + prebuild_args(key), cwd=root,
                                  stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        with open(path, 'rb') as f:
            rewritten = f.read()
    finally:
        with open(path, 'wb') as f:
            f.write(original)
    if proc.returncode != 0:
        return key, [f'{key}: the identity could not be re-derived (exit {proc.returncode}):'] + proc.stdout.splitlines()[-15:]
    if rewritten == original:
        return key, []
    return key, describe_difference(key, original.decode('utf-8'), rewritten.decode('utf-8'))


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('key', nargs='*', help='prebuilt/<key> directories to check (default: every committed manifest)')
    args = parser.parse_args(argv)
    keys = args.key or committed_keys()
    if not keys:
        print('cook-identity-drift: no prebuilt/*/manifest.json; nothing was checked', file=sys.stderr)
        return 1
    bad = False
    with concurrent.futures.ThreadPoolExecutor(len(keys)) as pool:
        for key, problems in pool.map(check_key, keys):
            if problems:
                bad = True
                print('cook-identity-drift: ' + '\n  '.join(problems), file=sys.stderr)
                print(f'  repair: tools/prebuild.sh --identity-only {" ".join(prebuild_args(key))}', file=sys.stderr)
            else:
                print(f'✓ cook identity matches what the compiler reads: prebuilt/{key}')
    if bad:
        print('cook-identity-drift: commit the repaired manifests with the change that caused the drift.', file=sys.stderr)
    return 1 if bad else 0


if __name__ == '__main__':
    compile_budget.hold()
    sys.exit(main(sys.argv[1:]))
