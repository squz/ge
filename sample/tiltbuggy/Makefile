# TiltBuggy — in-tree ge sample app.
#
# Demonstrates the minimal-Makefile integration pattern: declare app-level
# variables, include ge/Module.mk, done. Everything else (link/compile rules,
# default target, shader compilation, run, clean, depgraph, compile_commands)
# is inherited.
#
# 🎯T276 frame timing on a reserved Tab A9 (debug APK, direct rendering).
# Run make ge/android-init once, then make ge/android. Within spyder run:
#   spyder deploy "A9 tablet" android/app/build/outputs/apk/debug/app-debug.apk --bundle-id com.squz.tiltbuggy.dev --env GE_A9=1
# After window 14 (about 32 s), read spyder log "A9 tablet" --since -40s --regex GE_A9
# for this PID. Divide total elapsed_ns by total frames and 1e6 for ms/frame.
# Use windows 1–5 for debug drawing and 7–14 for 300 extra texture runs.
# Omit startup (0) and the transition (6). No launch flag gives the stock scene.
# 2026-12-28, Tab A9 GLES3, engine 1cb1e12 with the ab836fb sample (cv 12234,
# 12239, Spyder 20261227-231352-13b003). Normal 613 frames at 16.37 ms/frame,
# stress 990 at 16.35 ms/frame. These are frame intervals, not GPU timings.

ge := ../..

APP_NAME    := tiltbuggy
APP_DISPLAY_NAME := TiltBuggy
APP_ID      := com.squz.tiltbuggy
APP_SRC     := src/main.cpp src/Scene.cpp src/Renderer.cpp src/AvPulse.cpp src/GlassFx.cpp src/TextFieldDemo.cpp src/IapDemo.cpp
# `=`, not `:=`: Module.mk sets BUILD_DIR (build, or build-server for
# `make server`), so the path must expand per build (🎯T221).
APP_SHADERS  = $(BUILD_DIR)/shaders/simple.h

-include $(ge)/Module.mk

# Only this sample links its controls into the engine test runner.
demo_tests = $(BUILD_DIR)/src/IapDemo.o $(BUILD_DIR)/src/IapDemo_test.o
ge/TEST_OBJ += $(demo_tests)
$(ge/TEST_BIN): $(demo_tests)
$(ge)/Module.mk:
	git submodule update --init --recursive

# ── Visual regression baseline update ───────────────────────────────
#
# Re-runs the two visual-regression cells in update mode: each cell captures
# a screenshot at its known-stable point and calls `spyder baseline_update`
# to write the new PNG to ~/.spyder/visualdiff/ge-tiltbuggy/<cell-id>/...
#
# This target is developer-only — not part of `make check`. Run it after a
# deliberate rendering change to bless the new look as the correct baseline.
#
# Prerequisites:
#   - spyder installed and `spyder serve` running (or spyder auto-starts)
#   - iOS Simulator (tablet form factor) booted for the ios-sim-tablet-dist cell
#   - Android emulator running for the android-emu-tablet-dist cell
#
# Usage:
#   make update-baselines
#   make update-baselines VR_PIXEL_TOLERANCE=12   # loosen tolerance for a specific cell
.PHONY: update-baselines
update-baselines:
	VR_UPDATE_MODE=1 $(ge)/tools/matrix-cell.sh ios-sim-tablet-dist
	VR_UPDATE_MODE=1 GE_ANDROID_TABLET_AVD=$(GE_ANDROID_TABLET_AVD) \
	    $(ge)/tools/matrix-cell.sh android-emu-tablet-dist

include fixtures/render.mk
