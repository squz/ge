#!/usr/bin/env python3
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""tools/check_cook_identity_drift.py: drift is reported and the tree is left as it was.

The cook is faked by a script that rewrites manifest.json the way
tools/prebuild.sh --identity-only would: the tests are about what the check
does with the answer, not about compiling.
"""

import json
import os
import stat
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_cook_identity_drift as drift  # noqa: E402
import compile_budget  # noqa: E402

COMMITTED = {'scripts': {'tools/prebuild.sh': 'aa'}, 'inputs': {'src/a.cpp': '01'}}


def manifest_text(doc):
    return json.dumps(doc, indent=2, sort_keys=True) + '\n'


class Fixture:
    def __init__(self, test, derived, exit_code=0, key='ios-arm64'):
        self.dir = tempfile.TemporaryDirectory()
        test.addCleanup(self.dir.cleanup)
        self.root, self.key = self.dir.name, key
        os.makedirs(os.path.join(self.root, 'prebuilt', key))
        self.path = os.path.join(self.root, 'prebuilt', key, 'manifest.json')
        self.original = manifest_text(COMMITTED)
        with open(self.path, 'w') as f:
            f.write(self.original)
        # Stand-in for tools/prebuild.sh: records its arguments, rewrites the manifest.
        self.fake = os.path.join(self.root, 'fake-prebuild.sh')
        self.args = os.path.join(self.root, 'args')
        with open(self.fake, 'w') as f:
            f.write(f'#!/bin/sh\necho "$@" > {self.args}\ncat > {self.path} <<\'EOF\'\n{manifest_text(derived)}EOF\nexit {exit_code}\n')
        os.chmod(self.fake, os.stat(self.fake).st_mode | stat.S_IXUSR)

    def check(self):
        return drift.check_key(self.key, root=self.root, prebuild=[self.fake])

    def text(self):
        with open(self.path) as f:
            return f.read()


class CheckKey(unittest.TestCase):
    def test_a_manifest_that_matches_is_clean(self):
        fx = Fixture(self, COMMITTED)
        self.assertEqual(fx.check(), ('ios-arm64', []))

    def test_a_source_the_compiler_reads_but_the_manifest_lacks_is_drift(self):
        derived = {'scripts': COMMITTED['scripts'], 'inputs': {'src/a.cpp': '01', 'src/devupdate.cpp': '02'}}
        fx = Fixture(self, derived)
        key, problems = fx.check()
        self.assertEqual(problems, ['ios-arm64: inputs: +src/devupdate.cpp'])

    def test_a_listed_input_the_compiler_no_longer_reads_is_drift(self):
        derived = {'scripts': COMMITTED['scripts'], 'inputs': {}}
        self.assertEqual(Fixture(self, derived).check()[1], ['ios-arm64: inputs: -src/a.cpp'])

    def test_a_changed_hash_is_drift(self):
        derived = {'scripts': {'tools/prebuild.sh': 'bb'}, 'inputs': COMMITTED['inputs']}
        self.assertEqual(Fixture(self, derived).check()[1], ['ios-arm64: scripts: ~tools/prebuild.sh'])

    def test_the_manifest_is_put_back_after_drift(self):
        fx = Fixture(self, {'scripts': {}, 'inputs': {}})
        fx.check()
        self.assertEqual(fx.text(), fx.original)

    def test_a_failed_derivation_is_a_problem_and_the_manifest_is_put_back(self):
        fx = Fixture(self, COMMITTED, exit_code=3)
        key, problems = fx.check()
        self.assertIn('could not be re-derived (exit 3)', problems[0])
        self.assertEqual(fx.text(), fx.original)

    def test_a_debug_key_asks_for_the_debug_cook_of_its_platform(self):
        fx = Fixture(self, COMMITTED, key='android-arm64-debug')
        fx.check()
        with open(fx.args) as f:
            self.assertEqual(f.read().split(), ['--identity-only', '--debug', 'android-arm64'])


class Keys(unittest.TestCase):
    def test_prebuild_args(self):
        self.assertEqual(drift.prebuild_args('web-wasm'), ['web-wasm'])
        self.assertEqual(drift.prebuild_args('ios-arm64-simulator-debug'), ['--debug', 'ios-arm64-simulator'])

    def test_every_committed_manifest_is_a_key(self):
        keys = drift.committed_keys()
        self.assertIn('web-wasm', keys)
        self.assertIn('ios-arm64', keys)
        self.assertEqual(keys, sorted(keys))

    def test_a_directory_without_a_manifest_is_not_a_key(self):
        with tempfile.TemporaryDirectory() as d:
            os.makedirs(os.path.join(d, 'prebuilt', 'empty'))
            fx = os.path.join(d, 'prebuilt', 'ok')
            os.makedirs(fx)
            open(os.path.join(fx, 'manifest.json'), 'w').close()
            self.assertEqual(drift.committed_keys(d), ['ok'])


if __name__ == '__main__':
    compile_budget.hold()
    unittest.main()
