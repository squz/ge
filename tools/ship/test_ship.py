#!/usr/bin/env python3
"""Hermetic oracle for ge's ship scripts (🎯T183 credential front door,
🎯T202 tagged-worktree builds).

Each test builds a throwaway consumer repo with real git (a bare `origin`
beside it) holding a committed copy of the production ship scripts and
Module.mk, exactly as a game holds them under ge/. Only `spyder` and `bundle`
are fakes: no keys, keychain, network, signing or fastlane. The fake spyder
records every call, refuses to run with credentials in its environment, and
for build_ipa writes an .ipa recording which project, source and cwd it was
given, so a test can prove which tree a build came from.
"""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
import unittest

GE = Path(__file__).resolve().parents[2]
CREDENTIALS = ['MATCH_PASSWORD', 'APP_STORE_CONNECT_API_KEY_KEY_ID',
               'APP_STORE_CONNECT_API_KEY_ISSUER_ID', 'APP_STORE_CONNECT_API_KEY_KEY_PATH']
SCHEME = 'Fixture Game'
DEFAULT_PROJECT = f'ios/build/xcode/{SCHEME}.xcodeproj'

FAKE = r'''#!PYTHON
import json, os, pathlib, sys
name = pathlib.Path(sys.argv[0]).name
a = sys.argv[1:]
with open(os.environ['CALLS'], 'a') as f:
    f.write(json.dumps([name, a, os.getcwd()]) + '\n')
if name == 'bundle':
    sys.exit(99)  # Any bypass of spyder is a test failure.
leaked = [k for k in CREDENTIALS if k in os.environ]
if leaked:
    print('fake spyder: parent leaked', leaked, file=sys.stderr)
    sys.exit(98)
if a[:2] == ['secret', 'missing']:
    sys.exit(20 if a[-1] == os.environ.get('MISSING') else 0)
lane = a[a.index('--') + 1]
if lane == os.environ.get('FAIL_LANE'):
    sys.exit(37)
if lane == 'build_ipa' and not os.environ.get('NO_IPA'):
    opt = dict(x.split(':', 1) for x in a[a.index('--') + 2:])
    project = pathlib.Path(opt['project'])
    if not project.is_absolute():
        project = pathlib.Path.cwd() / project
    source = (project / 'source.txt').read_text().strip() if (project / 'source.txt').exists() else '(no project)'
    out = pathlib.Path(opt['output_dir'])
    out.mkdir(parents=True, exist_ok=True)
    (out / 'fixture.ipa').write_text(json.dumps(
        {'source': source, 'project': str(project), 'cwd': os.getcwd()}))
sys.exit(0)
'''.replace('#!PYTHON', '#!' + sys.executable).replace(
    'CREDENTIALS', repr(CREDENTIALS))

# The consumer's project codegen: copies the checked-out source marker into
# the generated "project", so the IPA shows which tree generated it.
CONSUMER_MAKEFILE = '''ge := ge
BUILD_DIR := build
APP_DISPLAY_NAME := Fixture Game
-include ge/Module.mk
PROJ = $(or $(SHIP_PROJECT),ios/build/xcode/$(SHIP_SCHEME).xcodeproj)
ios:
\t@mkdir -p "$(PROJ)" && cp src/marker.txt "$(PROJ)/source.txt"
\t@echo generated > codegen
'''


class Fixture(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        base = Path(self.tmp.name).resolve()
        self.root = base / 'consumer'
        self.remote = base / 'origin.git'
        self.bin = base / 'bin'
        self.calls = base / 'calls.jsonl'
        self.bin.mkdir()
        for cmd in ('spyder', 'bundle'):
            p = self.bin / cmd
            p.write_text(FAKE)
            p.chmod(0o755)
        tool_path = os.pathsep.join(str(Path(shutil.which(t)).parent)
                                    for t in ('git', 'make'))
        self.env = dict(
            PATH=f'{self.bin}:{tool_path}:/usr/bin:/bin',
            HOME=str(base), TMPDIR=str(base), CALLS=str(self.calls),
            GIT_CONFIG_NOSYSTEM='1', GIT_CONFIG_GLOBAL=os.devnull,
            GIT_AUTHOR_NAME='fixture', GIT_AUTHOR_EMAIL='fixture@example.invalid',
            GIT_COMMITTER_NAME='fixture', GIT_COMMITTER_EMAIL='fixture@example.invalid',
            SHIP_SCHEME=SCHEME, APP_ID='com.example.fixture', APPLE_TEAM_ID='EXAMPLE')
        # Production scripts and Module.mk, committed into the consumer as a
        # game holds them under ge/ (byte-identical copies).
        engine = self.root / 'ge'
        shutil.copytree(GE / 'tools/ship', engine / 'tools/ship',
                        ignore=shutil.ignore_patterns('test_*.py', '__pycache__'))
        shutil.copy(GE / 'Module.mk', engine / 'Module.mk')
        shutil.copy(GE / 'tools/ge-sources.mk', engine / 'tools/ge-sources.mk')
        shutil.copy(GE / 'tools/jobs.mk', engine / 'tools/jobs.mk')  # Module.mk includes it (🎯T196)
        (self.root / 'Makefile').write_text(CONSUMER_MAKEFILE)
        (self.root / '.gitignore').write_text('build/\nios/\ncodegen\n')
        (self.root / 'src').mkdir()
        self.git('init', '-q', '--bare', '-b', 'master', str(self.remote), cwd=base)
        self.git('init', '-q', '-b', 'master')
        self.git('remote', 'add', 'origin', str(self.remote))
        self.commit_marker('initial')
        self.git('push', '-q', 'origin', 'master')

    # ── helpers ──────────────────────────────────────────────────────────
    def git(self, *args, cwd=None):
        r = subprocess.run(['git', *args], cwd=cwd or self.root, env=self.env,
                           text=True, capture_output=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        return r.stdout.strip()

    def commit_marker(self, text):
        (self.root / 'src/marker.txt').write_text(text + '\n')
        self.git('add', '-A')
        self.git('commit', '-q', '-m', text)
        return self.git('rev-parse', 'HEAD')

    def run_script(self, script, *args, code=0, **env):
        r = subprocess.run(['bash', str(self.root / 'ge/tools/ship' / (script + '.sh')), *args],
                           cwd=self.root, env=self.env | env, text=True,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self.assertEqual(r.returncode, code, r.stdout)
        return r.stdout

    def run_make(self, *args, **env):
        return subprocess.run(['make', *args], cwd=self.root, env=self.env | env, text=True,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT)

    def log(self):
        if not self.calls.exists():
            return []
        return [json.loads(x) for x in self.calls.read_text().splitlines()]

    def spyder(self):
        return [a for name, a, _ in self.log() if name == 'spyder']

    def fastlane(self):
        return [(a, cwd) for name, a, cwd in self.log() if name == 'spyder' and a[0] == 'fastlane']

    def lanes(self):
        return [a[a.index('--') + 1] for a, _ in self.fastlane()]

    def worktrees(self):
        return [l for l in self.git('worktree', 'list', '--porcelain').splitlines()
                if l.startswith('worktree ')]

    def ipa(self, tag):
        return json.loads((self.root / 'build/ship' / tag / 'fixture.ipa').read_text())

    def assert_no_mutation(self):
        self.assertFalse((self.root / 'build').exists())
        self.assertFalse((self.root / 'codegen').exists())
        self.assertEqual(self.fastlane(), [])
        self.assertEqual(self.git('tag'), '')
        self.assertEqual(self.git('ls-remote', '--tags', str(self.remote)), '')
        self.assertEqual(len(self.worktrees()), 1)


class CredentialFrontDoor(Fixture):
    """🎯T183: every fastlane call goes through `spyder fastlane --studio`,
    secrets are checked with `spyder secret missing` before anything mutates,
    and the parent environment never holds a credential."""

    def test_all_lanes_studio_project_and_confirmation(self):
        for lane in ('alpha', 'beta', 'release'):
            with self.subTest(lane=lane):
                self.calls.unlink(missing_ok=True)
                args = ['--lane', lane]
                if lane != 'alpha':
                    args += ['--version', f'1.2.{len(lane)}']
                if lane == 'release':
                    args += ['--confirm']
                self.run_script('release', *args, STUDIO='other-studio',
                                SHIP_PROJECT='ios/My Game.xcodeproj')
                calls = self.spyder()
                self.assertTrue(all(a[a.index('--studio') + 1] == 'other-studio' for a in calls))
                self.assertEqual([a[-1] for a in calls if a[0] == 'secret'],
                                 ['match', 'pilot'] + (['deliver'] if lane == 'release' else []))
                fast = [a for a, _ in self.fastlane()]
                self.assertTrue(any(x.startswith('project:') and x.endswith('ios/My Game.xcodeproj')
                                    for x in fast[0]), fast[0])
                self.assertIn(f'scheme:{SCHEME}', fast[0])
                self.assertIn('external:' + ('true' if lane == 'beta' else 'false'), fast[1])
                if lane == 'release':
                    self.assertEqual(fast[2], ['fastlane', '--studio', 'other-studio',
                                               '--confirm', '--', 'submit_release'])

    def test_missing_secrets_refuse_before_mutation(self):
        for lane, missing in [('alpha', 'match'), ('beta', 'pilot'), ('release', 'deliver')]:
            with self.subTest(lane=lane):
                self.run_script('release', '--lane', lane, '--version', '1.2.3',
                                '--confirm', code=20, MISSING=missing)
                self.assert_no_mutation()

    def test_confirmation_and_invalid_input(self):
        for args in [('--lane', 'release', '--version', '1.2.3'),
                     ('--lane', 'beta', '--version', 'v1.2.3'), ('--lane', 'typo')]:
            self.run_script('release', *args, code=1)
            self.assert_no_mutation()
        self.assertEqual(self.spyder(), [])

    def test_parent_credentials_never_reach_spyder(self):
        # A shell that still exports MATCH_PASSWORD must not hand it on: the
        # fake spyder exits 98 if it sees one. The scripts do not scrub env,
        # so this documents that the Make/shell layer must never set it.
        out = self.run_script('release', '--lane', 'alpha', code=98, MATCH_PASSWORD='x')
        self.assertIn('parent leaked', out)

    def test_preflight_readonly_and_no_parent_credentials(self):
        self.assertIn('READY', self.run_script('preflight'))
        self.assertEqual(self.spyder()[-1], ['fastlane', '--studio', 'squz', '--',
                                             'sync_certs', 'app_identifier:com.example.fixture'])
        self.assertEqual(list(self.root.parent.glob('**/*api_key*.json')), [])

    def test_preflight_failure_propagates(self):
        self.run_script('preflight', code=20, MISSING='pilot')
        self.assert_no_mutation()
        self.run_script('preflight', code=37, FAIL_LANE='sync_certs')

    def test_dirty_preflight_never_syncs(self):
        (self.root / 'src/marker.txt').write_text('dirty\n')
        self.run_script('preflight', code=1)
        self.assertEqual(self.spyder(), [])

    def test_build_early_refusal(self):
        self.git('tag', '-a', 'v1.2.3', '-m', 'v1.2.3')
        self.run_script('build', '--tag', 'v1.2.3', '--lane', 'release', code=20, MISSING='match')
        self.assertFalse((self.root / 'build').exists())
        self.assertEqual(self.fastlane(), [])

    def test_upload_failures_propagate(self):
        for lane in ('build_ipa', 'upload_testflight', 'submit_release'):
            with self.subTest(lane=lane):
                self.calls.unlink(missing_ok=True)
                version = f'1.3.{len(lane)}'
                self.run_script('release', '--lane', 'release', '--version', version,
                                '--confirm', code=37, FAIL_LANE=lane)
                self.assertEqual(self.lanes()[-1], lane)

    def test_alpha_dry_run_only_needs_match(self):
        self.run_script('release', '--lane', 'alpha', SHIP_DRY_RUN='1', MISSING='pilot')
        self.assertEqual([a[-1] for a in self.spyder() if a[0] == 'secret'], ['match'])
        self.assertEqual(self.lanes(), ['build_ipa'])

    def test_alpha_dry_run_fails_without_an_ipa(self):
        # 🎯T213: fastlane exiting 0 is not proof of an .ipa; a dry run must not
        # claim a build it cannot show.
        out = self.run_script('release', '--lane', 'alpha', code=1, SHIP_DRY_RUN='1', NO_IPA='1')
        self.assertIn('no .ipa in', out)
        self.assertNotIn('built (', out)

    def test_make_checks_before_codegen(self):
        for args, env in [(('ship-alpha',), {'MISSING': 'match'}),
                          (('ship-beta', 'VERSION=1.2.3'), {'MISSING': 'pilot'}),
                          (('ship-release', 'VERSION=1.2.3', 'CONFIRM=1'), {'MISSING': 'deliver'}),
                          (('ship-release', 'VERSION=1.2.3'), {})]:
            r = self.run_make(*args, **env)
            self.assertNotEqual(r.returncode, 0, r.stdout)
            self.assert_no_mutation()

    def test_make_codegen_failure_stops_before_build(self):
        with (self.root / 'Makefile').open('a') as f:
            f.write('\t@exit 42\n')
        r = self.run_make('ship-alpha')
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertEqual(self.fastlane(), [])

    def test_make_preflight_metadata_and_studio(self):
        r = self.run_make('ship-preflight', 'STUDIO=custom', 'APPLE_TEAM_ID=TEAM')
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertTrue(all(a[a.index('--studio') + 1] == 'custom' for a in self.spyder()))

    def test_make_forwards_studio_project(self):
        r = self.run_make('ship-alpha', 'STUDIO=custom', 'SHIP_PROJECT=ios/Custom Project.xcodeproj')
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertTrue((self.root / 'codegen').exists())
        self.assertTrue(all(a[a.index('--studio') + 1] == 'custom' for a in self.spyder()))
        fast = self.fastlane()[0][0]
        self.assertIn('project:ios/Custom Project.xcodeproj', fast)
        self.assertEqual(self.ipa('alpha-1')['source'], 'initial')


class TaggedWorktreeBuild(Fixture):
    """🎯T202: versioned builds generate the project and run build_ipa in the
    tagged worktree, and their outputs outlive that worktree."""

    def worktree_dir(self, tag):
        return self.root / 'build/ship/worktrees' / tag

    def assert_built_from(self, tag, source):
        ipa = self.ipa(tag)
        wt = str(self.worktree_dir(tag))
        self.assertEqual(ipa['source'], source)
        self.assertEqual(ipa['cwd'], wt)
        self.assertTrue(ipa['project'].startswith(wt + '/'), ipa['project'])

    def assert_outputs(self, tag, sha):
        manifest = json.loads((self.root / 'build/ship' / tag / 'manifest.json').read_text())
        self.assertEqual(manifest['tag'], tag)
        self.assertEqual(manifest['git_sha'], sha)

    def assert_worktree_removed(self, tag):
        self.assertFalse(self.worktree_dir(tag).exists())
        self.assertEqual(len(self.worktrees()), 1)

    def test_build_uses_tag_not_parent_head_or_wip(self):
        sha = self.commit_marker('tagged')
        self.git('tag', '-a', 'v1.0.0', '-m', 'v1.0.0')
        self.commit_marker('after-tag')
        (self.root / 'src/marker.txt').write_text('uncommitted wip\n')
        self.run_script('build', '--tag', 'v1.0.0', '--lane', 'release')
        self.assert_built_from('v1.0.0', 'tagged')
        self.assert_outputs('v1.0.0', sha)
        self.assert_worktree_removed('v1.0.0')
        # The parent working copy was neither used nor touched.
        self.assertEqual((self.root / 'src/marker.txt').read_text(), 'uncommitted wip\n')
        self.assertFalse((self.root / 'codegen').exists())

    def test_build_custom_output_dir_survives(self):
        self.commit_marker('tagged')
        self.git('tag', '-a', 'v1.0.1', '-m', 'v1.0.1')
        out = self.root.parent / 'ipas'
        self.run_script('build', '--tag', 'v1.0.1', '--lane', 'release', '--output-dir', str(out))
        self.assertTrue((out / 'v1.0.1/fixture.ipa').is_file())
        self.assert_worktree_removed('v1.0.1')

    def test_versioned_lanes_build_committed_tag_not_wip(self):
        for lane, version in (('beta', '2.0.0'), ('release', '2.1.0')):
            with self.subTest(lane=lane):
                sha = self.commit_marker(f'{lane} source')
                (self.root / 'src/marker.txt').write_text('uncommitted wip\n')
                args = ['--lane', lane, '--version', version] + (['--confirm'] if lane == 'release' else [])
                self.run_script('release', *args)
                tag = f'v{version}-beta.1' if lane == 'beta' else f'v{version}'
                self.assert_built_from(tag, f'{lane} source')
                self.assert_outputs(tag, sha)
                self.assert_worktree_removed(tag)
                self.assertIn(tag, self.git('ls-remote', '--tags', str(self.remote)))
                ipa_arg = next(x for x in self.fastlane()[1][0] if x.startswith('ipa:'))
                self.assertEqual(ipa_arg, f'ipa:{self.root}/build/ship/{tag}/fixture.ipa')
                self.git('checkout', '-q', '--', 'src/marker.txt')
                self.calls.unlink()

    def test_make_versioned_lane_does_not_codegen_parent(self):
        self.commit_marker('tagged by make')
        r = self.run_make('ship-beta', 'VERSION=3.0.0')
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertFalse((self.root / 'codegen').exists())
        self.assert_built_from('v3.0.0-beta.1', 'tagged by make')

    def test_build_failure_keeps_outputs_and_worktree_until_removed(self):
        sha = self.commit_marker('tagged')
        self.git('tag', '-a', 'v1.1.0', '-m', 'v1.1.0')
        self.run_script('build', '--tag', 'v1.1.0', '--lane', 'release', code=37, FAIL_LANE='build_ipa')
        wt = self.worktree_dir('v1.1.0')
        self.assertTrue(wt.is_dir(), 'failed build leaves the worktree for inspection')
        self.assert_outputs('v1.1.0', sha)
        self.run_script('worktree', '--remove', str(wt))
        self.assert_worktree_removed('v1.1.0')
        self.assert_outputs('v1.1.0', sha)

    def test_build_fails_when_fastlane_writes_no_ipa(self):
        # 🎯T213: build.sh checks the output directory, not fastlane's exit code.
        self.commit_marker('tagged')
        self.git('tag', '-a', 'v1.1.1', '-m', 'v1.1.1')
        out = self.run_script('build', '--tag', 'v1.1.1', '--lane', 'release', code=1, NO_IPA='1')
        self.assertIn('no .ipa is in', out)

    def test_codegen_failure_in_tag_stops_before_fastlane(self):
        with (self.root / 'Makefile').open('a') as f:
            f.write('\t@exit 42\n')
        self.commit_marker('broken codegen at tag')
        self.git('tag', '-a', 'v1.2.0', '-m', 'v1.2.0')
        out = self.run_script('build', '--tag', 'v1.2.0', '--lane', 'release', code=2)
        self.assertEqual(self.fastlane(), [], out)
        self.assertTrue(self.worktree_dir('v1.2.0').is_dir())

    def test_project_outside_repo_is_refused(self):
        self.commit_marker('tagged')
        self.git('tag', '-a', 'v1.3.0', '-m', 'v1.3.0')
        self.run_script('build', '--tag', 'v1.3.0', '--lane', 'release', code=1,
                        SHIP_PROJECT='/elsewhere/Game.xcodeproj')
        self.assertEqual(self.fastlane(), [])

    def test_absolute_project_under_repo_maps_into_worktree(self):
        self.commit_marker('tagged')
        self.git('tag', '-a', 'v1.4.0', '-m', 'v1.4.0')
        self.run_script('build', '--tag', 'v1.4.0', '--lane', 'release',
                        SHIP_PROJECT=str(self.root / DEFAULT_PROJECT))
        self.assert_built_from('v1.4.0', 'tagged')

    def test_clean_prunes_old_worktrees_only(self):
        sha = self.commit_marker('tagged')
        self.git('tag', '-a', 'v1.5.0', '-m', 'v1.5.0')
        self.run_script('build', '--tag', 'v1.5.0', '--lane', 'release', '--keep-worktree')
        wt = self.worktree_dir('v1.5.0')
        self.assertTrue(wt.is_dir())
        old = time.time() - 3 * 86400
        for p in (wt, self.root / 'build/ship/v1.5.0'):
            os.utime(p, (old, old))
        self.run_script('worktree', '--clean', '--max-age-days', '1')
        self.assert_worktree_removed('v1.5.0')
        self.assert_outputs('v1.5.0', sha)
        self.assertTrue((self.root / 'build/ship/v1.5.0/fixture.ipa').is_file())


if __name__ == '__main__':
    unittest.main(verbosity=2)
