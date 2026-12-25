#!/usr/bin/env python3
"""Tests for tools/check_app_identity.py (🎯T252): a dev build is APP_ID.dev, a
store build is exactly APP_ID, and the check reads the built artifact."""
import contextlib
import io
import plistlib
import tempfile
import unittest
import zipfile
import xml.etree.ElementTree as ET
from pathlib import Path
from unittest import mock

import check_app_identity as cai

APP_ID = 'com.example.game'


def write_app(root: Path, bundle_id: str) -> Path:
    app = root / 'Game.app'
    app.mkdir()
    (app / 'Info.plist').write_bytes(plistlib.dumps({'CFBundleIdentifier': bundle_id}))
    return app


class IdentityRules(unittest.TestCase):
    def test_dev_lane_accepts_only_the_dev_id(self):
        cai.check_id('dev', APP_ID, APP_ID + '.dev', 'a.apk')
        with self.assertRaisesRegex(cai.IdentityError, 'replaces the Play / App Store app'):
            cai.check_id('dev', APP_ID, APP_ID, 'a.apk')
        with self.assertRaises(cai.IdentityError):
            cai.check_id('dev', APP_ID, APP_ID + '.dev.dev', 'a.apk')

    def test_store_lane_accepts_only_the_bare_id(self):
        cai.check_id('store', APP_ID, APP_ID, 'a.aab')
        with self.assertRaisesRegex(cai.IdentityError, "exactly 'com.example.game'"):
            cai.check_id('store', APP_ID, APP_ID + '.dev', 'a.aab')

    def test_message_names_both_ids(self):
        with self.assertRaises(cai.IdentityError) as ctx:
            cai.check_id('dev', APP_ID, 'com.other.thing', 'a.apk')
        self.assertIn('com.other.thing', str(ctx.exception))
        self.assertIn(APP_ID + '.dev', str(ctx.exception))

    def test_authorities_must_sit_under_the_artifacts_own_id(self):
        cai.check_authorities('dev', APP_ID, [APP_ID + '.dev.androidx-startup'], 'a.apk')
        cai.check_authorities('store', APP_ID, [APP_ID + '.androidx-startup'], 'a.aab')
        # A literal authority built from the store id collides with the Play app.
        with self.assertRaisesRegex(cai.IdentityError, 'INSTALL_FAILED_CONFLICTING_PROVIDER'):
            cai.check_authorities('dev', APP_ID, [APP_ID + '.fileprovider'], 'a.apk')
        # A dev authority leaking into the store lane is also wrong.
        with self.assertRaises(cai.IdentityError):
            cai.check_authorities('store', APP_ID, [APP_ID + '.dev.fileprovider'], 'a.aab')
        # Authority lists are semicolon separated; each name counts.
        with self.assertRaises(cai.IdentityError):
            cai.check_authorities('dev', APP_ID, [APP_ID + '.dev.a;' + APP_ID + '.b'], 'a.apk')

    def test_a_missing_launcher_icon_is_seen(self):
        self.assertTrue(cai.badging_has_icon("package: name='p'\napplication: label='G' icon='res/x.xml'\n"))
        self.assertFalse(cai.badging_has_icon("package: name='p'\napplication: label='G' icon=''\n"))
        self.assertFalse(cai.badging_has_icon("package: name='p'\n"))

    def test_manifest_authorities(self):
        xml = ('<manifest xmlns:android="http://schemas.android.com/apk/res/android" package="p">'
               '<application><provider android:authorities="x.y"/>'
               '<provider android:authorities="z"/></application></manifest>')
        self.assertEqual(cai.manifest_authorities(ET.fromstring(xml)), ['x.y', 'z'])

    def test_apk_authorities_parse_aapt2_xmltree(self):
        tree = '''N: android=http://schemas.android.com/apk/res/android
  E: manifest (line=2)
    E: application (line=10)
      E: provider (line=20)
        A: http://schemas.android.com/apk/res/android:name(0x01010003)="androidx.startup.InitializationProvider"
        A: http://schemas.android.com/apk/res/android:authorities(0x01010018)="com.example.game.dev.androidx-startup" (Raw: "com.example.game.dev.androidx-startup")
      E: activity (line=30)
        A: http://schemas.android.com/apk/res/android:authorities(0x01010018)="not.a.provider"
'''
        with mock.patch.object(cai.subprocess, 'check_output', return_value=tree):
            self.assertEqual(cai.apk_authorities('x.apk'),
                             ['com.example.game.dev.androidx-startup'])


class IosApp(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)

    def test_reads_the_built_bundle_id(self):
        app = write_app(self.root, APP_ID + '.dev')
        self.assertEqual(cai.main(['--lane', 'dev', '--app-id', APP_ID, 'ios-app', str(app)]), 0)
        # A products directory with one .app works too (the Makefile passes that).
        self.assertEqual(cai.main(['--lane', 'dev', '--app-id', APP_ID, 'ios-app', str(self.root)]), 0)

    def test_dev_lane_fails_a_store_id_app(self):
        app = write_app(self.root, APP_ID)
        self.assertEqual(cai.main(['--lane', 'dev', '--app-id', APP_ID, 'ios-app', str(app)]), 1)

    def test_store_lane_fails_a_dev_id_app(self):
        app = write_app(self.root, APP_ID + '.dev')
        self.assertEqual(cai.main(['--lane', 'store', '--app-id', APP_ID, 'ios-app', str(app)]), 1)

    def test_missing_artifact_fails_not_passes(self):
        self.assertEqual(cai.main(['--lane', 'dev', '--app-id', APP_ID, 'ios-app',
                                   str(self.root / 'nothing')]), 1)


class AndroidApk(unittest.TestCase):
    def run_main(self, lane, package, authorities):
        with mock.patch.object(cai, 'apk_package', return_value=package), \
             mock.patch.object(cai, 'apk_authorities', return_value=authorities), \
             mock.patch.object(cai, 'apk_badging', return_value="application: label='G' icon=''\n"):
            return cai.main(['--lane', lane, '--app-id', APP_ID, 'android-apk', 'x.apk'])

    def test_debug_apk(self):
        self.assertEqual(self.run_main('dev', APP_ID + '.dev', [APP_ID + '.dev.androidx-startup']), 0)
        self.assertEqual(self.run_main('dev', APP_ID, [APP_ID + '.androidx-startup']), 1)
        self.assertEqual(self.run_main('dev', APP_ID + '.dev', [APP_ID + '.fileprovider']), 1)

    def test_a_dev_apk_with_no_icon_is_warned_about_and_passes(self):
        for lane, app_id, warned in (('dev', APP_ID + '.dev', True), ('store', APP_ID, False)):
            err = io.StringIO()
            with contextlib.redirect_stderr(err):
                self.assertEqual(self.run_main(lane, app_id, []), 0)
            self.assertEqual('no launcher icon' in err.getvalue(), warned)

    def test_release_apk(self):
        self.assertEqual(self.run_main('store', APP_ID, [APP_ID + '.androidx-startup']), 0)
        self.assertEqual(self.run_main('store', APP_ID + '.dev', []), 1)


class FindApk(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)

    def test_a_file_is_the_artifact(self):
        self.assertEqual(cai.find_apk('some/app-release.apk'), 'some/app-release.apk')

    def test_a_directory_with_one_apk(self):
        (self.root / 'app-release-unsigned.apk').write_text('x')
        self.assertEqual(cai.find_apk(str(self.root)), str(self.root / 'app-release-unsigned.apk'))

    def test_a_directory_with_two_apks_is_ambiguous_not_the_newest(self):
        # A stale signed APK beside a fresh unsigned one: mtime picked either.
        (self.root / 'app-release.apk').write_text('old')
        (self.root / 'app-release-unsigned.apk').write_text('new')
        with self.assertRaisesRegex(cai.IdentityError, 'pass the one that was just built'):
            cai.find_apk(str(self.root))

    def test_a_directory_with_no_apk_fails(self):
        with self.assertRaisesRegex(cai.IdentityError, 'no .apk found'):
            cai.find_apk(str(self.root))

    def test_main_checks_the_file_it_is_given_not_a_sibling(self):
        (self.root / 'app-release.apk').write_text('old')
        fresh = self.root / 'app-release-unsigned.apk'
        fresh.write_text('new')
        seen = []
        with mock.patch.object(cai, 'apk_package', side_effect=lambda a: seen.append(a) or APP_ID), \
             mock.patch.object(cai, 'apk_authorities', return_value=[]):
            self.assertEqual(cai.main(['--lane', 'store', '--app-id', APP_ID, 'android-apk', str(fresh)]), 0)
        self.assertEqual(seen, [str(fresh)])


class AndroidAab(unittest.TestCase):
    def manifest(self, package, authorities=()):
        providers = ''.join(f'<provider android:authorities="{a}"/>' for a in authorities)
        return ET.fromstring(
            f'<manifest xmlns:android="http://schemas.android.com/apk/res/android" package="{package}">'
            f'<application>{providers}</application></manifest>')

    def run_main(self, lane, package, authorities=()):
        with mock.patch.object(cai, 'aab_manifest', return_value=self.manifest(package, authorities)):
            return cai.main(['--lane', lane, '--app-id', APP_ID, 'android-aab', 'app-release.aab'])

    def test_store_bundle_with_the_bare_id(self):
        self.assertEqual(self.run_main('store', APP_ID, [APP_ID + '.androidx-startup']), 0)

    def test_store_bundle_with_the_dev_id_fails(self):
        self.assertEqual(self.run_main('store', APP_ID + '.dev', [APP_ID + '.dev.androidx-startup']), 1)

    def test_store_bundle_with_a_foreign_authority_fails(self):
        self.assertEqual(self.run_main('store', APP_ID, ['com.other.fileprovider']), 1)

    def test_unreadable_bundle_fails_not_passes(self):
        with mock.patch.object(cai, 'aab_manifest', side_effect=OSError('no bundletool')):
            self.assertEqual(cai.main(['--lane', 'store', '--app-id', APP_ID, 'android-aab', 'a.aab']), 1)


class IosIpa(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)

    def ipa(self, bundle_id, apps=('Game',)):
        path = self.root / 'Game.ipa'
        with zipfile.ZipFile(path, 'w') as z:
            for name in apps:
                z.writestr(f'Payload/{name}.app/Info.plist', plistlib.dumps({'CFBundleIdentifier': bundle_id}))
        return str(path)

    def test_store_ipa_with_the_bare_id(self):
        self.assertEqual(cai.main(['--lane', 'store', '--app-id', APP_ID, 'ios-ipa', self.ipa(APP_ID)]), 0)

    def test_store_ipa_with_the_dev_id_fails(self):
        self.assertEqual(cai.main(['--lane', 'store', '--app-id', APP_ID, 'ios-ipa',
                                   self.ipa(APP_ID + '.dev')]), 1)

    def test_ipa_without_exactly_one_app_fails(self):
        self.assertEqual(cai.main(['--lane', 'store', '--app-id', APP_ID, 'ios-ipa',
                                   self.ipa(APP_ID, apps=('A', 'B'))]), 1)


class IosXcarchive(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)

    def archive(self, bundle_id, recorded=None, apps=('Game',)):
        path = self.root / 'Game.xcarchive'
        for name in apps:
            app = path / 'Products' / 'Applications' / f'{name}.app'
            app.mkdir(parents=True)
            (app / 'Info.plist').write_bytes(plistlib.dumps({'CFBundleIdentifier': bundle_id}))
        (path / 'Info.plist').write_bytes(plistlib.dumps(
            {'ApplicationProperties': {'CFBundleIdentifier': recorded or bundle_id}}))
        return str(path)

    def run_store(self, archive):
        return cai.main(['--lane', 'store', '--app-id', APP_ID, 'ios-xcarchive', archive])

    def test_store_archive_with_the_bare_id(self):
        self.assertEqual(self.run_store(self.archive(APP_ID)), 0)

    def test_store_archive_with_the_dev_id_fails_before_export(self):
        self.assertEqual(self.run_store(self.archive(APP_ID + '.dev')), 1)

    def test_archive_whose_record_disagrees_with_its_app_fails(self):
        self.assertEqual(self.run_store(self.archive(APP_ID, recorded=APP_ID + '.dev')), 1)

    def test_archive_without_exactly_one_app_fails(self):
        self.assertEqual(self.run_store(self.archive(APP_ID, apps=('A', 'B'))), 1)

    def test_missing_archive_fails_not_passes(self):
        self.assertEqual(self.run_store(str(self.root / 'nope.xcarchive')), 1)

    def test_dev_lane_accepts_a_dev_archive_only(self):
        self.assertEqual(cai.main(['--lane', 'dev', '--app-id', APP_ID, 'ios-xcarchive',
                                   self.archive(APP_ID + '.dev')]), 0)


if __name__ == '__main__':
    unittest.main(verbosity=2)
