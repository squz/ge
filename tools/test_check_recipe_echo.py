#!/usr/bin/env python3
"""Red and green cases for check_recipe_echo.py, and ge/android's own dial-in
lines run with a canary key: the echo must not hold it, and gradle must get it."""

import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
GE = os.path.dirname(HERE)
sys.path.insert(0, HERE)
from check_recipe_echo import faults  # noqa: E402

RED = {
    "Module.mk": 'a:\n\tcd x && GE_SPYDER_KEY="$(ge/SPYDER_KEY)" ./gradlew\n',
    "Makefile": "a:\n\tcurl -H \\\n\t  ${API_TOKEN} x\n",
    "read.mk": "a:\n\tx -p $(shell security find-generic-password -s s -w)\n",
    "cvfile": "a:\n    tool --password $(STORE_PASSWORD)\n",
    "t.sh": "set -euxo pipefail\necho $ANDROID_KEY_PASSWORD\n",
}
GREEN = {
    "Makefile": 'a:\n\tK="$$API_TOKEN" tool\n\t@tool $(API_TOKEN)\n\ttool $(API_KEY_PATH) $(PREBUILT_KEY) $(APPSTORE_API_KEY)\n',
    "t.sh": "set -euo pipefail\necho $ANDROID_KEY_PASSWORD >/dev/null\n",
    "u.sh": "set -x\nls\n",
}
CANARY = "c0ffee" * 10 + "cafe"
DIAL = "canary-host.invalid:3033"


def write(path, body):
    with open(path, "w") as fh:
        fh.write(body)


def android_recipe(tmp):
    """Run ge/android's dial-in lines in a throwaway consumer with a stub gradlew."""
    with open(os.path.join(GE, "Module.mk")) as fh:
        lines = fh.read().split("\n")
    start = next(i for i, line in enumerate(lines) if line.startswith("ge/android:"))
    recipe = []
    continued = False  # the line before was taken and ends in a backslash
    for line in lines[start + 1:]:
        if not line.startswith("\t"):
            break
        if continued or "SPYDER" in line.upper():
            recipe.append(line)
            continued = line.endswith("\\")
    defs = [l for l in lines if l.startswith(("ge/SPYDER_DIAL =", "ge/SPYDER_DIAL_GIVEN =", "ge/SPYDER_KEY ="))]
    assert recipe and len(defs) == 3, "ge/android's dial-in lines moved"
    write(os.path.join(tmp, "Makefile"), "\n".join(defs + ["a:"] + recipe) + "\n")
    os.mkdir(os.path.join(tmp, "android"))
    gradlew = os.path.join(tmp, "android", "gradlew")
    write(gradlew, '#!/bin/sh\nprintf "%s %s" "$GE_SPYDER_DIAL" "$GE_SPYDER_KEY" > got\n')
    os.chmod(gradlew, 0o755)
    env = {k: v for k, v in os.environ.items() if not k.startswith(("MAKE", "MFLAGS", "GE_"))}
    # No address to be found (no spyder on PATH) and none given: the build
    # stops and says why, before gradle. Given empty on purpose, it builds.
    got = os.path.join(tmp, "android", "got")
    bare = dict(env, PATH="/usr/bin:/bin", GE_SPYDER_KEY=CANARY)
    run = subprocess.run(["make", "a"], cwd=tmp, env=bare, capture_output=True, text=True)
    assert run.returncode != 0, "a build with no spyder address went through"
    assert "no spyder address" in run.stderr, run.stderr
    assert not os.path.exists(got), "gradle ran with no address"
    run = subprocess.run(["make", "a"], cwd=tmp, env=dict(bare, GE_SPYDER_DIAL=""),
                         capture_output=True, text=True)
    assert run.returncode == 0, run.stderr
    with open(got) as fh:
        assert fh.read() == " " + CANARY, "an address turned off on purpose did not build"
    ways = (("environment", {"GE_SPYDER_KEY": CANARY, "GE_SPYDER_DIAL": DIAL}, []),
            ("command line", {}, ["GE_SPYDER_KEY=" + CANARY, "GE_SPYDER_DIAL=" + DIAL]))
    for how, extra_env, args in ways:
        run = subprocess.run(["make", "a"] + args, cwd=tmp, env=dict(env, **extra_env),
                             capture_output=True, text=True)
        assert run.returncode == 0, run.stderr
        out = run.stdout + run.stderr
        assert CANARY not in out, "%s: the key was echoed" % how
        assert DIAL not in out, "%s: the address was echoed" % how
        with open(os.path.join(tmp, "android", "got")) as fh:
            assert fh.read() == DIAL + " " + CANARY, "%s: gradle did not get them" % how


def main():
    missed = []
    for name, body in {
        "bash.sh": "bash -eux child \"$DEPLOY_TOKEN\"",
        "shebang.sh": "#!/bin/bash -x\ntool \"$STORE_PASS\"",
        "trace.mk": "a:\n\t@bash -x child $$FASTLANE_SESSION",
        "alias.mk": "A = $(B)\nB := $(STORE_PASSWORD)\na:\n\ttool $(A)",
        "cycle.mk": "A = $(B)\nB = $(A) $(API_TOKEN)\na:\n\ttool $(A)",
        "store.mk": "A := $(shell security find-generic-password -s s -w)\na:\n\ttool $(A)",
        "cvfile": "a:\n    tool $UNITY_SERIAL",
        **{key + ".mk": "a:\n\ttool $(" + key + ")" for key in (
            "APPSTORE_API_KEY_CONTENT", "APPSTORE_API_KEY_P8", "APPSTORE_P8",
            "API_KEY_FILE_CONTENT", "STORE_PASS", "DB_PWD", "SENTRY_DSN",
            "FASTLANE_SESSION", "WEBHOOK_URL", "SIGN_PASSPHRASE", "CI_CREDENTIALS")},
    }.items():
        with tempfile.TemporaryDirectory() as d:
            write(os.path.join(d, name), body)
            if not list(faults(d)):
                missed.append(name)
    with open(os.path.join(GE, "android-shared", "ge-dev.init.gradle")) as fh:
        if "${geSpyderDial}" in fh.read():
            missed.append("Gradle dial diagnostic")
    assert not missed, "not caught: " + ", ".join(missed)
    for name, body in RED.items():
        with tempfile.TemporaryDirectory() as d:
            write(os.path.join(d, name), body)
            assert list(faults(d)), "not caught: %s %r" % (name, body)
    with tempfile.TemporaryDirectory() as d:
        for name, body in GREEN.items():
            write(os.path.join(d, name), body)
        found = list(faults(d))
        assert not found, found
    with tempfile.TemporaryDirectory() as d:
        android_recipe(d)
    print("check_recipe_echo: ok")


if __name__ == "__main__":
    main()
