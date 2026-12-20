#!/usr/bin/env python3
"""Hermetic checks on what `make ge/ios-init` / `make ge/android-init`
generate (🎯T225, 🎯T228). Runs the production init scripts into a temp
directory; no Xcode, Gradle, network or keys.

These guard the store-acceptance properties of the templates. The real
acceptance — a fresh project archived and validated by App Store Connect, a
fresh AAB validated by Play — is a store round-trip and is not run here.
"""
import os
from pathlib import Path
import plistlib
import re
import subprocess
import tempfile
import unittest
import xml.etree.ElementTree as ET

GE = Path(__file__).resolve().parents[1]


def init(script, *args, env=None):
    tmp = tempfile.TemporaryDirectory()
    r = subprocess.run([str(GE / 'tools' / script), *args], cwd=tmp.name,
                       env=env, text=True, capture_output=True)
    if r.returncode != 0:
        raise AssertionError(f'{script} failed:\n{r.stdout}\n{r.stderr}')
    return tmp


class IosTemplate(unittest.TestCase):
    def setUp(self):
        self.tmp = init('init-ios.sh', 'com.example.fresh', 'Fresh Game', 'TEAMID1234')
        self.addCleanup(self.tmp.cleanup)
        self.plist = plistlib.loads((Path(self.tmp.name) / 'ios/Info.plist').read_bytes())

    def test_package_type_is_appl(self):
        # App Store Connect: "Invalid Bundle OS Type code … must be one of [APPL]".
        self.assertEqual(self.plist.get('CFBundlePackageType'), 'APPL')

    def test_writes_gemfile_for_bundle_exec(self):
        # make ge/ios runs `bundle exec ruby ios/project.rb` in the app root.
        gemfile = (Path(self.tmp.name) / 'Gemfile').read_text()
        self.assertRegex(gemfile, r'gem "xcodeproj"')

    def test_keeps_an_existing_gemfile(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        (Path(tmp.name) / 'Gemfile').write_text('# mine\n')
        r = subprocess.run([str(GE / 'tools' / 'init-ios.sh'), 'com.example.keep', 'Keep'],
                           cwd=tmp.name, capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual((Path(tmp.name) / 'Gemfile').read_text(), '# mine\n')

    def test_ipad_orientations_pass_app_store_connect(self):
        # ASC: an iPad bundle lists all four orientations or requires full screen.
        orients = set(self.plist.get('UISupportedInterfaceOrientations~ipad',
                                     self.plist['UISupportedInterfaceOrientations']))
        all_four = {'UIInterfaceOrientationPortrait', 'UIInterfaceOrientationPortraitUpsideDown',
                    'UIInterfaceOrientationLandscapeLeft', 'UIInterfaceOrientationLandscapeRight'}
        self.assertTrue(self.plist.get('UIRequiresFullScreen') is True or orients == all_four)

    def test_versions_come_from_project_rb(self):
        self.assertEqual(self.plist['CFBundleShortVersionString'], '$(MARKETING_VERSION)')
        self.assertEqual(self.plist['CFBundleVersion'], '$(CURRENT_PROJECT_VERSION)')


class AndroidTemplate(unittest.TestCase):
    def generate(self, iap):
        tmp = init('init-android.sh', 'com.example.fresh', 'Fresh Game',
                   env=os.environ | {'GE_IAP': '1' if iap else '0'})
        self.addCleanup(tmp.cleanup)
        root = Path(tmp.name) / 'android'
        return root, (root / 'app/build.gradle').read_text()

    def test_sdl_handles_configuration_changes_in_place(self):
        # SDK 36 configChanges flags, excluding the resourcesUnused override.
        # SDL quits the native game on destruction, even behind a Play sheet.
        required = set("""
            mcc mnc locale touchscreen keyboard keyboardHidden navigation
            orientation screenLayout uiMode screenSize smallestScreenSize
            density layoutDirection colorMode grammaticalGender fontScale
            fontWeightAdjustment assetsPaths
        """.split())
        android = '{http://schemas.android.com/apk/res/android}'
        for iap in (False, True):
            with self.subTest(iap=iap):
                root, _ = self.generate(iap)
                manifest = ET.parse(root / 'app/src/main/AndroidManifest.xml')
                activity = manifest.find(f"./application/activity[@{android}name='ge.GeActivity']")
                self.assertIsNotNone(activity)
                handled = set(activity.get(android + 'configChanges', '').split('|'))
                self.assertFalse(required - handled, f'missing configChanges: {sorted(required - handled)}')

    def test_window_source_set_dependencies_declared_without_iap(self):
        # ge.GeWindowLayout compiles into every app; its imports must resolve
        # without Play Billing's transitive androidx.core (geIap=false).
        _, gradle = self.generate(iap=False)
        src = (GE / 'android-shared/src/window/java/ge/GeWindowLayout.java').read_text()
        if 'androidx.core.' in src:
            self.assertRegex(gradle, r"implementation\s+'androidx\.core:core:")
        if 'androidx.window.java.' in src:
            self.assertIn("androidx.window:window-java:", gradle)

    def test_release_signs_with_upload_key_never_debug(self):
        _, gradle = self.generate(iap=False)
        self.assertNotRegex(gradle, r'signingConfig\s*=\s*signingConfigs\.debug')
        self.assertRegex(gradle, r'signingConfig\s*=\s*signingConfigs\.release')
        for var in ('ANDROID_KEYSTORE_PATH', 'ANDROID_KEYSTORE_PASSWORD',
                    'ANDROID_KEY_ALIAS', 'ANDROID_KEY_PASSWORD'):
            self.assertIn(f"'{var}'", gradle)
        self.assertIn('bundleRelease needs the Play upload key', gradle)

    def test_billing_is_opt_in(self):
        root, gradle = self.generate(iap=False)
        self.assertIn('geIap=false', (root / 'gradle.properties').read_text())
        # The Billing dependency and the bridge exclusion both hang off geIap.
        self.assertRegex(gradle, r"if \(geIap\) \{\s*implementation 'com\.android\.billingclient:billing:")
        self.assertRegex(gradle, r"if \(!geIap\) \{\s*java\.exclude 'ge/IapBridge\.java'")
        root, _ = self.generate(iap=True)
        self.assertIn('geIap=true', (root / 'gradle.properties').read_text())

    def test_billing_at_least_8(self):
        _, gradle = self.generate(iap=True)
        versions = re.findall(r"com\.android\.billingclient:billing:(\d+)\.", gradle)
        self.assertTrue(versions)
        self.assertTrue(all(int(v) >= 8 for v in versions), versions)

    def test_version_from_properties(self):
        root, gradle = self.generate(iap=False)
        self.assertIn('versionCode=1', (root / 'version.properties').read_text())
        self.assertIn('versionCode = resolvedVersionCode', gradle)


if __name__ == '__main__':
    unittest.main(verbosity=2)
