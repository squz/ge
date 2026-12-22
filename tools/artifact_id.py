#!/usr/bin/env python3
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""Print the app id of the artifact a lane is about to install or launch (🎯T252).

Every lab, e2e, perf and screenshot lane launches the app it just deployed, so
the id it launches comes from that artifact and from nowhere else. A hardcoded
default is the store id, and a dev build (APP_ID.dev) installed beside it is a
different app: the lane would start the App Store app, or nothing, and report on
the wrong thing. A lane reads the id with this tool (or `artifact_id()`), and a
missing or unreadable artifact stops the lane with a message naming it; there is
no fallback id.

  artifact_id.py ios/build/Build/Products/Debug-iphonesimulator/Game.app
  artifact_id.py Game.ipa | Game.xcarchive | app-debug.apk | app-release.aab
  artifact_id.py DIR            (a directory holding exactly one .app or .apk)

Prints the id and nothing else on stdout, so `id=$(artifact_id.py "$app")` is
safe under `set -e`. Exit 1 on any failure, with `artifact-id: FAIL:` on stderr.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_app_identity as ident  # noqa: E402


class ArtifactIdError(Exception):
    pass


def artifact_id(path: str) -> str:
    """The app id the artifact at `path` carries. Raises ArtifactIdError."""
    if not path:
        raise ArtifactIdError('no artifact path: the lane has nothing to read an app id from')
    if not os.path.exists(path):
        raise ArtifactIdError(f'{path}: no such artifact (was it built?)')
    try:
        path = path.rstrip('/') if path != '/' else path
        if path.endswith('.ipa'):
            found = ident.ipa_app_id(path)
        elif path.endswith('.xcarchive'):
            found = ident.xcarchive_app_id(path)
        elif path.endswith('.aab'):
            found = ident.aab_manifest(path).get('package', '')
        elif path.endswith('.apk'):
            found = ident.apk_package(path)
        elif os.path.isdir(path) and not path.endswith('.app') and _only(path, '.apk'):
            found = ident.apk_package(ident.find_apk(path))
        else:
            found = ident.ios_app_id(ident.find_ios_app(path))
    except ident.IdentityError as exc:
        raise ArtifactIdError(str(exc)) from exc
    except Exception as exc:  # unreadable plist, missing aapt2, corrupt zip ...
        raise ArtifactIdError(f'{path}: cannot read an app id: {exc}') from exc
    if not found or not isinstance(found, str):
        raise ArtifactIdError(f'{path}: the artifact carries no app id')
    return found


def _only(directory: str, suffix: str) -> bool:
    return any(name.endswith(suffix) for name in os.listdir(directory)) \
        and not any(name.endswith('.app') for name in os.listdir(directory))


def main(argv=None) -> int:
    args = sys.argv[1:] if argv is None else argv
    if len(args) != 1:
        print('usage: artifact_id.py ARTIFACT', file=sys.stderr)
        return 2
    try:
        print(artifact_id(args[0]))
    except ArtifactIdError as exc:
        print(f'artifact-id: FAIL: {exc}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
