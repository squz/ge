#!/usr/bin/env python3
"""Fail-closed tests for the matrix / smoke / visual check scripts (🎯T212).

Every check here names an observation (a reference compared, a frame sampled,
an orientation read back, a session count that fell and rose). Each test puts
stand-in tools (spyder, adb, xcrun, ffmpeg, convert, curl, osascript …) on
PATH, runs the real bash function or script, and asserts:

  * red:     when the named observation did not happen, the check FAILS;
  * control: when the stand-ins let it happen, the same check PASSES —
             so a red result cannot come from a broken harness.

Functions are extracted verbatim from tools/matrix-cell.sh (which runs a whole
cell when sourced), so what runs here is the shipped code.

Run: `python3 tools/test_matrix_checks.py`
     `make matrix-check-test`   (wired into bullseye)
"""

from __future__ import annotations

import http.server
import json
import os
import re
import shutil
import stat
import plistlib
import subprocess
import sys
import tempfile
import textwrap
import threading
import unittest
from pathlib import Path

# GE_ROOT_UNDER_TEST points the suite at another tree's tools/ — used to run
# it against the pre-🎯T212 scripts and watch the red cases fail there.
# GE_TEST_TOLERATE_MISSING=1 then skips helper functions the old tree lacks.
ROOT = Path(os.environ.get("GE_ROOT_UNDER_TEST") or Path(__file__).resolve().parent.parent)
TOLERATE_MISSING = os.environ.get("GE_TEST_TOLERATE_MISSING") == "1"
MATRIX_CELL = ROOT / "tools/matrix-cell.sh"
REAL_PYTHON = sys.executable
BASE_PATH = "/usr/bin:/bin:/usr/sbin:/sbin"


def functions(names: list[str], path: Path = MATRIX_CELL) -> str:
    src = path.read_text()
    out = []
    for name in names:
        m = re.search(rf"^{re.escape(name)}\(\) \{{\n.*?^\}}\n", src, re.S | re.M)
        if not m and TOLERATE_MISSING:
            continue
        assert m, f"function {name} not found in {path.name}"
        out.append(m.group(0))
    return "\n".join(out)


COMMON = ["pass_check", "fail_check", "warn_check"]


class Case(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = Path(tempfile.mkdtemp(prefix="ge-matrix-test-"))
        self.addCleanup(shutil.rmtree, self.tmp, ignore_errors=True)
        self.bin = self.tmp / "bin"
        self.bin.mkdir()
        self.state = self.tmp / "state"
        self.state.mkdir()
        self.artifacts = self.tmp / "artifacts"
        self.artifacts.mkdir()
        # The checks sleep to let devices settle; the stand-ins answer at once.
        # Long-lived stand-ins use /bin/sleep explicitly.
        self.stub("sleep", 'exec /bin/sleep 0.05\n')

    # stand-in executables ------------------------------------------------
    def stub(self, name: str, body: str) -> None:
        p = self.bin / name
        p.write_text("#!/bin/bash\n" + textwrap.dedent(body))
        p.chmod(p.stat().st_mode | stat.S_IXUSR)

    def set_state(self, name: str, value: str) -> None:
        (self.state / name).write_text(value)

    # run bash ------------------------------------------------------------
    def bash(self, script: str, extra_env: dict[str, str] | None = None,
             timeout: int = 120) -> subprocess.CompletedProcess:
        env = {
            "PATH": f"{self.bin}:{BASE_PATH}",
            "HOME": str(self.tmp),
            "STATE": str(self.state),
            "ARTIFACTS": str(self.artifacts),
            "TMPDIR": str(self.tmp),
            **(extra_env or {}),
        }
        return subprocess.run(["bash", "-c", script], env=env, capture_output=True,
                              text=True, timeout=timeout)

    def run_fn(self, fn_names: list[str], call: str, prelude: str = "",
               extra_env: dict[str, str] | None = None,
               extra_sources: list[str] | None = None,
               timeout: int = 120) -> tuple[subprocess.CompletedProcess, str, str, int]:
        """Define the named matrix-cell functions, run `call`, and report
        (process, failed-subchecks, passed-subchecks, call exit status)."""
        script = textwrap.dedent(
            """\
            set -u
            SUBCHECKS_PASSED=(); SUBCHECKS_FAILED=()
            VERBOSE=0
            """
        ) + prelude + "\n" + "\n".join(extra_sources or []) + "\n" + functions(
            COMMON + fn_names
        ) + textwrap.dedent(
            f"""
            rc=0
            {call} || rc=$?
            echo "RC=$rc"
            echo "FAILED=${{SUBCHECKS_FAILED[*]:-}}"
            echo "PASSED=${{SUBCHECKS_PASSED[*]:-}}"
            """
        )
        r = self.bash(script, extra_env, timeout)
        out = r.stdout
        rc = int(re.search(r"^RC=(\d+)$", out, re.M).group(1)) if "RC=" in out else -1
        failed = re.search(r"^FAILED=(.*)$", out, re.M)
        passed = re.search(r"^PASSED=(.*)$", out, re.M)
        return r, (failed.group(1) if failed else "?"), (passed.group(1) if passed else "?"), rc

    def assert_red(self, res, subcheck: str, msg_part: str = "") -> None:
        r, failed, passed, rc = res
        self.assertNotEqual(rc, 0, r.stdout + r.stderr)
        self.assertIn(subcheck, failed.split(), r.stdout + r.stderr)
        self.assertNotIn(subcheck, passed.split(), "a failed check must not also be recorded as passed")
        if msg_part:
            self.assertIn(msg_part, r.stdout + r.stderr)

    def assert_green(self, res, subcheck: str) -> None:
        r, failed, passed, rc = res
        self.assertEqual(rc, 0, r.stdout + r.stderr)
        self.assertEqual(failed.strip(), "", r.stdout + r.stderr)
        self.assertIn(subcheck, passed.split(), r.stdout + r.stderr)


# ── check_or_capture_ref ─────────────────────────────────────────────

class RefTests(Case):
    PRELUDE = 'CAPTURE_REFS=0; RMS=0.08; APP_DIR="{app}"; REFS_DIR="{refs}"'

    def prelude(self) -> str:
        app = self.tmp / "app"
        (app / "bin").mkdir(parents=True)
        self.refs = app / "test/refs"
        self.refs.mkdir(parents=True)
        self.shot = self.tmp / "shot.png"
        self.shot.write_bytes(b"png")
        write = app / "bin/imgdiff"
        write.write_text("#!/bin/sh\necho 0.001\nexit 0\n")
        write.chmod(0o755)
        return self.PRELUDE.format(app=app, refs=self.refs)

    def test_missing_reference_fails(self) -> None:
        pre = self.prelude()
        res = self.run_fn(["imgdiff_compare", "check_or_capture_ref"],
                          f'check_or_capture_ref cold-launch "{self.shot}" missing.png', pre)
        self.assert_red(res, "cold-launch", "no ref")

    def test_present_reference_passes(self) -> None:
        pre = self.prelude()
        (self.refs / "there.png").write_bytes(b"png")
        res = self.run_fn(["imgdiff_compare", "check_or_capture_ref"],
                          f'check_or_capture_ref cold-launch "{self.shot}" there.png', pre)
        self.assert_green(res, "cold-launch")


# ── visual-regression.sh ─────────────────────────────────────────────

class VisualRegressionTests(Case):
    def vr(self, with_spyder: bool, diff_exit: int = 0):
        if with_spyder:
            self.stub("spyder", f"""
                case "$1" in
                  screenshot) out=""; while [ $# -gt 0 ]; do [ "$1" = "--output" ] && out="$2"; shift; done
                              printf png > "$out"; exit 0 ;;
                  diff) echo "report"; exit {diff_exit} ;;
                esac
                exit 0
                """)
        return self.run_fn(
            [], "visual_regression_check dev cell-x",
            prelude=f'VR_ARTIFACTS_DIR="{self.artifacts}"',
            extra_sources=[f'source "{ROOT}/tools/visual-regression.sh"'],
        )

    def test_spyder_absent_fails(self) -> None:
        self.assert_red(self.vr(False), "visual-regression", "spyder not found")

    def test_no_baseline_diff_exit_10_fails(self) -> None:
        self.assert_red(self.vr(True, 10), "visual-regression", "no baseline")

    def test_mismatch_fails(self) -> None:
        self.assert_red(self.vr(True, 1), "visual-regression")

    def test_baseline_match_passes(self) -> None:
        self.assert_green(self.vr(True, 0), "visual-regression")


# ── matrix-test.sh ───────────────────────────────────────────────────

class MatrixTestScript(Case):
    def app(self) -> Path:
        app = self.tmp / "fakeapp"
        (app / "bin").mkdir(parents=True)
        (app / "Makefile").write_text("all:\n\t@true\n")
        (app / "bin/imgdiff").write_text("#!/bin/sh\necho 0.0\n")
        (app / "bin/imgdiff").chmod(0o755)
        (app / "bin/fakeapp").write_text("#!/bin/sh\n/bin/sleep 30\n")
        (app / "bin/fakeapp").chmod(0o755)
        return app

    def run_matrix(self, cells: str, path_extra: str = ""):
        app = self.app()
        shot = self.tmp / "canned.png"
        shot.write_bytes(b"png")
        # screencapture stand-in: copy a canned PNG to the last argument.
        self.stub("screencapture", f'for last; do :; done\ncp "{shot}" "$last"\n')
        env = {"PATH": f"{self.bin}:{BASE_PATH}:/opt/homebrew/bin", "HOME": str(self.tmp)}
        return subprocess.run(
            ["bash", str(ROOT / "tools/matrix-test.sh"), "--app", str(app), "--cells", cells,
             "--app-name", "fakeapp", "--timeout", "1"],
            env=env, capture_output=True, text=True, timeout=120,
        )

    def test_selected_cell_with_no_reference_exits_nonzero(self) -> None:
        r = self.run_matrix("desktop-dist")
        self.assertNotEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("no reference", r.stdout)
        self.assertNotIn("SKIP", r.stdout.split("Summary")[-1])

    def test_skipped_cell_is_not_a_green_summary(self) -> None:
        # No ios/ project in the fake app: the cell reports SKIP (or, with no
        # Xcode, SKIP for that). Either way the run must not exit 0.
        r = self.run_matrix("ios-sim-dist")
        self.assertIn("SKIP", r.stdout, r.stdout + r.stderr)
        self.assertNotEqual(r.returncode, 0, r.stdout + r.stderr)


# ── startup-flash ────────────────────────────────────────────────────

class StartupFlashTests(Case):
    FNS = ["magenta_percent", "scan_magenta_frames",
           "check_startup_flash_android", "check_startup_flash_ios"]

    def tools(self, *, pull_creates: bool = True, am_start_rc: int = 0,
              frames: int = 3, convert_rc: int = 0, magenta: str = "0") -> None:
        self.stub("adb", f"""
            args="$*"
            case "$args" in
              *screenrecord*) exit 0 ;;
              *"am start"*)   exit {am_start_rc} ;;
              *" pull "*)     {'printf video > "$5"' if pull_creates else ': > "$5"'}; exit 0 ;;
            esac
            exit 0
            """)
        self.stub("xcrun", f"""
            case "$*" in
              *recordVideo*) for last; do :; done; printf video > "$last"; exit 0 ;;
              *"simctl launch"*) exit {am_start_rc} ;;
            esac
            exit 0
            """)
        self.stub("ffmpeg", f"""
            for last; do :; done
            i=1
            while [ $i -le {frames} ]; do
              f=$(printf "$last" $i); printf png > "$f"; i=$((i+1))
            done
            exit 0
            """)
        self.stub("convert", f"""
            [ {convert_rc} -ne 0 ] && exit {convert_rc}
            printf "{magenta}"
            """)
        self.stub("python3", f'exec "{REAL_PYTHON}" "$@"')

    def android(self):
        return self.run_fn(
            self.FNS, 'check_startup_flash_android serial pkg pkg/.Act',
            prelude=f'ARTIFACTS="{self.artifacts}"')

    def ios(self):
        return self.run_fn(
            self.FNS, 'check_startup_flash_ios udid com.example.app',
            prelude=f'ARTIFACTS="{self.artifacts}"')

    def test_android_control_passes(self) -> None:
        self.tools()
        self.assert_green(self.android(), "startup-flash")

    def test_android_empty_video_fails(self) -> None:
        self.tools(pull_creates=False)
        self.assert_red(self.android(), "startup-flash", "video capture empty")

    def test_android_zero_frames_fails(self) -> None:
        self.tools(frames=0)
        self.assert_red(self.android(), "startup-flash", "no frames extracted")

    def test_android_sampler_failure_fails(self) -> None:
        self.tools(convert_rc=1)
        self.assert_red(self.android(), "startup-flash", "sampler failed")

    def test_android_failed_am_start_fails(self) -> None:
        self.tools(am_start_rc=1)
        self.assert_red(self.android(), "startup-flash", "am start failed")

    def test_android_magenta_frame_fails(self) -> None:
        self.tools(magenta="0.9")
        self.assert_red(self.android(), "startup-flash", "magenta flash detected")

    def test_ios_control_passes(self) -> None:
        self.tools()
        self.assert_green(self.ios(), "startup-flash")

    def test_ios_sampler_exception_fails(self) -> None:
        self.tools(convert_rc=1)
        self.assert_red(self.ios(), "startup-flash", "sampler failed")

    def test_ios_failed_launch_fails(self) -> None:
        self.tools(am_start_rc=1)
        self.assert_red(self.ios(), "startup-flash", "simctl launch failed")


# ── reconnect ────────────────────────────────────────────────────────

class ReconnectTests(Case):
    FNS = ["server_attached_sessions", "current_sessions", "wait_for_server_sessions",
           "wait_for_server_sessions_below", "kill_bg", "observe_server_reconnect",
           "check_reconnect_desktop_player", "check_reconnect_ios_device_player",
           "check_reconnect_android_device_player", "check_or_capture_ref",
           "imgdiff_compare"]

    def setUp(self) -> None:
        super().setUp()
        # curl stand-in: the relay's /stream/servers, sessions from $STATE/count.
        self.stub("curl", """
            n=$(cat "$STATE/count" 2>/dev/null || echo 0)
            printf '{"servers":[{"name":"s","sessions":%s}]}' "$n"
            """)
        self.stub("python3", f'exec "{REAL_PYTHON}" "$@"')
        # A game server stand-in. On start it registers its session (unless
        # told not to); on TERM it deregisters (unless told not to) and exits.
        self.stub("server", """
            exec >/dev/null 2>&1
            [ "${SERVER_ON_START:-1}" = 1 ] && echo 1 > "$STATE/count"
            /bin/sleep 30 &
            nap=$!
            trap 'kill $nap; [ "${SERVER_ON_TERM:-1}" = 1 ] && echo 0 > "$STATE/count"; exit 0' TERM
            wait
            """)
        self.app = self.tmp / "app"
        (self.app / "test/refs").mkdir(parents=True)
        (self.app / "bin").mkdir()
        (self.app / "bin/imgdiff").write_text("#!/bin/sh\necho 0.0\n")
        (self.app / "bin/imgdiff").chmod(0o755)

    PRE = textwrap.dedent("""\
        STREAM_PORT=1; COLD_LAUNCH_TIMEOUT=2; CAPTURE_REFS=0; RMS=0.08
        APP_DIR="{app}"; APP_NAME=server; DESKTOP_BIN="{bin}/server"; SERVER_ARGS=""
        REFS_DIR="{app}/test/refs"; CELL=desktop-player
        shot_window_by_pid() {{ printf png > "$2"; }}
        """)

    def run_reconnect(self, call: str, *, initial: int = 1, env: dict | None = None):
        self.set_state("count", str(initial))
        pre = self.PRE.format(app=self.app, bin=self.bin)
        # The "old" server: a background stand-in whose pid the check kills.
        pre += textwrap.dedent("""\
            SERVER_ON_START=0 "{bin}/server" & OLD_SRV=$!
            sleep 0.3
            """.format(bin=self.bin))
        return self.run_fn(self.FNS, call.replace("$OLD_SRV", "$OLD_SRV"), pre,
                           extra_env=env, timeout=60)

    def test_observe_passes_when_count_falls_and_rises(self) -> None:
        res = self.run_reconnect('observe_server_reconnect reconnect "$OLD_SRV" test; rc=$?; '
                                 'kill_bg "$RECONNECT_SRV_PID"; (exit $rc)')
        self.assertEqual(res[3], 0, res[0].stdout + res[0].stderr)
        self.assertEqual(res[1].strip(), "")

    def test_count_never_falls_fails(self) -> None:
        res = self.run_reconnect('observe_server_reconnect reconnect "$OLD_SRV" test',
                                 env={"SERVER_ON_TERM": "0"})
        self.assert_red(res, "reconnect", "did not fall")

    def test_count_never_rises_fails(self) -> None:
        res = self.run_reconnect('observe_server_reconnect reconnect "$OLD_SRV" test',
                                 env={"SERVER_ON_START": "0"})
        self.assert_red(res, "reconnect", "did not reconnect")

    def test_no_session_before_restart_fails(self) -> None:
        res = self.run_reconnect('observe_server_reconnect reconnect "$OLD_SRV" test', initial=0)
        self.assert_red(res, "reconnect", "no session attached")

    def test_desktop_screenshot_without_committed_reference_fails(self) -> None:
        # The relay observation passes, the post-reconnect shot has nothing to
        # be compared against: not a pass.
        res = self.run_reconnect('check_reconnect_desktop_player "$OLD_SRV" 1')
        self.assert_red(res, "reconnect", "no ref")

    def test_desktop_screenshot_with_reference_passes(self) -> None:
        (self.app / "test/refs/desktop-player-reconnect.png").write_bytes(b"png")
        res = self.run_reconnect('check_reconnect_desktop_player "$OLD_SRV" 1')
        self.assert_green(res, "reconnect")

    def test_device_variants_observe_too(self) -> None:
        for fn in ("check_reconnect_ios_device_player", "check_reconnect_android_device_player"):
            with self.subTest(fn=fn):
                self.set_state("count", "1")
                res = self.run_reconnect(f'{fn} "$OLD_SRV" dev', env={"SERVER_ON_TERM": "0"})
                self.assert_red(res, "reconnect", "did not fall")
                res = self.run_reconnect(f'{fn} "$OLD_SRV" dev')
                self.assert_green(res, "reconnect")


# ── accelsynth ───────────────────────────────────────────────────────

class AccelSynthTests(Case):
    def run_check(self, log_lines: str, launch_rc: int = 0):
        (self.state / "log").write_text(log_lines)
        self.stub("xcrun", f"""
            case "$*" in
              *"simctl spawn"*) cat "$STATE/log"; /bin/sleep 5 ;;
              *"simctl launch"*) exit {launch_rc} ;;
            esac
            exit 0
            """)
        return self.run_fn(["check_accelsynth_ios_sim"],
                           "check_accelsynth_ios_sim udid com.example.app",
                           prelude=f'ARTIFACTS="{self.artifacts}"')

    OK = "x accelerometer synthesis enabled\nx AccelSynth: emit g=(2.54,0.00)\n"

    def test_control_passes(self) -> None:
        self.assert_green(self.run_check(self.OK), "accelsynth")

    def test_unparseable_gx_fails(self) -> None:
        self.assert_red(self.run_check("x accelerometer synthesis enabled\nx AccelSynth: emit g=garbage\n"),
                        "accelsynth", "could not parse gx")

    def test_zero_gx_fails(self) -> None:
        self.assert_red(self.run_check("x accelerometer synthesis enabled\nx AccelSynth: emit g=(0.00,0.00)\n"),
                        "accelsynth")

    def test_failed_launch_fails(self) -> None:
        self.assert_red(self.run_check(self.OK, launch_rc=1), "accelsynth", "launch failed")


# ── rotation ─────────────────────────────────────────────────────────

class RotationTests(Case):
    def ios_tools(self, *, osascript_rc: int = 0, toggles: bool = True) -> None:
        self.set_state("orient", "portrait")
        self.stub("osascript", f"""
            [ {osascript_rc} -ne 0 ] && exit {osascript_rc}
            case "$*" in
              *"ASCII character 29"*) [ {1 if toggles else 0} = 1 ] && echo landscape > "$STATE/orient" ;;
              *"ASCII character 28"*) [ {1 if toggles else 0} = 1 ] && echo portrait  > "$STATE/orient" ;;
            esac
            exit 0
            """)
        self.stub("xcrun", """
            case "$*" in
              *"io "*screenshot*) for last; do :; done; cp "$STATE/orient" "$last"; exit 0 ;;
              *launchctl*) echo "123 0 com.example.app"; exit 0 ;;
            esac
            exit 0
            """)
        self.stub("sips", """
            for last; do :; done
            o=$(cat "$last" 2>/dev/null)
            if [ "$o" = landscape ]; then w=2000; h=1000; else w=1000; h=2000; fi
            case "$*" in *pixelWidth*) echo "  pixelWidth: $w" ;; *pixelHeight*) echo "  pixelHeight: $h" ;; esac
            """)

    def ios(self):
        return self.run_fn(["ios_sim_is_running", "ios_sim_orientation", "check_rotation_ios_sim"],
                           "check_rotation_ios_sim udid com.example.app")

    def test_ios_control_passes(self) -> None:
        self.ios_tools()
        self.assert_green(self.ios(), "rotation-round-trip")

    def test_ios_rotate_command_failure_fails(self) -> None:
        self.ios_tools(osascript_rc=1)
        self.assert_red(self.ios(), "rotation-round-trip", "rotate-right command failed")

    def test_ios_orientation_unchanged_fails(self) -> None:
        self.ios_tools(toggles=False)
        self.assert_red(self.ios(), "rotation-round-trip", "orientation unchanged")

    def android_tools(self, *, put_rc: int = 0, follows: bool = True) -> None:
        self.set_state("rot", "0")
        self.stub("adb", f"""
            case "$*" in
              *"settings put system user_rotation"*)
                  [ {put_rc} -ne 0 ] && exit {put_rc}
                  [ {1 if follows else 0} = 1 ] && echo "${{@: -1}}" > "$STATE/rot"; exit 0 ;;
              *"settings put system accelerometer_rotation"*) exit 0 ;;
              *dumpsys*) echo "  SurfaceOrientation: $(cat "$STATE/rot")"; exit 0 ;;
              *pidof*) echo 4321; exit 0 ;;
            esac
            exit 0
            """)

    def android(self):
        return self.run_fn(["android_is_running", "android_display_rotation",
                            "android_set_rotation", "check_rotation_android_emu"],
                           "check_rotation_android_emu serial pkg")

    def test_android_control_passes(self) -> None:
        self.android_tools()
        self.assert_green(self.android(), "rotation-round-trip")

    def test_android_rotate_command_failure_fails(self) -> None:
        self.android_tools(put_rc=1)
        self.assert_red(self.android(), "rotation-round-trip")

    def test_android_readback_unchanged_fails(self) -> None:
        self.android_tools(follows=False)
        self.assert_red(self.android(), "rotation-round-trip")


# ── device power state ───────────────────────────────────────────────

class DeviceAwakeTests(Case):
    def probe(self, spyder_body: str | None):
        if spyder_body is not None:
            self.stub("spyder", spyder_body)
        self.stub("python3", f'exec "{REAL_PYTHON}" "$@"')
        return self.run_fn(["check_device_awake", "post_run_device_power_probe"],
                           "check_device_awake dev", prelude="DEVICE_ASLEEP_EXIT=50")

    def test_spyder_missing_fails(self) -> None:
        res = self.probe(None)
        self.assert_red(res, "device-power-probe", "spyder not installed")
        self.assertNotEqual(res[3], 50)

    def test_nonzero_exit_fails(self) -> None:
        self.assert_red(self.probe("exit 7\n"), "device-power-probe")

    def test_garbage_reply_fails(self) -> None:
        self.assert_red(self.probe('echo "not json"\n'), "device-power-probe")

    def test_unrecognized_state_fails(self) -> None:
        self.assert_red(self.probe('echo \'{"state":"napping"}\'\n'), "device-power-probe", "unrecognized")

    def test_unknown_is_not_a_failure(self) -> None:
        r, failed, passed, rc = self.probe('echo \'{"state":"unknown"}\'\n')
        self.assertEqual(rc, 0)
        self.assertEqual(failed.strip(), "")

    def test_awake_passes(self) -> None:
        self.assert_green(self.probe('echo \'{"state":"awake"}\'\n'), "device-power-state")

    def test_asleep_and_display_off_still_exit_50(self) -> None:
        for state in ("asleep", "display_off"):
            with self.subTest(state=state):
                r, failed, passed, rc = self.probe(f'echo \'{{"state":"{state}"}}\'\n')
                self.assertEqual(rc, 50, r.stdout + r.stderr)
                self.assertIn("device-power-state", failed.split())


# ── bg/fg, clean exit, device crash source ───────────────────────────

class LifecycleTests(Case):
    def setUp(self) -> None:
        super().setUp()
        self.stub("python3", f'exec "{REAL_PYTHON}" "$@"')

    # A physical iOS device as devicectl shows it (🎯T252): installed apps with
    # their bundle paths, and running processes under those paths. `terminate`
    # removes the named pid unless the test says the process survives.
    DEV_URL = "file:///private/var/containers/Bundle/Application/AAAA/Game.app/"
    STORE_URL = "file:///private/var/containers/Bundle/Application/BBBB/Game.app/"

    # What the devicectl stand-in does on `process terminate`, after recording
    # the call. devicectl without --wait reports delivery only, so a signal the
    # app outlives still exits 0.
    TERM_ENDS = 'cp "$STATE/empty.json" "$STATE/procs.json"'
    TERM_IGNORED = ':'
    TERM_NEEDS_KILL = 'case "$*" in *--kill*) cp "$STATE/empty.json" "$STATE/procs.json";; esac'
    TERM_UNKILLABLE = ('case "$*" in *--kill*) echo "ERROR: Failed to send signal 9 to process 100." >&2; '
                       'exit 1;; esac')
    TERM_UNDELIVERED = 'echo "ERROR: Failed to send signal 15 to process 100. Operation not permitted" >&2; exit 1'
    TERM_ALREADY_GONE = ('cp "$STATE/empty.json" "$STATE/procs.json"; '
                         'echo "ERROR: Failed to send signal 15 to process 100. No such process" >&2; exit 1')
    TERM_RELAUNCHED = 'cp "$STATE/launched.json" "$STATE/procs.json"'
    TERM_BREAKS_LIST = 'echo "not json" > "$STATE/procs.json"'

    def device(self, installed: dict, running: list, *, survives: bool = False,
               info_rc: int = 0, launch_runs: str = "", needs_kill: bool = False,
               terminate: str = "", procs_raw: str | None = None) -> None:
        """installed: bundle id -> bundle url. running: executable urls.
        launch_runs: the executable a `process launch` starts.
        needs_kill: the app catches SIGTERM; only `--kill` ends it.
        terminate: one of the TERM_* behaviours, overriding the two above.
        procs_raw: what `info processes` writes, in place of a valid list."""
        if not terminate:
            terminate = (self.TERM_NEEDS_KILL if needs_kill
                         else self.TERM_IGNORED if survives else self.TERM_ENDS)
        apps = {"result": {"apps": [{"bundleIdentifier": b, "url": u}
                                    for b, u in installed.items()]}}
        procs = {"result": {"runningProcesses": [
            {"executable": e, "processIdentifier": 100 + i} for i, e in enumerate(running)]}}
        (self.state / "apps.json").write_text(json.dumps(apps))
        (self.state / "procs.json").write_text(json.dumps(procs) if procs_raw is None else procs_raw)
        (self.state / "empty.json").write_text(json.dumps({"result": {"runningProcesses": []}}))
        (self.state / "launched.json").write_text(json.dumps({"result": {"runningProcesses": [
            {"executable": launch_runs, "processIdentifier": 7}]}}))
        self.stub("xcrun", f"""
            out="$(echo "$*" | sed -n 's/.*-j \\([^ ]*\\).*/\\1/p')"
            case "$*" in
              *"info apps"*) [ {info_rc} = 0 ] || exit 1; cp "$STATE/apps.json" "$out"; exit 0 ;;
              *"info processes"*) [ {info_rc} = 0 ] || exit 1; cp "$STATE/procs.json" "$out"; exit 0 ;;
              *"process terminate"*) echo "$*" >> "$STATE/terminated"
                  {terminate}; exit 0 ;;
              *"process launch"*) {'cp "$STATE/launched.json" "$STATE/procs.json"' if launch_runs else ':'}; exit 0 ;;
            esac
            exit 0
            """)

    def test_ios_bgfg_background_command_failure_fails(self) -> None:
        self.stub("xcrun", 'case "$*" in *springboard*) exit 1;; esac; exit 0\n')
        res = self.run_fn(["ios_sim_is_running", "check_bgfg_ios"], "check_bgfg_ios udid com.example.app",
                          prelude=f'ARTIFACTS="{self.artifacts}"')
        self.assert_red(res, "bg/fg", "failed to background")

    def test_android_bgfg_background_command_failure_fails(self) -> None:
        self.stub("adb", 'case "$*" in *KEYCODE_HOME*) exit 1;; esac; exit 0\n')
        res = self.run_fn(["android_is_running", "check_bgfg_android"],
                          "check_bgfg_android serial pkg pkg/.Act",
                          prelude=f'ARTIFACTS="{self.artifacts}"')
        self.assert_red(res, "bg/fg", "failed to background")

    def test_ios_sim_clean_exit_terminate_failure_fails(self) -> None:
        self.stub("xcrun", 'case "$*" in *terminate*) exit 1;; esac; exit 0\n')
        res = self.run_fn(self.SIM_FNS,
                          "check_clean_exit_ios_sim udid com.example.app")
        self.assert_red(res, "clean-exit", "terminate failed")

    def test_android_clean_exit_force_stop_failure_fails(self) -> None:
        self.stub("adb", 'case "$*" in *force-stop*) exit 1;; esac; exit 0\n')
        res = self.run_fn(["android_crash_count", "android_app_running", "check_clean_exit_android"],
                          "check_clean_exit_android serial pkg")
        self.assert_red(res, "clean-exit", "force-stop failed")

    def test_android_clean_exit_control_passes(self) -> None:
        self.assert_green(self.android_clean_exit("echo pidof-status=1; exit 0"), "clean-exit")

    def test_ios_device_crash_source_is_spyder_not_the_mac_folder(self) -> None:
        # A DiagnosticReports file that names the bundle sits in HOME. The old
        # check counted it against the physical device; the new one must not
        # even look, and with spyder unable to answer it must FAIL.
        reports = self.tmp / "Library/Logs/DiagnosticReports"
        reports.mkdir(parents=True)
        (reports / "com.example.app-2026.ips").write_text("x")
        self.stub("spyder", "exit 1\n")
        res = self.run_fn(self.device_fns("check_soak_ios_device"),
                          "check_soak_ios_device udid com.example.app",
                          prelude="SOAK_TIME=0")
        self.assert_red(res, "soak", "crash source unavailable")

    def test_ios_device_crash_count_reads_spyder(self) -> None:
        self.stub("spyder", 'echo \'[{"name":"a"},{"name":"b"}]\'\n')
        r = self.bash(functions(["ios_device_crash_count"]) + "\nios_device_crash_count udid com.x\n")
        self.assertEqual(r.stdout.strip(), "2", r.stderr)

    def test_ios_device_clean_exit_terminate_failure_fails(self) -> None:
        self.stub("spyder", "echo '[]'\n")
        # devicectl lists no running process for the bundle: nothing to terminate.
        self.device({"com.example.app": self.STORE_URL}, [])
        res = self.run_fn(self.device_fns("check_clean_exit_ios_device"),
                          "check_clean_exit_ios_device udid com.example.app")
        self.assert_red(res, "clean-exit", "terminate failed")

    def test_ios_device_bgfg_without_observed_terminate_fails(self) -> None:
        self.device({"com.example.app": self.STORE_URL}, [])
        res = self.run_fn(self.device_fns("check_bgfg_ios_device"),
                          "check_bgfg_ios_device udid com.example.app")
        self.assert_red(res, "bg/fg", "no terminate observed")

    # 🎯T252: a `.dev` id's last label is "dev". The process of the dev build is
    # found by its installed bundle path, so a name guessed from the id cannot
    # break the liveness check, soak, bg/fg or clean exit.
    def device_fns(self, *extra: str) -> list:
        return ["ios_device_crash_count", "ios_device_app_pids", "ios_device_app_pid",
                "ios_device_pid_state", "ios_device_is_running", "ios_device_signal_pid",
                "ios_device_end_pid", "ios_device_terminate_app", *extra]

    def test_ios_device_dev_id_is_running_by_its_bundle_path(self) -> None:
        self.device({"com.example.app.dev": self.DEV_URL}, [self.DEV_URL + "Game"])
        r = self.bash(functions(self.device_fns()) +
                      "\nios_device_app_pid udid com.example.app.dev\nios_device_is_running udid com.example.app.dev; echo rc=$?\n")
        self.assertIn("100", r.stdout, r.stderr)
        self.assertIn("rc=0", r.stdout)

    def test_ios_device_dev_id_ignores_the_store_apps_process(self) -> None:
        # The store app and the dev build share an executable name. Only the
        # store app runs: the dev build is not running.
        self.device({"com.example.app": self.STORE_URL, "com.example.app.dev": self.DEV_URL},
                    [self.STORE_URL + "Game"])
        r = self.bash(functions(self.device_fns()) +
                      "\nios_device_is_running udid com.example.app.dev; echo dev_rc=$?\n"
                      "ios_device_is_running udid com.example.app; echo store_rc=$?\n")
        self.assertIn("dev_rc=1", r.stdout, r.stderr)
        self.assertIn("store_rc=0", r.stdout)

    def test_ios_device_unreadable_devicectl_is_not_running(self) -> None:
        self.device({"com.example.app.dev": self.DEV_URL}, [self.DEV_URL + "Game"], info_rc=1)
        r = self.bash(functions(self.device_fns()) +
                      "\nios_device_is_running udid com.example.app.dev; echo rc=$?\n")
        self.assertIn("rc=1", r.stdout, r.stderr)

    def test_ios_device_dev_id_soak_passes_when_alive(self) -> None:
        self.stub("spyder", "echo '[]'\n")
        self.device({"com.example.app.dev": self.DEV_URL}, [self.DEV_URL + "Game"])
        res = self.run_fn(self.device_fns("check_soak_ios_device"),
                          "check_soak_ios_device udid com.example.app.dev", prelude="SOAK_TIME=0")
        self.assert_green(res, "soak")

    def test_ios_device_dev_id_soak_fails_when_only_the_store_app_runs(self) -> None:
        self.stub("spyder", "echo '[]'\n")
        self.device({"com.example.app": self.STORE_URL, "com.example.app.dev": self.DEV_URL},
                    [self.STORE_URL + "Game"])
        res = self.run_fn(self.device_fns("check_soak_ios_device"),
                          "check_soak_ios_device udid com.example.app.dev", prelude="SOAK_TIME=0")
        self.assert_red(res, "soak", "exited")

    def test_ios_device_dev_id_clean_exit_terminates_the_dev_process(self) -> None:
        self.stub("spyder", "echo '[]'\n")
        self.device({"com.example.app": self.STORE_URL, "com.example.app.dev": self.DEV_URL},
                    [self.STORE_URL + "Game", self.DEV_URL + "Game"])
        res = self.run_fn(self.device_fns("check_clean_exit_ios_device"),
                          "check_clean_exit_ios_device udid com.example.app.dev")
        self.assert_green(res, "clean-exit")
        self.assertIn("--pid 101", (self.state / "terminated").read_text())

    def test_ios_device_dev_id_clean_exit_fails_when_the_process_survives(self) -> None:
        self.stub("spyder", "echo '[]'\n")
        self.device({"com.example.app.dev": self.DEV_URL}, [self.DEV_URL + "Game"], survives=True)
        res = self.run_fn(self.device_fns("check_clean_exit_ios_device"),
                          "check_clean_exit_ios_device udid com.example.app.dev")
        self.assert_red(res, "clean-exit", "survived")

    def test_ios_device_clean_exit_fails_when_the_app_survives_sigterm(self) -> None:
        # Seen on lab iPhones: SIGTERM ends a ge game's run loop, but SDL keeps
        # the process alive after main returns, with no window: a black screen.
        # The check used to SIGKILL such a process and pass.
        self.stub("spyder", "echo '[]'\n")
        self.device({"com.example.app.dev": self.DEV_URL}, [self.DEV_URL + "Game"], needs_kill=True)
        res = self.run_fn(self.device_fns("check_clean_exit_ios_device"),
                          "check_clean_exit_ios_device udid com.example.app.dev")
        self.assert_red(res, "clean-exit", "survived SIGTERM")
        # The survivor is still cleared off the device.
        terminated = (self.state / "terminated").read_text().splitlines()
        self.assertEqual(len(terminated), 2, terminated)
        self.assertNotIn("--kill", terminated[0])
        self.assertIn("--kill", terminated[1])
        self.assertEqual(json.loads((self.state / "procs.json").read_text()),
                         {"result": {"runningProcesses": []}})

    def test_ios_device_bgfg_escalates_to_kill_when_the_app_survives_sigterm(self) -> None:
        # bg/fg is about terminate and relaunch, not how the app took the
        # signal: it still ends a SIGTERM survivor with SIGKILL and goes on.
        self.device({"com.example.app.dev": self.DEV_URL}, [self.DEV_URL + "Game"],
                    needs_kill=True, launch_runs=self.DEV_URL + "Game")
        res = self.run_fn(self.device_fns("check_bgfg_ios_device"),
                          "check_bgfg_ios_device udid com.example.app.dev")
        self.assert_green(res, "bg/fg")
        terminated = (self.state / "terminated").read_text().splitlines()
        self.assertEqual(len(terminated), 2, terminated)
        self.assertIn("--kill", terminated[1])

    def test_ios_device_dev_id_bgfg_terminates_and_relaunches(self) -> None:
        # The relaunch puts the process back, as a real launch does.
        self.device({"com.example.app.dev": self.DEV_URL}, [self.DEV_URL + "Game"],
                    launch_runs=self.DEV_URL + "Game")
        res = self.run_fn(self.device_fns("check_bgfg_ios_device"),
                          "check_bgfg_ios_device udid com.example.app.dev")
        self.assert_green(res, "bg/fg")

    # 🎯T252: an id must not match its `.dev` sibling by substring.
    def test_ios_sim_is_running_does_not_match_the_dev_sibling(self) -> None:
        self.stub("xcrun", "echo '4242 0 UIKitApplication:com.example.app.dev[abcd][rb-legacy]'\n")
        r = self.bash(functions(["ios_sim_is_running"]) +
                      "\nios_sim_is_running udid com.example.app; echo store_rc=$?\n"
                      "ios_sim_is_running udid com.example.app.dev; echo dev_rc=$?\n")
        self.assertIn("store_rc=1", r.stdout, r.stderr)
        self.assertIn("dev_rc=0", r.stdout)

    def test_ios_sim_crash_count_skips_the_dev_siblings_reports(self) -> None:
        reports = self.tmp / "Library/Logs/DiagnosticReports"
        reports.mkdir(parents=True)
        for name in ("com.example.app-1.ips", "com.example.app.dev-2.ips", "com.example.app.dev-3.ips"):
            (reports / name).write_text("x")
        r = self.bash(functions(["ios_sim_crash_count"]) +
                      "\nios_sim_crash_count com.example.app\nios_sim_crash_count com.example.app.dev\n")
        self.assertEqual(r.stdout.split(), ["1", "2"], r.stderr)

    def test_android_crash_count_does_not_count_the_dev_sibling(self) -> None:
        self.stub("adb", "echo 'Process: com.example.app.dev, PID: 5'; echo 'Process: com.example.app, PID: 6'\n")
        r = self.bash(functions(["android_crash_count"]) +
                      "\nandroid_crash_count s 0 com.example.app\nandroid_crash_count s 0 com.example.app.dev\n")
        self.assertEqual(r.stdout.split(), ["1", "1"], r.stderr)

    def test_ios_device_cold_launch_without_screenshot_fails(self) -> None:
        self.device({"com.example.app": self.STORE_URL}, [], launch_runs=self.STORE_URL + "Game")
        self.stub("spyder", "exit 1\n")
        # `python3 -m pymobiledevice3` must never reach a real device from a test.
        self.stub("python3", f'[ "$1" = "-m" ] && exit 1\nexec "{REAL_PYTHON}" "$@"\n')
        res = self.cold_launch()
        self.assert_red(res, "cold-launch", "screenshot unavailable")

    def cold_launch(self):
        return self.run_fn(["run", *self.device_fns("cold_launch_ios_device")],
                           "cold_launch_ios_device com.example.app /tmp/x.app tablet",
                           prelude=(f'ARTIFACTS="{self.artifacts}"; COLD_LAUNCH_TIMEOUT=0; CELL=c; '
                                    'ios_device_get_udid() { echo UDID; }; CAPTURE_REFS=0'))

    # ── an observation that may be stale or unreadable is not a pass ──

    def clean_exit_dev(self):
        self.stub("spyder", "echo '[]'\n")
        return self.run_fn(self.device_fns("check_clean_exit_ios_device"),
                           "check_clean_exit_ios_device udid com.example.app.dev")

    def terminated(self) -> list:
        f = self.state / "terminated"
        return f.read_text().splitlines() if f.exists() else []

    def test_ios_device_unreadable_process_list_is_not_an_empty_one(self) -> None:
        # Each of these used to read as "no such process", which the checks
        # took for "the app is gone".
        game = self.DEV_URL + "Game"
        for name, raw in (
            ("not json", "not json"),
            ("no result", "{}"),
            ("no process list", json.dumps({"result": {}})),
            ("process list is not a list", json.dumps({"result": {"runningProcesses": "none"}})),
            ("matched process has no pid", json.dumps({"result": {"runningProcesses": [{"executable": game}]}})),
            ("pid is not a number", json.dumps({"result": {"runningProcesses": [
                {"executable": game, "processIdentifier": "100"}]}})),
        ):
            with self.subTest(name):
                self.device({"com.example.app.dev": self.DEV_URL}, [], procs_raw=raw)
                r = self.bash(functions(self.device_fns()) +
                              "\nios_device_app_pids udid com.example.app.dev; echo rc=$?\n"
                              "ios_device_pid_state udid com.example.app.dev 100; echo state_rc=$?\n")
                self.assertIn("rc=1", r.stdout.split(), r.stdout + r.stderr)
                self.assertIn("state_rc=1", r.stdout.split(), r.stdout + r.stderr)
                self.assert_red(self.clean_exit_dev(), "clean-exit", "process list is unreadable")
                self.assertEqual(self.terminated(), [])

    def test_ios_device_valid_empty_process_list_reads_as_no_process(self) -> None:
        self.device({"com.example.app.dev": self.DEV_URL}, [])
        r = self.bash(functions(self.device_fns()) +
                      "\nout=$(ios_device_app_pids udid com.example.app.dev); echo \"rc=$? out=[$out]\"\n"
                      "ios_device_pid_state udid com.example.app.dev 100\n")
        self.assertIn("rc=0 out=[]", r.stdout, r.stderr)
        self.assertIn("gone", r.stdout.split())

    def test_ios_device_python_failure_is_unreadable(self) -> None:
        self.device({"com.example.app.dev": self.DEV_URL}, [self.DEV_URL + "Game"])
        self.stub("python3", "exit 1\n")
        r = self.bash(functions(self.device_fns()) +
                      "\nios_device_app_pids udid com.example.app.dev; echo rc=$?\n")
        self.assertIn("rc=1", r.stdout.split(), r.stdout + r.stderr)
        # bg/fg reads no crash source first, so the reader's failure is what it meets.
        res = self.run_fn(self.device_fns("check_bgfg_ios_device"),
                          "check_bgfg_ios_device udid com.example.app.dev")
        self.assert_red(res, "bg/fg", "process list is unreadable")
        self.assertEqual(self.terminated(), [])

    def test_ios_device_clean_exit_keeps_a_signal_delivery_failure(self) -> None:
        # devicectl refused to send the signal and the process is still there.
        # The old check threw the error away and reported a survivor.
        self.device({"com.example.app.dev": self.DEV_URL}, [self.DEV_URL + "Game"],
                    terminate=self.TERM_UNDELIVERED)
        res = self.clean_exit_dev()
        self.assert_red(res, "clean-exit", "SIGTERM could not be delivered to pid 100")
        self.assertIn("Operation not permitted", res[0].stdout + res[0].stderr)
        self.assertNotIn("survived SIGTERM", res[0].stdout + res[0].stderr)

    def test_ios_device_clean_exit_does_not_credit_an_undelivered_signal(self) -> None:
        # The process went away, but not on this SIGTERM: no clean exit seen.
        self.device({"com.example.app.dev": self.DEV_URL}, [self.DEV_URL + "Game"],
                    terminate=self.TERM_ALREADY_GONE)
        res = self.clean_exit_dev()
        self.assert_red(res, "clean-exit", "SIGTERM was not delivered to pid 100")
        self.assertEqual(len(self.terminated()), 1, self.terminated())

    def test_ios_device_clean_exit_never_signals_a_replacement_process(self) -> None:
        # pid 100 exits and the app comes back as pid 7 (relaunched by someone
        # else). The old cleanup looked the pid up again and SIGKILLed pid 7.
        self.device({"com.example.app.dev": self.DEV_URL}, [self.DEV_URL + "Game"],
                    terminate=self.TERM_RELAUNCHED, launch_runs=self.DEV_URL + "Game")
        res = self.clean_exit_dev()
        self.assert_red(res, "clean-exit", "running again as pid 7")
        terminated = self.terminated()
        self.assertEqual(len(terminated), 1, terminated)
        self.assertIn("--pid 100", terminated[0])
        self.assertNotIn("--kill", terminated[0])

    def test_ios_device_clean_exit_reports_a_failed_cleanup(self) -> None:
        # The survivor could not be killed either. The old check ignored the
        # kill's outcome, so the report read as if the device were clear.
        self.device({"com.example.app.dev": self.DEV_URL}, [self.DEV_URL + "Game"],
                    terminate=self.TERM_UNKILLABLE)
        res = self.clean_exit_dev()
        self.assert_red(res, "clean-exit", "cleanup FAILED")
        self.assertIn("survived SIGTERM", res[0].stdout + res[0].stderr)
        terminated = self.terminated()
        self.assertEqual(len(terminated), 2, terminated)
        self.assertTrue(all("--pid 100" in t for t in terminated), terminated)

    def test_ios_device_clean_exit_reports_a_successful_cleanup(self) -> None:
        self.device({"com.example.app.dev": self.DEV_URL}, [self.DEV_URL + "Game"], needs_kill=True)
        self.assert_red(self.clean_exit_dev(), "clean-exit", "cleanup: SIGKILL ended pid 100")

    def test_ios_device_clean_exit_fails_when_the_list_breaks_after_the_signal(self) -> None:
        self.device({"com.example.app.dev": self.DEV_URL}, [self.DEV_URL + "Game"],
                    terminate=self.TERM_BREAKS_LIST)
        self.assert_red(self.clean_exit_dev(), "clean-exit", "process list is unreadable after SIGTERM")

    def test_ios_device_bgfg_fails_on_an_unreadable_process_list(self) -> None:
        self.device({"com.example.app.dev": self.DEV_URL}, [], procs_raw="not json")
        res = self.run_fn(self.device_fns("check_bgfg_ios_device"),
                          "check_bgfg_ios_device udid com.example.app.dev")
        self.assert_red(res, "bg/fg", "no terminate observed")
        self.assertIn("unreadable", res[0].stdout + res[0].stderr)

    def test_ios_device_cold_launch_fails_on_an_unreadable_process_list(self) -> None:
        # Unreadable used to mean "no earlier copy": the launch went ahead and
        # could attach to a stale process.
        self.device({"com.example.app": self.STORE_URL}, [], info_rc=1,
                    launch_runs=self.STORE_URL + "Game")
        self.stub("spyder", "exit 1\n")
        self.stub("python3", f'[ "$1" = "-m" ] && exit 1\nexec "{REAL_PYTHON}" "$@"\n')
        self.assert_red(self.cold_launch(), "cold-launch", "process list is unreadable")

    def test_ios_device_cold_launch_ends_the_earlier_copy_by_its_pid(self) -> None:
        self.device({"com.example.app": self.STORE_URL}, [self.STORE_URL + "Game"],
                    launch_runs=self.STORE_URL + "Game")
        self.stub("spyder", "exit 1\n")
        self.stub("python3", f'[ "$1" = "-m" ] && exit 1\nexec "{REAL_PYTHON}" "$@"\n')
        self.assert_red(self.cold_launch(), "cold-launch", "screenshot unavailable")
        self.assertEqual(len(self.terminated()), 1, self.terminated())
        self.assertIn("--pid 100", self.terminated()[0])

    def test_ios_device_cold_launch_fails_when_the_earlier_copy_cannot_be_ended(self) -> None:
        self.device({"com.example.app": self.STORE_URL}, [self.STORE_URL + "Game"],
                    terminate=self.TERM_UNKILLABLE, launch_runs=self.STORE_URL + "Game")
        self.stub("spyder", "exit 1\n")
        self.stub("python3", f'[ "$1" = "-m" ] && exit 1\nexec "{REAL_PYTHON}" "$@"\n')
        self.assert_red(self.cold_launch(), "cold-launch", "earlier copy of the app could not be ended")

    # Simulator: `simctl terminate` exiting 0 is not the app seen gone.
    SIM_FNS = ["ios_sim_crash_count", "ios_sim_app_running", "check_clean_exit_ios_sim"]

    def sim_clean_exit(self, launchctl: str):
        self.stub("xcrun", f'case "$*" in *launchctl*) {launchctl} ;; esac; exit 0\n')
        return self.run_fn(self.SIM_FNS, "check_clean_exit_ios_sim udid com.example.app")

    def test_ios_sim_clean_exit_control_passes(self) -> None:
        # The dev sibling still running must not read as this app running.
        self.assert_green(self.sim_clean_exit(
            "echo '4242 0 UIKitApplication:com.example.app.dev[abcd][rb-legacy]'; exit 0"), "clean-exit")

    def test_ios_sim_clean_exit_fails_when_the_app_is_still_running(self) -> None:
        self.assert_red(self.sim_clean_exit(
            "echo '4242 0 UIKitApplication:com.example.app[abcd][rb-legacy]'; exit 0"),
            "clean-exit", "still running after simctl terminate")

    def test_ios_sim_clean_exit_fails_when_the_process_list_is_unreadable(self) -> None:
        self.assert_red(self.sim_clean_exit("exit 1"), "clean-exit", "process list is unreadable")

    # Android: `am force-stop` exiting 0 is not the app seen gone.
    def android_clean_exit(self, pidof: str):
        self.stub("adb", f'case "$*" in *pidof*) {pidof} ;; esac; exit 0\n')
        return self.run_fn(["android_crash_count", "android_app_running", "check_clean_exit_android"],
                           "check_clean_exit_android serial pkg")

    def test_android_clean_exit_fails_when_the_app_is_still_running(self) -> None:
        self.assert_red(self.android_clean_exit("echo 4321; echo pidof-status=0; exit 0"),
                        "clean-exit", "still running after am force-stop")

    def test_android_clean_exit_fails_when_adb_cannot_say(self) -> None:
        # adb answered nothing: the old check took that for a clean stop.
        self.assert_red(self.android_clean_exit("exit 0"), "clean-exit", "cannot say whether")
        self.assert_red(self.android_clean_exit("exit 1"), "clean-exit", "cannot say whether")

    # Desktop: the app is this shell's own child, so every signal below goes to
    # a process the test started.
    def desktop_clean_exit(self, app: str):
        return self.run_fn(["check_clean_exit_desktop"],
                           f"{app}\ncheck_clean_exit_desktop $pid",
                           prelude="APP_NAME=ge-matrix-test-no-such-app")

    def test_desktop_clean_exit_control_passes(self) -> None:
        self.assert_green(self.desktop_clean_exit("/bin/sleep 30 & pid=$!"), "clean-exit")

    def test_desktop_clean_exit_fails_when_the_app_survives_sigterm(self) -> None:
        # The old check SIGKILLed a survivor and passed.
        res = self.desktop_clean_exit(
            "( trap '' TERM; while :; do /bin/sleep 0.2; done ) & pid=$!; /bin/sleep 0.3")
        self.assert_red(res, "clean-exit", "survived SIGTERM")
        self.assertIn("cleanup: SIGKILL ended pid", res[0].stdout + res[0].stderr)

    def test_desktop_clean_exit_fails_when_the_app_had_already_exited(self) -> None:
        res = self.desktop_clean_exit("/usr/bin/true & pid=$!; wait $pid")
        self.assert_red(res, "clean-exit", "no exit observed")


# ── smoke-test.sh ────────────────────────────────────────────────────

class _Relay(http.server.BaseHTTPRequestHandler):
    def do_GET(self):  # noqa: N802
        body = json.dumps({"servers": [{"name": "tiltbuggy", "sessions": 1}]}).encode()
        self.send_response(200)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *a):  # silence
        pass


class SmokeTestScript(Case):
    @classmethod
    def setUpClass(cls) -> None:
        cls.httpd = http.server.HTTPServer(("127.0.0.1", 0), _Relay)
        cls.port = cls.httpd.server_address[1]
        threading.Thread(target=cls.httpd.serve_forever, daemon=True).start()

    @classmethod
    def tearDownClass(cls) -> None:
        cls.httpd.shutdown()

    def smoke(self, *, resolve_rc=0, deploy_rc=0, deploy_out='{"pid": 77}', apps_rc=0,
              log_rc=0, log_out="[]", install=False, state_rc=0,
              artifact_id="com.example.app.dev", bundle_id=None, artifact="ios-device"):
        self.stub("spyder", f"""
            case "$1" in
              resolve)  echo '{{"alias":"Dev"}}'; exit {resolve_rc} ;;
              deploy)   echo '{deploy_out}'; exit {deploy_rc} ;;
              list-apps) echo '[{{"bundle_id":"com.example.app"}}]'; exit {apps_rc} ;;
              device-state) echo '{{"foreground_app":"com.example.app"}}'; exit {state_rc} ;;
              log)      echo '{log_out}'; exit {log_rc} ;;
            esac
            exit 0
            """)
        # Without --install the id is the caller's; with it, it comes from the
        # artifact (🎯T252), which must be a dev build.
        args = ["bash", str(ROOT / "tools/smoke-test.sh"), "--device", "Dev",
                "--bundle-id", bundle_id or ("com.example.app.dev" if install else "com.example.app"),
                "--stream-port", str(self.port), "--timeout", "4"]
        if install and artifact == "apk":
            # An APK carries no platform marker; its id is read with aapt2.
            self.stub("aapt2", f"echo \"package: name='{artifact_id}' versionCode='1'\"\n")
            art = self.tmp / "app.apk"
            art.write_text("x")
            args += ["--install", str(art)]
        elif install:
            art = self.tmp / "App.app"
            art.mkdir()
            (art / "Info.plist").write_bytes(plistlib.dumps(
                {"CFBundleIdentifier": artifact_id,
                 "DTPlatformName": "iphonesimulator" if artifact == "ios-sim" else "iphoneos"}))
            args += ["--install", str(art)]
        env = {"PATH": f"{self.bin}:{BASE_PATH}:/opt/homebrew/bin", "HOME": str(self.tmp)}
        return subprocess.run(args, env=env, capture_output=True, text=True, timeout=60)

    def test_control_passes(self) -> None:
        r = self.smoke()
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_resolve_unexpected_exit_fails(self) -> None:
        r = self.smoke(resolve_rc=5)
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertIn("exited 5", r.stdout)

    def test_deploy_exit_zero_without_pid_fails(self) -> None:
        r = self.smoke(deploy_out="{}", install=True)
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertIn("no pid", r.stdout)

    def test_install_refuses_a_store_id_device_build(self) -> None:
        r = self.smoke(install=True, artifact_id="com.example.app", bundle_id="com.example.app")
        self.assertEqual(r.returncode, 1, r.stdout + r.stderr)
        self.assertIn("would replace the", r.stdout)

    def test_install_refuses_a_store_id_apk(self) -> None:
        # Nothing names the store id here: the artifact's id alone decides.
        r = self.smoke(install=True, artifact="apk", artifact_id="com.example.app", bundle_id="com.example.app")
        self.assertEqual(r.returncode, 1, r.stdout + r.stderr)
        self.assertIn("not a .dev id", r.stdout)

    def test_install_accepts_a_dev_id_apk(self) -> None:
        r = self.smoke(install=True, artifact="apk")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_install_refuses_an_apk_whose_id_cannot_be_read(self) -> None:
        self.smoke(install=True, artifact="apk")   # lays down the stubs
        (self.bin / "aapt2").unlink()              # now no aapt2 to read the id with
        art = self.tmp / "app.apk"
        env = {"PATH": f"{self.bin}:/usr/bin:/bin", "HOME": str(self.tmp)}
        r = subprocess.run(["bash", str(ROOT / "tools/smoke-test.sh"), "--device", "Dev", "--install", str(art)],
                           env=env, capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, 1, r.stdout + r.stderr)
        self.assertIn("cannot read the app id", r.stdout)

    def test_install_allows_a_store_id_simulator_build(self) -> None:
        # No store app lives on a simulator.
        r = self.smoke(install=True, artifact="ios-sim", artifact_id="com.example.app",
                       bundle_id="com.example.app")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_install_refuses_a_bundle_id_that_disagrees_with_the_artifact(self) -> None:
        r = self.smoke(install=True, bundle_id="com.example.app")
        self.assertEqual(r.returncode, 1, r.stdout + r.stderr)
        self.assertIn("does not match the artifact", r.stdout)

    def test_install_without_bundle_id_uses_the_artifacts(self) -> None:
        r = self.smoke(install=True)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_deploy_with_pid_passes(self) -> None:
        r = self.smoke(install=True)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_list_apps_unexpected_exit_fails(self) -> None:
        r = self.smoke(apps_rc=7)
        self.assertNotEqual(r.returncode, 0, r.stdout)

    def test_non_json_log_payload_fails(self) -> None:
        r = self.smoke(log_out="this is not json")
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertIn("not a JSON list", r.stdout)

    def test_log_probe_that_did_not_run_fails(self) -> None:
        for rc in (10, 11, 12, 3):
            with self.subTest(rc=rc):
                r = self.smoke(log_rc=rc)
                self.assertNotEqual(r.returncode, 0, r.stdout)

    def test_documented_fail_code_still_fails(self) -> None:
        r = self.smoke(deploy_rc=22, install=True)
        self.assertNotEqual(r.returncode, 0)

    def test_device_state_unavailable_fails(self) -> None:
        r = self.smoke(state_rc=9)
        self.assertNotEqual(r.returncode, 0, r.stdout)


# ── render-on-demand-check.sh ────────────────────────────────────────

class RenderOnDemandTests(Case):
    def tree(self, app_body: str) -> Path:
        root = self.tmp / "tree"
        (root / "tools").mkdir(parents=True)
        (root / "sample/tiltbuggy/bin").mkdir(parents=True)
        shutil.copy(ROOT / "tools/render-on-demand-check.sh", root / "tools/")
        app = root / "sample/tiltbuggy/bin/tiltbuggy"
        app.write_text("#!/bin/bash\n" + textwrap.dedent(app_body))
        app.chmod(0o755)
        return root / "tools/render-on-demand-check.sh"

    def run_desktop(self, app_body: str, *, cpu: str = "0.0"):
        script = self.tree('echo "$$" > "$HOME/app.pid"\n' + app_body)
        # The guarded test runner cannot execute /bin/ps. Check the real
        # child's identity and liveness, and supply only the CPU sample.
        # Keep /bin/sleep real for the startup and sampling windows.
        stubs = self.tmp / "ps-bin"
        stubs.mkdir()
        ps = stubs / "ps"
        ps.write_text('''#!/bin/bash
set -eu
read -r pid < "$HOME/app.pid"
kill -0 "$pid" || exit 1
case "$*" in
    "-p $pid") exit 0 ;;
    "-o %cpu= -p $pid") echo "$CPU_SAMPLE" ;;
    *) exit 2 ;;
esac
''')
        ps.chmod(0o755)
        return subprocess.run(["bash", str(script), "--settle", "1", "--window", "1"],
                              env={"PATH": f"{stubs}:{BASE_PATH}", "HOME": str(self.tmp), "CPU_SAMPLE": cpu},
                              capture_output=True, text=True, timeout=60)

    def test_idle_with_ticks_passes(self) -> None:
        # Start after the one-second settle interval that used to double as
        # the startup deadline.
        r = self.run_desktop('sleep 2; echo "render-on-demand ON"; echo "tick: 60"; exec /bin/sleep 30\n')
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_no_tick_line_fails(self) -> None:
        r = self.run_desktop('echo "render-on-demand ON"; sleep 30\n')
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertIn("no 'tick:'", r.stdout)

    def test_still_ticking_fails(self) -> None:
        r = self.run_desktop('echo "render-on-demand ON"; while :; do echo "tick: 1"; sleep 0.2; done\n')
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertIn("kept presenting", r.stdout)

    def test_exited_app_fails(self) -> None:
        r = self.run_desktop('echo "render-on-demand ON"; echo "tick: 1"; exit 0\n')
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertIn("app exited", r.stdout)

    def test_missing_cpu_fails(self) -> None:
        r = self.run_desktop('echo "render-on-demand ON"; echo "tick: 1"; exec /bin/sleep 30\n', cpu="")
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertIn("could not read the app's CPU usage", r.stdout)

    def test_busy_cpu_fails(self) -> None:
        r = self.run_desktop('echo "render-on-demand ON"; echo "tick: 1"; exec /bin/sleep 30\n', cpu=" 98.0")
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertIn("exceeds 15%", r.stdout)

    # device arm: spyder stand-in with a frames_presented counter in $STATE.
    def run_device(self, *, perf_ok=True, idle_flat=True, advances=True, tap_ok=True):
        self.set_state("n", "100")
        self.stub("spyder", f"""
            n=$(cat "$STATE/n")
            case "$1" in
              app-perf-get)
                [ {1 if perf_ok else 0} = 0 ] && exit 3
                echo "{{\\"counters\\": {{\\"frames_presented\\": $n}}}}"
                [ {1 if not idle_flat else 0} = 1 ] && echo $((n+5)) > "$STATE/n"
                exit 0 ;;
              input-tap)
                [ {1 if tap_ok else 0} = 0 ] && exit 4
                [ {1 if advances else 0} = 1 ] && echo $((n+50)) > "$STATE/n"
                exit 0 ;;
            esac
            exit 0
            """)
        script = self.tree("sleep 1\n")
        env = {"PATH": f"{self.bin}:{BASE_PATH}", "HOME": str(self.tmp), "STATE": str(self.state),
               "WAKE_S": "0"}
        return subprocess.run(["bash", str(script), "--device", "Dev", "--settle", "0", "--window", "0"],
                              env=env, capture_output=True, text=True, timeout=60)

    def test_device_control_passes(self) -> None:
        self.stub("python3", f'exec "{REAL_PYTHON}" "$@"')
        r = self.run_device()
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_device_cannot_sample_fails(self) -> None:
        self.stub("python3", f'exec "{REAL_PYTHON}" "$@"')
        r = self.run_device(perf_ok=False)
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertIn("could not sample", r.stdout)

    def test_device_idle_not_flat_fails(self) -> None:
        self.stub("python3", f'exec "{REAL_PYTHON}" "$@"')
        r = self.run_device(idle_flat=False)
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertIn("advanced while the screen was static", r.stdout)

    def test_device_no_advance_after_input_fails(self) -> None:
        self.stub("python3", f'exec "{REAL_PYTHON}" "$@"')
        r = self.run_device(advances=False)
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertIn("did not advance after input", r.stdout)


if __name__ == "__main__":
    unittest.main(verbosity=2)
