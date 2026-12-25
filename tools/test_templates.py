#!/usr/bin/env python3
"""Checks on what `make ge/ios-init` / `make ge/android-init`
generate (🎯T225, 🎯T228). Runs the production init scripts into a temp
directory. Requires the compile SDK data files, no Xcode, Gradle, network or keys.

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

from check_android_config import ANDROID, REQUIRED_CONFIG_CHANGES, check_config_changes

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

    def test_debug_permissions_come_from_ge(self):
        # ge-dev.init.gradle adds android-shared's manifest (RECORD_AUDIO and
        # the rest) to every debug variant, beside whatever debug manifest the
        # game has. It used to stand aside for a game with its own, and Your
        # World's dev build then had no microphone, no speech and no updater.
        root, _ = self.generate(iap=False)
        self.assertFalse((root / 'app/src/debug/AndroidManifest.xml').exists())
        shared = (Path(__file__).resolve().parent.parent / 'android-shared/src/debug/AndroidManifest.xml').read_text()
        self.assertIn('android.permission.RECORD_AUDIO', shared)
        init = (Path(__file__).resolve().parent.parent / 'android-shared/ge-dev.init.gradle').read_text()
        self.assertRegex(init, r"withBuildType\('debug'\)\) \{ variant ->\n"
                               r"\s+variant\.sources\.manifests\.addStaticManifestFile\(geDebugManifest\.absolutePath\)")
        self.assertNotIn('own.exists()', init)

    def test_debug_manifest_names_every_service_its_java_looks_for(self):
        # Android 11+ hides a service from an app whose manifest does not name
        # it: the phone then says it has no recogniser, or no speech, with
        # nothing wrong in the code. The Fold heard no spoken command for it.
        shared = Path(__file__).resolve().parent.parent / 'android-shared/src/debug'
        manifest = ET.parse(shared / 'AndroidManifest.xml')
        named = {a.get(ANDROID + 'name') for a in manifest.findall('./queries/intent/action')}
        java = '\n'.join(f.read_text() for f in shared.rglob('*.java'))
        for uses, service in (('android.speech.SpeechRecognizer', 'android.speech.RecognitionService'),
                              ('android.speech.tts.TextToSpeech', 'android.intent.action.TTS_SERVICE')):
            with self.subTest(uses=uses):
                self.assertIn(uses, java)
                self.assertIn(service, named)

    def test_sdl_handles_configuration_changes_in_place(self):
        # SDL quits the native game on destruction, even behind a Play sheet.
        sdk = Path(os.environ.get('ANDROID_HOME') or Path.home() / 'Library/Android/sdk')
        for iap in (False, True):
            with self.subTest(iap=iap):
                root, gradle = self.generate(iap)
                match = re.search(r'^\s*compileSdk\s*=\s*(\d+)\s*$', gradle, re.MULTILINE)
                self.assertIsNotNone(match, 'cannot determine generated compileSdk')
                platform = sdk / 'platforms' / f'android-{match[1]}'
                attrs = ET.parse(platform / 'data/res/values/attrs_manifest.xml')
                # resourcesUnused overrides individual flags and is not a change.
                required = {f.attrib['name']: int(f.attrib['value'], 0)
                            for f in attrs.findall(".//attr[@name='configChanges']/flag")
                            if f.attrib['name'] != 'resourcesUnused'}
                self.assertTrue(required, 'SDK has no configChanges flags')
                manifest = ET.parse(root / 'app/src/main/AndroidManifest.xml')
                activity = manifest.find(f"./application/activity[@{ANDROID}name='ge.GeActivity']")
                self.assertIsNotNone(activity)
                handled = set(activity.get(ANDROID + 'configChanges', '').split('|'))
                self.assertEqual(handled, set(required))
                mask = 0
                for bit in required.values():
                    mask |= bit
                self.assertEqual(hex(REQUIRED_CONFIG_CHANGES), hex(mask))

    def test_back_reaches_the_activity_and_can_return_to_the_caller(self):
        # Without the first, Android 13-15 deliver Back as a key; without the
        # second, leaving the game takes its caller's screen along (🎯T44).
        root, _ = self.generate(False)
        app = ET.parse(root / 'app/src/main/AndroidManifest.xml').find('./application')
        self.assertEqual(app.get(ANDROID + 'enableOnBackInvokedCallback'), 'true')
        activity = app.find(f"./activity[@{ANDROID}name='ge.GeActivity']")
        self.assertEqual(activity.get(ANDROID + 'launchMode'), 'singleInstance')

    def test_compiled_activity_requires_every_bit(self):
        manifest = ET.fromstring(f'<manifest xmlns:android="{ANDROID[1:-1]}"><application>'
                                 '<activity android:name="ge.GeActivity"/></application></manifest>')
        activity = manifest.find('./application/activity')
        activity.set(ANDROID + 'configChanges', '0xd000ffff')
        self.assertEqual(check_config_changes(manifest), 0xd000ffff)
        # Drop fontScale only, as in the Play checkout regression.
        activity.set(ANDROID + 'configChanges', '0x9000ffff')
        with self.assertRaisesRegex(SystemExit, 'missing configChanges bits 0x40000000'):
            check_config_changes(manifest)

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

    def test_dev_identity_applied_below_the_android_block(self):
        # 🎯T252: debug and releaseDev are APP_ID.dev; the script reads the
        # finished buildTypes, so it must be applied after the android block.
        root, gradle = self.generate(iap=False)
        applied = re.search(r'apply from: "\$\{rootDir\}/(\S+?)/tools/android-dev-identity\.gradle"', gradle)
        self.assertIsNotNone(applied, 'template does not apply the dev identity script')
        self.assertGreater(applied.start(), gradle.index('android {'))
        self.assertGreater(applied.start(), gradle.rindex('\n}\n', 0, gradle.index('syncAssets')))
        self.assertTrue((GE / 'tools/android-dev-identity.gradle').is_file())

    def test_dev_identity_never_touches_release(self):
        script = (GE / 'tools/android-dev-identity.gradle').read_text()
        # The suffix is set exactly twice: debug and releaseDev.
        self.assertEqual(len(re.findall(r'applicationIdSuffix\s*=', script)), 2)
        self.assertRegex(script, r"debug \{\s*applicationIdSuffix")
        self.assertRegex(script, r"releaseDev \{\s*initWith\(release\)\s*applicationIdSuffix")
        # The debug key signs releaseDev only; the store release never gets it.
        self.assertEqual(len(re.findall(r'signingConfigs\.debug', script)), 1)
        self.assertNotRegex(script, r'(?m)^\s*release\s*\{')
        # Both directions fail configuration.
        self.assertIn("must be exactly", script)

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
