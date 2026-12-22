#!/usr/bin/env python3
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""A release libge carrying any development marker fails tools/check_release_libge.py."""

import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_android_release_clean as android  # noqa: E402
import check_release_libge as scan  # noqa: E402


def write_object(root, name, data):
    path = os.path.join(root, 'ge', name)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as f:
        f.write(data)


class Markers(unittest.TestCase):
    def test_ios_list_is_read_from_the_cook_check(self):
        found = scan.ios_markers()
        self.assertIn('SPYDER_APP_CHANNEL', found)
        self.assertGreaterEqual(len(found), 6)

    def test_union_covers_both_lists(self):
        names = {m for _, m in scan.markers()}
        self.assertTrue({m for _, m in android.NATIVE_MARKERS} <= names)
        self.assertTrue(set(scan.ios_markers()) <= names)

    def test_a_marker_only_ios_lists_is_still_checked(self):
        with tempfile.TemporaryDirectory() as d:
            ruby = os.path.join(d, 'build_project.rb')
            with open(ruby, 'w') as f:
                f.write("  DEV_MARKERS='ONLY_IOS_KNOWS|SPYDER_DIAL'\n")
            self.assertEqual(scan.ios_markers(ruby), ['ONLY_IOS_KNOWS', 'SPYDER_DIAL'])

    def test_an_unreadable_ios_list_is_an_error_not_an_empty_list(self):
        with tempfile.TemporaryDirectory() as d:
            ruby = os.path.join(d, 'build_project.rb')
            with open(ruby, 'w') as f:
                f.write('# the line moved\n')
            with self.assertRaises(SystemExit):
                scan.ios_markers(ruby)


class Scan(unittest.TestCase):
    def test_clean_objects_pass(self):
        with tempfile.TemporaryDirectory() as d:
            write_object(d, 'src_a.o', b'\x00hello world\x00')
            self.assertEqual(scan.scan(d), [])

    def test_every_marker_is_found_in_utf8(self):
        for what, marker in scan.markers():
            with tempfile.TemporaryDirectory() as d:
                write_object(d, 'src_a.o', b'\x00' + marker.encode() + b'\x00')
                found = scan.scan(d)
                self.assertEqual(len(found), 1, marker)
                self.assertIn(marker, found[0])

    def test_a_wide_string_is_found(self):
        with tempfile.TemporaryDirectory() as d:
            write_object(d, 'src_a.o', 'SPYDER_APP_CHANNEL'.encode('utf-16-le'))
            self.assertEqual(len(scan.scan(d)), 1)

    def test_the_object_that_carries_it_is_named(self):
        with tempfile.TemporaryDirectory() as d:
            write_object(d, 'src_clean.o', b'nothing')
            write_object(d, 'src_audio.o', b'..SPYDER_APP_CHANNEL..')
            found = scan.scan(d)
            self.assertEqual(len(found), 1)
            self.assertIn('src_audio.o', found[0])

    def test_nothing_to_scan_fails(self):
        with tempfile.TemporaryDirectory() as d:
            self.assertEqual(len(scan.scan(d)), 1)
            self.assertIn('nothing was scanned', scan.scan(d)[0])

    def test_main_exits_nonzero_on_a_marker_and_zero_when_clean(self):
        with tempfile.TemporaryDirectory() as d:
            write_object(d, 'src_a.o', b'clean')
            self.assertEqual(scan.main(['--objects', d]), 0)
            write_object(d, 'src_b.o', b'GE_IAP_MODE')
            self.assertEqual(scan.main(['--objects', d]), 1)


if __name__ == '__main__':
    unittest.main()
