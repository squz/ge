#!/usr/bin/env python3
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""Oracle for 🎯T252: nothing reaches `xcodebuild -exportArchive` unchecked, and
no lane exports or uploads outside the choke points.

ios-export.sh runs against a faked xcodebuild that records its calls (the real
one would need signing). The audit runs against throwaway git repos.
"""
import os
import plistlib
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

TOOLS = Path(__file__).resolve().parent
APP_ID = 'com.example.game'
sys.path.insert(0, str(TOOLS))
import check_ios_upload_paths as audit  # noqa: E402


def make_archive(root: Path, bundle_id: str) -> Path:
    path = root / 'Game.xcarchive'
    app = path / 'Products' / 'Applications' / 'Game.app'
    app.mkdir(parents=True)
    (app / 'Info.plist').write_bytes(plistlib.dumps({'CFBundleIdentifier': bundle_id}))
    (path / 'Info.plist').write_bytes(plistlib.dumps(
        {'ApplicationProperties': {'CFBundleIdentifier': bundle_id}}))
    return path


class IosExport(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.calls = self.root / 'xcodebuild.calls'
        self.fake = self.root / 'xcodebuild'
        # Writes an .ipa carrying $FAKE_IPA_ID when asked to, like destination export.
        self.fake.write_text(
            '#!/bin/sh\n'
            'echo "$@" >> "$FAKE_CALLS"\n'
            'while [ $# -gt 0 ]; do [ "$1" = -exportPath ] && out="$2"; shift; done\n'
            '[ -n "$FAKE_IPA_ID" ] && python3 -I "$FAKE_WRITE_IPA" "$out/Game.ipa" "$FAKE_IPA_ID"\n'
            'exit 0\n')
        self.fake.chmod(0o755)
        writer = self.root / 'write_ipa.py'
        writer.write_text(
            'import plistlib, sys, zipfile\n'
            'import os; os.makedirs(os.path.dirname(sys.argv[1]), exist_ok=True)\n'
            'with zipfile.ZipFile(sys.argv[1], "w") as z:\n'
            '    z.writestr("Payload/Game.app/Info.plist", plistlib.dumps({"CFBundleIdentifier": sys.argv[2]}))\n')
        self.writer = writer
        (self.root / 'options.plist').write_bytes(plistlib.dumps({'method': 'app-store-connect'}))

    def export(self, archive_id, ipa_id='', extra=()):
        archive = make_archive(self.root, archive_id)
        env = dict(os.environ, GE_XCODEBUILD=str(self.fake), FAKE_CALLS=str(self.calls),
                   FAKE_IPA_ID=ipa_id, FAKE_WRITE_IPA=str(self.writer))
        return subprocess.run(
            [str(TOOLS / 'ios-export.sh'), '--app-id', APP_ID, '--archive', str(archive),
             '--export-path', str(self.root / 'out'), '--options', str(self.root / 'options.plist'), *extra],
            env=env, capture_output=True, text=True)

    def test_store_archive_exports(self):
        r = self.export(APP_ID)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn('-exportArchive', self.calls.read_text())

    def test_dev_archive_is_refused_before_xcodebuild_runs(self):
        r = self.export(APP_ID + '.dev')
        self.assertNotEqual(r.returncode, 0)
        self.assertFalse(self.calls.exists(), 'xcodebuild ran on a .dev archive')
        self.assertIn('com.example.game.dev', r.stderr)

    def test_exported_ipa_with_the_wrong_id_fails(self):
        r = self.export(APP_ID, ipa_id=APP_ID + '.dev')
        self.assertNotEqual(r.returncode, 0)

    def test_exported_ipa_with_the_store_id_passes(self):
        r = self.export(APP_ID, ipa_id=APP_ID)
        self.assertEqual(r.returncode, 0, r.stderr)

    def test_extra_arguments_after_double_dash_reach_xcodebuild(self):
        r = self.export(APP_ID, extra=('--', '-authenticationKeyID', 'K1'))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn('-authenticationKeyID K1', self.calls.read_text())

    def test_missing_arguments_fail(self):
        r = subprocess.run([str(TOOLS / 'ios-export.sh'), '--app-id', APP_ID], capture_output=True, text=True)
        self.assertEqual(r.returncode, 2)


class UploadPathAudit(unittest.TestCase):
    def repo(self, files):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        root = Path(tmp.name)
        subprocess.run(['git', 'init', '-q', str(root)], check=True)
        for rel, text in files.items():
            (root / rel).parent.mkdir(parents=True, exist_ok=True)
            (root / rel).write_text(text)
        subprocess.run(['git', '-C', str(root), 'add', '-A'], check=True)
        return str(root)

    def test_a_makefile_exporting_directly_fails(self):
        root = self.repo({'Makefile': 'testflight:\n\txcodebuild -exportArchive -archivePath a\n'})
        self.assertEqual([f[0] for f in audit.audit(root)], ['Makefile'])

    def test_a_cv_rule_exporting_directly_fails(self):
        root = self.repo({'cv/ios.cv': '!up:\n    /usr/bin/xcodebuild -exportArchive -archivePath a\n'})
        self.assertEqual([f[0] for f in audit.audit(root)], ['cv/ios.cv'])

    def test_altool_and_transporter_fail(self):
        root = self.repo({'tools/up.sh': 'xcrun altool --upload-app\n',
                          'tools/up2.sh': 'iTMSTransporter -m upload\n'})
        self.assertEqual(sorted(f[0] for f in audit.audit(root)), ['tools/up.sh', 'tools/up2.sh'])

    def test_a_pilot_call_outside_the_fastfile_fails(self):
        root = self.repo({'lanes.rb': 'pilot(ipa: x)\n'})
        self.assertEqual([f[0] for f in audit.audit(root)], ['lanes.rb'])

    def test_the_choke_points_are_allowed(self):
        root = self.repo({'tools/ios-export.sh': 'xcodebuild -exportArchive\n',
                          'fastlane/Fastfile': 'pilot(ipa: x)\ndeliver(force: true)\n'})
        self.assertEqual(audit.audit(root), [])

    def test_calling_the_export_wrapper_and_the_lane_is_fine(self):
        root = self.repo({'cvfile': '!up:\n    ge/tools/ios-export.sh --app-id x\n'
                                    '    spyder fastlane -- upload_testflight ipa:x\n'})
        self.assertEqual(audit.audit(root), [])

    def test_code_and_docs_that_mention_deliver_are_not_lanes(self):
        root = self.repo({'src/a.cpp': 'deliver(e);\n', 'README.md': 'xcodebuild -exportArchive\n',
                          'docs/x.sh': 'xcodebuild -exportArchive\n', 'tools/a.py': 'deliver(e)\n',
                          'Makefile': '# xcodebuild -exportArchive is run by the wrapper\n'})
        self.assertEqual(audit.audit(root), [])


if __name__ == '__main__':
    unittest.main()
