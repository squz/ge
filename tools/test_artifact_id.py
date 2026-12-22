#!/usr/bin/env python3
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""Oracle for 🎯T252: a lane reads the id of the artifact it installs, loudly."""
import plistlib
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

TOOLS = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS))
import artifact_id  # noqa: E402


class ArtifactId(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)

    def app(self, name, bundle_id, parent=None):
        app = (parent or self.root) / name
        app.mkdir(parents=True)
        (app / 'Info.plist').write_bytes(plistlib.dumps({'CFBundleIdentifier': bundle_id}))
        return app

    def test_an_app_reports_its_own_id_dev_or_store(self):
        self.assertEqual(artifact_id.artifact_id(str(self.app('A.app', 'com.x.game.dev'))), 'com.x.game.dev')
        self.assertEqual(artifact_id.artifact_id(str(self.app('B.app', 'com.x.game'))), 'com.x.game')

    def test_a_trailing_slash_and_a_products_directory_work(self):
        app = self.app('A.app', 'com.x.game.dev', parent=self.root / 'Products')
        self.assertEqual(artifact_id.artifact_id(str(app) + '/'), 'com.x.game.dev')
        self.assertEqual(artifact_id.artifact_id(str(self.root / 'Products')), 'com.x.game.dev')

    def test_an_ipa_and_an_xcarchive_report_their_id(self):
        ipa = self.root / 'G.ipa'
        with zipfile.ZipFile(ipa, 'w') as z:
            z.writestr('Payload/G.app/Info.plist', plistlib.dumps({'CFBundleIdentifier': 'com.x.game'}))
        self.assertEqual(artifact_id.artifact_id(str(ipa)), 'com.x.game')
        archive = self.root / 'G.xcarchive'
        self.app('G.app', 'com.x.game', parent=archive / 'Products' / 'Applications')
        (archive / 'Info.plist').write_bytes(plistlib.dumps({'ApplicationProperties': {'CFBundleIdentifier': 'com.x.game'}}))
        self.assertEqual(artifact_id.artifact_id(str(archive)), 'com.x.game')

    def test_missing_empty_and_unreadable_artifacts_fail_with_the_path(self):
        for bad in ('', str(self.root / 'Nope.app')):
            with self.subTest(bad=bad), self.assertRaises(artifact_id.ArtifactIdError):
                artifact_id.artifact_id(bad)
        broken = self.root / 'Broken.app'
        broken.mkdir()
        with self.assertRaises(artifact_id.ArtifactIdError) as ctx:
            artifact_id.artifact_id(str(broken))
        self.assertIn('Broken.app', str(ctx.exception))
        empty = self.root / 'Empty.app'
        self.app('Empty.app', '')
        with self.assertRaises(artifact_id.ArtifactIdError):
            artifact_id.artifact_id(str(empty))

    def test_two_apps_in_a_directory_are_ambiguous_not_guessed(self):
        self.app('A.app', 'com.x.a', parent=self.root / 'P')
        self.app('B.app', 'com.x.b', parent=self.root / 'P')
        with self.assertRaises(artifact_id.ArtifactIdError):
            artifact_id.artifact_id(str(self.root / 'P'))

    def test_the_command_prints_only_the_id_and_fails_loudly(self):
        app = self.app('A.app', 'com.x.game.dev')
        ok = subprocess.run([sys.executable, str(TOOLS / 'artifact_id.py'), str(app)], capture_output=True, text=True)
        self.assertEqual((ok.returncode, ok.stdout), (0, 'com.x.game.dev\n'))
        bad = subprocess.run([sys.executable, str(TOOLS / 'artifact_id.py'), str(self.root / 'Nope.app')],
                             capture_output=True, text=True)
        self.assertEqual((bad.returncode, bad.stdout), (1, ''))
        self.assertIn('artifact-id: FAIL', bad.stderr)


if __name__ == '__main__':
    unittest.main()
