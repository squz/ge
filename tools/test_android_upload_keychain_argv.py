#!/usr/bin/env python3
"""android-upload-keychain.sh puts no secret on a command line.

`ps` shows every argument of every process to every user on the
machine, so a password or key passed as an argument is published for as
long as the process lives. The script reaches keytool, python and
`security` through the environment and stdin instead.

This runs mint, export and fingerprint against stand-ins for openssl,
keytool, security and python3 that record their arguments, with a
canary as the generated password, and fails if the canary (or the
envelope that carries it) appears in any recorded argument. It also
checks the round trip still works: what mint stores, export reads back.

Everything it writes is inside a temporary directory it creates, bar
the keystore `export` makes with mktemp, which the test removes.
"""
import base64
import json
import os
import re
import stat
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPT = os.path.join(HERE, "android-upload-keychain.sh")
CANARY = "canary+Pw/9f3a1c77e2="
KEYSTORE = b"stand-in pkcs12"
KEYSTORE_B64 = base64.b64encode(KEYSTORE).decode("ascii")

RECORD = r'''
import json, os, sys
with open(os.environ["STUB_ARGV_LOG"], "a") as fh:
    fh.write(json.dumps([os.path.basename(sys.argv[0])] + sys.argv[1:]) + "\n")
'''

OPENSSL = RECORD + r'''
print(os.environ["STUB_CANARY"])
'''

KEYTOOL = RECORD + r'''
args = sys.argv[1:]
def opt(name):
    return args[args.index(name) + 1]
# A password option must name a variable that holds the canary.
for name in ("-storepass:env", "-keypass:env"):
    if name in args and os.environ.get(opt(name)) != os.environ["STUB_CANARY"]:
        sys.exit("keytool stub: %s names no variable holding the password" % name)
if "-genkeypair" in args:
    with open(opt("-keystore"), "wb") as fh:
        fh.write(os.environ["STUB_KEYSTORE"].encode())
else:
    print("Alias name: upload")
    print("SHA256: 00:11")
'''

SECURITY = RECORD + r'''
import shlex
store = os.environ["STUB_KEYCHAIN"]
args = sys.argv[1:]
if args == ["-i"]:
    line = sys.stdin.buffer.readline(4095)
    if not line.endswith(b"\n"):
        sys.exit("security stub: truncated command")
    args = shlex.split(line.decode())
cmd = args[0]
if cmd == "find-generic-password":
    if not os.path.exists(store):
        sys.exit(44)
    if "-w" in args:
        sys.stdout.write(open(store).read() + "\n")
elif cmd == "delete-generic-password":
    os.remove(store)
elif cmd == "add-generic-password":
    if os.path.exists(store):
        if "-U" not in args:
            sys.exit("duplicate item")
        if "-T" in args:
            sys.exit("security stub: update would prompt for an ACL change")
    elif "-U" in args or "-T" not in args or args[args.index("-T") + 1] != "/usr/bin/security":
        sys.exit("security stub: creation must grant access to /usr/bin/security")
    with open(store, "w") as fh:
        fh.write(args[args.index("-w") + 1])
else:
    sys.exit("security stub: unexpected " + cmd)
'''

PYTHON = RECORD + r'''
if "-c" in sys.argv:
    import stat
    if not stat.S_ISFIFO(os.fstat(0).st_mode):
        sys.exit("expected a pipe")
os.execv(os.environ["STUB_REAL_PYTHON"], [os.environ["STUB_REAL_PYTHON"]] + sys.argv[1:])
'''


class NoSecretOnACommandLine(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        root = self.tmp.name
        self.bin = os.path.join(root, "bin")
        self.work = os.path.join(root, "work")
        os.mkdir(self.bin)
        os.mkdir(self.work)
        self.log = os.path.join(root, "argv.log")
        self.store = os.path.join(root, "keychain-item")
        for name, body in (
            ("openssl", OPENSSL),
            ("keytool", KEYTOOL),
            ("security", SECURITY),
            ("python3", PYTHON),
        ):
            path = os.path.join(self.bin, name)
            with open(path, "w") as fh:
                fh.write("#!" + sys.executable + "\n" + body)
            os.chmod(path, stat.S_IRWXU)
        self.env = {
            "PATH": self.bin + ":/usr/bin:/bin",
            "HOME": self.work,
            "TMPDIR": self.work,
            "STUB_ARGV_LOG": self.log,
            "STUB_KEYCHAIN": self.store,
            "STUB_CANARY": CANARY,
            "STUB_KEYSTORE": KEYSTORE.decode(),
            "STUB_REAL_PYTHON": sys.executable,
            "ANDROID_KEYSTORE_KEYCHAIN_ACCOUNT": "teststudio",
        }

    def run_script(self, command):
        return subprocess.run(
            ["/bin/bash", SCRIPT, command],
            env=self.env,
            cwd=self.work,
            capture_output=True,
            text=True,
        )

    def assert_no_secret_in_arguments(self, step):
        with open(self.log) as fh:
            recorded = fh.read()
        self.assertTrue(recorded, "the stand-ins recorded nothing")
        for line in recorded.splitlines():
            program = line.split('"')[1]
            self.assertNotIn(
                CANARY,
                line,
                "%s: the password is an argument to %s, so `ps` shows it" % (step, program),
            )
            self.assertNotIn(
                KEYSTORE_B64,
                line,
                "%s: the key envelope is an argument to %s, so `ps` shows it" % (step, program),
            )

    def test_mint_export_and_fingerprint_keep_the_password_off_argv(self):
        mint = self.run_script("mint")
        self.assertEqual(mint.returncode, 0, mint.stderr)
        self.assertNotIn(CANARY, mint.stdout + mint.stderr, "mint printed the password")
        with open(self.store) as fh:
            stored = fh.read()
        self.assertIn('"password":"%s"' % CANARY, stored, "mint did not store the envelope")
        self.assert_no_secret_in_arguments("mint")

        export = self.run_script("export")
        self.assertEqual(export.returncode, 0, export.stderr)
        self.assertIn("export ANDROID_KEYSTORE_PASSWORD='%s'" % CANARY, export.stdout)
        path = re.search(r"export ANDROID_KEYSTORE_PATH='([^']+)'", export.stdout).group(1)
        self.assertEqual(os.path.dirname(path), self.work)
        self.assertTrue(os.path.basename(path).startswith("play-upload."), path)
        with open(path, "rb") as fh:
            self.assertEqual(fh.read(), KEYSTORE, "export wrote a different keystore")
        os.remove(path)
        self.assert_no_secret_in_arguments("export")

        fingerprint = self.run_script("fingerprint")
        self.assertEqual(fingerprint.returncode, 0, fingerprint.stderr)
        self.assertIn("SHA256:", fingerprint.stdout)
        self.assertNotIn(CANARY, fingerprint.stdout + fingerprint.stderr)
        self.assert_no_secret_in_arguments("fingerprint")
        # fingerprint exports the key to read it, and must wipe that file.
        with open(self.log) as fh:
            last_keytool = [json.loads(l) for l in fh if l.startswith('["keytool"')][-1]
        exported = last_keytool[last_keytool.index("-keystore") + 1]
        self.assertFalse(os.path.exists(exported), "fingerprint left the exported key on disk")

    def test_replace_refuses_long_line_before_touching_item(self):
        with open(self.store, "w") as fh:
            fh.write("old item")
        self.env["ANDROID_KEYSTORE_KEYCHAIN_REPLACE"] = "1"
        self.env["STUB_KEYSTORE"] = "k" * 3000
        mint = self.run_script("mint")
        self.assertNotEqual(mint.returncode, 0)
        self.assertTrue(os.path.exists(self.store), "lost the existing item")
        with open(self.store) as fh:
            self.assertEqual(fh.read(), "old item")
        self.assertIn("too long", mint.stderr)
        with open(self.log) as fh:
            self.assertNotIn(["security", "-i"], [json.loads(s) for s in fh])

    def test_replace_updates_in_place_and_export_reads_a_pipe(self):
        with open(self.store, "w") as fh:
            fh.write("old item")
        self.env["ANDROID_KEYSTORE_KEYCHAIN_REPLACE"] = "1"
        mint = self.run_script("mint")
        self.assertEqual(mint.returncode, 0, mint.stderr)
        with open(self.log) as fh:
            self.assertNotIn("delete-generic-password", fh.read())
        export = self.run_script("export")
        self.assertEqual(export.returncode, 0, export.stderr)
        self.assertIn("export ANDROID_KEYSTORE_PASSWORD='%s'" % CANARY, export.stdout)
        self.assert_no_secret_in_arguments("replace and export")

    def test_mint_refuses_an_alias_that_would_break_the_keychain_command(self):
        self.env["ANDROID_KEY_ALIAS"] = "up'load"
        mint = self.run_script("mint")
        self.assertNotEqual(mint.returncode, 0)
        self.assertFalse(os.path.exists(self.store), "mint stored an envelope it should refuse")


if __name__ == "__main__":
    unittest.main()
