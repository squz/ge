#!/usr/bin/env python3
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""Check the compiled GeActivity in the release AAB before upload (🎯T250)."""

import argparse
import subprocess
import xml.etree.ElementTree as ET

ANDROID = '{http://schemas.android.com/apk/res/android}'
# SDK 36 individual flags. test_templates.py checks this against the SDK.
REQUIRED_CONFIG_CHANGES = 0xD000FFFF


def check_config_changes(manifest: ET.Element) -> int:
    activity = manifest.find(f"./application/activity[@{ANDROID}name='ge.GeActivity']")
    if activity is None:
        raise SystemExit('android-release: missing ge.GeActivity')
    value = activity.get(ANDROID + 'configChanges', '0')
    try:
        handled = int(value, 0)
    except ValueError:
        raise SystemExit(f'android-release: invalid compiled configChanges {value!r}') from None
    missing = REQUIRED_CONFIG_CHANGES & ~handled
    if missing:
        raise SystemExit(f'android-release: GeActivity missing configChanges bits {missing:#010x}')
    return handled


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('aab')
    args = parser.parse_args()
    try:
        xml = subprocess.check_output(['bundletool', 'dump', 'manifest', '--bundle=' + args.aab])
        handled = check_config_changes(ET.fromstring(xml))
    except (OSError, subprocess.CalledProcessError, ET.ParseError) as exc:
        raise SystemExit(f'android-release: cannot read manifest from {args.aab}: {exc}') from exc
    print(f'GeActivity configChanges {handled:#010x} verified in {args.aab}')
