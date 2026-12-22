#!/usr/bin/env python3
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""Fail when an iOS export or upload happens outside the checked choke points (🎯T252).

An iOS build leaves for Apple through exactly two places, and each reads the
app's id back before anything goes:

  tools/ios-export.sh   xcodebuild -exportArchive (archive checked, any .ipa checked)
  fastlane/Fastfile     build_ipa / upload_testflight (the .ipa is checked)

A lane that exports or uploads some other way (a Makefile calling xcodebuild
-exportArchive, a cv rule running altool, a script calling pilot) can ship the
dev app (APP_ID.dev) with nothing noticing. This audit reads the repo's tracked
files and fails on any of those primitives in a file that is not a choke point.

  check_ios_upload_paths.py [ROOT]      (default: the current directory)

Docs, ledgers and test fixtures are not lanes and are skipped; a repo that
vendors ge as a submodule is audited without it (git lists a submodule as one
entry; ge audits itself).
"""

import os
import re
import subprocess
import sys

# Files that can hold a lane. Source code (C++, Swift, ...) is not one.
LANE_FILES = re.compile(r'(?:^|/)(?:Makefile|cvfile|Fastfile)$|\.(?:mk|cv|sh|rb|py|star|yml|yaml)$')
# Fastlane actions are Ruby calls; `deliver(` is also an ordinary function name
# elsewhere, so they are only read in Fastfiles and Ruby / shell files.
FASTLANE_FILES = re.compile(r'(?:^|/)Fastfile$|\.(?:rb|sh)$')

PRIMITIVES = [
    ('xcodebuild -exportArchive', re.compile(r'-exportArchive\b'), LANE_FILES),
    ('altool', re.compile(r'\baltool\b'), LANE_FILES),
    ('iTMSTransporter', re.compile(r'\biTMSTransporter\b'), LANE_FILES),
    ('Transporter upload', re.compile(r'\bxcrun\s+(?:--\S+\s+)*Transporter\b'), LANE_FILES),
    ('fastlane pilot / upload_to_testflight', re.compile(r'\b(?:pilot|upload_to_testflight)\s*\('), FASTLANE_FILES),
    ('fastlane deliver / upload_to_app_store', re.compile(r'\b(?:deliver|upload_to_app_store)\s*\('), FASTLANE_FILES),
]

# Paths (relative to ROOT) that are the choke points: they own the primitives.
CHOKE_POINTS = {
    'tools/ios-export.sh',
    'ge/tools/ios-export.sh',
    'fastlane/Fastfile',
    'ge/fastlane/Fastfile',
}
# Not lanes: they describe or test the primitives.
SKIP_SUFFIXES = ('.md', '.txt', '.rst')
SKIP_NAMES = {'bullseye.yaml', 'hygiene.yaml', 'check_ios_upload_paths.py', 'check_app_identity.py'}
SKIP_DIR_PREFIXES = ('docs/', 'vendor/', 'test/', 'tests/', 'build/', 'node_modules/')


def tracked_files(root: str) -> list:
    out = subprocess.run(['git', '-C', root, 'ls-files', '-z'], check=True,
                         capture_output=True, text=True).stdout
    return [p for p in out.split('\0') if p]


def skipped(rel: str) -> bool:
    base = os.path.basename(rel)
    return (base in SKIP_NAMES or base.startswith('test_') or base.endswith(SKIP_SUFFIXES)
            or rel.startswith(SKIP_DIR_PREFIXES))


def audit(root: str) -> list:
    findings = []
    for rel in tracked_files(root):
        if rel in CHOKE_POINTS or skipped(rel) or not LANE_FILES.search(rel):
            continue
        path = os.path.join(root, rel)
        if os.path.islink(path) or not os.path.isfile(path):
            continue
        try:
            with open(path, encoding='utf-8') as f:
                lines = f.read().splitlines()
        except (UnicodeDecodeError, OSError):
            continue   # binary or unreadable: not a lane
        for n, line in enumerate(lines, 1):
            code = line.split('#', 1)[0]
            for label, pattern, files in PRIMITIVES:
                if files.search(rel) and pattern.search(code):
                    findings.append((rel, n, label, line.strip()))
    return findings


def main(argv=None) -> int:
    root = os.path.abspath((argv or sys.argv[1:] or ['.'])[0])
    findings = audit(root)
    for rel, n, label, text in findings:
        print(f'ios-upload-paths: FAIL: {rel}:{n}: {label} outside a checked choke point: {text[:140]}',
              file=sys.stderr)
    if findings:
        print('ios-upload-paths: export through ge/tools/ios-export.sh (archive and ipa id are read back), '
              'upload through the fastlane upload_testflight lane (the ipa id is read back).',
              file=sys.stderr)
        return 1
    print(f'ios-upload-paths: ok: no iOS export or upload outside the choke points in {root}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
