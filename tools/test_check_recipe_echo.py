#!/usr/bin/env python3
"""Red and green cases for check_recipe_echo.py, and ge/android's own dial-in
lines run with a canary key: the echo must not hold it, and gradle must get it."""

import os
import re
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


def recipe_of(lines, target, wanted):
    """The lines of `target`'s recipe holding any of `wanted`, with their
    continuations."""
    start = next(i for i, line in enumerate(lines) if line.startswith(target + ":"))
    recipe = []
    continued = False  # the line before was taken and ends in a backslash
    for line in lines[start + 1:]:
        if not line.startswith("\t"):
            break
        if continued or any(w in line for w in wanted):
            recipe.append(line)
            continued = line.endswith("\\")
    assert recipe, "%s's lines moved" % target
    return recipe


def consumer(tmp, lines, recipe):
    """A throwaway consumer running `recipe` with a stub cook and a stub gradlew."""
    defs = [l for l in lines if l.startswith(("ge/SPYDER_DIAL =", "ge/SPYDER_DIAL_GIVEN =", "ge/SPYDER_KEY =", "ge/RELEASE_ENV ="))]
    assert len(defs) >= 3, "ge/android's dial-in definitions moved"
    head = ["ge = " + GE, "define ge/ensure-prebuilt", "@touch cooked", "endef"]
    write(os.path.join(tmp, "Makefile"), "\n".join(head + defs + ["a:"] + recipe) + "\n")
    os.makedirs(os.path.join(tmp, "android"), exist_ok=True)
    gradlew = os.path.join(tmp, "android", "gradlew")
    write(gradlew, '#!/bin/sh\nprintf "%s %s" "$GE_SPYDER_DIAL" "$GE_SPYDER_KEY" > got\n')
    os.chmod(gradlew, 0o755)


def android_recipe(tmp):
    """Run ge/android's dial-in lines and the cook step, in the recipe's order:
    a bad input fails before the cook, a good one reaches gradle unechoed."""
    with open(os.path.join(GE, "Module.mk")) as fh:
        lines = fh.read().split("\n")
    consumer(tmp, lines, recipe_of(lines, "ge/android", ("SPYDER", "spyder", "ensure-prebuilt")))
    env = {k: v for k, v in os.environ.items() if not k.startswith(("MAKE", "MFLAGS", "GE_"))}
    # No spyder on PATH: nothing is found, only what is given counts.
    bare = dict(env, PATH="/usr/bin:/bin")
    got = os.path.join(tmp, "android", "got")
    cooked = os.path.join(tmp, "cooked")
    problems = []

    def make(extra_env, args=()):
        for path in (got, cooked):
            if os.path.exists(path):
                os.remove(path)
        return subprocess.run(["make", "a", *args], cwd=tmp, env=dict(bare, **extra_env),
                              capture_output=True, text=True)

    def read(path):
        if not os.path.exists(path):
            return None
        with open(path) as fh:
            return fh.read()

    key = {"GE_SPYDER_KEY": CANARY}
    refused = (
        ("no address found", key, "no spyder address"),
        ("a blank address", dict(key, GE_SPYDER_DIAL="  "), "host:port"),
        ("a host with no port", dict(key, GE_SPYDER_DIAL="canary-host.invalid"), "host:port"),
        ("port 0", dict(key, GE_SPYDER_DIAL="canary-host.invalid:0"), "host:port"),
        ("port 70000", dict(key, GE_SPYDER_DIAL="canary-host.invalid:70000"), "host:port"),
        ("no key found", {"GE_SPYDER_DIAL": DIAL}, "app-channel-key"),
        ("a malformed key", {"GE_SPYDER_DIAL": DIAL, "GE_SPYDER_KEY": "abc123"}, "64 hex"),
    )
    for name, extra, says in refused:
        run = make(extra)
        if run.returncode == 0 or says not in run.stderr:
            problems.append("%s: not refused with %r: %r" % (name, says, run.stderr))
        if os.path.exists(cooked):
            problems.append("%s: cooked first" % name)
    off = (("environment", dict(key, GE_SPYDER_DIAL=""), []),
           ("command line", key, ["GE_SPYDER_DIAL="]),
           ("command line over environment", dict(key, GE_SPYDER_DIAL=DIAL), ["GE_SPYDER_DIAL="]))
    for how, extra, args in off:
        run = make(extra, args)
        if run.returncode != 0 or read(got) != " " + CANARY:
            problems.append("turned off on the %s, did not build: %r" % (how, run.stderr))
    ways = (("environment", {"GE_SPYDER_KEY": CANARY, "GE_SPYDER_DIAL": DIAL}, []),
            ("command line", {}, ["GE_SPYDER_KEY=" + CANARY, "GE_SPYDER_DIAL=" + DIAL]))
    for how, extra, args in ways:
        run = make(extra, args)
        out = run.stdout + run.stderr
        if run.returncode != 0 or read(got) != DIAL + " " + CANARY or not os.path.exists(cooked):
            problems.append("%s: gradle did not get them: %r" % (how, run.stderr))
        if CANARY in out or DIAL in out:
            problems.append("%s: the address or key was echoed" % how)
    return problems


def release_recipes(tmp):
    """A release build never sees a developer's exported dial-in settings."""
    with open(os.path.join(GE, "Module.mk")) as fh:
        lines = fh.read().split("\n")
    env = {k: v for k, v in os.environ.items() if not k.startswith(("MAKE", "MFLAGS", "GE_", "ANDROID_KEY"))}
    keystore = os.path.join(tmp, "keystore")
    write(keystore, "not a key")
    env.update(GE_SPYDER_DIAL=DIAL, GE_SPYDER_KEY="abc123", ANDROID_KEYSTORE_PATH=keystore)
    problems = []
    for target in ("ge/android-release", "ge/android-release-dev", "ge/android-bundle"):
        sub = os.path.join(tmp, target.replace("/", "_"))
        os.mkdir(sub)
        cooks = "ensure-prebuilt"
        recipe = recipe_of(lines, target, ("./gradlew $", cooks, "--require true"))
        consumer(sub, lines, [l.replace("ensure-prebuilt-release", "ensure-prebuilt") for l in recipe])
        for args in ([], ["GE_SPYDER_DIAL=" + DIAL]):
            run = subprocess.run(["make", "a", *args], cwd=sub, env=env, capture_output=True, text=True)
            assert run.returncode == 0, run.stderr
            with open(os.path.join(sub, "android", "got")) as fh:
                if fh.read() != " ":
                    problems.append("%s: gradle saw the dial-in settings %s" % (target, args))
        if target == "ge/android-bundle":
            # A key that is not there stops the build before the cook.
            os.remove(os.path.join(sub, "cooked"))
            run = subprocess.run(["make", "a"], cwd=sub, capture_output=True, text=True,
                                 env=dict(env, ANDROID_KEYSTORE_PATH=keystore + ".missing"))
            if run.returncode == 0 or os.path.exists(os.path.join(sub, "cooked")):
                problems.append("%s: cooked without an upload key" % target)
    return problems


# `make ... ge/android` itself, not ge/android-init or -release-dev.
DEV_BUILD = re.compile(r"\bmake\b[^;&|()]*?\sge/android(?![\w/.-])")
# A dial-in assignment as its own word: FOO_GE_SPYDER_DIAL= is another variable.
DIAL_ASSIGNED = re.compile(r"(?<!\S)GE_SPYDER_DIAL=")
COMMENT = re.compile(r"(?<![^\s;&|()])#.*")
ON_MAKE_LINE = re.compile(r"\bmake\b[^;&|()]*?\bGE_SPYDER_(?:DIAL|KEY)=")


def code_of(line):
    """A shell line without its quoted text (messages and values, never the
    command word) or its comment, and whether it had a comment."""
    code = re.sub(r""""[^"]*"|'[^']*'""", '""', line.strip())
    code, comments = COMMENT.subn("", code)
    return code, bool(comments)


def dial_fault(line):
    """What is wrong with how a shell line gives make the dial-in settings.
    They go in the environment: run() echoes its arguments under --verbose,
    and a blank value on make's command line is stripped to a deliberate empty."""
    code, _ = code_of(line)
    if ON_MAKE_LINE.search(code):
        return "dial-in setting on the make command line"
    for build in DEV_BUILD.finditer(code):
        prefix = re.split(r"[;&|(]", code[:build.start()])[-1]
        if not DIAL_ASSIGNED.search(prefix):
            return "bare make ge/android"
    return None


def script_faults(text):
    """(line number, fault) for each command of a shell script, continuation
    lines joined. A backslash at the end of a comment continues nothing."""
    joined, first = "", 0
    for number, line in enumerate(text.split("\n"), 1):
        first = first if joined else number
        if line.endswith("\\") and not code_of(joined + line)[1]:
            joined += line[:-1] + " "
            continue
        fault = dial_fault(joined + line)
        joined = ""
        if fault:
            yield first, fault


def bare_dev_builds():
    """ge's own scripts run apps that spyder or adb launches: they say what
    address they want, so they build on a Mac that cannot find one."""
    given = 'GE_SPYDER_DIAL="${GE_SPYDER_DIAL-}" '
    for line in (given + "make ge/android", '( cd "$A" && ' + given + "run make ge/android )",
                 "make ge/android-init", '( cd "$A" && run make ge/android-release-dev )',
                 'echo "  building (make ge/android) ..."'):
        assert not dial_fault(line), "wrongly rejected: " + line
    for line in ("make ge/android", '( cd "$A" && run make ge/android )', "(run make ge/android)",
                 "make -j8 ge/android || exit 1", 'make ge/android GE_SPYDER_DIAL="${GE_SPYDER_DIAL-}"',
                 given + "make ge/android GE_SPYDER_KEY=$k"):
        assert dial_fault(line), "not caught: " + line
    for script, numbers in (("# build \\\nmake ge/android", [2]),
                            ("cd x  # there \\\nmake ge/android", [2]),
                            ("cd x && \\\n  # build \\\nmake ge/android", [3]),
                            (given + "\\\n  make ge/android", []),
                            ('echo "#" && ' + given + "\\\n  make ge/android", [])):
        found = [number for number, _ in script_faults(script)]
        assert found == numbers, "%r: faults on lines %s" % (script, found)
    line = "FOO_GE_SPYDER_DIAL=x make ge/android"
    assert dial_fault(line), "not caught: " + line
    problems = []
    for name in sorted(os.listdir(HERE)):
        if not name.endswith(".sh"):
            continue
        with open(os.path.join(HERE, name)) as fh:
            problems += ["%s:%d: %s" % (name, number, fault)
                         for number, fault in script_faults(fh.read())]
    return problems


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
    problems = bare_dev_builds()
    for check in (android_recipe, release_recipes):
        with tempfile.TemporaryDirectory() as d:
            problems += check(d)
    assert not problems, "\n".join(problems)
    print("check_recipe_echo: ok")


if __name__ == "__main__":
    main()
