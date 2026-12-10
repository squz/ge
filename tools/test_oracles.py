#!/usr/bin/env python3
"""Fail-closed tests for ge's oracle scripts (🎯T210).

Each oracle named in 🎯T210 gets a red case: a frozen or hand-written input
that a vacuous or fail-open oracle would pass and a fail-closed one rejects,
plus a green control so a red result cannot come from a broken harness.

  scripts/judge                      stub `claude` on PATH
  scripts/t163_analyze.py            committed evidence under verdicts/T163/
  scripts/t156_compare.py            committed evidence under verdicts/T156.6/
  tools/check-ios-orientation-path.py  mutated copies of the real sources
  tools/check-release-surface.sh     stub `nm` on PATH

The evidence directories under verdicts/ are committed outputs of real runs;
nothing here asks an oracle to produce its own fixture.

Run: `python3 tools/test_oracles.py`
     `make python-test`           (wired into bullseye)
"""

from __future__ import annotations

import importlib.util
import json
import os
import shutil
import stat
import subprocess
import sys
import tempfile
import textwrap
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
T156_GREEN = ROOT / "verdicts/T156.6/20260718T235908Z"
T156_RED = ROOT / "verdicts/T156.6/20260718T230454Z"  # stream peaks were 0
T163_GREEN = ROOT / "verdicts/T163/20260718T235948Z"
MAX_TORN_LINES = 2


def write_exe(path: Path, text: str) -> None:
    path.write_text(text)
    path.chmod(path.stat().st_mode | stat.S_IXUSR)


class TmpCase(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = Path(tempfile.mkdtemp(prefix="ge-oracle-test-"))
        self.addCleanup(shutil.rmtree, self.tmp, ignore_errors=True)


# ── scripts/judge ───────────────────────────────────────────────────

class JudgeTests(TmpCase):
    """The judge runs in a throwaway git repo against a stub `claude`."""

    def setUp(self) -> None:
        super().setUp()
        self.repo = self.tmp / "repo"
        self.repo.mkdir()
        (self.repo / "scripts").mkdir()
        shutil.copy(ROOT / "scripts/judge", self.repo / "scripts/judge")
        (self.repo / "bullseye.yaml").write_text(
            "targets:\n  T1:\n    name: x\n    acceptance:\n    - a thing\n"
        )
        subprocess.run(["git", "init", "-q"], cwd=self.repo, check=True)
        self.bin = self.tmp / "bin"
        self.bin.mkdir()

    def judge(self, claude_stdout: str, claude_exit: int = 0):
        body = textwrap.dedent(
            """\
            #!/bin/sh
            if [ "$1" = "--version" ]; then echo stub-claude; exit 0; fi
            cat <<'OUT'
            {out}
            OUT
            exit {rc}
            """
        ).format(out=claude_stdout, rc=claude_exit)
        write_exe(self.bin / "claude", body)
        env = {**os.environ, "PATH": f"{self.bin}:{os.environ['PATH']}"}
        return subprocess.run(
            ["sh", str(self.repo / "scripts/judge"), "T1"],
            cwd=self.repo, env=env, capture_output=True, text=True,
        )

    def test_confirmed_passes(self) -> None:
        r = self.judge("[CONFIRMED] a thing — ok\nVERDICT: CONFIRMED")
        self.assertEqual(r.returncode, 0, r.stderr)

    def test_claude_nonzero_fails_even_with_confirmed_text(self) -> None:
        r = self.judge("VERDICT: CONFIRMED", claude_exit=3)
        self.assertNotEqual(r.returncode, 0, "claude exited 3; judge must not exit 0")

    def test_last_verdict_line_wins(self) -> None:
        r = self.judge("VERDICT: CONFIRMED\nmore thought\nVERDICT: REFUTED")
        self.assertNotEqual(r.returncode, 0)

    def test_confirmed_then_trailing_text_is_not_exact(self) -> None:
        r = self.judge("VERDICT: CONFIRMED (with reservations)")
        self.assertNotEqual(r.returncode, 0)

    def test_refuted_fails(self) -> None:
        r = self.judge("VERDICT: REFUTED")
        self.assertEqual(r.returncode, 1)

    def test_no_verdict_fails(self) -> None:
        r = self.judge("I could not decide.")
        self.assertNotEqual(r.returncode, 0)

    def test_earlier_confirmed_then_later_nonverdict_still_last_match(self) -> None:
        # The last line MATCHING ^VERDICT: is what counts, not the last line.
        r = self.judge("VERDICT: CONFIRMED\nnotes after the verdict")
        self.assertEqual(r.returncode, 0, r.stderr)


# ── scripts/t163_analyze.py ─────────────────────────────────────────

class T163Tests(TmpCase):
    def evidence(self) -> Path:
        ev = self.tmp / "ev"
        ev.mkdir()
        for name in ("s1.trace", "s2.trace"):
            shutil.copy(T163_GREEN / name, ev / name)
        # The committed mother.log carries one spawn line (the second child's
        # line is not in it); the oracle wants two. Synthesised, not a
        # verdict: only the torn-line behaviour is under test here.
        line = ("[info] ServerSession: spawned child pid 1 for session {} "
                "(own world/state)\n")
        (ev / "mother.log").write_text(line.format("s1") + line.format("s2"))
        return ev

    def run_analyze(self, ev: Path):
        return subprocess.run(
            [sys.executable, str(ROOT / "scripts/t163_analyze.py"), str(ev)],
            capture_output=True, text=True,
        )

    def test_control_passes(self) -> None:
        r = self.run_analyze(self.evidence())
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_two_torn_lines_tolerated(self) -> None:
        ev = self.evidence()
        with open(ev / "s1.trace", "a") as f:
            f.write("{garbage\n{more garbage\n")
        r = self.run_analyze(ev)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_three_torn_lines_fail(self) -> None:
        ev = self.evidence()
        with open(ev / "s1.trace", "a") as f:
            f.write("{garbage\n{more garbage\n{third\n")
        r = self.run_analyze(ev)
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertIn("unparseable", r.stderr)


# ── scripts/t156_compare.py ─────────────────────────────────────────

class T156Tests(TmpCase):
    def copy_green(self) -> Path:
        ev = self.tmp / "ev"
        shutil.copytree(T156_GREEN, ev)
        return ev

    def rewrite(self, path: Path, fn) -> None:
        out = []
        for line in path.read_text().splitlines():
            line = line.strip()
            if not line:
                continue
            try:
                j = json.loads(line)
            except json.JSONDecodeError:
                out.append(line)
                continue
            fn(j)
            out.append(json.dumps(j))
        path.write_text("\n".join(out) + "\n")

    def scale_both_hosts(self, ev: Path, scenario: str, k: float) -> None:
        """Scale the sensor gx and tilt x of BOTH hosts by k. The hosts still
        agree with each other exactly; only the frozen literal can object."""
        def f(j):
            if j["k"] == "sensor":
                j["gx"] *= k
            elif j["k"] == "tilt":
                j["x"] *= k
        for host in ("direct", "stream"):
            self.rewrite(ev / f"{scenario}-{host}.trace", f)

    def compare(self, ev: Path):
        return subprocess.run(
            [sys.executable, str(ROOT / "scripts/t156_compare.py"), str(ev)],
            capture_output=True, text=True,
        )

    def test_green_evidence_passes(self) -> None:
        r = self.compare(self.copy_green())
        self.assertEqual(r.returncode, 0, r.stdout[-1500:] + r.stderr)

    def test_committed_red_run_fails(self) -> None:
        ev = self.tmp / "red"
        shutil.copytree(T156_RED, ev)
        self.assertNotEqual(self.compare(ev).returncode, 0)

    def test_shift_both_hosts_wrong_the_same_way_fails(self) -> None:
        ev = self.copy_green()
        self.scale_both_hosts(ev, "shift", 0.5)
        r = self.compare(ev)
        self.assertNotEqual(r.returncode, 0, "hosts agree but peak != frozen literal")
        s = json.loads((ev / "summary.json").read_text())["scenarios"]["shift"]
        self.assertTrue(s["peaks_within_2pct"], "the cross-check alone is satisfied")
        self.assertFalse(s["peaks_match_literal"])

    def test_finger_both_hosts_wrong_the_same_way_fails(self) -> None:
        ev = self.copy_green()
        self.scale_both_hosts(ev, "finger", 1.5)
        self.assertNotEqual(self.compare(ev).returncode, 0)

    def test_zero_peak_fails(self) -> None:
        ev = self.copy_green()
        self.scale_both_hosts(ev, "shift", 0.0)
        r = self.compare(ev)
        self.assertNotEqual(r.returncode, 0)
        s = json.loads((ev / "summary.json").read_text())["scenarios"]["shift"]
        self.assertFalse(s["peaks_nonzero"])

    def test_one_host_zero_peak_fails(self) -> None:
        ev = self.copy_green()
        def zero(j):
            if j["k"] == "sensor":
                j["gx"] = 0.0
        self.rewrite(ev / "finger-stream.trace", zero)
        self.assertNotEqual(self.compare(ev).returncode, 0)

    def test_accel_sequence_must_equal_scripted(self) -> None:
        ev = self.copy_green()
        # Both hosts deliver the SAME wrong sequence (gx doubled).
        def f(j):
            if j["k"] == "sensor":
                j["gx"] *= 2
        for host in ("direct", "stream"):
            self.rewrite(ev / f"accel-{host}.trace", f)
        r = self.compare(ev)
        self.assertNotEqual(r.returncode, 0)
        s = json.loads((ev / "summary.json").read_text())["scenarios"]["accel"]
        self.assertTrue(s["sequence_equal"])
        self.assertFalse(s["direct_matches_script"])


# ── tools/check-ios-orientation-path.py ─────────────────────────────

class OrientationPathTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        spec = importlib.util.spec_from_file_location(
            "check_ios_orientation_path", ROOT / "tools/check-ios-orientation-path.py"
        )
        cls.mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(cls.mod)
        cls.mm = (ROOT / "tools/player_orientation_ios.mm").read_text()
        cls.sh = (ROOT / "src/SessionHost.mm").read_text()

    def failures(self, mm: str) -> list[str]:
        return [n for n, ok in self.mod.check(mm, self.sh) if not ok]

    def test_real_sources_pass(self) -> None:
        self.assertEqual(self.failures(self.mm), [])

    def test_sdl_class_only_outside_the_swizzle_path_fails(self) -> None:
        call = 'geSwizzleOrientationMethods(NSClassFromString(@"SDL_uikitviewcontroller"));'
        self.assertIn(call, self.mm)
        # The name survives in a comment (and in the file header comment), but
        # nothing swizzles it.
        mm = self.mm.replace(call, '// SDL_uikitviewcontroller is not swizzled')
        fails = self.failures(mm)
        self.assertTrue(any("SDL_uikitviewcontroller" in n for n in fails), fails)

    def test_sdl_class_in_unrelated_code_fails(self) -> None:
        call = 'geSwizzleOrientationMethods(NSClassFromString(@"SDL_uikitviewcontroller"));'
        mm = self.mm.replace(call, 'NSLog(@"SDL_uikitviewcontroller");')
        self.assertTrue(any("SDL_uikitviewcontroller" in n for n in self.failures(mm)))

    def test_only_timeout_freeze_log_fails(self) -> None:
        matched = '"playerForceOrientation: freeze ON (interface matches mask 0x{:x})"'
        self.assertIn(matched, self.mm)
        mm = self.mm.replace(matched, '"playerForceOrientation: frozen"')
        self.assertIn("freeze ON (timeout settle)", mm)
        self.assertTrue(any("freeze ON" in n for n in self.failures(mm)))

    def test_freeze_text_only_in_a_comment_fails(self) -> None:
        matched = 'SPDLOG_INFO("playerForceOrientation: freeze ON (interface matches mask 0x{:x})",'
        self.assertIn(matched, self.mm)
        mm = self.mm.replace(matched, '// freeze ON\n    SPDLOG_INFO("frozen",')
        self.assertTrue(any("freeze ON" in n for n in self.failures(mm)))


# ── tools/check-release-surface.sh ──────────────────────────────────

class ReleaseSurfaceTests(TmpCase):
    def setUp(self) -> None:
        super().setUp()
        self.bin = self.tmp / "bin"
        self.bin.mkdir()
        real_nm = shutil.which("nm")
        self.assertIsNotNone(real_nm)
        self.real_nm = real_nm
        # Stand-in sample binary: no stream/encode symbols.
        src = self.tmp / "s.c"
        src.write_text("int main(void){return 0;}\n")
        self.sample = self.tmp / "sample-bin"
        subprocess.run(["clang", str(src), "-o", str(self.sample)], check=True)

    def run_script(self, nm_stub: str | None):
        env = {**os.environ, "GE_SAMPLE_BIN": str(self.sample), "TMPDIR": str(self.tmp)}
        if nm_stub is not None:
            write_exe(self.bin / "nm", nm_stub)
            env["PATH"] = f"{self.bin}:{os.environ['PATH']}"
        return subprocess.run(
            ["bash", str(ROOT / "tools/check-release-surface.sh")],
            cwd=ROOT, env=env, capture_output=True, text=True,
        )

    def test_control_with_real_nm_passes(self) -> None:
        r = self.run_script(None)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_nm_failing_on_sample_binary_fails(self) -> None:
        # nm works on the appchannel objects, dies on the sample binary: the
        # old `nm ... 2>/dev/null | grep` form read that as "no forbidden
        # symbols".
        stub = textwrap.dedent(
            f"""\
            #!/bin/sh
            for a in "$@"; do
              if [ "$a" = "-gU" ]; then echo "nm: simulated failure" >&2; exit 1; fi
            done
            exec {self.real_nm} "$@"
            """
        )
        r = self.run_script(stub)
        self.assertNotEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("nm", r.stderr)

    def test_nm_failing_on_release_object_fails(self) -> None:
        # nm fine on the debug object, dies on the release one: the old
        # `|| true` made REL_CH = 0, i.e. "stripped".
        stub = textwrap.dedent(
            f"""\
            #!/bin/sh
            for a in "$@"; do
              case "$a" in *appchannel-release.o) echo "nm: simulated failure" >&2; exit 1;; esac
            done
            exec {self.real_nm} "$@"
            """
        )
        r = self.run_script(stub)
        self.assertNotEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("nm", r.stderr)


if __name__ == "__main__":
    unittest.main(verbosity=2)
