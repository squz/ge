# ge — top-level delegator.
#
# ge itself has no standalone build: it's a library consumed via
# `-include $(ge)/Module.mk` from an app's Makefile. This file exists
# purely for developer ergonomics — running `make check` (or any other
# app-level target) from the ge root proxies to the canonical in-tree
# sample at sample/tiltbuggy/.
#
# The sample is responsible for exercising as much of ge's surface as
# practicable; see sample/tiltbuggy/Makefile.

SAMPLE ?= sample/tiltbuggy

# Default to parallel build for any meta-target that has multiple
# independent dependencies (prebuild, for one). Module.mk includes the same
# file for consumer-side builds; including it here covers ge-developer
# targets in this file. -j on the command line wins (🎯T196).
include tools/jobs.mk

# Specific targets the delegator should proxy. `check` is the big one:
# runs the 24-cell e2e matrix via the sample's Module.mk integration.
.PHONY: cook-identity-drift release-libge-markers
.PHONY: all check matrix-test check-list unit-test init clean run bullseye ruby-test \
        ledger-check ledger-land cook-identity cook-identity-check incremental-deps-test ship-test render-test release-surface-oracle-test matrix-check-test \
        python-test dispatch-null-safety-test release-surface-test ndk-discovery-test tool-scripts-test \
        docs-protocol-test public-headers-test protocol-parity-test sokol-record-test parity-oracle-test headless-server-check \
        server-clean-tree-check stream-matrix \
        prebuild prebuild-ios-arm64 prebuild-ios-arm64-simulator prebuild-android-arm64 \
        prebuild-libge prebuild-libge-ios-arm64 prebuild-libge-ios-arm64-simulator \
        prebuild-libge-android-arm64 \
        ge/lift-headers depgraph clean-depgraph

all check matrix-test check-list unit-test clean run:
	$(MAKE) -C $(SAMPLE) $@

# ge/init and the sample's init both contribute to dev-machine setup.
init:
	$(MAKE) -C $(SAMPLE) ge/init
	$(MAKE) -C $(SAMPLE) init 2>/dev/null || true

# `ge/*` engine targets can be invoked directly from here
# via the sample's Module.mk. Forward anything starting with `ge/`.
ge/%:
	$(MAKE) -C $(SAMPLE) $@

# Forward per-cell invocations for parity with the sample:
#   make cell.ios-sim-tablet-dist
cell.%:
	$(MAKE) -C $(SAMPLE) $@

# Standing invariants for /cv. Exit 0 means all green; non-zero means a
# violation. Stdout is relayed verbatim to the agent. Ignores untracked
# files so the user's WIP notes don't trip the check.
#
# 🎯T198: `unit-test` is a prerequisite so a red doctest suite on master
# cannot sit unnoticed. It went unnoticed once already — the T156.6 parity
# oracle was failing intermittently while agents cited green gates that ran
# downstream of it. CI is not the right home for this one: the unit suite
# needs a macOS runner (10x minute multiplier) and a from-source SDL cook,
# which release.yml already defers for cost, so the gate rides the local
# standing path that /cv actually runs. Incremental after the first build.
#
# 🎯T210: `render-test` joins the gate. The tiltbuggy golden-image check, the
# python oracle suites and the release-surface check all existed, and
# render-test ran only when a human typed `make -C sample/tiltbuggy
# render-test`. It never rewrites goldens; re-blessing stays the separate
# `update-render-goldens` target.
bullseye: ruby-test python-test dispatch-null-safety-test release-surface-test ndk-discovery-test \
          docs-protocol-test public-headers-test protocol-parity-test sokol-record-test parity-oracle-test unit-test render-test release-surface-oracle-test matrix-check-test
	@git diff --quiet && git diff --cached --quiet \
	  && echo "✓ no uncommitted changes to tracked files" \
	  || { echo "✗ uncommitted changes to tracked files"; \
	       git status --short --untracked-files=no; exit 1; }
	@untracked=$$(git ls-files --others --exclude-standard); \
	  if [ -n "$$untracked" ]; then \
	    echo "ℹ untracked files (not a violation):"; \
	    echo "$$untracked" | sed 's/^/    /'; \
	  fi

# 🎯T194: the committed cook identity (prebuilt/*/manifest.json) must describe
# the committed tree. This reads git, not the working tree, so it judges what a
# commit (or a consumer's submodule pin) actually contains and is unaffected by
# local edits. The same check runs in scripts/hooks/pre-commit (staged tree,
# only when the commit touches a cook input) and in CI (verify-prebuilds.yml).
# A new include is only found by compiling; see tools/verify-manifest.py's hint.
cook-identity-check:
	@python3 tools/verify-manifest.py --rev HEAD

# Repair: re-hash every manifest against the working tree (no cook). Per
# platform, `tools/prebuild.sh --identity-only <platform>` additionally finds
# headers a source newly reads.
cook-identity:
	@python3 tools/write-manifest.py --refresh

bullseye: cook-identity-check iap-restore-check

.PHONY: iap-restore-check
iap_test_flags := -std=c++20 -DNDEBUG -Iinclude -Ivendor/github.com/libsdl-org/SDL/include
iap-restore-check:
	@set -eu; dir=$$(mktemp -d); trap 'rm -rf "$${dir:?}"' EXIT; \
	  $(CXX) $(iap_test_flags) -fno-delete-null-pointer-checks -c test/iap_restore.cpp -o "$$dir/startup.o"; \
	  $(CXX) $(iap_test_flags) -Ivendor/include -Ivendor/github.com/gabime/spdlog/include \
	      -O2 -c src/iap.cpp -o "$$dir/iap.o"; \
	  $(CXX) $(iap_test_flags) -Ivendor/include -Ivendor/github.com/gabime/spdlog/include \
	      -c src/iap_apple.mm -o "$$dir/apple.o"; \
	  $(CXX) "$$dir/startup.o" "$$dir/iap.o" "$$dir/apple.o" -framework Foundation -o "$$dir/startup"; \
	  rc=0; "$$dir/startup" >"$$dir/startup.log" 2>&1 || rc=$$?; \
	  if [ "$$rc" != 0 ]; then echo "Null gesture rejection failed (exit $$rc)"; cat "$$dir/startup.log"; fi; \
	  [ "$$(grep -c 'UserGesture: rejected bound action' "$$dir/startup.log")" = 1 ] || { echo "Expected one gesture warning"; exit 1; }; \
	  [ "$$rc" = 0 ] || exit "$$rc"; \
	  echo "null gesture rejected at -O2"; \
	  $(CXX) $(iap_test_flags) -DGE_STANDALONE_IAP_TEST -c test/iap_standalone.cpp -o "$$dir/test.o"; \
	  $(CXX) "$$dir/test.o" -o "$$dir/standalone"; "$$dir/standalone"; \
	  if $(CXX) $(iap_test_flags) -fsyntax-only test/iap_standalone.cpp 2>"$$dir/compile.log"; then \
	    echo "Release accepted the standalone gesture helper"; exit 1; \
	  fi; \
	  grep -q 'error: .*StandaloneGesture requires GE_STANDALONE_IAP_TEST' "$$dir/compile.log" || { cat "$$dir/compile.log"; exit 1; }; \
	  if $(CXX) "$$dir/test.o" "$$dir/iap.o" "$$dir/apple.o" -framework Foundation \
	      -o "$$dir/mixed" 2>"$$dir/link.log"; then \
	    echo "Standalone gesture linked with the real store"; exit 1; \
	  fi; \
	  grep -E 'duplicate symbol.*dispatchUserGesture' "$$dir/link.log" || { cat "$$dir/link.log"; exit 1; }

# What cook-identity-check cannot see: an input the manifest does not list. A
# source added to the cook, or a header a source newly includes, shows only when
# the compiler runs, so this re-derives every committed manifest (prebuild.sh
# --identity-only: syntax-only compiles, no archives), compares, and puts the
# manifest back. 0b44176 and the web-wasm / iOS-debug refresh that came with this
# target were all drift that a cook would have rewritten into a consumer's tree.
# Needs the iOS SDK, an NDK r27 and Emscripten; a missing one fails. About 30-45 s.
#
# Ordered after matrix-check-test: both checks here compile on every core, and
# render-on-demand's busy-CPU case judges a spinning process by `ps %cpu` over a
# one-second window, which a starved process reads as idle (it failed 2 gates
# in 3 with this check running beside it).
cook-identity-drift: matrix-check-test
	$(ge/JOBSERVER)@python3 tools/check_cook_identity_drift.py

bullseye: cook-identity-drift web-smoke-test

# Drift temporarily rewrites the manifest that make web checks before linking.
# Run the linked app too: syntax checks cannot catch a broken Asyncify rewind.
.PHONY: web-smoke-test
# A standalone smoke run needs only the web toolchain.
ifneq ($(MAKECMDGOALS),web-smoke-test)
web-smoke-test: cook-identity-drift
endif
# This probe expects TiltBuggy.html and TiltBuggy’s tick log even when SAMPLE changes.
web-smoke-test:
	$(MAKE) -C sample/tiltbuggy web
	node tools/web-smoke.mjs sample/tiltbuggy/build/web TiltBuggy.html

# 🎯T252: a store build carries none of ge's development code. The Android
# artifact check and the iOS "Verify prebuilt cook" phase refuse a release libge
# that carries a dev marker, but only on a store build, so audio.cpp's
# SPYDER_APP_CHANNEL read (616c553) sat on master until a TestFlight upload.
# This compiles libge's release (NDEBUG) objects for ios-arm64 and android-arm64
# into a scratch directory and searches them for the union of both marker lists.
# About 25 s, in parallel with the rest of the gate.
release-libge-markers: matrix-check-test
	$(ge/JOBSERVER)@python3 tools/check_release_libge.py

bullseye: release-libge-markers

# 🎯T100 / 🎯T182.1 (ENT-001): a changed engine header must rebuild the engine
# objects that include it and relink libge.a. Asked of `make -n`, so it compiles
# nothing. Ordered after unit-test, which builds the tree whose .d files this
# exercises (and would race it under -j otherwise).
incremental-deps-test: unit-test
	@tools/check-incremental-deps.sh

bullseye: incremental-deps-test

# Ruby-side regression tests for ge tooling (build_project.rb etc.).
# Fast — runs in well under a second; safe to wire into `bullseye` so
# every /cv invocation guards against regressions.
ruby-test:
	@bundle exec ruby tools/ios-build/test_build_project.rb

# Python-side regression tests — currently the prebuilt-staleness
# verifier (🎯T78). Runs in ~1s; wired into `bullseye` for the same
# reason as ruby-test.
#
# 🎯T210: also the cook verifier's suite, the iOS orientation-path structural
# check, and tools/test_oracles.py (red cases for scripts/judge, the t156 and
# t163 oracles and the orientation-path check). Pure Python: runs on a bare CI
# runner, no compiler or submodules.
python-test:
	@python3 tools/test_verify_manifest.py
	@python3 tools/test_verify_prebuilds.py
	@python3 tools/test_templates.py
	@python3 tools/test_check_app_identity.py
	@python3 tools/test_ios_export.py
	@python3 tools/test_artifact_id.py
	@python3 tools/check_ios_upload_paths.py .
	@python3 tools/test_verify_cook.py
	@python3 tools/test_cook_identity.py
	@python3 tools/check-ios-orientation-path.py
	@python3 tools/test_oracles.py
	@python3 tools/test_check_android_release_clean.py
	@python3 tools/test_check_release_libge.py
	@python3 tools/test_check_cook_identity_drift.py
	@python3 tools/test_check_recipe_echo.py
	@python3 tools/check_recipe_echo.py .
	@python3 tools/test_android_upload_keychain_argv.py

# 🎯T183/🎯T202: ship lanes reach fastlane only through `spyder fastlane`,
# check secrets before mutating anything, and build versioned lanes from the
# tagged worktree with outputs that outlive it. Hermetic (real git, fake
# spyder, no keys); ~20 s.
bullseye: ship-test

ship-test:
	@python3 tools/ship/test_ship.py

# 🎯T210: tiltbuggy golden-image regression (🎯T124). Fails on any golden
# mismatch; never rewrites goldens (that is `update-render-goldens` in
# sample/tiltbuggy).
render-test:
	@$(MAKE) -C $(SAMPLE) render-test

# 🎯T140/T141: the sokol dispatch shim's teardown forwarders (sg_isvalid /
# sg_shutdown) must be NULL-safe when no backend is bound (the Android VK->GLES
# fallback-teardown crash the Fable-5 audit traced). Standalone: the shim
# defines real sg_* symbols that collide with sokol's SOKOL_IMPL in the doctest
# binary, so it can't ride `unit-test`.
dispatch-null-safety-test:
	@mkdir -p build
	@clang -DSOKOL_GLES3 -Itools/sokol-dispatch/generated \
	    -Ivendor/github.com/floooh/sokol -o build/dispatch-nullsafe-test \
	    tools/sokol-dispatch/generated/ge_sokol_dispatch.c \
	    tools/sokol-dispatch/nullsafe_test.c
	@build/dispatch-nullsafe-test

# 🎯T145 acceptance #2: NDEBUG strips app-channel; default (non-GE_SERVER)
# sample link dead-strips stream/encode symbols.
release-surface-test:
	$(ge/JOBSERVER)@tools/check-release-surface.sh

# 🎯T210: the release-surface oracle must fail when `nm` fails. Needs clang++
# and the vendored headers, so it is not part of the bare-Python python-test.
release-surface-oracle-test:
	@python3 tools/test_release_surface.py

# 🎯T212: the matrix / smoke / visual-regression / render-on-demand checks must
# fail when the observation they name did not happen. Runs the real bash
# functions and scripts against stand-in spyder/adb/xcrun/ffmpeg tools, with a
# red case and a green control for each. macOS only: the scripts it exercises
# are macOS-host scripts and the functions run under its bash 3.2.
matrix-check-test:
	@python3 tools/test_matrix_checks.py

# 🎯T200: the intent ledger must not live only in a working copy.
#
# `bullseye` writes bullseye.yaml into whatever checkout it is pointed at, so
# a filing is silent and invisible the instant it is written. 🎯T188 wrote the
# rule into AGENTS.md and it held for under an hour — three actors re-forked
# the ledger the same evening, one of them the PO who wrote the rule, and two
# of them filed the same defect minutes apart because neither filing was
# visible to the other. Documentation was already tried; this is the part that
# cannot be forgotten.
#
# Deliberately its own target rather than folded into the dirty-tree check
# above: that check fails on *any* uncommitted file, so in a checkout carrying
# unrelated WIP it is permanently red and says nothing about the ledger. A
# signal that is always on is one nobody reads — which is exactly how tonight's
# fork stayed invisible.
#
# The prerequisite is declared on its own line (Make accumulates prerequisites
# across declarations) so wiring this in does not edit the `bullseye` recipe
# body, which has a long-lived WIP branch against it.
bullseye: ledger-check

ledger-check:
	@tools/check-ledger-parity.sh

# The remedy the check points at. A loud refusal with no cheap way out is one
# people learn to bypass.
ledger-land:
	@tools/land-ledger.sh

# 🎯T191/🎯T186: Android toolchain paths come from globs, not from parsing
# `ls`, so a colourised host cannot break the cook. Sub-second; wired into
# `bullseye` so a reintroduced `$(ls …)` capture is caught at /cv time.
ndk-discovery-test:
	@tools/test-android-ndk.sh

# 🎯T213: tool scripts that claim success must exit non-zero when the artifact
# they name is missing (wire-icons, ship/build+release, patch-dawn, vkprobe,
# tiltbuggy oracle build). Fixture-driven, a few seconds; no device is touched
# (vkprobe runs against a fake adb). Wired into `bullseye` on its own line so
# the recipe body above is not edited.
tool-scripts-test:
	@tools/test-tool-scripts.sh

bullseye: tool-scripts-test

# 🎯T128.6: prove running stream-server processes are fully headless — no GPU
# user client, no window, no GPU memory, no Metal frames in a sample. Run while
# the servers stream to a glass:
#   make headless-server-check PIDS="<pid> ..."            (explicit pids)
#   make headless-server-check MATCH='bin/tiltbuggy-server' (pgrep -f pattern)
# OUT names the evidence directory, SECS the sample length.
HEADLESS_OUT ?= build/headless-check
headless-server-check: build/window_owners
	@pids="$(PIDS)"; \
	  if [ -z "$$pids" ] && [ -n "$(MATCH)" ]; then pids=$$(pgrep -f '$(MATCH)'); fi; \
	  if [ -z "$$pids" ]; then echo "headless-server-check: no pids (set PIDS or MATCH)"; exit 2; fi; \
	  tools/headless-check/check.sh -w build/window_owners -o "$(or $(OUT),$(HEADLESS_OUT))" \
	    -s "$(or $(SECS),5)" $$pids

build/window_owners: tools/headless-check/window_owners.c
	@mkdir -p $(@D)
	clang -O2 -o $@ $< -framework CoreGraphics -framework CoreFoundation

# 🎯T182.2 (ENT-002): AGENTS.md / STABILITY.md / agents-guide.md state the
# protocol version and wire magics of include/ge/Protocol.h, and do not name the
# stream player as a ge product.
docs-protocol-test:
	@python3 tools/check-docs-protocol.py

# 🎯T182.6 (ENT-006): every public header under include/ge/ compiles on its own.
public-headers-test:
	$(ge/JOBSERVER)@tools/check-public-headers.sh

# 🎯T128.9.1: ge/include/ge/Protocol.h and spyder's Protocol.h must not drift.
protocol-parity-test:
	@tools/check-protocol-parity.sh

# 🎯T196: however the gate nests (make, python drivers, prebuild.sh), no more
# than the budget's compilers run at once. Stand-in compiler; a few seconds.
.PHONY: compile-budget-test
bullseye: compile-budget-test
compile-budget-test:
	@python3 tools/test_compile_budget.py

# macOS's own bash is 3.2: no tracked script may need a newer one.
.PHONY: macos-bash-test
bullseye: macos-bash-test
macos-bash-test:
	@python3 tools/test_macos_bash.py

# Exercise the pass dispatcher with NDEBUG even when libge is a debug build.
.PHONY: geometry-pass-test
bullseye: geometry-pass-test
PASS_TEST_FLAGS := -DNDEBUG -Ivendor/github.com/floooh/sokol -Itools/sokol-dispatch/generated
geometry-pass-test:
	@mkdir -p build
	@clang $(PASS_TEST_FLAGS) -c src/render/SokolBackendDummy.c -o build/pass-dummy.o
	@clang $(PASS_TEST_FLAGS) -c tools/sokol-dispatch/generated/ge_sokol_dispatch.c -o build/pass-dispatch.o
	@clang++ -std=c++20 $(PASS_TEST_FLAGS) -Isrc -Ivendor/github.com/gabime/spdlog/include \
	    src/render/GeometryPass.cpp tools/sokol-dispatch/pass_test.cpp \
	    build/pass-dummy.o build/pass-dispatch.o -o build/pass-test
	@rc=0; for mode in many nested commit update index storage outside order; do \
	    if build/pass-test $$mode; then echo "PASS: $$mode"; else echo "FAIL: $$mode"; rc=1; fi; \
	done; exit $$rc

# 🎯T128.2.2 / 🎯T128.2.4 / 🎯T204.2 / 🎯T204.3: end-to-end test of the generated
# sokol recording dispatch table against SokolBackendDummy.
sokol-record-test:
	@$(MAKE) -C $(SAMPLE) GE_SERVER=1 BUILD_DIR=build-server ge=../.. build-server/libge.a >/dev/null
	@mkdir -p build
	@clang++ -std=c++20 -O2 -DGE_SERVER_BUILD \
	    -Iinclude -Ivendor/include -Ivendor/github.com/floooh/sokol \
	    -Ivendor/github.com/gabime/spdlog/include -Ivendor/github.com/libsdl-org/SDL/include -Ivendor/sdl3/include \
	    -Itools/sokol-dispatch/generated \
	    tools/sokol-dispatch/record_test.cpp \
	    $(SAMPLE)/build-server/libge.a \
	    vendor/sdl3/lib/macos-arm64/libSDL3.a \
	    vendor/sdl3/lib/macos-arm64/libSDL3_image.a \
	    vendor/sdl3/lib/macos-arm64/libSDL3_ttf.a \
	    vendor/sdl3/lib/macos-arm64/libfreetype.a \
	    vendor/sdl3/lib/macos-arm64/libharfbuzz.a \
	    vendor/sdl3/lib/macos-arm64/libplutosvg.a \
	    vendor/sdl3/lib/macos-arm64/libplutovg.a \
	    -framework Metal -framework MetalKit -framework QuartzCore \
	    -framework Cocoa -framework IOKit -framework CoreFoundation \
	    -framework Carbon -framework CoreAudio -framework AudioToolbox \
	    -framework CoreHaptics -framework GameController -framework CoreVideo \
	    -framework ForceFeedback -framework AVFoundation -framework CoreMedia \
	    -framework UniformTypeIdentifiers -framework CoreGraphics \
	    -framework VideoToolbox -framework CoreMotion -framework StoreKit \
	    -o build/sokol-record-test
	@build/sokol-record-test

# The test links vendor/sdl3/lib/macos-arm64/*.a directly. Those are cooked
# from source by the sample's unit-test build, so in a fresh checkout under -j
# this ran before the libraries existed and clang++ failed with "no such file".
# Order it after unit-test, as incremental-deps-test is above.
sokol-record-test: unit-test

# 🎯T204.7: parity oracle self-test (clean pass + dropped draw / swapped texture / wrong viewport fail).
# tools/oracle-python.sh picks an interpreter that has numpy and Pillow,
# whatever the caller's PATH, or stops here naming what is missing. A bare
# `python3` made the gate pass in one shell and fail in another (cv 3356).
parity-oracle-test:
	@py=$$(tools/oracle-python.sh numpy PIL) && "$$py" tools/parity-oracle.py --self-test

# 🎯T221: the sample's server build resolves and its objects compile from an
# empty BUILD_DIR, with the shader headers made as prerequisites of the objects
# (no hand-run `make build/shaders/simple.h`). Seconds: app objects only, plus
# a dry run of the full link. FULL=1 links the whole server from clean.
# Declared on its own line, like ledger-check, to leave the recipe above alone.
bullseye: server-clean-tree-check

server-clean-tree-check:
	@tools/server-clean-tree-check.sh $(SAMPLE)

# 🎯T204.8: the four-game sokol-stream device matrix. One cv workflow
# (tools/stream-matrix.cv): the four servers build in parallel, then each
# game × device cell runs as its own lab-pool recipe under a spyder
# reservation, and the dated table lands in build/stream-matrix/<stamp>/.
# Never part of `bullseye` — it drives real devices for ~30–60 minutes.
#   make stream-matrix                       (all cells)
#   make stream-matrix GAMES=tiltbuggy CELLS="iphone android-phone"
STREAM_MATRIX_ARGS = $(if $(GAMES),games="$(GAMES)") $(if $(CELLS),cells="$(CELLS)")
stream-matrix:
	@py=$$(tools/oracle-python.sh numpy PIL) && "$$py" tools/stream-matrix.py run-workflow $(STREAM_MATRIX_ARGS)

# ── Prebuilt static libs (🎯T73) ───────────────────────────────────
#
# Each per-platform rule shells out to tools/prebuild.sh <platform>. The
# meta-target `prebuild` runs all three as plain Make dependencies, so
# the MAKEFLAGS -j set above runs them in parallel. Their compiles share that
# one budget through the jobserver (tools/compile-budget.sh).
#
# Per-platform prereqs:
#   ios-arm64 / ios-arm64-simulator  → Xcode + iphoneos/iphonesimulator SDKs
#   android-arm64                    → Android NDK (auto-detected from
#                                       ANDROID_NDK_HOME or ~/Library/Android/sdk/ndk/)

prebuild-ios-arm64:
	$(ge/JOBSERVER)tools/prebuild.sh ios-arm64

prebuild-ios-arm64-simulator:
	$(ge/JOBSERVER)tools/prebuild.sh ios-arm64-simulator

prebuild-android-arm64:
	$(ge/JOBSERVER)tools/prebuild.sh android-arm64

# Debug prebuilts: prebuilt/<platform>-debug/ with -g -O2 on *all* archives
# (libge + vendor) so optimised-only bugs still reproduce under the debugger.
# GE_PREBUILD_OPT=0 for true -O0. Android Studio Debug links
# android-arm64-debug via cmake/android-arm64.cmake.
prebuild-ios-arm64-debug:
	$(ge/JOBSERVER)tools/prebuild.sh --debug ios-arm64

prebuild-ios-arm64-simulator-debug:
	$(ge/JOBSERVER)tools/prebuild.sh --debug ios-arm64-simulator

prebuild-android-arm64-debug:
	$(ge/JOBSERVER)tools/prebuild.sh --debug android-arm64

prebuild-debug: prebuild-ios-arm64-debug prebuild-ios-arm64-simulator-debug prebuild-android-arm64-debug

prebuild-web-wasm:
	$(ge/JOBSERVER)tools/prebuild.sh web-wasm

prebuild: prebuild-ios-arm64 prebuild-ios-arm64-simulator prebuild-android-arm64 prebuild-web-wasm

# Historical names: always full cook (partial libge-only cooks removed).
prebuild-libge-ios-arm64: prebuild-ios-arm64
prebuild-libge-ios-arm64-simulator: prebuild-ios-arm64-simulator
prebuild-libge-android-arm64: prebuild-android-arm64
prebuild-libge: prebuild
prebuild-libge-android-arm64-debug: prebuild-android-arm64-debug

# ── ge-maintenance rules (not for consuming apps) ──────────────────
#
# These live here because they touch ge's own source tree — consumers
# would gain nothing by running them. The `ge/%` pattern delegator
# above is hit only for targets not matched explicitly here, so these
# explicit definitions take precedence.

# Refresh headers/<vendor>/include/ trees from submodule sources. Pairs
# with the prebuild scripts: when vendor submodule SHAs change, lift +
# rebuild both run.
ge/lift-headers:
	tools/lift-headers.sh

# Visualise ge's internal module dependency graph (engine source files →
# headers). Useful when refactoring ge; consumers want their own graph,
# not this one.
DEPGRAPH_DEPS := $(wildcard src/*.cpp src/**/*.cpp src/*.mm src/**/*.mm include/ge/*.h) tools/depgraph.py

depgraph: deps.svg

deps.svg: $(DEPGRAPH_DEPS)
	python3 tools/depgraph.py --format svg --output deps

deps.dot: $(DEPGRAPH_DEPS)
	python3 tools/depgraph.py --format dot --output deps

clean-depgraph:
	rm -f deps.dot deps.svg deps.png

include test/dropship/tests.mk
unit-test: dropship-test

# src/RunEnd_ios.mm ends the iOS process when the app's main returns to SDL's
# launcher. Built for the host against stand-ins for SDL's launch delegates
# (test/run_end_ios.mm); the greps hold the vendored SDL to the names and the
# shape the wrap relies on. The marker text is new on every run, so a marker
# left by an earlier run cannot pass.
.PHONY: run-end-test
bullseye: run-end-test
RUN_END_SRC ?= src/RunEnd_ios.mm
run_end_sdl := vendor/github.com/libsdl-org/SDL/src/video/uikit/SDL_uikitappdelegate.m
# Its own directory per run: two runs in one checkout must not share a marker.
run_end_dir := build/run-end-test/$(shell echo $$$$)
run-end-test:
	@set -eu; mkdir -p $(run_end_dir); \
	  for cls in SDLUIKitSceneDelegate SDLUIKitDelegate; do \
	    [ "$$(grep -c "^@implementation $$cls\$$" $(run_end_sdl))" = 1 ] \
	      || { echo "SDL no longer has one @implementation $$cls"; exit 1; }; \
	  done; \
	  [ "$$(grep -c '^- (void)postFinishLaunch$$' $(run_end_sdl))" = 2 ] \
	    || { echo "SDL no longer has two -postFinishLaunch methods"; exit 1; }; \
	  [ "$$(grep -c 'exit_status = SDL_CallMainFunction(forward_argc, forward_argv, forward_main);' $(run_end_sdl))" = 2 ] \
	    || { echo "SDL no longer calls main from two places"; exit 1; }; \
	  [ "$$(cat $(dir $(run_end_sdl))*.m vendor/github.com/libsdl-org/SDL/src/main/ios/*.m | grep -c 'SDL_CallMainFunction(')" = 2 ] \
	    || { echo "SDL's iOS launcher has a call of SDL_CallMainFunction that the two-delegate wrap does not cover"; exit 1; }; \
	  $(CXX) -std=c++20 -fobjc-arc -Isrc -Ivendor/include -Ivendor/github.com/gabime/spdlog/include \
	      $(RUN_END_SRC) test/run_end_ios.mm -framework Foundation -o $(run_end_dir)/run_end; \
	  text="cleanup done $$$$ $$(date +%s)"; rc=0; \
	  $(run_end_dir)/run_end nested $(run_end_dir)/marker "$$text" >$(run_end_dir)/nested.log 2>&1 || rc=$$?; \
	  [ -f $(run_end_dir)/marker ] && [ "$$(cat $(run_end_dir)/marker)" = "$$text" ] \
	    || { echo "✗ run-end, nested run loop: the process ended before main finished (exit $$rc)"; cat $(run_end_dir)/nested.log; exit 1; }; \
	  [ "$$rc" = 0 ] || { echo "✗ run-end, nested run loop: exit $$rc, expected 0"; cat $(run_end_dir)/nested.log; exit 1; }; \
	  echo "✓ run-end: main's cleanup through a nested run loop finishes, then the process ends"; \
	  rc=0; $(run_end_dir)/run_end nologger >$(run_end_dir)/nologger.log 2>&1 || rc=$$?; \
	  [ "$$rc" = 0 ] || { echo "✗ run-end, no default logger: exit $$rc, expected 0"; cat $(run_end_dir)/nologger.log; exit 1; }; \
	  echo "✓ run-end: the process ends cleanly with spdlog shut down"; \
	  $(CXX) -std=c++20 -fobjc-arc -DRUN_END_NO_DELEGATE -Isrc -Ivendor/include -Ivendor/github.com/gabime/spdlog/include \
	      $(RUN_END_SRC) test/run_end_ios.mm -framework Foundation -o $(run_end_dir)/run_end_nodelegate; \
	  rc=0; $(run_end_dir)/run_end_nodelegate nologger >$(run_end_dir)/nodelegate.log 2>&1 || rc=$$?; \
	  [ "$$rc" = 7 ] || { echo "✗ run-end, no launch delegate and no default logger: exit $$rc, expected 7"; cat $(run_end_dir)/nodelegate.log; exit 1; }; \
	  echo "✓ run-end: a missing launch delegate is reported without a logger"; \
	  rc=0; $(run_end_dir)/run_end norun >$(run_end_dir)/norun.log 2>&1 || rc=$$?; \
	  [ "$$rc" = 7 ] || { echo "✗ run-end, no finished ge::run: exit $$rc, expected 7 (left alone)"; cat $(run_end_dir)/norun.log; exit 1; }; \
	  echo "✓ run-end: a main that never finished ge::run is left alone"

.PHONY: present-mouse-test
bullseye: present-mouse-test
present-mouse-test:
	@mkdir -p build
	$(CXX) -std=c++20 -D__ANDROID__ -Iinclude -Ivendor/include -Ivendor/github.com/libsdl-org/SDL/include \
	    -Wl,-dead_strip test/present_mouse.cpp src/present_sdl.cpp -o build/present-mouse-test
	build/present-mouse-test
