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


REAL_FASTFILE = (TOOLS.parent / 'fastlane' / 'Fastfile').read_text()
REAL_EXPORT = (TOOLS / 'ios-export.sh').read_text()


class UploadPathAudit(unittest.TestCase):
    def repo(self, files):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        root = Path(tmp.name)
        subprocess.run(['git', 'init', '-q', str(root)], check=True)
        for rel, text in files.items():
            (root / rel).parent.mkdir(parents=True, exist_ok=True)
            if isinstance(text, bytes):
                (root / rel).write_bytes(text)
            else:
                (root / rel).write_text(text)
        subprocess.run(['git', '-C', str(root), 'add', '-A'], check=True)
        return str(root)

    def failing(self, files):
        return sorted({f[0] for f in audit.audit(self.repo(files))})

    def assertFails(self, files, *paths):
        self.assertEqual(self.failing(files), sorted(paths))

    def assertPasses(self, files):
        self.assertEqual(audit.audit(self.repo(files)), [])

    def fastfile(self, old, new, count=1):
        self.assertEqual(REAL_FASTFILE.count(old), count, f'fixture drifted: {old!r}')
        return REAL_FASTFILE.replace(old, new)

    # ── the strong verbs, anywhere ────────────────────────────────────────
    def test_a_makefile_exporting_directly_fails(self):
        self.assertFails({'Makefile': 'testflight:\n\txcodebuild -exportArchive -archivePath a\n'}, 'Makefile')

    def test_a_cv_rule_exporting_directly_fails(self):
        self.assertFails({'cv/ios.cv': '!up:\n    /usr/bin/xcodebuild -exportArchive -archivePath a\n'}, 'cv/ios.cv')

    def test_altool_and_transporter_fail(self):
        self.assertFails({'tools/up.sh': 'xcrun altool --upload-app\n',
                          'tools/up2.sh': 'iTMSTransporter -m upload\n',
                          'tools/up3.sh': 'xcrun --sdk iphoneos Transporter -m upload\n'},
                         'tools/up.sh', 'tools/up2.sh', 'tools/up3.sh')

    def test_a_script_with_no_extension_is_read(self):
        self.assertFails({'tools/ship-it': '#!/bin/sh\nxcrun altool --upload-app\n'}, 'tools/ship-it')

    def test_docs_test_and_tests_directories_are_read_like_any_other(self):
        self.assertFails({'docs/x.sh': 'xcodebuild -exportArchive\n', 'test/y.sh': 'xcrun altool\n',
                          'tests/z.py': 'run("xcrun altool --upload-app")\n'},
                         'docs/x.sh', 'test/y.sh', 'tests/z.py')

    def test_source_code_and_yaml_are_read_too(self):
        self.assertFails({'workflows/up.yaml': 'run: xcodebuild -exportArchive\n',
                          'tools/up.star': 'sh("xcrun altool --upload-app")\n',
                          'src/up.cpp': 'system("xcrun altool --upload-app");\n'},
                         'workflows/up.yaml', 'tools/up.star', 'src/up.cpp')

    def test_a_trailing_comment_does_not_hide_code_before_or_after_a_hash(self):
        self.assertFails({'tools/a.sh': 'echo "#"; xcrun altool --upload-app\n',
                          'tools/b.sh': 'xcrun altool --upload-app # fine\n'}, 'tools/a.sh', 'tools/b.sh')

    def test_a_patch_that_adds_an_export_fails_but_context_does_not(self):
        added = '--- a/Makefile\n+++ b/Makefile\n@@ -1,2 +1,3 @@\n x:\n+\txcodebuild -exportArchive -archivePath a\n'
        context = '--- a/Makefile\n+++ b/Makefile\n@@ -1,3 +1,4 @@\n x:\n \txcodebuild -exportArchive -archivePath a\n+\techo ok\n'
        self.assertFails({'a.patch': added}, 'a.patch')
        self.assertPasses({'b.patch': context})

    # ── fastlane on a command line ────────────────────────────────────────
    def test_fastlane_verbs_on_a_command_line_fail_with_or_without_parens(self):
        for i, text in enumerate([
            'spyder fastlane -- pilot ipa:x\n',
            'bundle exec fastlane deliver\n',
            'fastlane run upload_to_testflight ipa:x\n',
            'fastlane run pilot\n',
            'fastlane run "pilot"\n',
            'fastlane run upload_to_app_store\n',
            'spyder fastlane --env prod -- gym scheme:x\n',
            'fastlane build_app\n',
            'fastlane testflight\n',
            'fastlane ios appstore\n',
            'subprocess.run(["fastlane", "pilot"])\n',
            'ship_fastlane pilot ipa:x\n',
            'fastlane \\\n    pilot\n',
            'cmd = [\n    "fastlane",\n    "deliver",\n]\n',
        ]):
            with self.subTest(text=text):
                self.assertFails({f'tools/lane{i}.sh': text}, f'tools/lane{i}.sh')

    def test_fastlane_verbs_fail_in_a_makefile_a_cvfile_and_a_yaml(self):
        self.assertFails({'Makefile': 'up:\n\tspyder fastlane -- pilot ipa:x\n',
                          'cvfile': '!up:\n    bundle exec fastlane deliver\n',
                          'workflows/w.yaml': 'cmd: fastlane run upload_to_testflight\n'},
                         'Makefile', 'cvfile', 'workflows/w.yaml')

    def test_the_checked_lanes_and_option_values_are_not_verbs(self):
        self.assertPasses({'tools/ship/release.sh':
                           'ship_fastlane build_ipa project:"x" scheme:"y" type:"appstore"\n'
                           'ship_fastlane upload_testflight ipa:"$ipa" external:false\n'
                           'spyder fastlane -- sync_certs type:appstore\n'})

    def test_code_prose_and_comments_that_mention_deliver_are_not_lanes(self):
        self.assertPasses({'src/a.cpp': 'deliver(e);\n', 'README.md': 'xcodebuild -exportArchive\n',
                           'tools/a.py': 'deliver(e)\ngym = 3\n', 'tools/c.sh': 'echo "we deliver builds"\n',
                           'Makefile': '# xcodebuild -exportArchive is run by the wrapper\n',
                           'tools/d.sh': '  # spyder fastlane -- pilot is not allowed\n'})

    # ── Ruby: calls with or without parens, anywhere but the Fastfile lanes ─
    def test_ruby_calls_outside_the_fastfile_fail(self):
        for i, text in enumerate(['pilot(ipa: x)\n', 'pilot ipa: x\n', 'deliver force: true\n',
                                  'deliver\n', 'gym(scheme: "x")\n', 'build_app(scheme: "x")\n',
                                  'other_action.pilot(ipa: x)\n', 'x = upload_to_testflight(ipa: y)\n',
                                  'upload_to_app_store\n']):
            with self.subTest(text=text):
                self.assertFails({f'lanes{i}.rb': text}, f'lanes{i}.rb')

    def test_ruby_shebang_script_and_deliverfile_are_read(self):
        self.assertFails({'tools/up': '#!/usr/bin/env ruby\npilot(ipa: x)\n'}, 'tools/up')
        self.assertFails({'fastlane/Deliverfile': 'deliver(force: true)\n'}, 'fastlane/Deliverfile')
        self.assertFails({'fastlane/Deliverfile': 'ipa "build/Game.ipa"\n'}, 'fastlane/Deliverfile')

    def test_ruby_symbols_strings_and_comments_are_not_calls(self):
        self.assertPasses({'ios/project.rb': 'lane :deliver\nx = "pilot"\ny = {a: :gym}\nz = 1 # then deliver\n'
                                             '# pilot(ipa: x)\nputs "testflight"\n'})

    # ── the Fastfile: lane by lane ────────────────────────────────────────
    def test_the_real_fastfile_and_wrapper_pass(self):
        self.assertPasses({'fastlane/Fastfile': REAL_FASTFILE, 'tools/ios-export.sh': REAL_EXPORT})

    def test_a_fastlane_verb_on_a_continuation_line_in_the_fastfile_fails(self):
        ff = self.fastfile('  lane :sync_certs do |opts|\n',
                           '  lane :sync_certs do |opts|\n    sh("fastlane \\\n      pilot upload")\n')
        self.assertFails({'fastlane/Fastfile': ff}, 'fastlane/Fastfile')

    def test_a_second_pilot_in_another_lane_fails(self):
        ff = self.fastfile('  lane :sync_certs do |opts|\n',
                           '  lane :sync_certs do |opts|\n    pilot(ipa: "x")\n')
        self.assertFails({'fastlane/Fastfile': ff}, 'fastlane/Fastfile')

    def test_a_second_pilot_in_upload_testflight_before_its_check_fails(self):
        ff = self.fastfile('    check_ipa_identity(ipa, opts[:app_identifier] || ENV.fetch("APP_ID"))\n',
                           '    pilot(ipa: "other.ipa")\n'
                           '    check_ipa_identity(ipa, opts[:app_identifier] || ENV.fetch("APP_ID"))\n')
        self.assertFails({'fastlane/Fastfile': ff}, 'fastlane/Fastfile')

    def test_pilot_before_the_identity_check_fails(self):
        check = '    check_ipa_identity(ipa, opts[:app_identifier] || ENV.fetch("APP_ID"))\n'
        ff = self.fastfile(check, '')
        ff = ff.replace('      skip_waiting_for_build_processing:  true,\n    )\n',
                        '      skip_waiting_for_build_processing:  true,\n    )\n' + check)
        self.assertFails({'fastlane/Fastfile': ff}, 'fastlane/Fastfile')

    def test_upload_testflight_without_any_check_fails(self):
        ff = self.fastfile('    check_ipa_identity(ipa, opts[:app_identifier] || ENV.fetch("APP_ID"))\n', '')
        self.assertFails({'fastlane/Fastfile': ff}, 'fastlane/Fastfile')

    def test_gym_outside_build_ipa_or_without_a_check_after_fails(self):
        ff = self.fastfile('    pilot(\n', '    gym(scheme: "x")\n    pilot(\n')
        self.assertFails({'fastlane/Fastfile': ff}, 'fastlane/Fastfile')
        ff = self.fastfile('    check_ipa_identity(ipa, app_id)\n', '')
        self.assertFails({'fastlane/Fastfile': ff}, 'fastlane/Fastfile')

    def test_gym_with_an_upload_destination_fails(self):
        ff = self.fastfile('      export_method:    opts[:export_method] || "app-store",\n',
                           '      export_method:    opts[:export_method] || "app-store",\n'
                           '      export_options:   { destination: "upload" },\n')
        self.assertFails({'fastlane/Fastfile': ff}, 'fastlane/Fastfile')

    def test_a_stubbed_identity_check_fails(self):
        ff = self.fastfile('  sh("python3", File.expand_path("../tools/check_app_identity.py", __FILE__),\n'
                           '     "--lane", "store", "--app-id", app_id, "ios-ipa", File.expand_path(ipa))'
                           '  # `sh` runs in fastlane/\n', '  true\n')
        self.assertFails({'fastlane/Fastfile': ff}, 'fastlane/Fastfile')

    def test_a_fastfile_that_shells_out_to_an_upload_fails(self):
        ff = self.fastfile('  lane :sync_certs do |opts|\n',
                           '  lane :sync_certs do |opts|\n    sh("xcrun altool --upload-app -f x.ipa")\n')
        self.assertFails({'fastlane/Fastfile': ff}, 'fastlane/Fastfile')
        ff = self.fastfile('  lane :sync_certs do |opts|\n',
                           '  lane :sync_certs do |opts|\n    sh("fastlane run pilot")\n')
        self.assertFails({'fastlane/Fastfile': ff}, 'fastlane/Fastfile')

    def test_a_call_outside_any_lane_fails(self):
        ff = REAL_FASTFILE + '\ndeliver(force: true)\n'
        self.assertFails({'fastlane/Fastfile': ff}, 'fastlane/Fastfile')

    def test_submit_release_may_deliver_only_without_a_binary(self):
        ff = self.fastfile('skip_binary_upload: true,', 'skip_binary_upload: false,')
        self.assertFails({'fastlane/Fastfile': ff}, 'fastlane/Fastfile')
        ff = self.fastfile('skip_binary_upload: true,', 'skip_binary_upload: true,\n      ipa: "x.ipa",')
        self.assertFails({'fastlane/Fastfile': ff}, 'fastlane/Fastfile')

    def test_a_game_fastfile_that_imports_ge_has_nothing_to_check(self):
        self.assertPasses({'fastlane/Fastfile': 'import "../ge/fastlane/Fastfile"\n'})

    # ── the export wrapper ────────────────────────────────────────────────
    def test_the_wrapper_must_check_before_it_exports_and_after(self):
        no_check = '\n'.join(l for l in REAL_EXPORT.splitlines() if 'ios-xcarchive' not in l) + '\n'
        self.assertFails({'tools/ios-export.sh': no_check}, 'tools/ios-export.sh')
        no_ipa = '\n'.join(l for l in REAL_EXPORT.splitlines() if 'ios-ipa' not in l) + '\n'
        self.assertFails({'tools/ios-export.sh': no_ipa}, 'tools/ios-export.sh')

    def test_a_copy_of_the_wrapper_elsewhere_is_not_a_choke_point(self):
        self.assertFails({'tools/other/ios-export.sh': REAL_EXPORT}, 'tools/other/ios-export.sh')

    def test_the_wrapper_and_the_lane_may_be_called(self):
        self.assertPasses({'cvfile': '!up:\n    ge/tools/ios-export.sh --app-id x\n'
                                     '    spyder fastlane -- upload_testflight ipa:x\n'})

    # ── what is not read ──────────────────────────────────────────────────
    def test_binaries_ledgers_and_submodules_are_not_read(self):
        root = self.repo({'img.bin': b'\x00\x01xcrun altool\x00', 'bullseye.yaml': 'acceptance: runs altool\n',
                          'docs/releases.yaml': 'evidence: xcodebuild -exportArchive printed ok\n'})
        subprocess.run(['git', '-C', root, 'update-index', '--add', '--cacheinfo', '160000,' + '1' * 40 + ',ge'],
                       check=True)
        (Path(root) / 'ge').mkdir()
        (Path(root) / 'ge' / 'up.sh').write_text('xcrun altool\n')
        self.assertEqual(audit.audit(root), [])

    def test_a_ledger_name_outside_the_root_is_still_read(self):
        self.assertFails({'sub/bullseye.yaml': 'run: xcrun altool\n'}, 'sub/bullseye.yaml')

    def test_the_command_line_exits_nonzero_on_a_finding(self):
        root = self.repo({'Makefile': 'x:\n\tspyder fastlane -- pilot\n'})
        r = subprocess.run([sys.executable, str(TOOLS / 'check_ios_upload_paths.py'), root],
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 1)
        self.assertIn('Makefile:2', r.stderr)


if __name__ == '__main__':
    unittest.main()
