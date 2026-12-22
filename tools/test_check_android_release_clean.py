#!/usr/bin/env python3
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""A release artifact carrying any development marker fails the check."""

import os
import sys
import tempfile
import unittest
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_android_release_clean as clean  # noqa: E402

CLEAN_APK = {
    'AndroidManifest.xml': 'android.permission.INTERNET'.encode('utf-16-le'),
    'resources.arsc': 'app_name'.encode('utf-16-le'),
    'classes.dex': b'Lge/GeActivity;',
    'lib/arm64-v8a/libmain.so': b'\x7fELF release',
}


def artifact(files):
    fd, path = tempfile.mkstemp(suffix='.apk')
    os.close(fd)
    with zipfile.ZipFile(path, 'w') as z:
        for name, data in files.items():
            z.writestr(name, data)
    return path


class ReleaseCleanTest(unittest.TestCase):
    def check(self, files):
        path = artifact(files)
        try:
            return clean.main([path])
        finally:
            os.unlink(path)

    def test_clean_release_passes(self):
        self.assertEqual(self.check(CLEAN_APK), 0)

    def test_each_marker_fails(self):
        cases = {
            'dial resource (APK, UTF-16)': ('resources.arsc', 'ge_spyder_dial'.encode('utf-16-le')),
            'dial resource (AAB, UTF-8)': ('base/resources.pb', b'ge_spyder_dial'),
            'install permission (APK)': ('AndroidManifest.xml',
                                         'android.permission.REQUEST_INSTALL_PACKAGES'.encode('utf-16-le')),
            'install permission (AAB)': ('base/manifest/AndroidManifest.xml',
                                         b'android.permission.REQUEST_INSTALL_PACKAGES'),
            'updater class': ('classes2.dex', b'Lge/GeDevUpdate;'),
            'app channel native code': ('lib/arm64-v8a/libmain.so',
                                        b'appchannel: dialing spyder app-channel {}:{}'),
        }
        for label, (name, data) in cases.items():
            with self.subTest(label):
                files = dict(CLEAN_APK)
                files[name] = files.get(name, b'') + data
                self.assertEqual(self.check(files), 1, label)

    def test_marker_outside_its_file_class_is_ignored(self):
        # A game's own asset that happens to mention the name is not a leak.
        files = dict(CLEAN_APK)
        files['assets/data/notes.txt'] = b'ge_spyder_dial REQUEST_INSTALL_PACKAGES'
        self.assertEqual(self.check(files), 0)


if __name__ == '__main__':
    unittest.main()
