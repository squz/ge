#!/usr/bin/env python3
"""Tests for tools/check_app_identity.py (🎯T252): a dev build is APP_ID.dev, a
store build is exactly APP_ID, and the check reads the built artifact."""
import plistlib
import tempfile
import unittest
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
             mock.patch.object(cai, 'apk_authorities', return_value=authorities):
            return cai.main(['--lane', lane, '--app-id', APP_ID, 'android-apk', 'x.apk'])

    def test_debug_apk(self):
        self.assertEqual(self.run_main('dev', APP_ID + '.dev', [APP_ID + '.dev.androidx-startup']), 0)
        self.assertEqual(self.run_main('dev', APP_ID, [APP_ID + '.androidx-startup']), 1)
        self.assertEqual(self.run_main('dev', APP_ID + '.dev', [APP_ID + '.fileprovider']), 1)

    def test_release_apk(self):
        self.assertEqual(self.run_main('store', APP_ID, [APP_ID + '.androidx-startup']), 0)
        self.assertEqual(self.run_main('store', APP_ID + '.dev', []), 1)


if __name__ == '__main__':
    unittest.main(verbosity=2)
