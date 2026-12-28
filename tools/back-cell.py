#!/usr/bin/env python3
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""🎯T44 The Back cell: one system Back, one answer, on a real Android.

Runs tiltbuggy (a debug APK, whose launch extras adb's shell may set) through
every taker of Back in GeActivity.handleBack, by one of the two ways Android delivers
Back. Run it once for each:

  callback  predictive back: the APK as built, on Android 13 or newer.
  key       KEYCODE_BACK: the same APK on Android 12 or older, or, on any
            Android, one built with android:enableOnBackInvokedCallback="false"
            in the generated sample/tiltbuggy/android manifest.

  leave    no handler: Back leaves the game, the process lives on, and opening
           the game again resumes it.
  handler  a handler with two screens: two presses at once are two steps, the
           third leaves.
  hold     a held Back is one press (as a key only; Android has no held
           gesture).
  trap     SDL_HINT_ANDROID_TRAP_BACK_BUTTON: one key down and one key up, and
           the game stays.

Every case also counts GeActivity's own "back (…)" lines, so a press handled
twice fails even if the screen ends up right. It counts only what the process it
started has logged since it started it, and never clears the device's logs: the
phone is shared, and they are someone else's evidence too.

handler, hold and trap pick their mode with a launch extra, which the engine
honours only on API 30 (Android 11) or newer (GeLaunchEnv.MIN_REFERRER_SDK).
Below that only leave can pass.

Usage: back-cell.py DEVICE_SERIAL APK OWNER callback|key
OWNER holds the device's spyder reservation. Takes about half a
minute, nearly all of it app starts and the pauses that let a second, wrong
answer to a press show itself.
"""

import re
import subprocess
import sys
import time

BUNDLE = "com.squz.tiltbuggy.dev"
ACTIVITY = f"{BUNDLE}/ge.GeActivity"
READY = "tiltbuggy: layout #1 "
SETTLE_S = 1.0  # long enough for a duplicate answer to be logged


def main() -> int:
    serial, apk, owner, via = sys.argv[1:5]
    failed = []

    def shell(*args):
        return subprocess.run(["adb", "-s", serial, "shell", *args],
                              check=True, capture_output=True, text=True).stdout.strip()

    # Set by start(): the device's clock and the process of the case's launch.
    since = pid = None

    def log():
        return subprocess.run(["adb", "-s", serial, "logcat", "-d", "-v", "epoch",
                               "-T", since, f"--pid={pid}"],
                              check=True, capture_output=True, text=True, errors="replace").stdout

    def pidof():
        # The process id, or "" when there is none. pidof's status is echoed
        # back: only 0 and 1 are answers, and anything else (or a failed adb)
        # must not read as "no process".
        lines = shell(f"pidof {BUNDLE}; echo pidof-status=$?").splitlines()
        status = lines.pop().strip() if lines else ""
        if status == "pidof-status=1":
            return ""
        if status != "pidof-status=0":
            raise AssertionError(f"cannot tell whether {BUNDLE} is running: {status or 'no reply'}")
        return " ".join(lines).strip()

    def stop():
        shell("am", "force-stop", BUNDLE)
        wait("the game's process to end", lambda: not pidof())

    def count(pattern):
        return len(re.findall(pattern, log()))

    def wait(what, cond, timeout=30.0):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            if cond():
                return
            time.sleep(0.2)
        raise AssertionError(f"timed out waiting for {what}")

    def in_front():
        # None when no resumed activity is listed: neither in front nor not.
        m = re.search(r"topResumedActivity=.*? ([\w.]+)/", shell("dumpsys", "activity", "activities"))
        return m[1] == BUNDLE if m else None

    def start(back):
        nonlocal since, pid
        stop()
        since = shell("date", "+%s") + ".000"
        extra = ["--es", "TILTBUGGY_BACK", back] if back else []
        shell("am", "start", "-n", ACTIVITY, *extra)
        wait("the game's process", pidof)
        pid = pidof()
        wait("the game to start", lambda: READY in log() and in_front())
        time.sleep(SETTLE_S)

    def press(*flags, times=1):
        shell("input", "keyevent", *flags, *["KEYCODE_BACK"] * times)
        time.sleep(SETTLE_S)

    def expect(what, got, want):
        if got != want:
            raise AssertionError(f"{what}: got {got}, want {want}")

    def case(name, fn):
        try:
            fn()
            print(f"ok   {name}")
        except AssertionError as e:
            failed.append(name)
            print(f"FAIL {name}: {e}")

    subprocess.run(["spyder", "install", serial, apk, "--as", owner], check=True, stdout=subprocess.DEVNULL)
    answered = rf"ge +: back \({via}\)"
    anything = r"ge +: back \("

    def leave():
        start(None)
        press()
        expect("answers", (count(answered), count(anything)), (1, 1))
        expect("moves out of the game", count("back: left the game"), 1)
        expect("game in front", in_front(), False)
        expect("process", pidof(), pid)
        shell("am", "start", "-n", ACTIVITY)
        wait("the game to come back", in_front)
        time.sleep(SETTLE_S)
        expect("process after reopening", pidof(), pid)
        expect("game starts", count(READY), 1)

    def handler():
        start("2")
        press(times=2)
        expect("answers", (count(answered), count(anything)), (2, 2))
        expect("steps back", count("tiltbuggy: back used"), 2)
        expect("game in front", in_front(), True)
        press()
        expect("steps back", count("tiltbuggy: back used"), 2)
        expect("refusals", count("tiltbuggy: back not used"), 1)
        expect("moves out of the game", count("back: left the game"), 1)
        expect("game in front", in_front(), False)

    def hold():
        start("2")
        press("--longpress")
        expect("answers", (count(answered), count(anything)), (1, 1))
        expect("steps back", count("tiltbuggy: back used"), 1)

    def trap():
        start("trap")
        press()
        expect("answers", (count(answered), count(anything)), (1, 1))
        expect("key downs and ups", (count("tiltbuggy: back key down"),
                                     count("tiltbuggy: back key up")), (1, 1))
        expect("game in front", in_front(), True)

    try:
        case(f"{via}: leave", leave)
        case(f"{via}: handler", handler)
        if via == "key":
            case(f"{via}: hold", hold)
        case(f"{via}: trap", trap)
    finally:
        case(f"{via}: cleanup", stop)

    if failed:
        print("back-cell: failed:", ", ".join(failed))
        return 1
    print("back-cell: all passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
