#!/usr/bin/env python3
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""Fail when a built app carries the wrong identity for its lane (🎯T252).

Dev installs (debug APK, releaseDev APK, development-signed iOS .app) must be
`APP_ID.dev`, so they sit beside the store app. Store artifacts (release APK,
AAB, App Store-signed .app) must be exactly `APP_ID`. A dev build that kept the
store id replaces the Play / App Store install; a store build that picked up
the suffix uploads the wrong app. Both fail the build.

The id is read back from the built artifact, never from a variable the build
set, so a game that forked its gradle file and dropped the apply line, or a
builder that ignored the signing mode, is caught.

  check_app_identity.py --lane dev   --app-id com.squz.x android-apk app-debug.apk   (or a directory holding exactly one .apk)
  check_app_identity.py --lane store --app-id com.squz.x android-aab app-release.aab
  check_app_identity.py --lane dev   --app-id com.squz.x ios-app ios/build-device-dev/Build/Products/Debug-iphoneos
  check_app_identity.py --lane store --app-id com.squz.x ios-ipa build/Game.ipa            (fastlane build_ipa)
  check_app_identity.py --lane store --app-id com.squz.x ios-xcarchive ios/archive/Game.xcarchive   (before export)

The identity follows what the build is for, not how it is signed: a store
archive is signed for development on a machine with no match profile and still
has to be the store app. The .xcarchive check runs before `-exportArchive`, so a
`.dev` archive fails at build time naming the cause, not in Xcode's export with
"App record with bundle identifier ...dev not found".

Android artifacts are also checked for ContentProvider authorities: every
authority must sit under the artifact's own application id, so installing both
apps never fails with INSTALL_FAILED_CONFLICTING_PROVIDER.
"""

import argparse
import glob
import os
import plistlib
import re
import subprocess
import sys
import xml.etree.ElementTree as ET
import zipfile

DEV_SUFFIX = '.dev'
ANDROID = '{http://schemas.android.com/apk/res/android}'


class IdentityError(Exception):
    pass


def expected_id(lane: str, app_id: str) -> str:
    if lane == 'dev':
        return app_id + DEV_SUFFIX
    if lane == 'store':
        return app_id
    raise ValueError(lane)


def check_id(lane: str, app_id: str, actual: str, what: str) -> None:
    want = expected_id(lane, app_id)
    if actual != want:
        other = 'store' if lane == 'dev' else 'dev'
        raise IdentityError(
            f"{what}: built a {lane} artifact with id '{actual}' but the {lane} lane "
            f"must produce exactly '{want}' (APP_ID is '{app_id}'). "
            + ("A dev build with the store id replaces the Play / App Store app."
               if lane == 'dev' and actual == app_id else
               f"The id belongs to the {other} lane."))


def check_authorities(lane: str, app_id: str, authorities: list, what: str) -> None:
    """Every provider authority belongs to this artifact's own application id."""
    base = expected_id(lane, app_id)
    for authority in authorities:
        for name in filter(None, (a.strip() for a in authority.split(';'))):
            leaked = lane == 'store' and (name == base + DEV_SUFFIX
                                          or name.startswith(base + DEV_SUFFIX + '.'))
            if not leaked and (name == base or name.startswith(base + '.')):
                continue
            raise IdentityError(
                f"{what}: provider authority '{name}' is not under '{base}'. "
                f"A literal authority shared by the dev and store apps stops the second "
                f"from installing (INSTALL_FAILED_CONFLICTING_PROVIDER); "
                f"build it from ${{applicationId}}.")


def find_aapt2() -> str:
    sdk = os.environ.get('ANDROID_HOME') or os.environ.get('ANDROID_SDK_ROOT') \
        or os.path.expanduser('~/Library/Android/sdk')
    found = sorted(glob.glob(os.path.join(sdk, 'build-tools', '*', 'aapt2')))
    if found:
        return found[-1]
    return 'aapt2'


def find_apk(path: str) -> str:
    """A file is the artifact. A directory must hold exactly one .apk: with two
    (a stale app-release.apk beside a fresh app-release-unsigned.apk) the build
    that just ran cannot be told from an older one, and picking by time would
    check the wrong file. Recipes pass the exact file; this is the fallback."""
    if not os.path.isdir(path):
        return path
    apks = sorted(glob.glob(os.path.join(path, '*.apk')))
    if not apks:
        raise IdentityError(f'{path}: no .apk found')
    if len(apks) > 1:
        raise IdentityError(f'{path}: {len(apks)} .apk files ({", ".join(os.path.basename(a) for a in apks)}); '
                            f'pass the one that was just built')
    return apks[0]


def apk_badging(apk: str) -> str:
    return subprocess.check_output([find_aapt2(), 'dump', 'badging', apk], text=True)


def apk_package(apk: str) -> str:
    out = apk_badging(apk)
    m = re.search(r"^package: name='([^']+)'", out, re.M)
    if not m:
        raise IdentityError(f'{apk}: aapt2 badging shows no package name')
    return m.group(1)


def badging_has_icon(badging: str) -> bool:
    """Whether the launcher has an icon to show, from `aapt2 dump badging`."""
    # One that exists only for some densities is on its own application-icon line.
    return bool(re.search(r"^application(: .*\bicon=|-icon-\d+:)'[^']+'", badging, re.M))


def warn_no_icon(apk: str) -> None:
    """An app with no launcher icon draws as a blank robot, and Google's
    on-device abuse detector rates one that can install packages, as every ge
    dev build can, HARMFUL: it looks like a dropper hiding itself."""
    if not badging_has_icon(apk_badging(apk)):
        print(f'app-identity: WARNING: {apk} has no launcher icon, and Play Protect rates such a dev '
              'build HARMFUL. With an icons/icon.svg, run `make ge/app-icons` and commit the result.',
              file=sys.stderr)


def apk_authorities(apk: str) -> list:
    """Provider authorities in the merged manifest baked into the APK."""
    out = subprocess.check_output(
        [find_aapt2(), 'dump', 'xmltree', '--file', 'AndroidManifest.xml', apk], text=True)
    authorities, in_provider, provider_indent = [], False, 0
    for line in out.splitlines():
        indent = len(line) - len(line.lstrip())
        stripped = line.strip()
        if stripped.startswith('E: '):
            in_provider = stripped.startswith('E: provider ')
            provider_indent = indent
        elif in_provider and indent > provider_indent and 'authorities' in stripped:
            m = re.search(r'authorities\(0x[0-9a-f]+\)="([^"]*)"', stripped)
            if m:
                authorities.append(m.group(1))
    return authorities


def aab_manifest(aab: str) -> ET.Element:
    xml = subprocess.check_output(['bundletool', 'dump', 'manifest', '--bundle=' + aab])
    return ET.fromstring(xml)


def manifest_authorities(manifest: ET.Element) -> list:
    return [p.get(ANDROID + 'authorities', '')
            for p in manifest.findall('./application/provider')]


def ios_app_id(app: str) -> str:
    with open(os.path.join(app, 'Info.plist'), 'rb') as f:
        return plistlib.load(f)['CFBundleIdentifier']


def ipa_app_id(ipa: str) -> str:
    """The CFBundleIdentifier of the one Payload/<name>.app in an .ipa."""
    with zipfile.ZipFile(ipa) as z:
        plists = [n for n in z.namelist()
                  if re.fullmatch(r'Payload/[^/]+\.app/Info\.plist', n)]
        if len(plists) != 1:
            raise IdentityError(f'{ipa}: expected exactly one Payload/*.app, found {len(plists)}')
        return plistlib.loads(z.read(plists[0]))['CFBundleIdentifier']


def xcarchive_app_id(archive: str) -> str:
    """The CFBundleIdentifier of an .xcarchive: the one app inside it, and the
    archive's own record of it, which `-exportArchive` reads. They must agree."""
    apps = sorted(glob.glob(os.path.join(archive, 'Products', 'Applications', '*.app')))
    if len(apps) != 1:
        raise IdentityError(f'{archive}: expected exactly one Products/Applications/*.app, found {len(apps)}')
    app_id = ios_app_id(apps[0])
    with open(os.path.join(archive, 'Info.plist'), 'rb') as f:
        recorded = plistlib.load(f).get('ApplicationProperties', {}).get('CFBundleIdentifier')
    if recorded != app_id:
        raise IdentityError(f"{archive}: the app's Info.plist says '{app_id}' but the archive records "
                            f"'{recorded}'")
    return app_id


def find_ios_app(path: str) -> str:
    if path.endswith('.app'):
        return path
    apps = sorted(glob.glob(os.path.join(path, '*.app')))
    if len(apps) != 1:
        raise IdentityError(f'{path}: expected exactly one .app, found {len(apps)}')
    return apps[0]


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--lane', required=True, choices=['dev', 'store'])
    parser.add_argument('--app-id', required=True)
    parser.add_argument('kind', choices=['android-apk', 'android-aab', 'ios-app', 'ios-ipa', 'ios-xcarchive'])
    parser.add_argument('artifact')
    args = parser.parse_args(argv)
    try:
        if args.kind == 'android-apk':
            what = find_apk(args.artifact)
            actual = apk_package(what)
            check_id(args.lane, args.app_id, actual, what)
            check_authorities(args.lane, args.app_id, apk_authorities(what), what)
            if args.lane == 'dev':
                warn_no_icon(what)
        elif args.kind == 'android-aab':
            what = args.artifact
            manifest = aab_manifest(args.artifact)
            actual = manifest.get('package', '')
            check_id(args.lane, args.app_id, actual, what)
            check_authorities(args.lane, args.app_id, manifest_authorities(manifest), what)
        elif args.kind == 'ios-ipa':
            what = args.artifact
            actual = ipa_app_id(what)
            check_id(args.lane, args.app_id, actual, what)
        elif args.kind == 'ios-xcarchive':
            what = args.artifact
            actual = xcarchive_app_id(what)
            check_id(args.lane, args.app_id, actual, what)
        else:
            app = find_ios_app(args.artifact)
            actual = ios_app_id(app)
            check_id(args.lane, args.app_id, actual, app)
    except IdentityError as exc:
        print(f'app-identity: FAIL: {exc}', file=sys.stderr)
        return 1
    except (OSError, subprocess.CalledProcessError, ET.ParseError, KeyError) as exc:
        print(f'app-identity: FAIL: cannot read identity from {args.artifact}: {exc}',
              file=sys.stderr)
        return 1
    print(f'app-identity: {args.lane} lane ok: {actual} ({args.artifact})')
    return 0


if __name__ == '__main__':
    sys.exit(main())
