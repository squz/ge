#!/usr/bin/env python3
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""However a GE gate nests, no more compilers than the budget run at once.

Runs the real Makefile recipes, prebuild.sh and drivers in a throwaway tree with
a stand-in compiler that logs when it starts and stops. GE_BUDGET_TREE points at
another checkout to measure its tools instead of this one's.

The token cases hand a script a jobserver of their own and count what is left in
it: a slot lost makes every later compile under that make wait, a slot added
breaks the budget.

`bash` is macOS's own here, 3.2, which every cook must run under.
"""

import array
import concurrent.futures
import fcntl
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import termios
import time
import unittest

ROOT = os.environ.get('GE_BUDGET_TREE') or os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUDGET = 4
COPIED = ('Makefile', 'Module.mk', 'tools/jobs.mk', 'tools/jobs-chosen.sh', 'tools/prebuild.sh', 'tools/compile-budget.sh',
          'tools/compile_budget.py', 'tools/cmake-build.sh', 'tools/ge-sources.mk', 'tools/android-ndk.sh', 'tools/check-public-headers.sh',
          'tools/check_release_libge.py', 'tools/check_cook_identity_drift.py',
          'tools/check_android_release_clean.py', 'tools/rebuild-sdl-prebuilts.sh', 'tools/ensure-sdl.sh', 'tools/ios-build/build_project.rb', 'test/dropship/tests.mk')
KEYS = ('android-arm64-debug', 'ios-arm64', 'web-wasm')
COMPILER = '''#!/bin/sh
echo s >> "$BUDGET_LOG"
while [ $# -gt 0 ]; do
  case "$1" in -o|-MF) echo x > "$2"; shift ;; esac
  [ "$1" = long.c ] && long=1
  shift
done
if [ -n "$long" ]; then sleep 1.5; touch "$BUDGET_LOG.long"; else sleep 0.05; fi
echo e >> "$BUDGET_LOG"
'''
# Configure picks a generator as cmake does (an existing directory keeps its own)
# and "links" every library the SDL cook collects; the build is 20 compiles.
# --build closes the jobserver, as cmake's does.
CMAKE = """#!/bin/sh
if [ "$1" = --install ]; then exit 0; fi
if [ "$1" = --build ]; then
  dir=$2; shift 2
  if [ -f "$dir/Makefile" ]; then
    [ "$1" != --parallel ] || { shift; set -- "-j$1"; }
    exec make -C "$dir" "$@" 3>&- 4>&-
  fi
  case "$1" in --parallel) n=$2 ;; -j*) n=${1#-j} ;; esac
  cd "$dir" || exit
  seq 20 | exec xargs -P "$n" -I% clang -c x.c -o o%
  exit
fi
while [ $# -gt 0 ]; do [ "$1" = -B ] && dir=$2; shift; done
mkdir -p "$dir/external/freetype"
for lib in libSDL3 libSDL3_image libSDL3_ttf external/freetype/libfreetype; do echo x > "$dir/$lib.a"; done
if [ -f "$dir/build.ninja" ] || { [ ! -f "$dir/Makefile" ] && [ "$CMAKE_GENERATOR" = Ninja ]; }; then
  touch "$dir/build.ninja"
else
  printf 'all: o1 o2 o3 o4 o5 o6 o7 o8 o9 o10 o11 o12 o13 o14 o15 o16 o17 o18 o19 o20\\no%%:\\n\\t@clang -c x.c -o $@\\n.PHONY: all\\n' > "$dir/Makefile"
fi
"""
# The SDL cook's clones, with the two headers it copies.
GIT = """#!/bin/sh
[ "$1" = clone ] || exit 0
for dir in "$@"; do :; done
mkdir -p "$dir/.git" "$dir/include/SDL3_image" "$dir/include/SDL3_ttf"
touch "$dir/include/SDL3_image/SDL_image.h" "$dir/include/SDL3_ttf/SDL_ttf.h"
"""
# Every level of the gate at once: make's own compiles beside both drivers, the
# header check and four cooks.
FIXTURE_MK = '''include Makefile
.PHONY: everything plain sdl sdl-wait busy victim
web-app:
\t@$(MAKE) --no-print-directory -C app web
sdl-wait:
\t$(ge/JOBSERVER)@tools/ensure-sdl.sh macos-arm64
LIBS = libSDL3 libSDL3_image libSDL3_ttf libfreetype libharfbuzz libplutosvg libplutovg
# Compile, then finish the other cook: make its libraries and drop its lock.
busy: $(addprefix plain-,1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20)
\t@mkdir -p vendor/sdl3/lib/macos-arm64
\t@touch $(addprefix vendor/sdl3/lib/macos-arm64/,$(addsuffix .a,$(LIBS)))
\t@rm -rf build/.ensure-sdl-macos-arm64.lock
sdl:
\t$(ge/JOBSERVER)@tools/rebuild-sdl-prebuilts.sh macos-arm64
victim:
\t$(ge/JOBSERVER)@$(VICTIM) ./client
crowd: $(addprefix plain-,$(shell seq 40))
plain: $(addprefix plain-,1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20)
plain-%:
\t@clang -c x.c -o build/$@.o
everything: plain sdl web-app release-libge-markers cook-identity-drift public-headers-test prebuild-web-wasm
'''


class CompileBudget(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix='ge-budget-')
        self.addCleanup(tmp.cleanup)
        self.root = os.path.join(tmp.name, 'tree')
        self.bin = os.path.join(tmp.name, 'bin')
        self.log = os.path.join(tmp.name, 'compiles.log')
        for rel in COPIED:
            src = os.path.join(ROOT, rel)
            if os.path.exists(src):
                os.makedirs(os.path.dirname(os.path.join(self.root, rel)), exist_ok=True)
                shutil.copy2(src, os.path.join(self.root, rel))
        ndk = os.path.join(tmp.name, 'ndk', '27.0')
        for path in (os.path.join(self.bin, n) for n in ('clang', 'clang++', 'emcc', 'em++')):
            self.put(path, COMPILER)
        os.symlink('/bin/bash', os.path.join(self.bin, 'bash'))
        for name in ('clang', 'clang++'):
            self.put(os.path.join(ndk, 'toolchains/llvm/prebuilt/darwin-x86_64/bin', name), COMPILER)
        archiver = '#!/bin/sh\nfor a in "$@"; do case "$a" in *.a) [ -e "$a" ] || echo x > "$a" ;; esac; done\n'
        for path in ([os.path.join(self.bin, n) for n in ('emar', 'libtool', 'ranlib')]
                     + [os.path.join(ndk, 'toolchains/llvm/prebuilt/darwin-x86_64/bin/llvm-ar')]):
            self.put(path, archiver)
        # jobs-chosen.sh reads make's command line with ps, which sandboxes deny.
        self.put(os.path.join(self.bin, 'ps'), '#!/bin/sh\necho "$BUDGET_COMMAND"\n')
        self.put(os.path.join(self.bin, 'xcrun'),
                 f'#!/bin/sh\ncase "$*" in *--show-sdk-path) echo / ;; *) echo "{self.bin}/$4" ;; esac\n')
        self.put(os.path.join(self.root, 'vendor/github.com/floooh/sokol-tools-bin/bin/osx_arm64/sokol-shdc'),
                 '#!/bin/sh\n')
        for module in ('erincatto/box2d', 'sammycage/lunasvg'):
            self.put(os.path.join(self.root, 'vendor/github.com', module, '.git'), '')
        self.put(os.path.join(self.root, 'tools/write-manifest.py'), '')
        self.put(os.path.join(self.root, 'tools/test_matrix_checks.py'), '')
        for key in KEYS:
            self.put(os.path.join(self.root, 'prebuilt', key, 'manifest.json'), '{}')
        for n in range(24):
            self.put(os.path.join(self.root, f'include/ge/h{n}.h'), '')
        self.put(os.path.join(self.root, 'fixture.mk'), FIXTURE_MK)
        self.put(os.path.join(self.bin, 'cmake'), CMAKE)
        self.put(os.path.join(self.bin, 'emcmake'), '#!/bin/sh\nexec "$@"\n')
        self.put(os.path.join(self.bin, 'git'), GIT)
        self.put(os.path.join(self.root, 'vendor/github.com/libsdl-org/SDL/.git'), '')
        self.put(os.path.join(self.root, 'tools/ensure-prebuilt.sh'), '#!/bin/sh\n')
        self.put(os.path.join(self.root, 'app/Makefile'), 'ge := ..\nAPP_NAME := app\nAPP_SRC := main.cpp\ninclude ../Module.mk\n')
        os.makedirs(os.path.join(self.root, 'build'))
        self.tmpdir = os.path.join(tmp.name, 'tmp')
        os.makedirs(self.tmpdir)
        self.env = {k: v for k, v in os.environ.items()
                    if k not in ('MAKEFLAGS', 'MFLAGS', 'MAKELEVEL', 'GE_COMPILE_BUDGET', 'GE_PREBUILD_JOBS',
                                 'GE_PREBUILD_DEBUG', 'CMAKE_GENERATOR', 'GE_HOLDER')}
        self.env.update(PATH=self.bin + os.pathsep + self.env['PATH'], ANDROID_NDK_HOME=ndk, BUDGET_LOG=self.log,
                        TMPDIR=self.tmpdir)

    def put(self, path, text):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, 'w') as f:
            f.write(text)
        os.chmod(path, 0o755)

    def run_in_tree(self, *args, fails=False, **env):
        """(peak concurrent compilers, compiles) for one command."""
        open(self.log, 'w').close()
        proc = subprocess.run(args, cwd=self.root, env={**self.env, 'BUDGET_COMMAND': ' '.join(args), **env}, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, text=True, timeout=600)
        self.output = proc.stdout
        self.assertEqual(proc.returncode != 0, fails, proc.stdout[-4000:])
        self.assertNotIn('jobserver unavailable', proc.stdout)
        return self.peak()

    def peak(self):
        """(most stand-in compilers at once, compiles) since the log was emptied."""
        running = peak = total = 0
        with open(self.log) as f:
            for line in f:
                running += 1 if line == 's\n' else -1
                total += line == 's\n'
                peak = max(peak, running)
        return peak, total

    def assert_serial(self, result):
        peak, total = result
        self.assertGreaterEqual(total, 40)
        self.assertEqual(peak, 1)

    def assert_shared(self, result, at_least=200):
        peak, total = result
        print(f'  peak {peak} of budget {BUDGET}, {total} compiles')
        self.assertGreaterEqual(total, at_least)
        self.assertLessEqual(peak, BUDGET)
        self.assertGreaterEqual(peak, BUDGET - 1, 'the budget is not being used')
        self.assertEqual(os.listdir(self.tmpdir), [], 'left in TMPDIR')

    def test_declared_budget_bounds_the_nested_gate(self):
        self.assert_shared(self.run_in_tree('make', '-f', 'fixture.mk', f'ge/JOBS={BUDGET}', 'everything'))

    def test_dash_j_is_the_budget(self):
        self.assert_shared(self.run_in_tree('make', '-f', 'fixture.mk', f'-j{BUDGET}', 'plain', 'sdl', 'cook-identity-drift'))

    def test_four_cooks(self):
        self.assert_shared(self.run_in_tree('make', f'ge/JOBS={BUDGET}', 'prebuild'))

    def test_driver_run_by_hand(self):
        self.assert_shared(self.run_in_tree('python3', 'tools/check_cook_identity_drift.py',
                                            GE_COMPILE_BUDGET=str(BUDGET)))

    def test_cook_under_a_closed_jobserver(self):
        # gradle or xcodebuild: MAKEFLAGS names a jobserver whose pipe is gone.
        self.assert_shared(self.run_in_tree('tools/prebuild.sh', '--scan-markers', 'ios-arm64',
                                            MAKEFLAGS='--jobserver-fds=3,4 -j', GE_COMPILE_BUDGET=str(BUDGET)),
                           at_least=20)

    def test_serial_stays_serial(self):
        for key in KEYS[:-1]:
            os.unlink(os.path.join(self.root, 'prebuilt', key, 'manifest.json'))
        # A cook's own setting is a ceiling: it cannot raise -j1.
        peak, total = self.run_in_tree('make', '-j1', 'cook-identity-drift', GE_PREBUILD_JOBS=str(BUDGET))
        self.assertGreater(total, 50)
        self.assertEqual(peak, 1)

    # ── what the caller chose ───────────────────────────────────────

    CHOICES = ('-f', 'fixture.mk', 'plain', 'web-app', 'public-headers-test')

    def test_serial_stays_serial_whatever_the_budget_variable_says(self):
        for variable in (f'GE_COMPILE_BUDGET={BUDGET}', f'ge/JOBS={BUDGET}'):
            with self.subTest(variable):
                self.put(os.path.join(self.bin, 'ps'), '#!/bin/sh\nexit 1\n')  # the sub-make has its own command line
                self.assert_serial(self.run_in_tree('make', '-j1', variable, *self.CHOICES))

    def test_a_choice_is_seen_without_ps(self):
        self.put(os.path.join(self.bin, 'ps'), '#!/bin/sh\necho denied >&2\nexit 1\n')
        self.assert_serial(self.run_in_tree('make', '-j1', *self.CHOICES))
        self.assert_shared(self.run_in_tree('make', f'ge/JOBS={BUDGET}', *self.CHOICES), 40)
        self.assertNotIn('cannot read', self.output)

    def test_an_unreadable_command_line_adds_no_parallelism(self):
        for name in ('ps', 'pgrep'):
            self.put(os.path.join(self.bin, name), '#!/bin/sh\nexit 1\n')
        given = f'GE_COMPILE_BUDGET={BUDGET}'
        for flags in (['-j1'], []):
            with self.subTest(flags):
                self.assert_serial(self.run_in_tree('make', *flags, given, *self.CHOICES))
                self.assertIn("cannot read make's command line", self.output)
        self.assert_shared(self.run_in_tree('make', f'-j{BUDGET}', given, *self.CHOICES), 40)
        self.assert_shared(self.run_in_tree('make', given, *self.CHOICES, MAKEFLAGS=f'-j{BUDGET}'), 40)

    # ── a recipe that dies ──────────────────────────────────────────

    SHELL_VICTIMS = {  # each is stopped while its first compile, in the recipe's own slot, runs
        'job': 'run_job clang -c long.c -o build/long.o\nsleep 0.3\nSTOP\nsleep 9\n',
        'cmake': 'mkdir -p b\nprintf \'all:\\n\\t@clang -c long.c -o long.o\\n\' > b/Makefile\n'
                 '{ sleep 0.4; STOP; } &\nge_cmake_build b\nsleep 9\n',
        'ninja': 'mkdir -p b\ncmake() { clang -c long.c -o b/long.o; }\n{ sleep 0.4; STOP; } &\nge_cmake_build b\nsleep 9\n',
    }
    DRIVER_VICTIM = 'import time, signal\nstart("clang", "-c", "long.c")\ntime.sleep(0.4)\nSTOP\ntime.sleep(9)\n'

    def client(self, body, shell):
        path = os.path.join(self.root, 'client')
        if shell == 'python3':
            self.put(path, 'import sys, threading, os\nsys.path.insert(0, "tools")\nimport compile_budget\n'
                           'getattr(compile_budget, "hold", lambda: None)()\n'
                           'def start(*args):\n'
                           '    t = threading.Thread(target=compile_budget.run, args=(args,), daemon=True)\n'
                           '    t.start()\n    return t\n' + body)
        else:
            self.put(path, 'set -euo pipefail\nsource tools/compile-budget.sh\n' + body)
        return path

    def victims(self, signal_name, holder=False):
        pid = '${GE_HOLDER%% *}' if holder else '$$'
        for name, body in self.SHELL_VICTIMS.items():
            if signal_name == 'TERM' and name != 'job':
                continue  # differs from KILL only in how the client itself ends
            yield name, 'bash', body.replace('STOP', f'kill -{signal_name} {pid}')
        pid = 'int(os.environ["GE_HOLDER"].split()[0])' if holder else 'os.getpid()'
        yield 'driver', 'python3', self.DRIVER_VICTIM.replace('STOP', f'os.kill({pid}, signal.SIG{signal_name})')

    def test_no_compile_outlives_its_recipes_slot(self):
        # make -k gives a dead recipe's slot to the next compile at once. If the
        # recipe's own compile is still running then, three run in two slots.
        for signal_name in ('KILL', 'TERM'):
            for name, shell, body in self.victims(signal_name):
                with self.subTest(name, signal=signal_name):
                    self.client(body, shell)
                    result = self.run_in_tree('make', '-k', '-f', 'fixture.mk', 'ge/JOBS=2', f'VICTIM={shell}', 'victim',
                                              'crowd', fails=True)
                    self.assertEqual(result, (2, 41))
                    self.assertEqual(self.peak()[1], 41, 'the recipe ended before its compile')

    def test_a_recipe_stopped_from_outside_stops_its_compiles(self):
        for signal_name in ('TERM', 'KILL'):
            for name, shell, body in self.victims(signal_name, holder=True):
                with self.subTest(name, signal=signal_name):
                    flags, fds, left = self.jobserver(1)
                    started = time.monotonic()
                    status, out = self.script(body, flags, fds, shell)
                    self.assertEqual(status, -getattr(signal, f'SIG{signal_name}'), out)
                    self.assert_tokens(left, 1)
                    time.sleep(max(0, started + 2.5 - time.monotonic()))
                    self.assertEqual(self.peak()[1], 1)
                    self.assertFalse(os.path.exists(self.log + '.long'), 'its compile ran on to the end')

    def test_a_script_does_not_wait_for_what_it_left_running(self):
        started = time.monotonic()
        status, out = self.script('sleep 6 >/dev/null 2>&1 &\necho done\n')
        self.assertEqual((status, out), (0, 'done\n'))
        self.assertLess(time.monotonic() - started, 5)

    def ninja(self):
        """Build directories from before, which keep the generator they were made with."""
        for path in ('build/rebuild-sdl/sdl-macos-arm64', 'build/rebuild-sdl/sdl3_image', 'build/rebuild-sdl/sdl3_ttf',
                     'app/build/web'):
            shutil.rmtree(os.path.join(self.root, path), ignore_errors=True)  # the fixture's own, under setUp's mkdtemp
            self.put(os.path.join(self.root, path, 'build.ninja'), '')

    def test_each_build_alone_uses_the_budget(self):
        # The peak of a whole gate cannot show that one build in it runs serially.
        for generator in ('Makefiles', 'Ninja'):
            if generator == 'Ninja':
                self.ninja()
            for target, compiles in (('sdl', 60), ('web-app', 20), ('public-headers-test', 24), ('prebuild-web-wasm', 50)):
                with self.subTest(target, generator=generator):
                    self.assert_shared(self.run_in_tree('make', '-f', 'fixture.mk', f'ge/JOBS={BUDGET}', target), compiles)

    def test_ninja_builds_share_the_budget(self):
        self.ninja()
        self.assert_shared(self.run_in_tree('make', '-f', 'fixture.mk', f'ge/JOBS={BUDGET}', 'plain', 'sdl', 'web-app'), 100)

    def test_the_callers_generator_does_not_leave_the_budget(self):
        self.assert_shared(self.run_in_tree('make', '-f', 'fixture.mk', f'ge/JOBS={BUDGET}', 'plain', 'sdl', 'web-app',
                                            CMAKE_GENERATOR='Ninja'), 100)

    def test_sdl_cook_by_hand_is_the_budget(self):
        for generator in ('Makefiles', 'Ninja'):
            with self.subTest(generator):
                self.assert_shared(self.run_in_tree('tools/rebuild-sdl-prebuilts.sh', 'macos-arm64',
                                                    GE_COMPILE_BUDGET=str(BUDGET)), 60)
            self.ninja()

    # ── tokens ──────────────────────────────────────────────────────

    def jobserver(self, tokens, named=False):
        """MAKEFLAGS, descriptors to pass and a counter for a pool of `tokens`."""
        if named:
            path = os.path.join(tempfile.mkdtemp(dir=self.root), 'pool')
            os.mkfifo(path)
            # Counted on its own reader: macOS counts nothing on a read-write one.
            fds = (os.open(path, os.O_RDONLY | os.O_NONBLOCK), os.open(path, os.O_WRONLY))
            flags = f'--jobserver-auth=fifo:{path} -j'
        else:
            fds = os.pipe()
            flags = f'--jobserver-fds={fds[0]},{fds[1]} -j'
        for fd in fds:
            self.addCleanup(os.close, fd)
        os.write(fds[-1], b'+' * tokens)

        def left():
            count = array.array('i', [0])
            fcntl.ioctl(fds[0], termios.FIONREAD, count)
            return count[0]
        return flags, fds, left

    def assert_tokens(self, left, expected):
        """The pool settles at `expected`: a script that died may be a moment ahead of its tokens."""
        deadline = time.monotonic() + 3
        since = None
        while time.monotonic() < deadline:
            since = (since or time.monotonic()) if left() == expected else None
            if since and time.monotonic() - since > 0.3:
                return
            time.sleep(0.02)
        self.assertEqual(left(), expected, 'tokens left in the pool')

    def script(self, body, flags='', fds=(), shell='bash', timeout=20, **env):
        """Run `body` after sourcing compile-budget.sh, or as Python after importing compile_budget."""
        path = self.client(body, shell)
        open(self.log, 'w').close()
        proc = subprocess.Popen([shell, path], cwd=self.root, pass_fds=fds, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, text=True, start_new_session=True,
                                env={**self.env, 'MAKEFLAGS': flags, 'GE_COMPILE_BUDGET': str(BUDGET), **env})
        try:
            out, _ = proc.communicate(timeout=timeout)
        except subprocess.TimeoutExpired:
            os.killpg(proc.pid, signal.SIGKILL)  # the session started above, nothing else
            proc.communicate()
            self.fail('the script hung')
        return proc.returncode, out

    def test_every_token_comes_back(self):
        jobs = 'for i in 1 2 3 4 5 6 7 8 9; do run_job clang -c x.c -o build/$i.o; done\nwait_jobs\n'
        for shell in ('/bin/bash', 'bash'):  # macOS's own is 3.2
            for named in (False, True):
                with self.subTest(shell, named=named):
                    flags, fds, left = self.jobserver(BUDGET - 1, named)
                    status, out = self.script(jobs + 'run_job false\nwait_jobs\necho unreachable\n', flags, fds, shell)
                    self.assertEqual(status, 1, out)
                    self.assertIn('compile jobs failed', out)
                    self.assertNotIn('unreachable', out)
                    self.assertEqual(self.peak()[1], 9)
                    self.assert_tokens(left, BUDGET - 1)

    def test_a_scripts_cap_cannot_raise_the_budget(self):
        status, out = self.script('for i in 1 2 3 4; do run_job clang -c x.c -o build/$i.o; done\nwait_jobs\n',
                                  GE_COMPILE_BUDGET='1', JOB_CAP='4')
        self.assertEqual((status, self.peak()), (0, (1, 4)), out)

    def test_a_script_killed_as_it_gets_a_slot_loses_none(self):
        for name in ('TERM', 'KILL'):
            with self.subTest(name):
                flags, fds, left = self.jobserver(1)
                status, out = self.script(
                    'run_job sleep 0.5\n'  # in the script's own slot, so the next takes a token
                    f'read() {{ builtin read "$@" || return; kill -{name} $$; }}\nrun_job true\necho unreachable\n',
                    flags, fds)
                self.assertNotEqual(status, 0)
                self.assertNotIn('unreachable', out)
                self.assert_tokens(left, 1)

    def test_a_job_killed_outright_loses_no_token(self):
        flags, fds, left = self.jobserver(1)
        status, out = self.script("job() { sh -c 'kill -KILL $PPID'; :; }\n"
                                  'run_job sleep 0.5\nrun_job job\nwait_jobs\n', flags, fds)
        self.assertEqual(status, 1, out)
        self.assert_tokens(left, 1)

    def test_a_script_killed_as_it_lends_adds_no_token(self):
        flags, fds, left = self.jobserver(1)
        # ensure-sdl.sh's use, stopped the moment the slot is on its way out.
        status, out = self.script('trap ge_reclaim_slot EXIT\n'
                                  'printf() { builtin printf "$@"; trap - TERM; kill -TERM $$; }\n'
                                  'ge_lend_slot\necho unreachable\n', flags, fds)
        self.assertNotIn('unreachable', out)
        self.assert_tokens(left, 1)

    def test_a_driver_killed_loses_no_token(self):
        flags, fds, left = self.jobserver(1)
        status, _ = self.script('import signal, time\nstart("sleep", "0.5"); start("sleep", "0.5"); time.sleep(0.3)\n'
                                'os.kill(os.getpid(), signal.SIGTERM)\ntime.sleep(5)\n', flags, fds, 'python3')
        self.assertEqual(status, -signal.SIGTERM)
        self.assert_tokens(left, 1)

    def test_a_token_taken_by_another_reader_blocks_nobody(self):
        # select() reports a token, and another holder of the pipe reads it first.
        self.put(os.path.join(self.root, 'thief/sitecustomize.py'), """import os, select
real = select.select
def stolen(readers, *rest):
    ready = real(readers, *rest)
    if THIEF_FD in ready[0]:
        try:
            os.close(os.open(os.environ['STOLEN'], os.O_CREAT | os.O_EXCL))
            os.read(THIEF_FD, 1)
        except FileExistsError:
            pass
    return ready
THIEF_FD = int(os.environ.get('THIEF_FD', -1))
select.select = stolen
""")
        for shell, body in (('python3', 'first = start("sleep", "0.5")\nimport time; time.sleep(0.2)\n'
                                        'start("clang", "-c", "x.c").join()\n'),
                            ('bash', 'run_job sleep 0.5\nrun_job clang -c x.c\nwait_jobs\n')):
            with self.subTest(shell):
                flags, fds, left = self.jobserver(1)
                stolen = os.path.join(self.root, f'stolen-{shell}')
                status, out = self.script(body, flags, fds, shell, timeout=5, THIEF_FD=str(fds[0]), STOLEN=stolen,
                                          PYTHONPATH=os.path.join(self.root, 'thief'))
                self.assertEqual((status, self.peak()), (0, (1, 1)), out)
                if shell == 'python3':  # the old shell client reads without select()
                    self.assertTrue(os.path.exists(stolen), 'the token was never contested')
                    self.assert_tokens(left, 0)

    def test_a_closed_jobserver_is_not_a_token(self):
        many = '[t.join() for t in [start("clang", "-c", "x.c") for _ in range(6)]]\n'
        read, write = os.pipe()
        os.close(write)
        self.addCleanup(os.close, read)
        _, (other, open_write), _ = self.jobserver(0)
        status, out = self.script(many, f'--jobserver-fds={read},{open_write} -j', (read, open_write), 'python3')
        self.assertEqual((status, self.peak()), (0, (1, 6)), out)
        # Nor may taking a lent slot back wait for one forever.
        status, out = self.script('ge_lend_slot\nge_reclaim_slot\necho done\n', f'--jobserver-fds={read},{open_write} -j',
                                  (read, open_write), timeout=5)
        self.assertEqual(status, 0, out)

    def test_a_jobserver_that_is_no_fifo_is_not_one(self):
        path = os.path.join(self.root, 'not-a-fifo')
        self.put(path, '')
        status, out = self.script('[t.join() for t in [start("clang", "-c", "x.c") for _ in range(12)]]\n',
                                  f'--jobserver-auth=fifo:{path} -j', shell='python3')
        self.assertEqual((status, self.peak()), (0, (BUDGET, 12)), out)
        self.assertEqual(os.path.getsize(path), 0)

    def test_a_script_whose_broker_died_says_so(self):
        status, out = self.script('kill -KILL $(pgrep -P $PPID | grep -vx $$)\nrun_job true\necho unreachable\n')
        self.assertEqual(status, 1, out)
        self.assertIn('broker died', out)
        self.assertNotIn('unreachable', out)

    def test_waiting_for_a_cook_lends_the_slot(self):
        lock = os.path.join(self.root, 'build/.ensure-sdl-macos-arm64.lock')
        self.put(os.path.join(lock, 'pid'), str(os.getpid()))  # another cook, alive
        # Two slots: the waiter holds one of them unless it lends it.
        self.assertEqual(self.run_in_tree('make', '-f', 'fixture.mk', 'ge/JOBS=2', 'sdl-wait', 'busy'), (2, 20))

    def test_dry_run_with_long_options_runs_no_recipe(self):
        # server-clean-tree-check's form; make 3.81 then writes -n as its own word.
        self.assertEqual(self.run_in_tree('make', '--no-print-directory', '-n', '-f', 'fixture.mk', f'-j{BUDGET}', 'sdl'),
                         (0, 0))
        # A cook that ran under -n compiles nothing either, but leaves this behind.
        self.assertFalse(os.path.exists(os.path.join(self.root, 'build/rebuild-sdl')), 'the dry run ran the recipe')

    def test_dry_run_compiles_nothing(self):
        self.assertEqual(self.run_in_tree('make', '-n', 'release-libge-markers', 'cook-identity-drift',
                                          'prebuild'), (0, 0))


def run_all():
    """Every case in a process of its own, four at a time: each has its own tree, and mostly sleeps."""
    def one(name):
        return subprocess.run([sys.executable, os.path.abspath(__file__), f'CompileBudget.{name}'],
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    names = unittest.defaultTestLoader.getTestCaseNames(CompileBudget)
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        failed = [(name, proc.stdout) for name, proc in zip(names, pool.map(one, names)) if proc.returncode]
    for name, output in failed:
        print(f'{name}\n{output}')
    print(f'compile budget: {len(names)} cases, {len(failed)} failed' + ''.join(f'\n  {name}' for name, _ in failed))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(unittest.main() if len(sys.argv) > 1 else run_all())
