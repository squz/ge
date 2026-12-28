#!/usr/bin/env python3
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""A release artifact carrying any development marker fails the check.

Manifests are encoded here the way Android tooling writes them (binary XML
for an APK, aapt2 protobuf XML for an AAB) so the decoders are exercised,
not a byte search.
"""

import os
import struct
import sys
import tempfile
import unittest
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_android_release_clean as clean  # noqa: E402

INTERNET = 'android.permission.INTERNET'
INSTALL = 'android.permission.REQUEST_INSTALL_PACKAGES'
SILENT = 'android.permission.UPDATE_PACKAGES_WITHOUT_USER_ACTION'
NOTIFY = 'android.permission.POST_NOTIFICATIONS'
MIC = 'android.permission.RECORD_AUDIO'
REF = 'ref'  # android:debuggable="@bool/…": a value only the resource table can answer


# ── encoders ──────────────────────────────────────────────────────────

def axml(debuggable=None, perms=()):
    """Binary XML: <manifest><application [debuggable]/><uses-permission name=…/>…</manifest>."""
    strings = ['manifest', 'application', 'uses-permission', 'debuggable', 'name'] + list(perms)
    idx = {s: i for i, s in enumerate(strings)}
    # String pool, UTF-16.
    body = b''
    offs = []
    for s in strings:
        offs.append(len(body))
        enc = s.encode('utf-16-le')
        body += struct.pack('<H', len(s)) + enc + b'\0\0'
    while len(body) % 4:
        body += b'\0'
    hsize = 28
    str_start = hsize + 4 * len(strings)
    pool = struct.pack('<HHIIIIII', 0x0001, hsize, str_start + len(body), len(strings), 0, 0, str_start, 0)
    pool += struct.pack(f'<{len(strings)}I', *offs) + body
    # Resource map: indices 0..4 → ids for 'debuggable' (3) and 'name' (4).
    ids = [0, 0, 0, clean.ATTR_DEBUGGABLE, clean.ATTR_NAME]
    resmap = struct.pack('<HHI', 0x0180, 8, 8 + 4 * len(ids)) + struct.pack(f'<{len(ids)}I', *ids)

    def start(name, attrs):
        ext = struct.pack('<IIHHHHHH', 0xFFFFFFFF, idx[name], 20, 20, len(attrs), 0, 0, 0)
        a = b''
        for aname, raw, vtype, vdata in attrs:
            a += struct.pack('<IIIHBBI', 0xFFFFFFFF, idx[aname], raw, 8, 0, vtype, vdata)
        chunk = ext + a
        return struct.pack('<HHIII', 0x0102, 16, 16 + len(chunk), 1, 0xFFFFFFFF) + chunk

    def end(name):
        return struct.pack('<HHIIIII', 0x0103, 16, 24, 1, 0xFFFFFFFF, 0xFFFFFFFF, idx[name])

    xml = start('manifest', [])
    if debuggable is None:
        app_attrs = []
    elif debuggable == REF:
        app_attrs = [('debuggable', 0xFFFFFFFF, 0x01, 0x7F010001)]
    else:
        app_attrs = [('debuggable', 0xFFFFFFFF, 0x12, 0xFFFFFFFF if debuggable else 0)]
    xml += start('application', app_attrs) + end('application')
    for p in perms:
        xml += start('uses-permission', [('name', idx[p], 0x03, idx[p])]) + end('uses-permission')
    xml += end('manifest')
    rest = pool + resmap + xml
    return struct.pack('<HHI', 0x0003, 8, 8 + len(rest)) + rest


def _v(n):
    out = b''
    while True:
        b = n & 0x7F
        n >>= 7
        if n:
            out += bytes([b | 0x80])
        else:
            return out + bytes([b])


def _f(num, payload):
    return _v(num << 3 | 2) + _v(len(payload)) + payload


def _fv(num, value):
    return _v(num << 3) + _v(value)


def pbxml(debuggable=None, perms=(), perm_tag='uses-permission'):
    """aapt2 XmlNode: same tree as axml()."""
    def element(name, attrs=b'', children=()):
        e = _f(3, name.encode()) + attrs
        for c in children:
            e += _f(5, c)
        return _f(1, e)  # XmlNode.element

    app_attrs = b''
    if debuggable is not None:
        item = _f(1, _fv(2, 0x7F010001)) if debuggable == REF else _f(7, _fv(8, 1 if debuggable else 0))
        app_attrs = _f(4, _f(2, b'debuggable') + _fv(5, clean.ATTR_DEBUGGABLE) + _f(6, item))
    children = [element('application', app_attrs)]
    for p in perms:
        children.append(element(perm_tag,
                                _f(4, _f(2, b'name') + _fv(5, clean.ATTR_NAME) + _f(3, p.encode()))))
    return element('manifest', b'', children)


def apk(debuggable=None, perms=(), extra=None):
    files = {
        'AndroidManifest.xml': axml(debuggable, perms),
        'resources.arsc': 'app_name'.encode('utf-16-le'),
        'classes.dex': b'Lge/GeActivity; ge.GeDevBridge',
        'lib/arm64-v8a/libmain.so': b'\x7fELF release _ZN2ge10appchannel6activeEv',
    }
    files.update(extra or {})
    return files


def aab(debuggable=None, perms=(), extra=None):
    files = {
        'base/manifest/AndroidManifest.xml': pbxml(debuggable, perms),
        'base/resources.pb': b'app_name',
        'base/dex/classes.dex': b'Lge/GeActivity;',
        'base/lib/arm64-v8a/libmain.so': b'\x7fELF release',
        'BUNDLE-METADATA/com.android.tools.build.debugsymbols/arm64-v8a/libmain.so.sym': b'SPYDER_APP_CHANNEL',
    }
    files.update(extra or {})
    return files


def artifact(files, suffix):
    fd, path = tempfile.mkstemp(suffix=suffix)
    os.close(fd)
    with zipfile.ZipFile(path, 'w') as z:
        for name, data in files.items():
            z.writestr(name, data)
    return path


class ReleaseCleanTest(unittest.TestCase):
    def check(self, files, suffix='.apk', manifests=()):
        path = artifact(files, suffix)
        try:
            argv = [path]
            for m in manifests:
                argv += ['--source-manifest', m]
            return clean.main(argv)
        finally:
            os.unlink(path)

    def source_manifest(self, perms=()):
        fd, path = tempfile.mkstemp(suffix='.xml')
        with os.fdopen(fd, 'w') as f:
            f.write('<manifest xmlns:android="http://schemas.android.com/apk/res/android">\n'
                    '<!-- <uses-permission android:name="android.permission.INTERNET"/> -->\n')
            for p in perms:
                f.write(f'  <uses-permission android:name="{p}" />\n')
            f.write('</manifest>\n')
        self.addCleanup(os.unlink, path)
        return path

    def test_decoders_read_what_the_encoders_wrote(self):
        for dbg in (None, False, True):
            self.assertEqual(clean.axml_facts(axml(dbg, [INTERNET])), (bool(dbg), {INTERNET}, []))
            self.assertEqual(clean.pb_facts(pbxml(dbg, [INTERNET])), (bool(dbg), {INTERNET}, []))
        for facts in (clean.axml_facts(axml(REF)), clean.pb_facts(pbxml(REF))):
            self.assertEqual(facts[0], False)
            self.assertEqual(facts[2], ['android:debuggable is a resource reference'])

    def test_clean_release_passes(self):
        self.assertEqual(self.check(apk(debuggable=False)), 0)
        self.assertEqual(self.check(aab(), '.aab'), 0)

    def test_bundle_dir_checks_every_aab_and_needs_one(self):
        d = tempfile.mkdtemp()
        self.addCleanup(lambda: [os.unlink(os.path.join(d, n)) for n in os.listdir(d)] and None or os.rmdir(d))
        self.assertEqual(clean.main(['--bundle-dir', d]), 1)
        good = artifact(aab(), '.aab')
        os.replace(good, os.path.join(d, 'app-release.aab'))
        self.assertEqual(clean.main(['--bundle-dir', d]), 0)
        bad = artifact(aab(debuggable=True), '.aab')
        os.replace(bad, os.path.join(d, 'other.aab'))
        self.assertEqual(clean.main(['--bundle-dir', d]), 1)
        self.assertEqual(clean.main(['--bundle-dir', os.path.join(d, 'absent')]), 1)

    def test_fail_reason_fails_a_clean_artifact(self):
        path = artifact(apk(debuggable=False), '.apk')
        self.addCleanup(os.unlink, path)
        self.assertEqual(clean.main([path]), 0)
        self.assertEqual(clean.main(['--fail', 'GE_SKIP_ENSURE_PREBUILT=1 is set', path]), 1)

    def test_missing_artifact_fails(self):
        self.assertEqual(clean.main(['/nonexistent/app-release.apk']), 1)

    def test_debuggable_fails(self):
        self.assertEqual(self.check(apk(debuggable=True)), 1)
        self.assertEqual(self.check(aab(debuggable=True), '.aab'), 1)

    def test_internet_only_when_the_game_declares_it(self):
        self.assertEqual(self.check(apk(perms=[INTERNET])), 1)
        self.assertEqual(self.check(aab(perms=[INTERNET]), '.aab'), 1)
        commented = self.source_manifest()
        self.assertEqual(self.check(apk(perms=[INTERNET]), manifests=[commented]), 1)
        own = self.source_manifest([INTERNET])
        self.assertEqual(self.check(apk(perms=[INTERNET]), manifests=[commented, own]), 0)
        self.assertEqual(self.check(aab(perms=[INTERNET]), '.aab', manifests=[own]), 0)

    def test_debuggable_resource_reference_is_a_finding(self):
        # The check cannot resolve @bool/…, so it cannot say the build is not
        # debuggable: that is a finding, not a pass.
        self.assertEqual(self.check(apk(debuggable=REF)), 1)
        self.assertEqual(self.check(aab(debuggable=REF), '.aab'), 1)

    def test_notifications_only_when_the_game_declares_them(self):
        # ge adds POST_NOTIFICATIONS to debug builds for "Updated — tap to
        # reopen"; a release build has it only if the game itself asks.
        self.assertEqual(self.check(apk(perms=[NOTIFY])), 1)
        self.assertEqual(self.check(aab(perms=[NOTIFY]), '.aab'), 1)
        other = self.source_manifest([INTERNET])
        self.assertEqual(self.check(apk(perms=[NOTIFY]), manifests=[other]), 1)
        own = self.source_manifest([NOTIFY])
        self.assertEqual(self.check(apk(perms=[NOTIFY]), manifests=[own]), 0)
        self.assertEqual(self.check(aab(perms=[NOTIFY]), '.aab', manifests=[own]), 0)

    def test_microphone_only_when_the_game_declares_it(self):
        # ge adds RECORD_AUDIO to debug builds for spoken commentary; a
        # release build has it only if the game itself asks.
        self.assertEqual(self.check(apk(perms=[MIC])), 1)
        self.assertEqual(self.check(aab(perms=[MIC]), '.aab'), 1)
        own = self.source_manifest([MIC])
        self.assertEqual(self.check(apk(perms=[MIC]), manifests=[own]), 0)

    def test_malformed_source_manifest_is_a_finding_not_a_traceback(self):
        fd, bad = tempfile.mkstemp(suffix='.xml')
        with os.fdopen(fd, 'w') as f:
            f.write('<manifest><uses-permission')
        self.addCleanup(os.unlink, bad)
        with self.assertRaises(clean.Malformed):
            clean.declares(bad, INTERNET)
        self.assertEqual(self.check(apk(perms=[INTERNET]), manifests=[bad]), 1)
        self.assertEqual(self.check(apk(perms=[NOTIFY]), manifests=[bad]), 1)
        # Nothing in the artifact needs the manifest: still readable as clean.
        self.assertEqual(self.check(apk(debuggable=False), manifests=[bad]), 0)
        self.assertEqual(self.check(apk(debuggable=False), manifests=['/nonexistent/AndroidManifest.xml']), 0)
        self.assertEqual(self.check(apk(perms=[INTERNET]), manifests=['/nonexistent/AndroidManifest.xml']), 1)

    def test_install_permission_fails(self):
        self.assertEqual(self.check(apk(perms=[INSTALL])), 1)
        self.assertEqual(self.check(aab(perms=[INSTALL]), '.aab'), 1)
        self.assertEqual(self.check(apk(perms=[SILENT])), 1)
        self.assertEqual(self.check(aab(perms=[SILENT]), '.aab'), 1)

    def test_each_marker_fails(self):
        cases = {
            'dial resource (APK, UTF-16)': ('resources.arsc', 'ge_spyder_dial'.encode('utf-16-le')),
            'dev bridge class': ('classes2.dex', b'Lge/GeDevBridge;'),
            'updater class': ('classes2.dex', b'Lge/GeDevUpdate;'),
            'launch-extra gate class': ('classes2.dex', b'Lge/GeLaunchEnv;'),
            'launch extra constant (R8-renamed class)': ('classes.dex', b'Lb/a; SPYDER_APP_CHANNEL'),
            'dial constant': ('classes.dex', b'SPYDER_DIAL'),
            'spyder key resource (APK, UTF-16)': ('resources.arsc', 'ge_spyder_key'.encode('utf-16-le')),
            'spyder key lookup': ('classes.dex', b'ge_spyder_key'),
            'spyder key constant': ('classes.dex', b'SPYDER_KEY'),
            'spyder key env (native)': ('lib/arm64-v8a/libmain.so', b'SPYDER_KEY'),
            'peer proof (native)': ('lib/arm64-v8a/libmain.so', b'spyder app-channel peer v1'),
            'channel log line': ('lib/arm64-v8a/libmain.so', b'appchannel: dialing spyder app-channel {}:{}'),
            'channel env, log line renamed': ('lib/arm64-v8a/libmain.so', b'SPYDER_APP_CHANNEL'),
            'store test switch': ('lib/arm64-v8a/libmain.so', b'GE_IAP_MODE'),
            'dial identity env': ('lib/arm64-v8a/libgame.so', b'GE_BUNDLE_ID'),
            'updater log tag (R8-renamed class)': ('classes.dex', b'Lb/c; ge.devupdate'),
            'updater staging dir': ('classes.dex', b'ge-update-stage'),
            'updater env (dex)': ('classes.dex', b'GE_UPDATE_DIR'),
            'reopen notification (dex)': ('classes.dex', b'ge_dev_update'),
            'spoken command class': ('classes2.dex', b'Lge/GeCommandEars;'),
            'spoken command log tag (R8-renamed class)': ('classes.dex', b'Lb/d; ge.commands'),
            'spoken command native entry': ('lib/arm64-v8a/libmain.so', b'Java_ge_GeCommandEars_nativeWords'),
            'reopen marker file (dex)': ('classes.dex', b'ge-update-reopen'),
            'updater native entry': ('lib/arm64-v8a/libmain.so', b'Java_ge_GeDevUpdate_nativeOutputMuted'),
            'updater env (native)': ('lib/arm64-v8a/libmain.so', b'GE_UPDATE_DIR'),
            'updater fetch (native)': ('lib/arm64-v8a/libmain.so', b'build_chunk'),
            'commentary lease method': ('lib/arm64-v8a/libmain.so', b'commentary_heard'),
            'commentary speech push': ('lib/arm64-v8a/libgame.so', b'mic_speech'),
            'microphone dot': ('lib/arm64-v8a/libgame.so', b'NOT HEARD: '),
            'review speech class': ('classes2.dex', b'Lge/GeTts;'),
            'review speech log tag (R8-renamed class)': ('classes.dex', b'Lb/d; ge.review.tts'),
            'review mode (native)': ('lib/arm64-v8a/libmain.so', b'review_step'),
            'review speech lookup (native)': ('lib/arm64-v8a/libmain.so', b'ge.GeTts'),
            'spoken video class': ('classes2.dex', b'Lge/GeClipRecorder;'),
            'spoken video log tag (R8-renamed class)': ('classes.dex', b'Lb/e; ge.commentary.clip'),
            'spoken video lookup (native)': ('lib/arm64-v8a/libmain.so', b'ge.GeClipRecorder'),
            'spoken video note (native)': ('lib/arm64-v8a/libgame.so', b'Video clip'),
            'marker in another ABI': ('lib/x86_64/libmain.so', b'SPYDER_APP_CHANNEL'),
        }
        for label, (name, data) in cases.items():
            with self.subTest(label):
                files = apk()
                files[name] = files.get(name, b'') + data
                self.assertEqual(self.check(files), 1, label)
        with self.subTest('dial resource (AAB)'):
            self.assertEqual(self.check(aab(extra={'base/resources.pb': b'ge_spyder_dial'}), '.aab'), 1)

    def test_every_permission_form_and_module_is_read(self):
        sdk23 = pbxml(perms=[INSTALL], perm_tag='uses-permission-sdk-23')
        self.assertEqual(self.check(aab(extra={'base/manifest/AndroidManifest.xml': sdk23}), '.aab'), 1)
        feature = {'feature/manifest/AndroidManifest.xml': pbxml(perms=[SILENT])}
        self.assertEqual(self.check(aab(extra=feature), '.aab'), 1)
        debuggable_feature = {'feature/manifest/AndroidManifest.xml': pbxml(debuggable=True)}
        self.assertEqual(self.check(aab(extra=debuggable_feature), '.aab'), 1)

    def test_source_manifest_is_parsed_not_matched(self):
        def manifest(body):
            fd, path = tempfile.mkstemp(suffix='.xml')
            with os.fdopen(fd, 'w') as f:
                f.write('<manifest xmlns:android="http://schemas.android.com/apk/res/android" '
                        'xmlns:tools="http://schemas.android.com/tools">' + body + '</manifest>')
            self.addCleanup(os.unlink, path)
            return path
        single = manifest(f"<uses-permission android:name='{INTERNET}'/>")
        self.assertTrue(clean.declares(single, INTERNET))
        sdk23 = manifest(f'<uses-permission-sdk-23 android:name="{INTERNET}"/>')
        self.assertTrue(clean.declares(sdk23, INTERNET))
        removed = manifest(f'<uses-permission android:name="{INTERNET}" tools:node="remove"/>')
        self.assertFalse(clean.declares(removed, INTERNET))
        self.assertEqual(self.check(apk(perms=[INTERNET]), manifests=[removed]), 1)
        other = manifest('<uses-permission android:name="android.permission.INTERNET_X"/>')
        self.assertFalse(clean.declares(other, INTERNET))

    def test_missing_sections_fail(self):
        for drop in ('resources.arsc', 'classes.dex', 'lib/arm64-v8a/libmain.so'):
            with self.subTest(drop):
                files = apk()
                del files[drop]
                self.assertEqual(self.check(files), 1, drop)
        files = apk()
        files['AndroidManifest.xml'] = b'not xml'
        self.assertEqual(self.check(files), 1)
        files = apk()
        del files['AndroidManifest.xml']
        self.assertEqual(self.check(files), 1)

    def test_marker_outside_its_file_class_is_ignored(self):
        # A game's own asset that happens to mention the name is not a leak,
        # nor are Play's debug-symbol uploads.
        files = apk(extra={'assets/data/notes.txt': b'ge_spyder_dial SPYDER_APP_CHANNEL'})
        self.assertEqual(self.check(files), 0)


if __name__ == '__main__':
    unittest.main()
