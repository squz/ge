#!/usr/bin/env python3
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""Fail a release APK or AAB that carries ge's development-only machinery.

A release or Play build must not contain:
  - the baked spyder dial-in address (resource ge_spyder_dial),
  - the app channel itself (native code compiled without NDEBUG),
  - the self-updater (class ge.GeDevUpdate) or the
    REQUEST_INSTALL_PACKAGES permission it needs, which Play policy rejects.

It reads the bytes that ship, not the build scripts that should have left
them out: each marker is searched in its file class (manifest, resource
table, dex, native libraries) in both UTF-8 and UTF-16LE, the encodings
Android's binary XML and resource string pools use.
"""

import argparse
import sys
import zipfile

# (what, file-name predicate, marker)
MARKERS = [
    ('spyder dial-in address resource',
     lambda n: n.endswith('resources.arsc') or n.endswith('resources.pb'),
     'ge_spyder_dial'),
    ('REQUEST_INSTALL_PACKAGES permission',
     lambda n: n.endswith('AndroidManifest.xml'),
     'android.permission.REQUEST_INSTALL_PACKAGES'),
    ('self-updater class ge.GeDevUpdate',
     lambda n: n.endswith('.dex'),
     'Lge/GeDevUpdate'),
    ('app channel native code (built without NDEBUG)',
     lambda n: n.endswith('.so'),
     'appchannel: dialing spyder'),
]


def findings(path):
    out = []
    with zipfile.ZipFile(path) as z:
        names = z.namelist()
        if not any(n.endswith('AndroidManifest.xml') for n in names):
            raise SystemExit(f'android-release-clean: {path} has no AndroidManifest.xml; not an APK/AAB')
        for what, wanted, marker in MARKERS:
            needles = (marker.encode('utf-8'), marker.encode('utf-16-le'))
            for name in names:
                if not wanted(name):
                    continue
                data = z.read(name)
                if any(n in data for n in needles):
                    out.append(f'{what} in {name}')
                    break
    return out


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('artifact', nargs='+', help='release .apk or .aab')
    args = parser.parse_args(argv)
    bad = False
    for path in args.artifact:
        found = findings(path)
        if found:
            bad = True
            for f in found:
                print(f'android-release-clean: {path}: {f}', file=sys.stderr)
        else:
            print(f'android-release-clean: {path}: no development machinery')
    if bad:
        print('android-release-clean: a release build must not contain ge development '
              'machinery (see tools/check_android_release_clean.py)', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
