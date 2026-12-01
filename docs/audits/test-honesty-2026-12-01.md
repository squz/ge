# Test honesty audit — 2026-12-01

Kind: tests. Repository squz/ge. Branch `filler/audit-tests-2026-12-01`, cut from local master `13d77a0`. Method: reading only. No compile, no test run, no install. Every finding below is **by reading**.

Scope: `git ls-files` excluding `vendor/`, `headers/`, `verdicts/`, `prebuilt/`, `tools/sokol-dispatch/generated/`, and binary assets. Generated dispatch is cited as evidence and is not a checklist row. `bullseye.yaml` was not edited and is not treated as a source under review.

Checklist: 392 of 392 files read in full. A box is ticked only after a full read. This pass is complete.

## Checklist

- [x] `.claude-plugin/plugin.json`
- [x] `.claude/skills/assign/SKILL.md`
- [x] `.claude/skills/close-bug/SKILL.md`
- [x] `.claude/skills/comment/SKILL.md`
- [x] `.claude/skills/file-bug/SKILL.md`
- [x] `.gitattributes`
- [x] `.github/workflows/release.yml`
- [x] `.github/workflows/verify-prebuilds.yml`
- [x] `.gitignore`
- [x] `.gitmodules`
- [x] `AGENTS.md`
- [x] `CLAUDE.md`
- [x] `Gemfile`
- [x] `Gemfile.lock`
- [x] `LICENSE`
- [x] `Makefile`
- [x] `Module.mk`
- [x] `NOTICES.md`
- [x] `README.md`
- [x] `STABILITY.md`
- [x] `agents-guide.md`
- [x] `android-shared/src/main/java/ge/GeActivity.java`
- [x] `android-shared/src/main/java/ge/IapBridge.java`
- [x] `bullseye.yaml`
- [x] `cmake/android-arm64.cmake`
- [x] `cmake/ge-android-exports.version`
- [x] `cmake/web-wasm.cmake`
- [x] `docs/android-release.md`
- [x] `docs/android-renderer-backend.md`
- [x] `docs/audit/fable-2026-07.md`
- [x] `docs/audits/entropy-audit-2026-08-22.md`
- [x] `docs/build-perf-2026-06-04.md`
- [x] `docs/command-stream-transport.md`
- [x] `docs/device-api-migration.md`
- [x] `docs/device-api.md`
- [x] `docs/ge-remote.md`
- [x] `docs/globals-audit.md`
- [x] `docs/iap-testing.md`
- [x] `docs/ios26-orientation-letterbox-findings.md`
- [x] `docs/ios26-orientation-letterbox-handoff.md`
- [x] `docs/judging.md`
- [x] `docs/papers/adreno-830-bgfx-vulkan-crash.md`
- [x] `docs/papers/physics-temporal-optimization.md`
- [x] `docs/plans/upstream-bgfx-ios-rotation.md`
- [x] `docs/play-console.md`
- [x] `docs/release-setup.md`
- [x] `docs/rendering-library-choice.md`
- [x] `docs/vendor-prebuilds.md`
- [x] `docs/web-platform.md`
- [x] `fastlane/Fastfile`
- [x] `fastlane/Matchfile.example`
- [x] `formal/GedSessionLifecycle.cfg`
- [x] `formal/GedSessionLifecycle.tla`
- [x] `formal/GedSessionLifecycle_TTrace_1772415432.tla`
- [x] `formal/GedWireHandshake.cfg`
- [x] `formal/GedWireHandshake.tla`
- [x] `formal/tlc`
- [x] `hygiene.yaml`
- [x] `include/ge/AccelScreen.h`
- [x] `include/ge/CmdStream.h`
- [x] `include/ge/CubeSphere.h`
- [x] `include/ge/DampedRotation.h`
- [x] `include/ge/DampedValue.h`
- [x] `include/ge/DeltaTimer.h`
- [x] `include/ge/DeviceTier.h`
- [x] `include/ge/FileIO.h`
- [x] `include/ge/FontLoader.h`
- [x] `include/ge/FrameLog.h`
- [x] `include/ge/GeTexFormat.h`
- [x] `include/ge/GlobeController.h`
- [x] `include/ge/ImageDiff.h`
- [x] `include/ge/InputScript.h`
- [x] `include/ge/Linalg.h`
- [x] `include/ge/ManifestSchema.h`
- [x] `include/ge/MemoryFootprint.h`
- [x] `include/ge/Model.h`
- [x] `include/ge/ModelFormat.h`
- [x] `include/ge/Pass.h`
- [x] `include/ge/Protocol.h`
- [x] `include/ge/RefreshRateBoost.h`
- [x] `include/ge/RenderHost.h`
- [x] `include/ge/Resource.h`
- [x] `include/ge/SdlContext.h`
- [x] `include/ge/SeatPolicy.h`
- [x] `include/ge/SessionHost.h`
- [x] `include/ge/Signal.h`
- [x] `include/ge/SokolContext.h`
- [x] `include/ge/StreamHostPolicy.h`
- [x] `include/ge/TextureEncoder.h`
- [x] `include/ge/TilePack.h`
- [x] `include/ge/TilePackFormat.h`
- [x] `include/ge/Tweak.h`
- [x] `include/ge/VideoDecoder.h`
- [x] `include/ge/VideoEncoder.h`
- [x] `include/ge/ViewerMetrics.h`
- [x] `include/ge/WebSocketClient.h`
- [x] `include/ge/WireSdlEvent.h`
- [x] `include/ge/appchannel.h`
- [x] `include/ge/audio.h`
- [x] `include/ge/box2d_render.h`
- [x] `include/ge/box2d_slice.h`
- [x] `include/ge/button.h`
- [x] `include/ge/debug.h`
- [x] `include/ge/gesture.h`
- [x] `include/ge/hint.h`
- [x] `include/ge/hint_hand.h`
- [x] `include/ge/hint_input.h`
- [x] `include/ge/iap.h`
- [x] `include/ge/layout.h`
- [x] `include/ge/log.h`
- [x] `include/ge/long_press.h`
- [x] `include/ge/manifest.h`
- [x] `include/ge/metrics.h`
- [x] `include/ge/ortho.h`
- [x] `include/ge/png.h`
- [x] `include/ge/sdl_input.h`
- [x] `include/ge/solid.h`
- [x] `include/ge/sprite.h`
- [x] `include/ge/svg.h`
- [x] `include/ge/text.h`
- [x] `include/ge/texture.h`
- [x] `include/ge/transform.h`
- [x] `ios/StoreKit.storekit`
- [x] `sample/tiltbuggy/Makefile`
- [x] `sample/tiltbuggy/fixtures/default.json`
- [x] `sample/tiltbuggy/fixtures/hint-double-tap.json`
- [x] `sample/tiltbuggy/fixtures/hint-drag-mid.json`
- [x] `sample/tiltbuggy/fixtures/hint-long-press.json`
- [x] `sample/tiltbuggy/fixtures/hint-pinch-rotate.json`
- [x] `sample/tiltbuggy/fixtures/hint-pinch-zoom.json`
- [x] `sample/tiltbuggy/fixtures/hint-ring-tap.json`
- [x] `sample/tiltbuggy/fixtures/hint-swipe-mid.json`
- [x] `sample/tiltbuggy/fixtures/hint-tap-hover.json`
- [x] `sample/tiltbuggy/fixtures/hint-tap-press.json`
- [x] `sample/tiltbuggy/fixtures/manifest.json`
- [x] `sample/tiltbuggy/fixtures/pro.json`
- [x] `sample/tiltbuggy/fixtures/render.mk`
- [x] `sample/tiltbuggy/fixtures/tilted.json`
- [x] `sample/tiltbuggy/fonts/LICENSE-Roboto`
- [x] `sample/tiltbuggy/fonts/README.md`
- [x] `sample/tiltbuggy/icons/icon.svg`
- [x] `sample/tiltbuggy/oracle/.gitignore`
- [x] `sample/tiltbuggy/oracle/build.sh`
- [x] `sample/tiltbuggy/oracle/harness.cpp`
- [x] `sample/tiltbuggy/oracle/oracle.cpp`
- [x] `sample/tiltbuggy/shaders/simple.glsl`
- [x] `sample/tiltbuggy/src/Renderer.cpp`
- [x] `sample/tiltbuggy/src/Renderer.h`
- [x] `sample/tiltbuggy/src/Scene.cpp`
- [x] `sample/tiltbuggy/src/Scene.h`
- [x] `sample/tiltbuggy/src/main.cpp`
- [x] `sample/tiltcal/Makefile`
- [x] `sample/tiltcal/src/main.cpp`
- [x] `scripts/apply-vendor-patches.sh`
- [x] `scripts/hooks/post-checkout`
- [x] `scripts/hooks/post-commit`
- [x] `scripts/hooks/post-merge`
- [x] `scripts/hooks/pre-commit`
- [x] `scripts/hooks/pre-push`
- [x] `scripts/judge`
- [x] `scripts/t156-oracle`
- [x] `scripts/t163-oracle`
- [x] `shaders/test.wgsl`
- [x] `skills/onboard/SKILL.md`
- [x] `skills/release-notes/SKILL.md`
- [x] `skills/ship-status/SKILL.md`
- [x] `skills/ship/SKILL.md`
- [x] `src/AccelScreen_test.cpp`
- [x] `src/AccelSynth_test.cpp`
- [x] `src/Attitude.h`
- [x] `src/Attitude_android.cpp`
- [x] `src/Attitude_apple.mm`
- [x] `src/Attitude_stub.cpp`
- [x] `src/CmdStream.cpp`
- [x] `src/CmdStream_test.cpp`
- [x] `src/Context.cpp`
- [x] `src/Context_test.cpp`
- [x] `src/CubeSphere.cpp`
- [x] `src/CubeSphere_test.cpp`
- [x] `src/CutoutInsets.h`
- [x] `src/CutoutInsets_android.cpp`
- [x] `src/CutoutInsets_stub.cpp`
- [x] `src/DampedRotation_test.cpp`
- [x] `src/DeviceTier.cpp`
- [x] `src/DeviceTier_android.cpp`
- [x] `src/DeviceTier_apple.mm`
- [x] `src/DeviceTier_stub.cpp`
- [x] `src/DeviceTier_test.cpp`
- [x] `src/FileIO.cpp`
- [x] `src/FontLoader_android.cpp`
- [x] `src/FontLoader_apple.mm`
- [x] `src/FontLoader_web.cpp`
- [x] `src/GlobeController_test.cpp`
- [x] `src/H264Sps_test.cpp`
- [x] `src/Immersive.h`
- [x] `src/Immersive_android.cpp`
- [x] `src/Immersive_apple.mm`
- [x] `src/Immersive_stub.cpp`
- [x] `src/MemoryFootprint.cpp`
- [x] `src/MemoryFootprint_android.cpp`
- [x] `src/MemoryFootprint_apple.mm`
- [x] `src/MemoryFootprint_internal.h`
- [x] `src/MemoryFootprint_stub.cpp`
- [x] `src/MemoryFootprint_test.cpp`
- [x] `src/Model.cpp`
- [x] `src/Ortho_test.cpp`
- [x] `src/Pass.cpp`
- [x] `src/Rect_constexpr_test.cpp`
- [x] `src/Rect_test.cpp`
- [x] `src/Resource.cpp`
- [x] `src/RunDirect.h`
- [x] `src/SdlContext.cpp`
- [x] `src/SdlContext_android.cpp`
- [x] `src/SeatPolicy_test.cpp`
- [x] `src/SessionHost.mm`
- [x] `src/Signal.cpp`
- [x] `src/Signal_test.cpp`
- [x] `src/SokolContext.mm`
- [x] `src/SokolContext_android.cpp`
- [x] `src/SokolContext_web.cpp`
- [x] `src/StreamDbPolicy_test.cpp`
- [x] `src/TextureEncoder.cpp`
- [x] `src/TilePackFormat_test.cpp`
- [x] `src/VideoRoundtrip_test.cpp`
- [x] `src/ViewerMetrics_test.cpp`
- [x] `src/WebSocketClient.h`
- [x] `src/appchannel.cpp`
- [x] `src/appchannel_internal.h`
- [x] `src/appchannel_scoping_test.cpp`
- [x] `src/appchannel_test.cpp`
- [x] `src/audio.cpp`
- [x] `src/audio_apple.mm`
- [x] `src/audio_test.cpp`
- [x] `src/box2d_slice_test.cpp`
- [x] `src/bridge/H264Sps.cpp`
- [x] `src/bridge/H264Sps.h`
- [x] `src/bridge/ServerSession.h`
- [x] `src/bridge/ServerSession.mm`
- [x] `src/bridge/SessionHost_server.mm`
- [x] `src/bridge/VideoDecoder_android.cpp`
- [x] `src/bridge/VideoDecoder_apple.mm`
- [x] `src/bridge/VideoDecoder_ffmpeg.cpp`
- [x] `src/bridge/VideoEncoder_apple.mm`
- [x] `src/bridge/WebSocketClient.cpp`
- [x] `src/bridge/wire_input.h`
- [x] `src/button.cpp`
- [x] `src/button_test.cpp`
- [x] `src/debug.cpp`
- [x] `src/debug_test.cpp`
- [x] `src/gesture_test.cpp`
- [x] `src/hint.cpp`
- [x] `src/hint_hand.cpp`
- [x] `src/hint_input.cpp`
- [x] `src/hint_input_test.cpp`
- [x] `src/hint_test.cpp`
- [x] `src/iap.cpp`
- [x] `src/iap_android.cpp`
- [x] `src/iap_apple.mm`
- [x] `src/iap_apple.swift`
- [x] `src/iap_apple_bridge.h`
- [x] `src/iap_apple_local.swift`
- [x] `src/iap_entitlement_cache.h`
- [x] `src/iap_entitlement_cache_test.cpp`
- [x] `src/iap_internal.h`
- [x] `src/iap_local_test.cpp`
- [x] `src/iap_test.cpp`
- [x] `src/layout_test.cpp`
- [x] `src/log.cpp`
- [x] `src/log_android.cpp`
- [x] `src/log_apple.mm`
- [x] `src/long_press.cpp`
- [x] `src/long_press_test.cpp`
- [x] `src/main_test.cpp`
- [x] `src/manifest.cpp`
- [x] `src/manifest_test.cpp`
- [x] `src/metrics.cpp`
- [x] `src/metrics_test.cpp`
- [x] `src/png.cpp`
- [x] `src/png_test.cpp`
- [x] `src/render/AccelSynth.h`
- [x] `src/render/DirectRenderHost.h`
- [x] `src/render/DirectRenderHost.mm`
- [x] `src/render/LifecycleInject.h`
- [x] `src/render/RefreshRateBoost_android.cpp`
- [x] `src/render/RefreshRateBoost_apple.mm`
- [x] `src/render/RefreshRateBoost_desktop.cpp`
- [x] `src/render/RefreshRateBoost_test.cpp`
- [x] `src/render/RefreshRateBoost_web.cpp`
- [x] `src/render/RenderOnDemand.h`
- [x] `src/render/ScreenshotBridge.h`
- [x] `src/render/SensorControl.cpp`
- [x] `src/render/SensorControl.h`
- [x] `src/render/SensorControl_test.cpp`
- [x] `src/render/SokolBackendGLES_android.c`
- [x] `src/render/SokolBackendVK_android.c`
- [x] `src/render/ge_vk_loader.h`
- [x] `src/render/shaders/ge_debug.glsl`
- [x] `src/render/shaders/ge_hint.glsl`
- [x] `src/render/shaders/ge_solid.glsl`
- [x] `src/render/shaders/ge_sprite.glsl`
- [x] `src/render_on_demand_test.cpp`
- [x] `src/sdl_input.cpp`
- [x] `src/sdl_input_test.cpp`
- [x] `src/solid.cpp`
- [x] `src/sprite.cpp`
- [x] `src/sprite_internal.h`
- [x] `src/sprite_test.cpp`
- [x] `src/svg.cpp`
- [x] `src/svg_test.cpp`
- [x] `src/text.cpp`
- [x] `src/text_test.cpp`
- [x] `src/texture_load.cpp`
- [x] `src/texture_load_test.cpp`
- [x] `src/tilepack_load.cpp`
- [x] `src/tilepack_load_test.cpp`
- [x] `src/transform_test.cpp`
- [x] `src/wire_input_test.cpp`
- [x] `tools/AudioPlayer.cpp`
- [x] `tools/AudioPlayer.h`
- [x] `tools/TilePackWriter.cpp`
- [x] `tools/TilePackWriter.h`
- [x] `tools/android-ndk.sh`
- [x] `tools/android-template/.gitignore`
- [x] `tools/android-template/app/build.gradle.in`
- [x] `tools/android-template/app/src/main/AndroidManifest.xml.in`
- [x] `tools/android-template/app/src/main/cpp/CMakeLists.txt.in`
- [x] `tools/android-template/app/src/main/res/values/strings.xml.in`
- [x] `tools/android-template/build.gradle`
- [x] `tools/android-template/gradle.properties`
- [x] `tools/android-template/gradle/wrapper/gradle-wrapper.properties`
- [x] `tools/android-template/gradlew`
- [x] `tools/android-template/gradlew.bat`
- [x] `tools/android-template/settings.gradle`
- [x] `tools/android-upload-keychain.sh`
- [x] `tools/android-with-upload-key.sh`
- [x] `tools/check-ios-orientation-path.py`
- [x] `tools/check-ledger-parity.sh`
- [x] `tools/check-release-surface.sh`
- [x] `tools/depgraph.py`
- [x] `tools/ensure-prebuilt.sh`
- [x] `tools/ensure-sdl.sh`
- [x] `tools/ge-sources.mk`
- [x] `tools/generate-android-upload-keystore.sh`
- [x] `tools/icon-gen.cpp`
- [x] `tools/imgdiff.cpp`
- [x] `tools/init-android.sh`
- [x] `tools/init-ios.sh`
- [x] `tools/ios-build/build_project.rb`
- [x] `tools/ios-build/test_build_project.rb`
- [x] `tools/ios-register-devices.sh`
- [x] `tools/ios-template/Info.plist.in`
- [x] `tools/ios-template/project.rb.in`
- [x] `tools/land-ledger.sh`
- [x] `tools/lift-headers.sh`
- [x] `tools/macos/build-deps.sh`
- [x] `tools/matrix-cell.sh`
- [x] `tools/matrix-test.sh`
- [x] `tools/patch-dawn.py`
- [x] `tools/player_orientation.h`
- [x] `tools/player_orientation_ios.mm`
- [x] `tools/player_orientation_stub.cpp`
- [x] `tools/prebuild.sh`
- [x] `tools/rebuild-sdl-prebuilts.sh`
- [x] `tools/render-on-demand-check.sh`
- [x] `tools/ship/build.sh`
- [x] `tools/ship/manifest.sh`
- [x] `tools/ship/preflight.sh`
- [x] `tools/ship/release.sh`
- [x] `tools/ship/worktree.sh`
- [x] `tools/smoke-test.sh`
- [x] `tools/sokol-dispatch/gen.py`
- [x] `tools/sokol-dispatch/nullsafe_test.c`
- [x] `tools/spyder-pool.yaml`
- [x] `tools/test-android-ndk.sh`
- [x] `tools/test_verify_cook.py`
- [x] `tools/test_verify_manifest.py`
- [x] `tools/test_verify_prebuilds.py`
- [x] `tools/texenc.cpp`
- [x] `tools/texpack.cpp`
- [x] `tools/verify-cook.py`
- [x] `tools/verify-manifest.py`
- [x] `tools/verify-prebuilds.py`
- [x] `tools/visual-regression-baselines/README.md`
- [x] `tools/visual-regression.sh`
- [x] `tools/vkprobe/build-cli.sh`
- [x] `tools/vkprobe/ge_vkprobe.c`
- [x] `tools/vkprobe/ge_vkprobe.h`
- [x] `tools/web-template/CMakeLists.txt`
- [x] `tools/web-template/pre.js`
- [x] `tools/web-template/shell.html`
- [x] `tools/wire-icons.py`
- [x] `tools/write-manifest.py`

## Findings

### A missing image baseline is a pass

**Severity: high.** `make check` is the recorded end-to-end gate (24 cells). A cell can go green when the picture was never compared.

**Where (by reading).** `tools/matrix-cell.sh` `check_or_capture_ref` treats a missing ref as success (lines 665-668):

```
if [[ ! -f "$ref" ]]; then
    pass_check "$subcheck" "no ref (run --capture-refs to establish baseline)"
    return 0
fi
```

`tools/visual-regression.sh` does the same for the spyder baseline corpus, which is not in the repo (`~/.spyder/visualdiff/`, not `git ls-files`):

- lines 54-58: `spyder` absent → warn, `return 0`.
- lines 125-128: `spyder diff` exit 10 (no baseline) → warn, `return 0`.

`warn_check` (`tools/matrix-cell.sh` 448-455) appends the name to `SUBCHECKS_PASSED`. The cell summary then exits 0 when `SUBCHECKS_FAILED` is empty.

Desktop cold launch (`cold_launch_desktop`, about 1263-1286) does fail on a missing binary, an immediate exit, or an empty screenshot, and only then calls `check_or_capture_ref`. Committed refs under `sample/tiltbuggy/test/refs/` can still fail a desktop cell when a window shot exists and mismatches. The visual-regression cells and any cell whose ref file is absent do not have that backstop. `--capture-refs` copies the shot over the ref and passes. `shot_window_by_pid` (about 644-647) falls back to a full-screen `screencapture` when the window is not found, so a blessed ref can be the wrong image.

**Smallest honest change.** Fail when the corpus is absent. Do not record a skipped comparison as passed.

```bash
# tools/matrix-cell.sh check_or_capture_ref
if [[ ! -f "$ref" ]]; then
    fail_check "missing ref $ref"
    return 1
fi
```

```bash
# tools/visual-regression.sh — both early returns
echo "FAIL: visual baseline unavailable ($reason)"
return 1
```

The older driver `tools/matrix-test.sh` records the same hole as `SKIP` rather than `PASS`, and the summary exits 0 whenever no cell is `FAIL` (lines 720-736). A missing ref is `record SKIP` at 268-269, 332-333, 402-403, 523-524, 597-598, and 676-677. `make check` does not run that script: `Module.mk` 1142-1143 points both `check` and `matrix-test` at `cell.*`, which is `matrix-cell.sh`. Running the script by the usage in its own header still exits 0 with an empty `test/refs/`.

Confirm, unrun: `make -C sample/tiltbuggy cell.ios-sim-tablet-dist` with `~/.spyder/visualdiff/ge-tiltbuggy/` empty, and the same cell after deleting one file in `sample/tiltbuggy/test/refs/`. `tools/matrix-test.sh --cells desktop-dist` with that ref deleted must also exit non-zero.

### A broken magenta detector reports zero magenta

**Severity: high.** The Android startup-flash cell exists to catch a magenta frame. Tool failure is scored as a clean screen.

**Where (by reading).** `check_startup_flash_ios` (line 1083) fails when the video is empty (1110-1112) or when no frames extract (1120-1122), and it fails closed when `ffmpeg` or `convert` is missing (1089-1095). `check_startup_flash_android` (line 1160) does not:

- lines 1199-1201: empty `screenrecord` pull → `warn_check`, `return 0`.
- lines 1209-1211: zero extracted frames → `warn_check`, `return 0`. `ffmpeg ... || true` at 1204 means an extract failure takes this path.
- lines 1217-1232 and the iOS twin at 1128-1143: `except Exception: print('0.0')`, and the shell does `pct=$(...) || pct="0.0"`. A broken `convert`, a timeout, or a traceback scores as 0% magenta, which is under the `> 5` fail line (1146, 1235).
- line 1187: `am start ... || true` ignores a failed launch. The iOS twin is line 1105 (`simctl launch ... || true`). A failed launch with a non-empty recording of the previous screen can pass.

**Smallest honest change.**

```bash
# check_startup_flash_android, replacing lines 1199-1211
if [[ ! -s "$video_local" ]]; then
    fail_check "$subcheck" "video capture empty"
    return 1
fi
ffmpeg -y -i "$video_local" -vf fps=10 "$out_dir/frame_%04d.png" >/dev/null 2>&1 \
    || { fail_check "$subcheck" "ffmpeg extract failed"; return 1; }
```

```python
# both samplers: replace `print('0.0')` in the except
print("ERR", file=sys.stderr)
sys.exit(1)
```

```bash
pct=$(python3 - "$f" <<'PY'
...
PY
) || { fail_check "$subcheck" "magenta sampler failed on $f"; return 1; }
```

Confirm, unrun: point `convert` at a missing binary and run the android-emu cell; it must exit non-zero rather than print a pass.

### The standing gate does not run the hermetic render goldens, and CI does not run the unit suite

**Severity: high.** A wrong frame or a red doctest can ship past every automated path that GitHub runs. The local gate can still fail, so this is a missing gate, not a test that cannot fail.

**Where (by reading).**

- `Makefile` 59-60: `bullseye` depends on ruby-test, python-test, dispatch-null-safety-test, release-surface-test, ndk-discovery-test, unit-test, and (line 121) ledger-check. It does not depend on `render-test`.
- `Makefile` 55-57 states CI is not the home of `unit-test`. There is no `.github/workflows/ci.yml`. `.github/workflows/verify-prebuilds.yml` (full file) runs only `tools/verify-prebuilds.py`: on a pull request only when the listed paths change, and on every push to master. `.github/workflows/release.yml` (full file) sets `if: false` on the Android job (line 53) and the iOS job (line 127). A tag push skips both, and GitHub records the workflow as success. The Android sign step (97-99) is `echo "Signing step — configure keystore secret + sign_aab action"`, which exits 0.
- `sample/tiltbuggy/fixtures/render.mk`: `render-test` diffs renders against committed goldens and ends with `[ $$ok = 1 ]`. `update-render-goldens` is a separate target, so the check run does not rewrite its own corpus. The sample Makefile includes this fragment. Nothing in `Makefile` or `Module.mk` `ge/CELLS` lists `render-test` as a prerequisite of `check` or `bullseye`.
- `scripts/t156-oracle` and `scripts/t163-oracle` are manual drivers (they expect a built tiltbuggy and a spyder player). No Makefile or workflow target names them.

**Smallest honest change.** Add the golden loop to the local gate that `/cv` already runs:

```make
bullseye: ruby-test python-test dispatch-null-safety-test release-surface-test ndk-discovery-test \
          unit-test render-test

render-test:
	$(MAKE) -C sample/tiltbuggy render-test
```

A GitHub `unit-test` job is a larger change (macOS runner, SDL cook). The local prerequisite is the change that matches how this repo says it gates.

Confirm, unrun: `make -C sample/tiltbuggy render-test` and `rg -n 'render-test|unit-test' .github/workflows`.

### Android local IAP tests assert a copy of the remap

**Severity: high.** A wrong SKU in the shipping Android local store stays green.

**Where (by reading).** `src/iap_local_test.cpp` 45-51 defines `resolveAndroidLocalSku`. Cases at 57-95 call that helper only. Production is `AndroidLocalStore::setCatalogue` in `src/iap_android.cpp` 386-399, which rewrites catalogue entries before the billing client sees them. `iap_android.cpp` is not in the desktop unit-test link, and nothing in the test includes it. Line 180 is `CHECK(true)` under the title that a missing StoreKit file is documented. A bundled `StoreKit.storekit` selects stub, not local (`src/iap.cpp` 145-146, comment at 134-144). Explicit `GE_IAP_MODE=local` with the file missing, or with `SKTestSession` failing, logs and uses production StoreKit (`src/iap_apple_local.swift` 75-91, `src/iap_apple.mm` 273-276). The comment above the stub-store cases says the process store consults `GE_IAP_MODE` once, so those cases exercise the stub, which `src/iap_test.cpp` already owns.

**Smallest honest change.** Move the remap into a function both the Android store and the test compile, delete the test-local copy, and drop the placeholder:

```cpp
// include/ge/iap_local_sku.h  (header-only, no JNI)
inline void applyAndroidLocalSku(iap::Product& p) {
    if (p.sku && !p.sku->android.empty() &&
            p.sku->android.rfind("android.test.", 0) == 0) {
        return;  // explicit android.test.* override, iap_android.cpp 392-394
    }
    if (!p.sku) p.sku = iap::SkuMapping{};
    p.sku->android = "android.test.purchased";  // iap_android.cpp 397-398
}
```

`AndroidLocalStore::setCatalogue` calls `applyAndroidLocalSku` inside its loop. The test calls the same function and deletes `resolveAndroidLocalSku`. Delete the `CHECK(true)` case at line 177, or replace it with a call that would fail if the storekit-missing path started returning products. Do not leave a case whose body is `CHECK(true)`.

### The build-manifest tests assert a second parser

**Severity: high.** The test file says it tests `ge::readBuildManifest`. It tests a function written in the test.

**Where (by reading).** `src/manifest_test.cpp` 16-19: "Inline the extractor logic (same code as manifest.cpp)" and "Any divergence here would be caught by the integration test that calls `ge::readBuildManifest()` in a real build." The copy is `extractStringField` at line 23 and `parseManifest` at line 45. Every `TEST_CASE` calls the copy. `src/manifest.cpp` 27-104 holds the real `extractStringField` / `parseManifest`, both in an anonymous namespace. `readBuildManifest` is at line 108. A repo search for `readBuildManifest` hits the header, the definition, and the comment in the test. There is no integration test.

Changing the production needle, the escape rule, or the required-field check does not fail `make unit-test`.

**Smallest honest change.** Give the parser a linkage the test can call, and delete the copy:

```cpp
// src/manifest.cpp — drop the anonymous namespace around parseManifest
namespace ge {
std::optional<BuildManifest> parseBuildManifestJson(const std::string& json);
}

// src/manifest_test.cpp
auto m = ge::parseBuildManifestJson(kGoodManifest);
REQUIRE(m.has_value());
CHECK(m->tag == "v0.31.0");
```

`readBuildManifest()`'s file lookup (`readManifestJson`, lines 62-83) is still untested after that change. Say so in the test comment; do not claim an integration test that does not exist.

### SensorControl's test never runs in a gate

**Severity: high.** The file is a test in name only. `assert` also disappears under `NDEBUG`.

**Where (by reading).** `src/render/SensorControl_test.cpp` is a `main()` that `assert`s and returns 0. `Module.mk` `ge/TEST_SRC` (lines 275-322) does not list it. `rg SensorControl_test Makefile Module.mk .github` finds nothing. `src/appchannel_scoping_test.cpp` includes `SensorControl.h` and calls `resetSensorControl` (about line 455), so some reset behaviour is in the doctest binary. The standalone file is not.

**Smallest honest change.**

```cpp
TEST_CASE("SensorControl rate limit") {
    // replace assert(...) with CHECK(...) / REQUIRE(...)
}
```

```make
# Module.mk ge/TEST_SRC
	$(ge)/src/render/SensorControl_test.cpp \
```

Confirm, unrun: `rg SensorControl_test Module.mk`.

### The cook verifier's tests are not in python-test

**Severity: medium.** `verify-cook.py` is what the iOS and Android link gates call. Its unit tests are real and unused.

**Where (by reading).** `tools/test_verify_cook.py` subprocesses `tools/verify-cook.py` for a good cook, a missing cook, a hash mismatch, and an orphan archive (return code 1, `libextra.a` in stderr). `Makefile` 80-82 runs only `test_verify_manifest.py` and `test_verify_prebuilds.py`. `tools/verify-cook.py` returns 0 only when the error list is empty. `tools/ensure-prebuilt.sh` (about 73-122) recooks when verify-manifest or verify-cook fails, then verifies again. A stale tree does not fail the consumer build if the recook succeeds. `GE_SKIP_ENSURE_PREBUILT=1` (`Module.mk` about 693-699) is a documented opt-out, not a silent skip.

**Smallest honest change.**

```make
python-test:
	@python3 tools/test_verify_manifest.py
	@python3 tools/test_verify_prebuilds.py
	@python3 tools/test_verify_cook.py
```

### Text tests pass when the font is missing

**Severity: medium.** On a machine with no resolvable system font, the raster cases return before any `CHECK`. Doctest records them as passed.

**Where (by reading).** `src/text_test.cpp` returns with no `FAIL` at lines 22, 48, 52, 74, 85, 93, 102, 120, and 161 after `resolveFont` fails. The empty-font case (about 65-68) always runs and checks a null result. When a font does resolve, the pixel and face-reuse cases have real checks.

**Smallest honest change.**

```cpp
auto font = ge::resolveFont("system:sans-serif");
if (!font) FAIL("resolveFont(system:sans-serif) unavailable");
```

Better: commit a tiny fixture TTF and resolve that path, so the case cannot pass vacuously and does not depend on the host font set.

### PNG premultiply tests reimplement the formula

**Severity: medium.** The production function can change and the tests stay green. The file comment says the GPU path is covered above. It is not.

**Where (by reading).** `src/png.cpp` 30-42 defines `premultiplyRgba8InPlace` in an anonymous namespace: `(c * a + 127) / 255`. The only call is `imageFromSurface` line 67, which then fills an `sg_image_desc`. `src/png_test.cpp` 26-28 defines a local `premul` and the cases at 32-64 and 111-118 apply it to pixels the test loaded with `IMG_Load_IO` + `SDL_ConvertSurface`. `loadImage` is called only for a missing file (131-134). `imageFromSurface` is called only with `nullptr` (140-143). The comment at 145-151 says sokol is not initialised and the premul path is covered above.

**Smallest honest change.** Expose the function to the test and call it:

```cpp
// png.cpp: take premultiplyRgba8InPlace out of the anonymous namespace
namespace ge { void premultiplyRgba8InPlace(SDL_Surface* surface); }

// png_test.cpp, after SDL_ConvertSurface to RGBA32
ge::premultiplyRgba8InPlace(rgba);
CHECK(px[0] == expectedR);
```

Delete the local `premul`. GPU upload remains untested; the comment should say that.

### Named reconnect cells record a pass without reconnecting

**Severity: medium.** The cell name says reconnect. The sub-check does not attempt one.

**Where (by reading).** `tools/matrix-cell.sh` about 2247 and 2369: physical player cells call `warn_check "reconnect"` and do not run the reconnect sequence used by the sim cells. `warn_check` counts as passed. `|| true` after other `check_*` calls does not swallow a recorded failure: `fail_check` still fills `SUBCHECKS_FAILED`, and the script exits 1 at about 2540-2550 when that array is non-empty. The `|| true` only keeps `set -e` from aborting mid-cell. That pattern is not, by itself, a finding.

**Smallest honest change.** Delete the `warn_check "reconnect"` lines until the physical cells run the same reconnect function as the sim cells. Do not leave a passed sub-check with no body.

### NULL-safety covers two of the dispatch forwarders

**Severity: medium.** The gate's comment says teardown forwarders must be NULL-safe. The generated shim NULL-checks two functions. The test calls those two. A later crash in any other unbound `sg_*` stays invisible to this gate.

**Where (by reading).** `tools/sokol-dispatch/generated/ge_sokol_dispatch.c` (generated, not a checklist row): `sg_shutdown` and `sg_isvalid` test `g_ge_sg_api` (about lines 8-9). `sg_setup` and the other forwarders call through the table with no test. `tools/sokol-dispatch/nullsafe_test.c` calls only `sg_isvalid` and `sg_shutdown`. `Makefile` 84-95 builds that pair and runs it. The test can fail if those two regress. It cannot fail if `sg_destroy_image` or `sg_make_shader` starts dereferencing null, because it never calls them.

**Smallest honest change.** In `tools/sokol-dispatch/gen.py`, emit `if (!g_ge_sg_api) return <zero>;` for every forwarder that has a failure return, and extend `nullsafe_test.c` to call `sg_destroy_image`, `sg_end_pass`, and `sg_commit` on a null table. This audit did not read `gen.py` in full; the paste belongs there, not as a hand edit of the generated `.c`.

### Release-surface size bands are executor-owned, and a failed nm can look like zero channel symbols

**Severity: medium.** The symbol check is the real needle. The size check is a threshold the script author picked. An `nm` failure on the release object can satisfy it.

**Where (by reading).** `tools/check-release-surface.sh` 55-60 fails if the debug object is under 100000 bytes or the release object is over 50000. Lines 51-52:

```
DBG_CH=$(nm "$OUT/appchannel-debug.o" 2>/dev/null | grep -c 'appchannel.*Channel' || true)
REL_CH=$(nm "$OUT/appchannel-release.o" 2>/dev/null | grep -c 'appchannel.*Channel' || true)
```

`grep -c` exits 1 when the count is 0, so `|| true` is required for a genuinely empty release object. It also hides a failed `nm`: stderr is discarded, `grep -c` counts nothing, prints 0, and `|| true` succeeds. Line 64 then sees `REL_CH -gt 0` as false. If the debug `nm` still works, `DBG_CH -lt 1` (line 61) does not fire, and the release object passes with zero symbols whether or not `nm` read it. The sample scan (78-82) has the same shape under `pipefail`: `nm -gU "$SAMPLE_BIN"` discards stderr, and a failed `nm` makes the `if` false, so the script prints PASS for "no defined ServerSession/VideoEncoder/runServer symbols". The `GE_SERVER_BUILD` grep at 85-87 can still fail.

**Smallest honest change.**

```bash
if ! nm "$OUT/appchannel-release.o" >"$OUT/rel.nm" 2>"$OUT/rel.nm.err"; then
    cat "$OUT/rel.nm.err" >&2
    fail "nm failed on appchannel-release.o"
fi
REL_CH=$(grep -c 'appchannel.*Channel' "$OUT/rel.nm" || true)
```

Keep the same shape for the debug object. Drop the 100000/50000 bands, or treat them as a compile-sanity check only and say so: the symbol counts are the needle.

### Two weak assertions inside otherwise real cases

**Severity: low.** Each case can still fail for another reason. They are recorded so they are not mistaken for the load-bearing check.

- `src/DampedRotation_test.cpp` 63-76, "drag sequence is deterministic": two objects receive the same `applyDrag` calls and are compared to each other. A wrong but deterministic formula stays green. The 12 rad/s case at 122-131 is the absolute pin.
- `src/sprite_test.cpp` 239-245: four `static_assert`s plus `CHECK(true)`. The static asserts fail the build. `CHECK(true)` does not. The rest of the file, now read in full, pins quad corners, UVs, and `planSpriteRun` chunk sums. The header comment (lines 14-16) says plan coverage equals render coverage. `drawRun` is not called. The T135 cases use `fakeSprite` and `ge::detail::spriteReleaseCount()` without a live sokol context (comment about 230-237).
- `src/layout_test.cpp` 20-21 compares two `gridY` differences to each other. The same case pins absolute positions.
- `src/transform_test.cpp` 108-116 compares `frameCentered` to `frame(Rect::centered)`. A shared wrong origin stays green. The corner cases at 118-137 pin absolute points.
- `src/Rect_test.cpp` 106-107 uses `if (r) CHECK(true); else CHECK(false);`. The else can fail, and lines 98-103 already pin the cast. Not a finding. File now read in full. The fit/fill cases pin absolute rects (`Rect{256, 0, 512, 768}` at 310).

**Smallest honest change for the deterministic case:**

```cpp
CHECK(a.orientation().z == doctest::Approx(expectedZ).epsilon(1e-4));
```

with `expectedZ` computed once outside the test (or frozen from a known quaternion), not by a second `DampedRotation`.

### The log-push test round-trips a message it wrote itself

**Severity: medium.** The comment says this guards the regression where spyder ignored a field named `timestamp`. Renaming the production field back to `timestamp` does not fail the test.

**Where (by reading).** `src/appchannel_test.cpp` 160-178 builds a `json` object with keys `ts`, `level`, `subsystem`, `format`, wraps it as `{method, params}`, and checks `json::from_msgpack(json::to_msgpack(push))`. No call enters `AppChannelLogSink`. Production is `src/log.cpp` 84-89: `ge::appchannel::push("log", json{{"ts", ...}, ...})` inside `sink_it_`. The other cases in this file call `buildSliceDescriptors` / `buildHitTargetsPayload` / `buildMethodDescriptors` and can fail.

**Smallest honest change.**

```cpp
nlohmann::json pushed;
// test-only sink, or a hook on ge::appchannel::push
auto prev = ge::appchannel::testing::setPushHook([&](std::string_view method, const nlohmann::json& params) {
    if (method == "log") pushed = params;
});
ge::log::install("ge");
SPDLOG_INFO("hello world");
REQUIRE(pushed.is_object());
CHECK(pushed.contains("ts"));
CHECK_FALSE(pushed.contains("timestamp"));
CHECK(pushed["format"] == "hello world");
```

If `push` has no test hook, add one that the NDEBUG-stripped sink still reaches in the debug unit-test build, and delete the hand-built `params` object. Do not keep a round trip of a literal as the guard.

### An unparseable AccelSynth sample is a pass

**Severity: medium.** The sim cell exists to prove the autodrive emitted a non-zero gx. A line that does not match the parser is scored as passed.

**Where (by reading).** `tools/matrix-cell.sh` `check_accelsynth_ios_sim` fails when the "synthesis enabled" line is missing (1545-1547) and when no emit line exists (1553-1555). Lines 1561-1563:

```
if [[ -z "$gx" ]]; then
    warn_check "$subcheck" "could not parse gx from emit line: $sample_line"
    return 0
fi
```

`warn_check` appends the name to `SUBCHECKS_PASSED`. A log format change (`g=` without a comma, a unit suffix, a wrapped line) makes `sed` print nothing, and the cell goes green without the zero-gx fail at 1566-1568. Launch itself is `simctl launch ... || true` (1528-1529); a failed launch still fails the grep checks above, so that `|| true` is not the hole.

**Smallest honest change.**

```bash
if [[ -z "$gx" ]]; then
    fail_check "$subcheck" "could not parse gx from emit line: $sample_line"
    return 1
fi
```

Confirm, unrun: feed `check_accelsynth_ios_sim` a log whose emit line is `AccelSynth: emit g=2.54` (no parenthesis) and require a non-zero cell exit.

### A rotation round-trip passes when nothing rotated

**Severity: medium.** The sub-check name says the app survived portrait, landscape, and portrait. The body never reads the orientation, and a failed rotate command is ignored.

**Where (by reading).** `check_rotation_ios_sim` (`tools/matrix-cell.sh` 1642-1665) sends Cmd-Left / Cmd-Right through `osascript ... || true` and then only calls `ios_sim_is_running`. `check_rotation_android_emu` (1668-1695) runs `settings put system user_rotation` with `|| true` and then only calls `android_is_running`. An app that ignores rotation, a Simulator that did not receive the keystroke, and an `adb` that rejected `settings put` all take `pass_check` ("app survived portrait→landscape…").

**Smallest honest change.** Fail the `settings` / `osascript` command, then read the orientation back:

```bash
adb -s "$serial" shell settings put system user_rotation 1 \
    || { fail_check "$subcheck" "user_rotation 1 failed"; return 1; }
rot=$(adb -s "$serial" shell settings get system user_rotation | tr -d '\r')
[[ "$rot" == "1" ]] || { fail_check "$subcheck" "rotation stayed $rot"; return 1; }
```

On the sim, query `simctl status_bar` or the app's own orientation log after the keystroke, and fail when it still names the launch orientation. Do not `|| true` the command that is supposed to rotate.

Confirm, unrun: `adb shell settings put system user_rotation 1` against a device that rejects the write; the cell must exit 1.

### The Present "round-trip" never compares pixels

**Severity: medium.** The case is named as an LZ4 round-trip of a solid-red frame. A decoder that returns the right width and a cache entry of the wrong bytes stays green.

**Where (by reading).** `src/CmdStream_test.cpp` 232-303 builds a 32×32 BGRA buffer with R=255. The visitor (259-276) reads width, height, format, encoding, raw size, and hash, then discards all of them except width, height, and `c.ok`. After `decode`, the checks are `out.w`, `out.h`, `playerCache.size() == 1`, and that the warm payload is a `BlobRef` smaller than the cold payload. Nothing loads the cached blob and compares it to `px`. `skipVisit` for `Op::Present` (81-89) likewise discards the hash. The other cmdstream cases pin opcode presence and byte budgets (`avgWarm < 2048`, `payload.size() < flat / 8`). Those budgets can fail if a recipe inflates. They do not pin the decompressed image.

**Smallest honest change.** After the cold decode, fetch the one cache entry and compare:

```cpp
auto* blob = playerCache.get(/* hash recorded by the visitor */);
REQUIRE(blob);
REQUIRE(blob->size() == px.size());
CHECK(std::memcmp(blob->data(), px.data(), px.size()) == 0);
```

Record the hash in `Out` instead of `(void)h`. Keep the warm-ref size checks; they answer a different question.

### The SVG gap hit accepts either button

**Severity: medium.** The case is the fingertip-tolerance rule (a point in the gap selects the nearer element). Either answer passes.

**Where (by reading).** `src/svg_test.cpp` 108-121 places the probe at (7, 4), in the gap between `left` (x 0–6) and `right` (x 10–16), with radius 3. The comment says the ring is walked east-first, so `right` wins, then:

```cpp
CHECK((id == "left" || id == "right"));
```

Swapping the walk order, always returning the first element in document order, or picking the farther button does not fail. The centre-hit case at 97-106 pins `id == "left"` for a point that is inside one rect, so that case is honest. The "centre preferred over ring" case (146-157) uses one rect that covers both the centre and the ring, so it cannot tell which sample won. `registerSvgFontFace` returns false on an empty path (`src/svg.cpp` 132-135); the measure cases `REQUIRE` that, so a missing system font fails them rather than returning early. The `<text>` ink floor (`inkPixels > 20`, line 190) also fails on a blank raster. Those are not this finding.

**Smallest honest change.**

```cpp
CHECK(el.getAttribute("id") == "right");  // east sample at radius 3 hits x=10 first
```

Add a second probe at (9, 4) with radius 3 whose nearer element is `left` (west sample at x=6), and require `id == "left"`. Delete the `||` .

### Built-in hint playback compared with itself

**Severity: low.** One case cannot fail unless `Player(Kind)` and `Player(Clip)` diverge. They are the same clip.

**Where (by reading).** `src/hint_test.cpp` 438-461 builds `Clip clip = makeClip(kind, params)`, then `Player viaKind(kind, params)` and `Player viaClip(clip, params)`, and checks the tag sequences match. `Player::Player(Kind)` (`src/hint.cpp` 306-307) stores `clip_(makeClip(kind, params))`. Playing that clip twice yields the same tags for any `makeClip`, including a wrong one. The named cases above it (tap = contact then release, long-press hold, swipe apex between, pinch distance grows) are absolute and can fail. The first case in the file (47-66) compares fired tags to `clip.tags` from the player’s own clip; that one fails if `update` drops a tag, so it is a real playback check.

**Smallest honest change.** Delete the Kind-vs-clip loop, or assert each kind’s tag list as literals:

```cpp
CHECK(tagsKind == std::vector<std::string>{tag::contact, tag::release});  // Tap
```

Do not construct the expected list with `makeClip`.

### A judge confirms when any line says CONFIRMED

**Severity: medium.** `scripts/judge` is the convention that a target is achieved only after an independent verdict. The exit code looks for a string anywhere in the file, including a line the model copied from the prompt while refusing the target.

**Where (by reading).** `scripts/judge` 111-116:

```
if grep -q '^VERDICT: CONFIRMED$' "$outfile"; then
    echo "judge: ${id} CONFIRMED — commit ${outfile} with the achieve" >&2
    exit 0
fi
```

The prompt (88-93) tells the model to print `VERDICT: CONFIRMED` only when every criterion is confirmed, and `VERDICT: REFUTED` otherwise. Both strings are in the prompt. `grep -q` succeeds on the first matching line. A reply that restates the format and then ends `VERDICT: REFUTED` still exits 0. The script is `#!/bin/sh` with `set -eu` and no `pipefail`, so `claude -p ... | tee` (108-109) also keeps a failing `claude` from failing the script; the grep is then the only check. Nothing in `Makefile` runs `scripts/judge`. `make bullseye` does not call it.

**Smallest honest change.**

```sh
verdict=$(grep '^VERDICT: ' "$outfile" | tail -n 1)
if [ "$verdict" = "VERDICT: CONFIRMED" ]; then
    exit 0
fi
exit 1
```

Refuse the file when `VERDICT: REFUTED` or `UNVERIFIABLE` appears after that line. Add `set -o pipefail` and fail when `claude` exits non-zero.

Confirm, unrun: `printf 'VERDICT: CONFIRMED\nVERDICT: REFUTED\n' > verdicts/T0/x.md` through the same grep; the current script exits 0.

### A torn per-session trace can drop the sample that would fail

**Severity: medium.** `scripts/t163-oracle` is the only check that two glasses got two worlds. It skips every JSON line it cannot parse, with no cap.

**Where (by reading).** `scripts/t163-oracle` 104-118. `json.JSONDecodeError` hits `continue`. There is no torn counter. A trace with no parseable lines fails closed: `dominant_gx` stays 0 (134), `opposite_worlds` is false (142), and `len(traces) != 2` fails (123). A trace that loses the lines that were the wrong sign, or the short world's last timestamp, can still show two children, opposite dominant gx (`< -2` and `> 2`), three sensor events, and a survivor gap over 2000 ms (142-151). `wait "$PB" || true` (93) ignores the player exit code; the Python `sys.exit` is the verdict (162, 165). The script is not a `make` target. `scripts/t156-oracle` 172 caps the same tear at two lines (`assert torn <= 2`). This one does not.

**Smallest honest change.** Count decode failures and fail above the same cap:

```python
except json.JSONDecodeError:
    torn += 1
    continue
# after the loop
if torn > 2:
    raise SystemExit(f"{path}: {torn} unparseable lines")
```

Confirm, unrun: a two-trace fixture whose opposite-sign lines are not valid JSON, with three remaining in-range samples, must exit 1.

### Direct and stream peaks are compared to each other

**Severity: low.** `scripts/t156-oracle` can fail. The magnitude checks cannot see a bug that both hosts share.

**Where (by reading).** Host launches use `|| true` (`run_direct` line 101, player line 119). A missing trace then raises inside `load` (153-173), the Python exits non-zero, and the script exits `$rc` (324). That `|| true` is not a pass. For `shift` and `finger`, `plateaus_equal` (226) and `peaks_within_2pct` (229-231) compare the two traces. Both peaks at 0 satisfy `<= PEAK_TOL * max(peak, 1e-9)`. Both peaks at the same wrong value do too. `ease_returns_to_zero` (`abs < 0.15`, 239), both `no_reversal` checks (234-235), armstate (267), emit latency (287, missing trace sets `emit_latency_ok = False`), and gesture latency (303) are absolute and can fail. The `accel` scenario compares deduped sequences to each other (217), not to the scripted `(-3.0, 0.5)`, `(-1.0, 0.2)`, `(0.0, 0.0)` at lines 68-76. `stream_peak_tilt < 1e-6` (222) is absolute. The script is not a `make` prerequisite (Makefile `bullseye` at 59-60 and 121).

**Smallest honest change.** Pin the accel sequence to the script, and pin a minimum peak for the drag holds:

```python
r["sequence_matches_script"] = a == [(-3.0, 0.5), (-1.0, 0.2), (0.0, 0.0)]
ok = ok and r["sequence_matches_script"]
# shift/finger:
ok = ok and r["direct_peak_gx"] > 0.5 and r["stream_peak_gx"] > 0.5
```

Keep the 2% cross-check. It answers drift, not magnitude.

### Smoke probes that did not run are passes, and warnings do not fail

**Severity: medium.** `tools/smoke-test.sh` is what an agent runs before asking whether a device is drawing. Several branches record success when the probe returned nothing, and the summary exits 0 whenever `FAIL` is 0 (455-468). `WARN` is printed and ignored.

**Where (by reading).** Full file, 469 lines.

- `spyder resolve` for any exit other than 0, 10, 11, or 12 takes `pass "Device selector set: $DEVICE"` (236-242).
- Deploy exit 0 with an empty pid still takes `pass "App deployed and launched"` (271-278). The header says the deploy verifies the pid.
- `spyder list-apps` for any other exit takes `warn` (317-319), which does not increment `FAIL`. A foreground app that is not the bundle is also a warning (329-332). `device-state` failing is an `info` skip (337-338).
- Log retrieval exits 10, 11, and 12 skip the log check (409-412). Any other non-zero exit scans `~/Library/Logs/DiagnosticReports` and, when that directory has no recent file, takes `pass "No recent crash reports"` (413-426).
- When the log command exits 0, a `jq` failure is `|| true`, `errors` is empty, and the script takes `pass "No recent errors in device logs"` (397-407). A renamed level field looks like a clean log.

The stream-relay check fails on an empty server list (126-128). The player-connection check fails when no session appears before the timeout (370). Those two can still fail the script. They do not name the bundle, so a session that was already up satisfies them after the device probes above were warnings.

**Smallest honest change.** Count a probe that did not return data as a failure, and fail the script on warnings that mean "I did not look":

```bash
*) fail "spyder resolve '$DEVICE' exited $rc" ;;
```

```bash
*) fail "Could not list apps (spyder exit $rc)" ;;
```

```bash
errors=$(echo "$log_out" | jq -e -r \
    '[.[] | select(.level? and (.level | test("error|fatal|crash"; "i")))] | .[-5:] | .[].message') \
    || { fail "device log JSON could not be read"; return; }
```

```bash
if [[ $WARN -gt 0 ]]; then
    exit 1
fi
```

Do not `pass` a deploy whose pid is empty. Confirm, unrun: `spyder resolve` exiting 1, and a log payload that is not JSON. Both must make the script exit 1.

### A manifest with no inputs is fresh

**Severity: low.** `tools/verify-manifest.py` is a real hash compare for the keys it is given. The set of keys is the manifest under test.

**Where (by reading).** `verify_manifest` (73-132) loops `manifest.get("scripts", {})` and `manifest.get("inputs", {})`. A missing or empty map adds no error. Version, the two-way submodule check (92-110), and the Android NDK major parsed from `toolchain.ndk_path` (120-130) still run. The NDK check compares that recorded string to `"27"`. It does not open the archive. `tools/test_verify_manifest.py` drives this script for keys that the fixture wrote. Dropping `inputs` is not one of those cases. `python-test` runs that test.

**Smallest honest change.**

```python
for key in ("scripts", "inputs"):
    if not manifest.get(key):
        errors.append(f"manifest {key} is missing or empty")
```

Confirm, unrun: a `manifest.json` with `"version": 2`, matching submodule SHAs, and no `inputs` key, passed to `tools/verify-manifest.py --platform <that dir>`. It must exit 1.

### Archives outside four prefixes are not "prebuilts"

**Severity: low.** `tools/verify-prebuilds.py` fails for tracked cook outputs. A static library committed anywhere else is a pass, and the success line says the tree is clean.

**Where (by reading).** `is_forbidden` (56-75) is true for `shaderc` under `bin/`, and for the suffix list only when the path starts with `prebuilt/`, `vendor/`, or `bin/`, or the file name is `libge.a`, or the suffix is `.jar` (except `gradle-wrapper.jar`, 58-59). `sample/tiltbuggy/libextra.a` returns false. `main` (78-93) exits 0 and prints `prebuilts ok: no committed prebuilt/**/*.a (or related binary patterns)`. The test file and the workflow call this script. They do not commit a `.a` outside those prefixes.

**Smallest honest change.** Treat every tracked suffix as forbidden, and keep the gradle-wrapper exception:

```python
def is_forbidden(path: str) -> bool:
    if path.endswith("gradle-wrapper.jar"):
        return False
    name = path.rsplit("/", 1)[-1]
    if name == "shaderc" and path.startswith("bin/"):
        return True
    return path.lower().endswith(FORBIDDEN_SUFFIXES)
```

Confirm, unrun: `git add` a `sample/foo.a` in a temp repo and run `tools/verify-prebuilds.py`. It must exit 1.

### A reconnect pass does not wait for a new server attachment

**Severity: high.** The sim and desktop player cells are the ones that claim to reconnect. The function written for that claim counts the same sessions as "anything still on the relay".

**Where (by reading).** `server_attached_sessions` (`tools/matrix-cell.sh` 569-571) calls `current_sessions`. `wait_for_server_sessions` (591-600) polls that alias. The comment at 586-590 says a player keeps its relay session across a server restart, so `current_sessions` would return immediately, and that this function polls server assignment instead. It does not. `check_reconnect_desktop_player` (1700-1727), `check_reconnect_ios_sim_player` (1730-1757), and `check_reconnect_android_player` (1760-1787) kill the server, sleep 5, start a new one, and pass when that count is already ≥ 1 and the screenshot file is non-empty. They do not call `imgdiff`. Desktop `shot_window_by_pid` (644-647) falls back to a full-screen capture, so the file can be the desktop. A player that never reattached, a new server that never bound, and another process's pre-existing session all take `pass_check` ("player reconnected and rendered"). `check_reconnect_ios_device_player` (1945-1966) does wait for `baseline + 1`, and no cell runner calls it. The physical cells `warn_check "reconnect"` (2247, 2369), which also counts as passed (finding above).

**Smallest honest change.** Delete the alias. After the kill, require the session count to drop, then require it to rise again on the new server. Diff the shot. Do not pass on a non-empty file.

```bash
server_attached_sessions() {
    # Do not call current_sessions. Parse the relay field that is empty
    # while the server is down (the comment at 586-590 names server
    # assignment). If /stream/servers has only a session total, fail the
    # cell until the relay exposes assignment.
    :
}
```

```bash
before=$(current_sessions)
kill_bg "$srv_pid"
deadline=$(($(date +%s) + 10))
while [[ $(date +%s) -lt $deadline && $(current_sessions) -ge $before ]]; do
    sleep 0.5
done
[[ $(current_sessions) -lt $before ]] || { fail_check "$subcheck" "session count never dropped"; return 1; }
# start the new server, then wait_for_sessions $((dropped + 1))
check_or_capture_ref "$subcheck" "$shot" "$CELL-reconnect.png" || return 1
```

If the relay really does not drop `sessions` (the comment's claim), the drop-wait fails the cell instead of passing it. That is the honest result until assignment is observable. Call `check_reconnect_ios_device_player` from the device player cells, or delete it. Do not leave `warn_check "reconnect"` as a passed sub-check.

Confirm, unrun: kill the server, leave the player up, start a process that is not a stream host, and require the desktop-player cell to exit 1.

### Device crash checks read the Mac's crash folder

**Severity: medium.** A crash on a physical iPhone or iPad does not fail the soak's crash half or the clean-exit sub-check.

**Where (by reading).** `ios_device_crash_count` (`tools/matrix-cell.sh` 917-920) is `ls ~/Library/Logs/DiagnosticReports/ | grep -c "$bundle_id"`. `check_soak_ios_device` (1601-1618) fails when that count rises. `check_clean_exit_ios_device` (1909-1942) does the same after an optional terminate. Device crashes are not files in the Mac user's DiagnosticReports unless Xcode has already copied them, and the filename often does not contain the bundle id. The process check in the soak (`ios_device_is_running`, 893-914) can still fail if the process is gone. Clean-exit passes when the devicectl process list fails or the python match is empty (1928, `|| true`): it never terminates, then sees no new Mac crash file. `check_clean_exit_android` (1969-1983) runs `am force-stop ... || true` and then counts the whole crash buffer, not a delta, and does not check that the process exited. A failed force-stop with an empty crash buffer is `pass_check`. The simulator soak compares DiagnosticReports before and after, which is the folder simctl writes. That path can fail.

**Smallest honest change.**

```bash
ios_device_crash_count() {
    # pull from the device, not ~/Library/Logs/DiagnosticReports
    xcrun devicectl device info crashes -d "$udid" 2>/dev/null | grep -c "$bundle_id" || true
}
```

Use a before/after of that list. On clean-exit, fail when the pid lookup fails or the terminate command fails. On Android, record the crash-buffer length before force-stop, require `pidof` to go empty, and fail if the stop command fails.

Confirm, unrun: a device cell whose only crash is an on-device `.ips` must exit 1. Today the Mac folder check stays 0.

### A failed power-state probe is a pass

**Severity: medium.** Exit 50 exists so a soak against a sleeping device is not a green cell. The probe's failure paths never take that exit.

**Where (by reading).** `check_device_awake` (`tools/matrix-cell.sh` 479-517). `awake` is `pass_check`. `display_off` and `asleep` append `device-power-state` to `SUBCHECKS_FAILED` and the summary exits 50 (2532-2549). `spyder` missing (483-485), a failed `device_power_state` (489-491), JSON `unknown` (503-505), and any other string (513-515) call `warn_check`, which appends the name to `SUBCHECKS_PASSED`. The runners call this only when `SUBCHECKS_FAILED` is already empty (2200-2201, 2218-2219, 2253-2254, 2281-2282, 2314-2315, 2335-2336, 2374-2375). A missing spyder, a timed-out probe, or a new state string then makes the whole cell exit 0. The comment says unknown is no-signal. A probe that did not run is a different case: the asleep guard never executed.

**Smallest honest change.** Keep `unknown` as a warning that does not exit 50. Fail the other three.

```bash
if ! command -v spyder >/dev/null 2>&1; then
    fail_check "$subcheck" "spyder not installed — power-state probe did not run"
    return 1
fi
if ! raw=$(spyder device_power_state "$device_id" --timeout 35 2>/dev/null); then
    fail_check "$subcheck" "device_power_state failed"
    return 1
fi
# unknown stays warn_check
*) fail_check "$subcheck" "unrecognized state=$state"; return 1 ;;
```

Confirm, unrun: `PATH=` without spyder, and a `device_power_state` that exits 1. The cell must not exit 0.

### Backgrounding that did not happen still passes

**Severity: medium.** The sub-check name says the app survived background and foreground. The command that is supposed to background it is ignored when it fails, and the device variant never backgrounds.

**Where (by reading).** `check_bgfg_ios` (1792-1814) runs `simctl launch ... springboard ... || true`, then launches the app again and requires a non-empty screenshot. A failed SpringBoard launch leaves the app in front; the second launch succeeds; the shot is the app. `check_bgfg_android` (1839-1861) uses `input keyevent KEYCODE_HOME ... || true` the same way. `check_bgfg_ios_device` (1817-1836) never terminates and never sends Home. It launches the bundle, checks `ios_device_is_running`, and `pass_check`s "app survived terminate→relaunch". An app that was already running, and an app that cannot background, both pass. The screenshot is not diffed.

**Smallest honest change.**

```bash
xcrun simctl launch "$udid" com.apple.springboard >/dev/null 2>&1 \
    || { fail_check "$subcheck" "springboard launch failed"; return 1; }
if ios_sim_is_running "$udid" "$bundle_id"; then
    fail_check "$subcheck" "app still foreground after springboard"
    return 1
fi
```

```bash
adb -s "$serial" shell input keyevent KEYCODE_HOME >/dev/null 2>&1 \
    || { fail_check "$subcheck" "HOME failed"; return 1; }
```

On the device, terminate (and fail if the pid lookup fails) before the relaunch, or send the app to the background and read the frontmost bundle back. Do not pass on "process exists".

Confirm, unrun: a sim whose SpringBoard launch exits non-zero. The cell must exit 1.

### The render-on-demand device arm exits 0 without looking

**Severity: medium.** The script's header says the device arm asserts `frames_presented` goes flat, then advances after input. The body prints the commands and exits 0.

**Where (by reading).** `tools/render-on-demand-check.sh` 90-98: `device_check` echoes four spyder lines, prints `SKIP`, and `exit 0`. `--device Jevons` takes that path (101). Nothing in `Makefile` or `Module.mk` names the script. The desktop path can fail: the binary must exist (57), the process must survive settle (65-67), and the log must contain `render-on-demand ON` (68). Idle is `before == after` on a `grep -c 'tick:'` (73-80). A log that never prints `tick:` is 0 → 0 and then `PASS`. The CPU check (82-85) prints `WARN` and does not exit. A busy loop that stopped emitting `tick:` and a loop that never logged one tick both pass the present check.

**Smallest honest change.**

```bash
device_check() {
    echo "FAIL: device arm is not implemented"
    exit 1
}
```

```bash
[[ "$before" -gt 0 ]] || { echo "FAIL: no tick: lines before the idle window"; exit 1; }
if [[ "$before" != "$after" ]]; then
    echo "FAIL: render loop kept presenting while static"; exit 1
fi
if awk "BEGIN{exit !(${cpu:-0} > 15)}"; then
    echo "FAIL: idle CPU ${cpu}%"; exit 1
fi
```

Wire the script into `bullseye` only after the device arm calls `spyder app_perf_get` and fails when the second sample differs or the post-input sample does not advance. Until then, do not exit 0 from `--device`.

Confirm, unrun: `tools/render-on-demand-check.sh --device Jevons` must exit non-zero. A desktop log with `render-on-demand ON` and no `tick:` line must exit non-zero.

### The orientation proof is a substring search

**Severity: medium.** The script says it proves the shipped iOS orientation path covers the SDL glass. A comment that still contains the tokens passes.

**Where (by reading).** `tools/check-ios-orientation-path.py` 23-43 reads `tools/player_orientation_ios.mm` and `src/SessionHost.mm` and checks seven `in` tests: `SDL_uikitviewcontroller`, `g_supportedOrientation`, `g_freezeOrientation`, `requestGeometryUpdateWithPreferences`, `freeze ON`, `playerForceOrientation(config.orientation)` before the first `DirectRenderHost host(config)`, and `SDL_HINT_ORIENTATIONS`. The order test can fail if the call moves below the host. The other six cannot tell a live swizzle from a comment or an unused function. Nothing in `Makefile` or `Module.mk` runs the script. The installer is real: `geSwizzleOrientationMethods` (`tools/player_orientation_ios.mm` 86-138) is called from `geEnsureOrientationSwizzles` (140-142) on `UIViewController` and `SDL_uikitviewcontroller`, from `+load` (150-152), and again from `playerForceOrientation` (376). `freeze ON` is also logged by the timeout path (413-418), which sets `g_freezeOrientation = true` when `geInterfaceMatchesMask` never returned true. A comment, or that timeout log alone, satisfies the substring.

**Smallest honest change.** Require `SDL_uikitviewcontroller` inside `geSwizzleOrientationMethods`, and require the match log's longer token, not the shared `freeze ON` prefix. Keep the order test. Add the script to the local gate that already runs `python-test`.

```python
def func_body(src: str, name: str) -> str:
    i = src.find(name)
    if i < 0:
        return ""
    brace = src.find("{", i)
    # walk one brace depth; return that slice
    ...
checks = [
    ("swizzle names SDL_uikitviewcontroller",
     "SDL_uikitviewcontroller" in func_body(mm, "geSwizzleOrientationMethods")),
    ("freeze waits for a match",
     "freeze ON (interface matches mask" in mm),
]
```

A token that occurs only in a comment must fail. `freeze ON` alone must fail, because the timeout log at 418 contains it.

Confirm, unrun: move `SDL_uikitviewcontroller` into a comment and delete it from `geSwizzleOrientationMethods`. The script must exit 1.

### The physics harness always exits 0

**Severity: medium.** The only Chipmunk-versus-box2d comparison in the tree prints percentiles and returns success for every divergence.

**Where (by reading).** `sample/tiltbuggy/oracle/harness.cpp` `main` (239-251) runs `study` or `batch` and `return 0`. `batch` (135-208) prints p50/p90/p99 and a wild-heading breakdown. It never compares those numbers to a limit. `kDivergeThresh` (44) only labels rows. `sample/tiltbuggy/oracle/build.sh` hardcodes `/Users/marcelo/work/github.com/squz/ge` and `/Users/marcelo/work/marcelocantos.com/unwisegames/tiltbuggy/bricabrac/Chipmunk2D`, runs `make -C $TB || true` (16), and is not a `make` target. `sample/tiltbuggy/Makefile` includes `fixtures/render.mk` and defines `update-baselines`. It does not build the harness. `oracle.cpp` is the Chipmunk scene the harness steps. It has no assertion of its own.

**Smallest honest change.** Fail the process when the one-spin share at 30 frames exceeds a frozen rate, and stop swallowing the Scene build.

```cpp
if (wild && (100.0 * oneSpin / wild) > kMaxOneSpinPct)
    return 1;
return 0;
```

```bash
make -C "$TB" || exit 1
```

Commit `kMaxOneSpinPct` from a recorded batch. Do not compute it inside the same run that checks it. Point `GE` at the repo that contains the script, not a fixed home path.

Confirm, unrun: `./build/harness 20 90 1` after forcing `Scene::step` to ignore gravity. The process must exit 1.

### A cancelled Play Billing purchase finishes the buy callback

**Severity: medium.** Cancelling the sheet, or a purchase that stays pending, never calls the buy callback. No desktop test constructs `IapBridge`, so the suite stays green.

**Where (by reading).** `android-shared/src/main/java/ge/IapBridge.java` `onPurchasesUpdated` (150-154) returns on any non-OK `BillingResult`, including user cancel, without `nativeOnPurchaseUpdate`. `handlePurchase` (158-162) returns on `PENDING` the same way. `launchPurchase` (128-146) does report a missing product and a failed `launchBillingFlow`. `src/iap_android.cpp` `nativeOnBillingReady` (454-458) is empty, so the launch `queryPurchases` walk described at 80-88 never starts; a billing-setup failure (`IapBridge.java` 64-66) is only a log line. `acknowledgePurchase` failure (177-180) is a log line after `nativeOnPurchaseUpdate(sku, true)` (170), so `owned()` stays true. `iap_entitlement_cache_test.cpp` drives `EntitlementCache` only. `iap_local_test.cpp` copies the SKU remap (finding above).

**Smallest honest change.** Remember the sku in flight and fail that callback when the sheet is cancelled or the purchase is not `PURCHASED`. Start the entitlement walk when billing connects.

```java
private String pendingSku;

public boolean launchPurchase(String sku) {
    pendingSku = sku;
    // existing body; on success leave pendingSku set until onPurchasesUpdated
}

@Override
public void onPurchasesUpdated(BillingResult br, List<Purchase> purchases) {
    if (br.getResponseCode() != BillingClient.BillingResponseCode.OK || purchases == null) {
        if (pendingSku != null) {
            String err = br.getDebugMessage() != null ? br.getDebugMessage() : "purchase failed";
            nativeOnPurchaseUpdate(pendingSku, false, err);
            pendingSku = null;
        }
        return;
    }
    for (Purchase p : purchases) {
        if (p.getPurchaseState() != Purchase.PurchaseState.PURCHASED) {
            for (String sku : p.getProducts())
                nativeOnPurchaseUpdate(sku, false, "purchase not completed");
            continue;
        }
        handlePurchase(p);
    }
}
```

```cpp
JNIEXPORT void JNICALL Java_ge_IapBridge_nativeOnBillingReady(JNIEnv*, jclass) {
    if (g_instance) g_instance->restore(nullptr);
}
```

Confirm, unrun, on a device with `GE_IAP_MODE=platform`: buy a product and cancel the sheet. The callback must run with `ok == false`. Not run here.

### An Apple entitlement walk that finishes before the catalogue does not erase the Keychain

**Severity: medium.** A paid non-consumable can disappear from `owned()` for the rest of the process, and the Keychain copy used on the next launch is replaced with that empty set. No desktop test constructs `AppleStore`, so the suite stays green.

**Where (by reading).** `AppleStore::AppleStore` (`src/iap_apple.mm` 258-289) primes `EntitlementCache` from the Keychain and then calls `cache.beginWalk()` and `loadCurrentEntitlements` before `setCatalogue`. `onCurrentEntitlement` (408-420) drops any SKU that is not yet in `localBySkuPlatform` and logs that the next launch will pick it up. `onCurrentEntitlementsFinished` (423-432) always `finishWalk()` and `saveKeychainEntitlements`. `finishWalk` (`src/iap_entitlement_cache.h` 54-58) replaces the live set with the walk's pending set, which is empty when every SKU was unmapped. `setCatalogue` (304-316) fills the reverse map and fetches products. It does not start another walk. `store()` (`src/iap.cpp` 116-186) constructs the store on the first of `setCatalogue`, `owned`, `buy`, `restore`, or `products`. A first call that is not `setCatalogue` therefore starts the walk with an empty map. The comment at 410-413 is the case the code says it handles. The cache unit test never orders a walk ahead of a catalogue, and this file is not in the desktop link (`makePlatformStore` at 477-478 returns null off iOS).

**Smallest honest change.** Prime from the Keychain in the constructor, and start the walk only after the catalogue map exists.

```cpp
// AppleStore::AppleStore: keep cache.prime(loadKeychainEntitlements()).
// Delete cache.beginWalk() and [bridge loadCurrentEntitlements] (lines 288-289).

void AppleStore::setCatalogue(std::vector<Product> next) {
    // existing loop that fills catalogue, platformSkuByLocal, localBySkuPlatform
    {
        std::lock_guard lock(mu);
        cache.beginWalk();
    }
    [bridge loadCurrentEntitlements];
    [bridge fetchProducts:skus];
}
```

Confirm, unrun, on a device with a primed Keychain and `GE_IAP_MODE=platform`: call `owned("pro")` before `setCatalogue`, then `setCatalogue`. After the walk log, `owned("pro")` must still be true and the Keychain blob must still contain `pro`. Not run here.

### Restore's callback runs only after the Apple cache walk finishes

**Severity: medium.** `include/ge/iap.h` 103-106 says the entitlement cache is updated before the restore callback. The Apple path calls the callback as soon as `AppStore.sync()` returns, while the cache still holds the pre-restore set. A UI that gates on `owned()` inside that callback stays on the old answer. The desktop suite never constructs `AppleStore`.

**Where (by reading).** `include/ge/iap.h` 103-106. `AppleStore::onRestoreFinished` (`src/iap_apple.mm` 436-450) moves `pendingRestore`, starts `loadCurrentEntitlements` when `ok`, then calls `cb` immediately. Swift `restore` (`src/iap_apple.swift` 132-143) only `AppStore.sync()` and then `onRestoreFinished`. The walk's `onCurrentEntitlementsFinished` (423-432) is what `finishWalk`s and saves. `AndroidStore::onRestoreFinished` (`src/iap_android.cpp` 341-354) calls `finishWalk` or `abortWalk` before `cb`. Purchase cancel and pending on Apple do reach the callback (`src/iap_apple.swift` 100-103); that is not this defect.

**Smallest honest change.** Keep the callback until the walk that restore started has finished. On sync failure, call it immediately and do not walk.

```cpp
bool restoreAwaitingWalk = false;  // AppleStore member

void AppleStore::onRestoreFinished(bool ok, const std::string& error) {
    if (!ok) {
        RestoreCallback cb;
        {
            std::lock_guard lock(mu);
            cb = std::move(pendingRestore);
            pendingRestore = {};
        }
        if (cb) cb({.ok = false, .id = {}, .error = error});
        return;
    }
    {
        std::lock_guard lock(mu);
        cache.beginWalk();
        restoreAwaitingWalk = true;
    }
    [bridge loadCurrentEntitlements];
}

void AppleStore::onCurrentEntitlementsFinished() {
    std::unordered_set<std::string> snapshot;
    RestoreCallback cb;
    {
        std::lock_guard lock(mu);
        snapshot = cache.finishWalk();
        if (restoreAwaitingWalk) {
            cb = std::move(pendingRestore);
            pendingRestore = {};
            restoreAwaitingWalk = false;
        }
    }
    saveKeychainEntitlements(snapshot);
    if (cb) cb({.ok = true, .id = {}, .error = {}});
}
```

Confirm, unrun, on a device: revoke a non-consumable, then Restore. The callback must see `owned(id) == false`. Not run here.

### A multi-mip PNG getex upload reads the buffer after it moves

**Severity: medium.** A pack with more than one PNG mip can upload freed bytes. `texture_load_test.cpp` never builds a getex file, so the suite stays green.

**Where (by reading).** `expandPngGetex` (`src/texture_load.cpp` 127-156) pushes `sg_range{rgbaOut.data() + base, nbytes}` and then `rgbaOut.resize` on the next mip. That resize can move the buffer. The ranges are not rebuilt after the loop. `upload2dGetex` (163-178) and the cube PNG path (484-502) pass those ranges to `sg_make_image`. `texture_load_test.cpp` only checks `textureCandidatePaths` string order (19-38). `decodeGetexBytes` (56-91) fails closed on a short header, a bad magic, or a truncated level. That parser is not what this case misses.

**Smallest honest change.** Record offsets while the vector grows, then form the ranges once the buffer is stable.

```cpp
std::vector<size_t> offsets, sizes;
for (uint16_t i = 0; i < g.hdr.mipCount; ++i) {
    // existing decode; do not push sg_range here
    const size_t base = rgbaOut.size();
    rgbaOut.resize(base + nbytes);
    // existing row copy into rgbaOut
    offsets.push_back(base);
    sizes.push_back(nbytes);
    w = std::max(1, w / 2);
    h = std::max(1, h / 2);
}
levelRanges.clear();
for (size_t i = 0; i < offsets.size(); ++i)
    levelRanges.push_back(sg_range{rgbaOut.data() + offsets[i], sizes[i]});
```

Confirm, unrun: a two-mip `.png.getex` whose second level forces `rgbaOut` to reallocate. The first mip's pixels at `sg_make_image` must match the first PNG, not the freed allocation. Not run here.

### An incremental header edit rebuilds the objects the unit suite links

**Severity: medium.** `make unit-test` is the local correctness gate. After a header edit, Make can leave `bin/ge-test` and `libge.a` untouched and run the previous binary, so a pass describes objects that are no longer the sources on disk. A clean build still compiles the current files. This is a stale gate, not a test with no assertion.

**Where (by reading).** Engine, app, vendor, and debug-app recipes pass `-MMD -MP` (`Module.mk` 401, 410, 415, 431, 436, 446, 451, 476, 481, 910). The only `-include` of a `.d` is line 1392, and it names `$(APP_OBJ:.o=.d)` only. The comment at 1390-1391 says engine `.d` files are already picked up by implicit pattern-rule tracking. GNU Make does not do that. The comment at 422-424 says the order-only shader prerequisite is safe because those `.d` files capture header deps; those files are never included. `unit-test` (673-683) runs `$(ge/TEST_BIN)`, which depends on `$(ge/TEST_OBJ)` and `$(ge/LIB)`. Neither object's `.d` is included. SQLite, lz4, liteparser, Triangle, astcenc, etcpak, and `TilePackWriter` do not pass `-MMD` (454-471, 539-557, 602-604). Including `.d` files would not cover those recipes.

**Smallest honest change.** Include every `.d` the `-MMD` recipes write, and drop the false comment.

```makefile
# GNU Make does not apply a .d file unless it is included.
-include $(APP_OBJ:.o=.d) \
         $(APP_DEBUG_OBJ:.o=.d) \
         $(ge/OBJ:.o=.d) \
         $(ge/TEST_OBJ:.o=.d) \
         $(ge/VENDOR_CPP_OBJ:.o=.d) \
         $(ge/BOX2D_OBJ:.o=.d) \
         $(ge/LUNASVG_OBJ:.o=.d) \
         $(ge/PLUTOVG_OBJ:.o=.d)
```

Confirm, unrun, from `sample/tiltbuggy` after one successful `make unit-test`: `touch ../../include/ge/sprite.h && make -n unit-test`. The dry run must compile `sprite.o`. Not run here.

### A batch render exits 0 when a fixture state does not load

**Severity: medium.** `tiltbuggy render --batch` is the hermetic golden driver. A missing or invalid state file is discarded, the default scene is written, and the process exits 0 when every PNG write succeeds. The picture is not the fixture. The standing gate already does not run this command (finding above). This is the command itself reporting success.

**Where (by reading).** `sample/tiltbuggy/src/main.cpp` 763-768: when the manifest names `state`, a failed open or a JSON exception is an empty `catch` and `sj` stays null. The item is still pushed. `renderBatch` counts a written PNG. Lines 772-773 return 0 when that count equals the manifest length. The single-file path (777-783) returns 1 on a missing or bad state. `--isolate` (746-754) uses that path, so a bad state fails the child.

**Smallest honest change.** Do not enqueue an item whose named state did not load, and exit 1 when any were skipped.

```cpp
int skipped = 0;
for (const auto& e : manifest) {
    const std::string of = e.value("out", std::string());
    nlohmann::json sj;
    if (e.contains("state")) {
        const std::string sf = e["state"].get<std::string>();
        std::ifstream sin(sf);
        if (!sin) {
            SPDLOG_ERROR("render: cannot open state '{}'", sf);
            ++skipped;
            continue;
        }
        try { sin >> sj; }
        catch (const std::exception& ex) {
            SPDLOG_ERROR("render: bad state '{}': {}", sf, ex.what());
            ++skipped;
            continue;
        }
    }
    items.push_back({[&state, sj] {
        if (!sj.is_null()) applyState(state, sj);
    }, of});
}
const int ok = ge::renderBatch(factory,
    {.width = renderW, .height = renderH, .appName = "tiltbuggy"}, items);
return (skipped == 0 && ok == static_cast<int>(items.size())) ? 0 : 1;
```

Confirm, unrun: a batch manifest whose `state` path does not exist. `bin/tiltbuggy render --batch that.json` must exit non-zero and must not write that item's PNG. Not run here.

### Debug panel rows report the catalogue type

**Severity: low.** The owned flags in this case can still fail. The type field cannot. A consumable is labeled non-consumable and the test that registers it does not look.

**Where (by reading).** `DebugPanel::rows` (`src/iap.cpp` 205-212) sets `.type = Type::NonConsumable` for every product. `StubStore::products` (50-57) has the `Product`, including `p.type`, and does not copy it. `LocalisedProduct` (`include/ge/iap.h` 62-68) has no type field. `src/iap_test.cpp` 182-202 registers `panel_hints` as `Type::Consumable` and checks `owned` only.

**Smallest honest change.** Carry the catalogue type out, and assert it.

```cpp
// include/ge/iap.h LocalisedProduct
Type type = Type::NonConsumable;

// StubStore::products, and the Apple and Android products() loops
out.push_back({.id = id, .title = id, .description = "(stub) " + id,
               .price = "$0.99", .currency = "USD", .type = p.type});

// DebugPanel::rows
out.push_back({.id = p.id, .type = p.type, .owned = owned(p.id)});
```

```cpp
CHECK(proRow->type == iap::Type::NonConsumable);
CHECK(hintsRow->type == iap::Type::Consumable);
```

Apple and Android `products()` must set the same field from their catalogues. A default of non-consumable would keep the lie.

Confirm, unrun: `make unit-test` filtered to `DebugPanel: rows`. It must fail until `rows()` stops hardcoding the type. Not run here.

### A Vulkan probe run cannot fail

**Severity: low.** The script is a manual device survey, not `make check`. A crash and a legitimate GLES fallback are the same exit.

**Where (by reading).** `tools/vkprobe/build-cli.sh` 47-52 runs `/data/local/tmp/ge-vkprobe` and appends `|| true`. `ge_vkprobe.c` `main` (301) returns `(int)v`, and `ge_vkprobe.h` 24 sets accept to 0 and reject to 1. Reject is a real verdict. A signal death is also non-zero, and `|| true` hides it. No attached `adb` device makes the loop empty, and the script still exits 0.

**Smallest honest change.** Keep exit 0 and exit 1. Fail the script on any other status.

```bash
rc=0
adb -s "$dev" shell /data/local/tmp/ge-vkprobe || rc=$?
if [[ "$rc" -gt 1 ]]; then
  echo "ge-vkprobe failed on $dev (exit $rc)" >&2
  exit "$rc"
fi
```

Confirm, unrun: `tools/vkprobe/build-cli.sh --run` against a device whose probe binary is killed. The script must exit non-zero. Not run here.

### Icon wiring exits 0 when the files are missing

**Severity: low.** `make ge/app-icons` runs this after the icons are generated. It is not `make check`. A project with no plist still finishes green.

**Where (by reading).** `tools/wire-icons.py` `main` returns 0 (166-167). A missing Info.plist, CMakeLists, or manifest is a skip (35-38, 86-89, 112-115). A plist with no `</dict>` (45-48), a CMakeLists with no `add_executable` (96-99), and a manifest with no `<application>` (119-122) also return without failing the process.

**Smallest honest change.** Return 1 when a path is missing or the file cannot be patched. Return 0 when the wiring is already present or this run added it.

```python
def main() -> int:
    args = ap.parse_args()
    for path in (args.ios_info_plist, args.ios_cmakelists, args.android_manifest):
        if not path.is_file():
            print(f"wire-icons: missing {path}", file=sys.stderr)
            return 1
    patch_info_plist(args.ios_info_plist)
    patch_cmakelists(args.ios_cmakelists)
    patch_android_manifest(args.android_manifest)
    return 0
```

The three patch helpers must also return failure, not `False`, when the plist has no `</dict>`, the CMakeLists has no `add_executable`, or the manifest has no `<application>`.

Confirm, unrun: `python3 tools/wire-icons.py --ios-info-plist /tmp/no-such-plist`. It must exit non-zero. Not run here.

### A ship build with no IPA still exits 0

**Severity: low.** `tools/ship/build.sh` is the ship orchestrator, not `make check`. fastlane can still fail the script. The artifact check cannot.

**Where (by reading).** After fastlane returns, line 130 runs `ls "${ipa_output_dir}"/*.ipa 2>/dev/null || echo "  (no .ipa found — check fastlane output)"`. The `echo` succeeds, so the script exits 0 when the directory has no IPA.

**Smallest honest change.** Fail when the directory has no IPA.

```bash
shopt -s nullglob
ipas=("${ipa_output_dir}"/*.ipa)
if [ ${#ipas[@]} -eq 0 ]; then
  echo "ship/build: no .ipa in ${ipa_output_dir}" >&2
  exit 1
fi
printf '%s\n' "${ipas[@]}"
```

Confirm, unrun: point `build.sh` at a `fastlane` that exits 0 and writes no IPA. The script must exit non-zero. Not run here.

### A missed Dawn patch still prints that the patches applied

**Severity: low.** `tools/patch-dawn.py` is the historical Dawn tree rewriter. It is not `make check`. `docs/ge-remote.md` says that path is superseded. The script's own success line cannot fail when the snippets are gone.

**Where (by reading).** `patch` warns and returns false when `old` is absent (19-22). `main` never reads those returns. It always prints `Dawn patches applied.` (166) and the process then exits 0. A missing file raises in `read_text` and does fail. A file that is present but no longer contains the snippet is reported as patched, including after earlier files in the same run were already rewritten.

**Smallest honest change.** Stop in `patch` when the snippet is absent, before `main` prints success.

```python
if old not in text:
    name = label or path.name
    print(f"  patch target not found in {name}", file=sys.stderr)
    sys.exit(1)
```

Confirm, unrun: run `python3 tools/patch-dawn.py` against a Dawn tree whose `DeviceVk.h` does not contain `GetFencedDeleter()`. The process must exit non-zero and must not print `Dawn patches applied.` Not run here.

### An alpha dry-run exits 0 without an IPA

**Severity: low.** `tools/ship/release.sh` is the ship lane, not `make check`. fastlane can still fail the script. The dry-run success line cannot see a missing IPA.

**Where (by reading).** `first_ipa` (43-50) returns 0 and prints nothing when the directory has no `.ipa`. The alpha lane runs `build_ipa`, then on `SHIP_DRY_RUN=1` prints that the build was built and exits 0 (172-176) before `first_ipa`. Beta and release pass `local_ipa` into `upload_testflight`. An empty path there is fastlane's to reject under `set -e`. This is a different check from `tools/ship/build.sh` line 130.

**Smallest honest change.** Refuse the dry-run when no IPA was written.

```bash
first_ipa() {
    local f
    for f in "$1"/*.ipa; do
        [ -f "$f" ] || continue
        printf '%s\n' "$f"
        return 0
    done
    return 1
}
```

```bash
if [ "${SHIP_DRY_RUN:-}" = "1" ]; then
    if ! first_ipa "${ipa_dir}" >/dev/null; then
        echo "ship/release: alpha dry-run produced no .ipa in ${ipa_dir}" >&2
        exit 1
    fi
    echo "ship/release: SHIP_DRY_RUN=1 — skipping TestFlight upload."
    exit 0
fi
```

Confirm, unrun: `SHIP_DRY_RUN=1` with a `fastlane` that exits 0 and writes no IPA. `tools/ship/release.sh alpha` must exit non-zero and must not print that the build was built. Not run here.

## Ranked untested paths

Ranked by how bad a silent failure is. "Untested" here means no gate runs an assertion on the production function. Several have a partial unit test named beside them.

1. **Per-session server worlds** (`ServerSession` / `SessionHost_server`, `scripts/t163-oracle`). `ServerSession.mm` is now read. `start` (681-704) spawns one child per `player_attached` unless `GE_BROADCAST=1`, which is the opt-in shared world. The header (18-19) and `docs/globals-audit.md` lines 4-6 still describe fan-out as the design. `SeatPolicy_test.cpp` pins seat authority for SDL, DeviceInfo, and safe area. Lifecycle (`dispatchPlayerMessage` 514-546) is not seat-filtered, so a broadcast spectator can inject background, back, memory, and audio focus. A failed `spawnChild` (345-348) only logs. The oracle is unwired, and a torn trace can drop the sample that would fail it (finding above).
2. **Direct vs stream trace parity on a live host** (`scripts/t156-oracle`, unwired). `AccelSynth_test.cpp` compares `AccelSynth::handle` with `packSdlEvent` → `unpackSdlEvent` → `handle` in-process, with absolute tilt pins. The oracle's plateau and peak checks compare the two hosts (finding above). Latency, arm state, ease, and reversal can still fail. The sim cell’s gx parser can pass without a number (finding above).
3. **H.264 delay on a device decoder.** `H264Sps_test.cpp` pins SPS bytes. `VideoRoundtrip_test.cpp` round-trips VideoToolbox on the desktop unit-test host. Neither measures the Android reorder delay the SPS comment describes. `tools/ge-sources.mk` lists only `VideoDecoder_apple.mm` (160). `VideoDecoder_android.cpp` labels a buffer of at least `width*height*4` bytes as BGRA before NV12 (235-238), truncates an oversized NAL and still queues it (193-196), and stamps every input at time 0 (205). `VideoDecoder_ffmpeg.cpp` logs the codec as opened when `open()` returned false (123-125).
4. **Swapchain present, sprite draw, shader compile, texture upload.** `texture_load_test.cpp` checks candidate path strings only. `expandPngGetex` (`src/texture_load.cpp` 142-152) stores `sg_range` pointers into a vector that reallocates on the next mip (finding below). `sprite.cpp` is read: `planSpriteRun` is what `sprite_test.cpp` pins; `drawRun` (186-234) is not called, and an overflow returns after a log, dropping the rest of the run. `drawSolid` warns when `vertex_stride != 20` and still draws (`src/solid.cpp` 100-103). `SokolContext.mm` presents through Metal; nothing in the suite calls `beginFrame`. `png_test.cpp` stops before sokol. `CmdStream_test.cpp` decodes a Present and does not compare pixels (finding above). `svg_test.cpp` does pin CPU raster pixels. `src/TextureEncoder.cpp` `astcEncode` swizzles alpha to `ASTCENC_SWZ_1` (78), so an ASTC cook stores opaque alpha. ETC2 copies alpha (111-114) and PNG writes four channels (129-131). No test calls `textureToFile`. `tools/TilePackWriter.cpp` `astcEncode4x4` uses the same swizzle (503). `TilePackFormat_test.cpp` checks r8 and rg8 bytes and does not decode the ASTC payload.
5. **StoreKit 2 and Play Billing purchase, restore, revocation.** `iap_entitlement_cache_test.cpp` pins the cache. `iap_apple.mm` / `iap_android.cpp` do not compile into the desktop suite. The Android local SKU path is tested only through a copy (finding above). `IapBridge.onPurchasesUpdated` drops cancel and pending, and `nativeOnBillingReady` does not start the walk (finding above). An Apple walk that finishes before `setCatalogue` persists an empty Keychain, and Apple restore calls back before `finishWalk` (findings above). `setCatalogue` does not start a second walk (`src/iap_apple.mm` 304-316). `src/iap.cpp` is read: the desktop suite hits `StubStore` only. `DebugPanel::rows` labels every product non-consumable (finding below).
6. **Android Vulkan/GLES bind and unbound dispatch teardown** beyond `sg_isvalid` / `sg_shutdown`. `SokolContext_android.cpp` is now read. The constructor (918-941) falls back to GLES when the Vulkan probe or bring-up fails. If `SDL_Init` fails, `m` stays null and `width()` dereferences it (946). `sgFormat` (95-100) returns RGBA8 for any format that is not RGBA8 or BGRA8. GLES `glReadPixels` (232) does not check `glGetError` and still calls the sink. Vulkan `captureSwapchain` (772-790) drops the sink when `vkMapMemory` fails. `ge_sokol_bind_gles` (`src/render/SokolBackendGLES_android.c` 27-31) only fills the dispatch table. `ge_vkprobe.c` and `SokolBackendVK_android.c` are now read. `ge_vk_probe` rejects instance < 1.1, device < 1.3, a missing descriptor-buffer extension or feature, missing bufferDeviceAddress / dynamicRendering / synchronization2, or no graphics queue (`tools/vkprobe/ge_vkprobe.c` 90-135, 153-157). `ge_sokol_vk_init_loader` (`src/render/SokolBackendVK_android.c` 42-48) returns on a failed `dlopen` and leaves the vk table null. No unit test calls the probe. `tools/vkprobe/build-cli.sh` `--run` treats every probe exit as success (finding below). `tools/sokol-dispatch/gen.py` emits a null test for `sg_isvalid` and `sg_shutdown` only (139-152).
7. **Render-on-demand idle in the host.** `eventResumesRendering` (`src/render/RenderOnDemand.h` 21-24) is "not a sensor event". `render_on_demand_test.cpp` checks only that. `Context_test.cpp` pins the flag machine and says the host wait is runtime-only. `DirectRenderHost::pumpEvents` (918-921) idles when rendering is not continuous and no redraw or trigger is pending; `SessionHost.mm` (185-191) then skips the draw. The redraw sentinel is dropped before that predicate (938-939). `tools/render-on-demand-check.sh` exits 0 on `--device` without sampling `frames_presented`, and the desktop arm treats a missing `tick:` log as idle (finding above).
8. **Physical-device reconnect** (findings above) and iOS device cold launch when the screenshot is missing: `tools/matrix-cell.sh` 1462-1466 passes with "app running (screenshot unavailable — device may be locked)" after `pymobiledevice3 screenshot ... || true`. The process-running check above it (1457) is real. Sim and desktop reconnect pass on a session count that never drops, plus a non-empty screenshot. Device crash counts read the Mac's DiagnosticReports.
9. **Orientation lock swizzle** (`tools/player_orientation_ios.mm`, now read). `geSwizzleOrientationMethods` (86) installs the lock. `AccelScreen_test.cpp` pins the remap, not the swizzle. The timeout path freezes even when the interface never matched (413-418) and logs the same `freeze ON` token the gate searches for (finding above). `playerContentRotationCwDegrees` is declared and stubbed; the iOS file does not define it, and nothing in the tree calls it.
10. **Audio focus observers and a live SDL device.** `audio_apple.mm` `installAppleAudioObservers` (49-104) is iOS-only. An interruption resumes only when `shouldResume` is set (66-78). A headphone unplug calls `onAudioFocusLost` and then `onAudioFocusGained` immediately (95-99), so focus cannot stay paused. `audio_test.cpp` pins the focus enum machine and does not install the observers.
11. **Refresh-rate boost platform objects.** `RefreshRateBoost_test.cpp` pins the counter. `DirectRenderHost::pumpEvents` engages on finger and non-synthetic mouse down and releases on up (1087-1100), and drains on background (957-958, 990). The four platform TUs are now read. Desktop and web only count presses. Android `callJavaBoost` (`src/render/RefreshRateBoost_android.cpp` 32-51) warns and returns when JNI or `setFrameRateBoost` is missing, and the counter still moves. Apple skips the display link when `maxFps <= 60` (`RefreshRateBoost_apple.mm` 72) and on the simulator. The unit test builds the desktop counter. Nothing asserts the JNI call or the CADisplayLink.
12. **WebGL2 context** (`SokolContext_web.cpp`, now read). `SDL_Init` or `sg_setup` failure returns a context whose `beginFrame` no-ops (157). `endFrame` calls `glReadPixels` and always invokes the sink (195-207), with no `glGetError` check. The comment at 17 says WebGL context-loss recovery is not implemented. No test constructs this file.
13. **Crash record on the app channel.** `Signal_test.cpp` checks stderr and the rethrow, not `app_log_get`.
14. **Build-manifest file load.** Parser is untested in production form (finding above); `readManifestJson` (`src/manifest.cpp` 62-83) has no test. `src/manifest.cpp` is now read in full.
15. **Box2d versus Chipmunk drift.** `sample/tiltbuggy/oracle/harness.cpp` prints it and always exits 0 (finding above). No `make` target runs it.

16. **WebSocket upgrade and client mask.** `connectWebSocket` (`src/bridge/WebSocketClient.cpp` 340) treats any status line containing `101` as a successful upgrade and does not check `Sec-WebSocket-Accept`. Client frames use one fixed mask (119). `wire_input_test.cpp` pins the payload cap only.

17. **Web IDBFS restore.** `tools/web-template/pre.js` 16-18 warns on a failed `FS.syncfs(true)` and still removes the run dependency, so `main` starts on an empty `/libsdl`. Persist errors (28-30) are also only `console.warn`. No test mounts IDBFS.

18. **Play upload signing in the Android template.** `tools/android-template/app/build.gradle.in` 33 sets the release `signingConfig` to `signingConfigs.debug`. The file never reads `ANDROID_KEYSTORE_PATH`. `Module.mk` 1015-1022 says `ge/android-bundle` never falls back to the debug keystore, and `android-with-upload-key.sh` only exports the PKCS12 before Gradle. `docs/android-release.md` 4-6 and 121 say the same, and `tools/android-upload-keychain.sh` `export` prints that PKCS12 env (229-232). No test inspects the AAB signer. `lint { abortOnError = false }` is lines 59-61.

19. **App-channel socket.** `src/appchannel.cpp` is debug-only (`#ifndef NDEBUG`, line 16). Release stubs (1362-1369) return `realDt` from `applyTimeControl` and `active()` false. `push` (286-291) returns when `live_` is false, and drops the oldest frame once the queue reaches 4096. `live_` becomes true only when a result object contains `spyder_version` (441-446). `sendFrame` (470-481) returns when the msgpack body exceeds 16 MB, and ignores a failed `writeAll`. `flush` (299-305) waits with no timeout; the `flush` RPC (652-654) uses that. `flushFor` (310-313) times out and does not take `sendMu_`. `appchannel_test.cpp` and `appchannel_scoping_test.cpp` drive `invokeMethodForTest` and the descriptor builders. They do not open a socket.

## Coverage

- **Read in full (392 of 392):** the ticked checklist rows. Appendix notes are below.
- **Read in part, not ticked:** generated `ge_sokol_dispatch.c` lines 5-34 (the generator is read in full; the generated file is not a checklist row).
- **Not reached:** none. This pass is complete.

## Appendix

One short section per in-scope file. Every checklist file has been read. Nothing in a section is a finding unless that section says so.

### `.claude-plugin/plugin.json`

Plugin name `ge`, version string `0.30.0`, skills directory `skills`. No test.

### `.claude/skills/assign/SKILL.md`

Skill prose: resolve an assignee from `git config` or `git log`, then set `assignee` in `docs/issues/` frontmatter and the README table. No test. Not a gate.

### `.claude/skills/close-bug/SKILL.md`

Skill prose: set `status: closed`, append an Updates entry, move the issue file, and edit `docs/issues/README.md`. No test. Not a gate.

### `.claude/skills/comment/SKILL.md`

Skill prose: append a dated Updates subsection to an issue file. No test. Not a gate.

### `.claude/skills/file-bug/SKILL.md`

Skill prose: mint the next `docs/issues/NNN-slug.md` and add an Open row. No test. Not a gate.

### `.gitattributes`

Marks `prebuilt/**/cook.json` and `manifest.json` as text. No test.

### `.github/workflows/release.yml`

Template for game repos. Both jobs are `if: false` (53, 127). The Android sign step is an `echo` (97-99). See the standing-gate finding. No unit test, no render golden.

### `.github/workflows/verify-prebuilds.yml`

On pull requests, runs only when `prebuilt/**`, `.gitattributes`, `.gitignore`, `tools/verify-prebuilds.py`, `scripts/hooks/pre-commit`, or this workflow change. On push to `master`, the path filter is absent, so every push runs `python3 tools/verify-prebuilds.py`. Checkout is `submodules: false`, `lfs: false`. The script inspects the git index. A pull request that does not touch those paths does not run this workflow; that is a skip of the job, not a pass inside it. Honest for the check it names.

### `.gitignore`

Ignores build products, `compile_commands.json`, sample `ios/` and `android/` trees, fastlane reports, Playwright captures, `prebuilt` binaries, and `*.jar`, then un-ignores `gradle-wrapper.jar`. No test.

### `.gitmodules`

Ten submodule URLs: spdlog, asio, SDL, QR-Code-generator, astc-encoder, box2d, FFmpeg, SDL_ttf, lunasvg, sokol-tools-bin. No test that the recorded commits match those URLs.

### `AGENTS.md`

Canonical agent instructions. Not a test. The constants table still says `kProtocolVersion` is 6 (565); `include/ge/Protocol.h` 64 is 9. The module table still names `tools/player.cpp`, `tools/ios/`, `tools/android/`, and the bgfx vendor tree (507-511), and the protocol section still says to update `player.cpp` in lockstep (1313), while the player section says the glass lives in spyder (591-594, 1308-1310). Hint goldens are described as enforced by `make render-test` in CI (925-927); the standing-gate finding is that CI does not run them. `Model.h` is still listed as public API (1013). Power-state `unknown` is documented as a warning that does not fail (1412-1414), the contract of the existing probe finding. Visual regression with spyder missing is a WARN and the cell continues (1458), the same missing-check class as the baseline finding. Nothing found beyond those.

### `CLAUDE.md`

Nineteen lines. `homebrew_tap: disabled` and `profile: game` match `AGENTS.md` lines 12 and 14. Nothing in this repo greps those lines. No test.

### `Gemfile`

Pins `fastlane ~> 2.234`, `openssl >= 3.0`, `xcodeproj ~> 1.27`, and `minitest ~> 5.0`. The minitest pin is for `build_project.rb`. This file is not a test.

### `Gemfile.lock`

Bundler lock. Resolves fastlane 2.234.0 (75), minitest 5.27.0 (177), openssl 4.0.2 (184), and xcodeproj 1.27.0 (220). Platforms are `arm64-darwin-25` and `ruby` (232-234). `BUNDLED WITH 4.0.11` (341-342). Checksums only. Pins what `tools/ship` and the ruby tests load. No assertion. Nothing found.

### `LICENSE`

Apache-2.0, 190 lines. Copyright line is "2026 The ge Authors" (179). No test.

### `Makefile`

Delegates `all`, `check`, `matrix-test`, `check-list`, `unit-test`, `clean`, and `run` to `sample/tiltbuggy` (30-31). `init` (34-36) runs the sample init with `|| true`; that is machine setup, not a pass/fail gate. `bullseye` (59-60, and `ledger-check` added at 121) runs ruby-test, python-test, dispatch-null-safety-test, release-surface-test, ndk-discovery-test, unit-test, and ledger-check, then fails on a dirty tracked tree (61-64). `python-test` (80-82) is only `test_verify_manifest.py` and `test_verify_prebuilds.py`. No target runs `render-test`, `scripts/judge`, `scripts/t156-oracle`, `scripts/t163-oracle`, `tools/test_verify_cook.py`, or the matrix. `dispatch-null-safety-test` (89-95) compiles and runs the two-function NULL test. Prebuild targets cook archives; they are not tests. Full file, 212 lines.

### `Module.mk`

Consumer build rules, now read in full. `unit-test` (673-683) runs `bin/ge-test` with no `|| true`. `check` / `matrix-test` (1142-1143) are the 24 `cell.*` rules; `CHECK_EXCLUDE` can drop every cell and the target still exits 0, and the summary prints the excluded count — that is the documented opt-out. `GE_SKIP_ENSURE_PREBUILT=1` (693-699) is the documented skip. `ge/android-bundle` (1019-1022) calls `android-with-upload-key.sh --require`; the template's debug `signingConfig` is path 18. `pool-init` exits 0 when `spyder` is missing (1185); it is setup, not `make check`. The stale dependency include is the finding below. `SensorControl_test.cpp` is still absent from `ge/TEST_SRC` (275-322).

### `NOTICES.md`

Third-party attribution. Triangle is not linked into `libge.a`; it compiles only through the opt-in `ge/TRIANGLE_OBJ` (27-30). FFmpeg is the Android prebuilt, `CONFIG_GPL 0`, with an LGPL-2.1 static-link relink obligation (48-61). The sokol notice records the local `_sg_vk_init_caps` patch (89-90). No test checks this file. Nothing found.

### `README.md`

Points `make unit-test` at the doctest suite (39) and does not name `make check`. Says release builds compile the app-channel out (27-28), which matches path 19. The orientation section restates the two knobs (136-141) and does not mention the iPadOS 26 windowed letterbox. Not a test.

### `STABILITY.md`

Pre-1.0 catalogue, snapshot v0.91.0 (5). Names `make release-surface-test` as the T145 oracle (12, 334, 499; the last box in this file is already checked). `Makefile` already runs that target from `bullseye`. Exit codes 0/1/2 (264) and `CHECK_EXCLUDE` (262) are the documented matrix contract; they do not close the missing-baseline finding. Lines 474 and 512 record that `matrix-cell.sh` compares `$CELL-cold-launch.png` (script 1288) while the sample refs use `-untilted.png`, as an open gap. Line 523 leaves rotation refs "captured on first run" unchecked. Same class as the missing-baseline finding. `parseAndReset`'s `"all"` substring (470) is marked needs-review; the `Tweak.h` appendix already notes it. The wire section says `kProtocolVersion = 7` (282); `include/ge/Protocol.h` 64 is 9. Catalogue drift, not a gate. Nothing found.

### `agents-guide.md`

Consumer guide. Not a test. The sample `onRender` still takes `(int w, int h)` and `Context` is described with `width()` / `height()` (153-170); the public contract is `onRender(const Context&)` and the point rects. It still tells a consumer to `make ge/player` (85) and to receive wire messages in `tools/player_core.cpp` (737). The orientation gotcha says a `kOrientation*` value is only a yes/no lock (782-784); the constants table in `AGENTS.md` (711-719) assigns each value a specific lock. A past desktop app-channel run is cited as verified (725-728); this pass did not re-run it. `renderBatch` is described as not sinking the run on one bad fixture (199-202), which is the batch-render finding. Nothing found.

### `android-shared/src/main/java/ge/GeActivity.java`

`getLibraries` returns `SDL3` and `main` (52-54). `getAttitude` returns the latest game-rotation quaternion (186). `passLaunchEnv` returns immediately when the app is not debuggable (216). `requestAudioFocus`'s result is ignored (135). `setFrameRateBoost` catches every exception and returns (259-261). No test. The earlier Attitude note that named `Activity.java.in` is stale; this is the activity.

### `android-shared/src/main/java/ge/IapBridge.java`

Play Billing client. `launchPurchase` reports a missing product and a failed flow. `onPurchasesUpdated` drops cancel and error, and `PENDING` returns without a callback (finding). Acknowledge failure is a log after the purchase was already reported ok. Billing-setup failure is a log. Not in the desktop suite.

### `bullseye.yaml`

Intent ledger, schema 5, 7167 lines. The banner forbids hand edits; this audit did not edit the file and did not treat it as a source under review. Achieved rows that cite GATE GREEN or an N/N pass are history of a past tree. 🎯T100 and 🎯T182.1 restate the incremental-header medium and were not edited. 🎯T182.3, 🎯T170, and ENT-003 restate the standing-gate high; 🎯T198's achieve says local `make bullseye` depends on `unit-test`, which does not put that suite on CI. 🎯T140, 🎯T141, and 🎯T182.5 restate the null-safe medium. 🎯T124 is the batch-render medium. 🎯T33 and 🎯T33.3 are set aside, so the parked spyder SSIM stub is not a second missing-baseline high. 🎯T36 restates the orientation contradiction already in the agents-guide note. 🎯T20's false red and 🎯T22's "debug cells reuse the release build" are achieved history; `tools/matrix-cell.sh` now builds a debug binary and fails the cell when that build fails (2379-2404). 🎯T192, 🎯T193, 🎯T194, 🎯T196, and 🎯T202 are identified product gaps, not gates that pass. Nothing new as a cannot-fail gate.

### `cmake/android-arm64.cmake`

Fatal if `GE_ROOT` is unset, the system is not Android, or `libge.a` is missing (39-97). Runs `tools/verify-cook.py` and fatals on any non-zero status (110-124). Appends `-Wl,-z,max-page-size=16384` before the SDL subdirectories (66). Exports `Java_ge_*` through the version script (233-234). No test lives in this file. The cook-verifier unit tests are the existing medium finding; this configure step does call the verifier.

### `cmake/ge-android-exports.version`

Linker version script. Exports `Java_ge_*` so `--gc-sections` does not drop JNI entry points that only Java calls. `cmake/android-arm64.cmake` 234 passes it as `--version-script`. No test checks that those symbols survive into `libmain.so`.

### `cmake/web-wasm.cmake`

Fatal if `GE_ROOT` is unset or the compiler is not Emscripten (29-34). Imports `prebuilt/web-wasm` archives and does not run `verify-cook.py` (37-63), unlike `cmake/android-arm64.cmake` 110-124. A missing archive fails at generate or link, not as a cook mismatch. Link options include IDBFS and ASYNCIFY (142-151). No test.

### `docs/android-release.md`

Says release packaging never falls back to the debug keystore (4-6) and that `make ge/android-bundle` requires an upload key (121). `ge/android-release` is described as unsigned unless secrets are present (120). The Gradle template still assigns `signingConfigs.debug` (path 18). The local `jarsigner` check (185-197) is a human command, not a gate. No test.

### `docs/android-renderer-backend.md`

Design and device record, 227 lines. Probe requirements match `ge_vkprobe.c` (Vulkan at least 1.3, descriptor buffer, bufferDeviceAddress, dynamicRendering, synchronization2). The startup choice falls back to GLES (77-81). Section 3 still names a separate `libgevkprobe.so` (106) and the export `ge_sokol_bind_vulkan` (118). The shipped names are `ge_sokol_bind_vk` and `ge_vkprobe.c` on the Android libge list (`tools/ge-sources.mk` 96-97). The as-shipped section (216-220) is closer. Line 143 says the device-verified rows were run with `tools/vkprobe/build-cli.sh --run`, which is the probe-exit finding. Not a gate.

### `docs/audit/fable-2026-07.md`

Prior product audit, dated 2026-07-02/03. It is not this report and it is not a gate. F1 says engine `.d` files are generated and never `-include`d, citing `Module.mk:1139`. In this tree the only `.d` `-include` is `Module.mk` 1392 (`$(APP_OBJ:.o=.d)`), under the same false comment that pattern rules already track engine deps (1390-1391). The full read of `Module.mk` confirms the same hole at 1390-1392; the finding is below. F2/F3/F4 are the existing medium: only `sg_isvalid` and `sg_shutdown` are null-safe. F5 (length wrap) and F6 (unbounded `recvFrame`) are product bugs, not a test that cannot fail. F7 is refuted in this document. F8 (`recordPresent` with no pass) is product accounting. F9 (`downscale2x` on a zero side) is already path 4. Nothing here turns a failing check into a pass.

### `docs/audits/entropy-audit-2026-08-22.md`

Prior entropy audit, 2026-08-22, snapshot `49f1994`. Not this report and not a gate. The commands in its table were that auditor's runs; this pass did not re-run them. ENT-001 is the incremental-deps medium; its `Module.mk` cites have moved, and the only `.d` include is now 1392. ENT-003 is the standing-gate high. ENT-005 is the two-symbol null-safe medium. ENT-007 is the ged TLA appendix. ENT-008 is the `recordPresent` note already on `DirectRenderHost.mm`. It says `hygiene.yaml` is absent (410); that file exists now and is already ticked. Protocol 6/7/9 (191-198) matches `AGENTS.md` 565 and `STABILITY.md` 282 against `Protocol.h` 64. Nothing here turns a failing check into a pass.

### `docs/build-perf-2026-06-04.md`

Historical timing note, 2026-06-04. Claims `tools/prebuild.sh --libge-only` and `write-manifest.py --merge-existing-inputs` were added. The verification it names is `python3 tools/verify-prebuilds.py`, `make python-test`, and `make ruby-test` (96-98). Those commands were not re-run. Not a gate. The recorded times are not a current budget.

### `docs/command-stream-transport.md`

Design note, status proposed and spike-pending, revised 2026-07-14 to pass-through plus cache (3-5). H.264 stays the floor; spyder only relays bytes (21-28). Cites `CmdStream_test` class-1 byte counts as a provisional GO (502-514) and an OTA Present measurement that is explicitly not the motion-bandwidth win (516-540). Present does not compare pixels (already path 4). Apple has no `g_ge_sg_api` (480). "Fan-out" at 542 names a target subgraph, not a shared world. Not a test that exits 0. Nothing found.

### `docs/device-api-migration.md`

Migration inventory for T154, dated 2026-07-14. The early table says SP2T has no handlers (91). The shipped-status table says the snapshot rung is shipped (209-210). Acceptance item 10 names unit tests and a TiltBuggy proof. This file does not run them. Not a gate.

### `docs/device-api.md`

Games talk only to `ge::Context`. Desktop and mobile are compile-time products; `make server` is the stream host. Each session runs its own game instance (99-127). Shared-world broadcast is called an interim defect, and `GE_BROADCAST=1` is the explicit opt-in (121-122). That matches `ServerSession` (path 1). The stale fan-out wording is the session-host header and `docs/globals-audit.md`, not this file. Latency at most 150 ms (176-178) is the live tier the t156 oracle already covers. Not a test.

### `docs/ge-remote.md`

Banner says the Dawn command stream and `ged` are superseded (1). The body still describes building Dawn players and scanning `ge-remote://`. Not a test. Not a current gate.

### `docs/globals-audit.md`

2026-07-27 table of process-global state, mostly marked fixed under T174/T175. Lines 4-6 still say the stream server runs single-world fan-out. `ServerSession.mm` now spawns one child per attach unless `GE_BROADCAST=1`. The `text.cpp` row still calls the FreeType library unsynchronised; `include/ge/text.h` says face create is mutex-guarded, and the `src/text.cpp` appendix does not mention a lock. Not a gate.

### `docs/iap-testing.md`

Human protocol for sandbox, license testers, TestFlight, and Play Internal. Not a test. The local-mode section describes `GE_IAP_MODE=local`, the production fallback when the local class or `StoreKit.storekit` is missing (130-134), and the Android default that maps every product to `android.test.purchased` (149-152). Credentials stay out of git (194-198). The high finding already covers the unit test that copies that remap and the `CHECK(true)`.

### `docs/ios26-orientation-letterbox-findings.md`

Research record, 2026-07-15. Says the letterbox is the iPadOS 26 compositor, not an engine bug (11-13). Rows 2-3 measured `UIRequiresFullScreen` and `UIDesignRequiresCompatibility` as inert (34-35). Recommends a third clause in AGENTS.md and says the `UIRequiresFullScreen` comments in `sample/tiltbuggy/ios/Info.plist` and `tools/ios-template/Info.plist.in` are stale on 26+ (77). Not a test. Those two plists are still unread.

### `docs/ios26-orientation-letterbox-handoff.md`

Handoff, not a test. Sections 1-10 treat the M5 letterbox as an engine or presentation bug. Section 11 (341-364) retracts that: the same binary forces landscape glass on M5 (`window.bounds` equals the landscape screen, Sokol 2752×2064), and the simctl black bars are the Simulator host mapping a landscape guest onto portrait `nativeBounds`. Retained code is early `playerForceOrientation`, the SDL glass-VC swizzle, and a TN3192 freeze only after the interface matches the mask. The findings doc is already ticked. No orientation-mapping finding.

### `docs/judging.md`

Says `scripts/judge` exits 0 only on `VERDICT: CONFIRMED`, and that an achieve without a verdict is invalid. The judge script is already covered by the CONFIRMED-substring finding. No Makefile or workflow names `scripts/judge`.

### `docs/papers/adreno-830-bgfx-vulkan-crash.md`

Historical record, 2026-04-18. The status line says ge no longer ships Android Vulkan and that direct mode uses OpenGL ES 3.2. The body describes a bgfx draw crash on Adreno 830 (`src/BgfxContext.mm`, bgfx `7ac84ae6d`). The current renderer is sokol (`sample/tiltbuggy/src/Renderer.cpp` is already read). Not a test and not a gate. The paper's file names are not current-tree facts.

### `docs/papers/physics-temporal-optimization.md`

Research record. Says ge has no physics engine of its own (3) and that Box2D wants a fixed outer `dt` (22). Design notes only. No test. Nothing that cannot fail.

### `docs/plans/upstream-bgfx-ios-rotation.md`

Obsolete 2026-06-30 plan (3-6). The banner says bgfx, the `bgfx-drawable-as-truth` patch, and the submodules were removed when the renderer moved to sokol. Not a gate. Step 3 still tells a session to run `scripts/apply-vendor-patches.sh` and expect "OK bgfx-drawable-as-truth.patch — already applied" (253-254). The live script's empty TARGETS line is already appendix. Nothing found.

### `docs/play-console.md`

Human Console process. Points at `android-release.md` for the upload key and `make ge/android-bundle` (49-50). Step 3 asks a person to match the upload-key SHA-256 with `keytool -list -v` (57). It does not inspect an AAB. Path 18 stands. No test.

### `docs/release-setup.md`

Human setup. The env names match preflight (`APP_STORE_CONNECT_API_KEY_*`, 41-43), not the names in `skills/onboard/SKILL.md`. Says `make ship-preflight` should print `READY` (96-97). Documents that the iOS GitHub job stays `if: false` (179-180), which matches the standing-gate finding. Android signing points at `android-release.md` (160-161). No test.

### `docs/rendering-library-choice.md`

The status line still says bgfx remains in use (5), and the sources list marks T38 deferred until releases ship (215). The reversal section (137-163) defers the sokol move until esfera2, multimaze2, and yourworld2 ship. The tree's renderer is sokol. Historical decision record. Not a test and not a gate.

### `docs/vendor-prebuilds.md`

Archives are a local cache, not git (7-10). `prebuilt/` is cooked by `ensure-prebuilt.sh` (verify-manifest and verify-cook). `vendor/sdl3/lib/` is cooked by `ensure-sdl.sh`, which asks only whether the archive exists (82-90). Partial `--libge-only` cooks are described as gone (119-122). `tools/prebuild.sh` accepts the flag, prints that it is removed, and still cooks the full tree (48-52). `verify-cook.py` is the link-time gate (129-131). `verify-manifest.py` is the staleness oracle (132-136). `verify-prebuilds.py` rejects committed binaries (144). The writer and the verifiers are excluded from the manifest scripts set (146-149). `GE_SKIP_ENSURE_PREBUILT=1` is the documented opt-out (201, 219). Matches the unwired-cook finding. Not a new gate.

### `docs/web-platform.md`

Says `shouldQuit` never trips in a browser, so `onShutdown` does not run (65-67). The verification section cites scratchpad scripts that are not in this tree (75-76). Persistence is `tools/web-template/pre.js` (ranked path 17). No in-repo test is named.

### `fastlane/Fastfile`

Lanes: `sync_certs` (readonly match), `rotate_certs` (raises without `app_identifier`, 61), `register_dev_devices` (errors on an empty list, 102-107), `build_ipa` (gym), `upload_testflight` (pilot), `submit_release` (`force` and `automatic_release` true, 167-175). `asc_api_key` uses `ENV.fetch` (36-38). No test in this file. The missing-IPA check is `tools/ship/build.sh` (finding).

### `fastlane/Matchfile.example`

Template. `git_url` is `YOUR_ORG/YOUR_CERTS_REPO`, `team_id` is `YOUR_TEAM_ID`, `type` is `appstore`. The comment says the live Matchfile belongs in the consuming game. No test.

### `formal/GedSessionLifecycle.cfg`

TLC config: `MaxServers = 2`, `MaxPlayers = 3`, invariant `Safety`. No liveness. No Makefile target runs `formal/tlc` on it.

### `formal/GedSessionLifecycle.tla`

TLA+ of the removed ged daemon (`daemon.go` session set, active server, bridge flags). `Safety` (343-345) is TypeOK, ActiveServerValid, SessionServerValid, BridgeSafety, ActiveServerExists, BridgedServerAlive, and WireRequiresServer. The matching `.cfg` and the trace module are already ticked. hygiene.yaml marks TLC skipped. No Makefile target runs this file. Not a live gate, and not a check that passes while skipping.

### `formal/GedSessionLifecycle_TTrace_1772415432.tla`

TLC error-trace replay for `GedSessionLifecycle`. `_inv` is the negation of one concrete state (14-31). `CHECK_DEADLOCK` is false (156-158). hygiene.yaml marks live TLC skipped because these models are the removed ged daemon. No Makefile target runs this file.

### `formal/GedWireHandshake.cfg`

TLC config: `MaxFrames = 4`, `InitialCredits = 2`, invariant `Safety`. `EventuallyRenders` and `RecoveryAfterSessionEnd` are commented out (11-12), with a note that liveness needs a stable wire. A TLC run of this config cannot fail those properties. Nothing in Make or CI names this file.

### `formal/GedWireHandshake.tla`

TLA+ of the player/ged/server handshake and credit-based frames. `Safety` (370-371) is HandshakeOrder, CreditsSafe, CreditConservation, BridgeRequirements, and ServerRenderingValid. Liveness `EventuallyRenders` and `RecoveryAfterSessionEnd` (386-392) is documented as not checked by default; the `.cfg` already comments those properties out. Cited sources include the removed daemon. Not a live gate.

### `formal/tlc`

Shell wrapper: `exec java ... tlc2.TLC` with the matching `.cfg`. A missing jar or a TLC error is java's exit code. No `|| true`. Not a `make check` target.

### `hygiene.yaml`

Declared posture, not a test runner. `correctness.pr-ci` is planned and says unit tests run on the laptop, not in GitHub Actions (113-124), which matches the standing-gate finding. `correctness.matrix` and `correctness.dispatch-null-safe` are present because the make targets exist (59-67, 86-93). The baseline hole and the two-function null check are the existing findings. `correctness.tlc` is skipped (149-159). `build.prebuilt-verify` points at `verify-prebuilds.yml`, which hashes committed binaries, not `verify-cook.py`.

### `include/ge/AccelScreen.h`

Inline `pickScreenOrientation` prefers a non-UNKNOWN platform value, else SDL. `rotateAccelToScreen` maps LANDSCAPE to (-y, x), LANDSCAPE_FLIPPED to (y, -x), PORTRAIT_FLIPPED to (-x, -y), and PORTRAIT / UNKNOWN to identity. `AccelScreen_test.cpp` pins those numbers. The header has no other branch.

### `include/ge/CmdStream.h`

Declarations plus an inline FNV-1a hash. Writer, Reader, Cache, LiveCapture, SyntheticScene, and H264Estimate are declared; the bodies are other translation units already read. `frameBegin` writes a zero content size as-is and the comment says the player falls back to window aspect (173-174). Image recipes are disabled by default (381-388). Present is the legacy multi-megabyte path. `CmdStream_test.cpp` is the oracle and does not compare pixels (path 4). Nothing in this header turns a wrong decode into a pass.

### `include/ge/CubeSphere.h`

Declarations for face UV, tile rects, and the ancestor remap. The comment says an ancestor level above `level` is undefined (86-87). Bodies are in `src/CubeSphere.cpp`, read this pass. No logic in the header.

### `include/ge/DampedRotation.h`

Header-only. Release speed is displacement over samples inside 0.02 s (114-127). A single sample stores `instant` (122-123). `setAngularVelocity` clears the ring (26-33). `src/DampedRotation_test.cpp` is the suite; the self-comparison case is the existing low, and the 12 rad/s case is an absolute pin. Nothing in this header turns a wrong result into a pass.

### `include/ge/DampedValue.h`

`update` adds `velocity * dt` and multiplies velocity by `damping^(60*dt)`, then zeros velocity under `1e-6`. `isMoving` is `velocity_ != 0`. `Rect_constexpr_test.cpp` static-asserts the type. No runtime case calls `update`. Nothing that cannot fail.

### `include/ge/DeltaTimer.h`

`tick` returns seconds from `SDL_GetTicks` since the last call. `reset` samples now. No test file. Nothing that cannot fail; the timer is untested.

### `include/ge/DeviceTier.h`

Declares `tierFor` as the pure rule and `queryDeviceTier` as that rule plus RAM and a live sokol check. `kFullTierMinRamBytes` is 5.5 GiB. No logic. `DeviceTier_test.cpp` pins `tierFor` and `levelCap`.

### `include/ge/FileIO.h`

Declares `openFile`. The body is the already-read `src/FileIO.cpp`: a missing file returns an istream with `failbit` set, not null.

### `include/ge/FontLoader.h`

Declares `resolveFont`. A failed `system:` URI throws and is memoized. `file:` does not check that the file exists. The body is still unread. Text tests return before `CHECK` when no font resolves (finding).

### `include/ge/FrameLog.h`

Double-buffered timing log. `record` locks and appends. The dumper thread sleeps 2s in `SDL_Delay`, swaps buffers, and calls the analyse function. `running` is a plain bool written from the destructor and read from that thread. No test names `FrameLog`. Nothing that cannot fail, because nothing asserts it.

### `include/ge/GeTexFormat.h`

`GeTexHeader` is 16 bytes (`static_assert`). Magic is `GETX`. Encodings are ASTC 4x4, PNG, ETC2 RGBA8. `decodeGetexBytes` checks the magic. No separate test of the struct.

### `include/ge/GlobeController.h`

Header-only. `GlobeController_test.cpp` pins drag axis, flick inertia, onRedraw, and the sim clock. A pinch with `lastPinchDist_ > 0.1` and a new distance of 0 takes `log(0)` (79-80). `releaseGesture` clears the gesture and calls `setAngularVelocity` with the current velocity (241-249), which clears the release ring. Nothing here turns a wrong drag into a pass.

### `include/ge/ImageDiff.h`

`compareCPU` returns `{0, 0, false}` when a pointer is null or a size is 0. A caller that reads only `rms` would treat that as identical. No test in the tree calls `compareCPU`.

### `include/ge/InputScript.h`

`loadInputScript` returns false when the file cannot be opened (44). A malformed line is logged and skipped, and the function still returns true (127-131), including when every line was skipped. `InputScriptPlayer::poll` delivers events whose `atMs` is at or before the elapsed clock (150-152). The header says a typo must not reorder a gesture. The skipped line is omitted, not reordered.

### `include/ge/Linalg.h`

Re-exports `linalg::aliases` and a fixed set of free functions into `ge::la`, plus `ge::Color`. No test of its own. Callers are pinned elsewhere.

### `include/ge/ManifestSchema.h`

JSON types for a mesh manifest. `from_json` uses `j.at` for `meshes`, `version`, `mesh_file`, `textures`, and `models`, so a missing key throws. `meta` is optional (44-46). No `*_test` names `ManifestDoc` or `MeshRef`.

### `include/ge/MemoryFootprint.h`

Declares the footprint queries, `publishMemoryFootprint`, and `memoryFootprintSampleDue`. The due helper treats `time_point::min()` as due so the first sample is not lost to a clock subtraction. `MemoryFootprint_test.cpp` pins that helper. The header has no other logic.

### `include/ge/Model.h`

`isValid` requires both the mesh and a non-null valid texture. The body of the constructor is the already-read `src/Model.cpp`. No test.

### `include/ge/ModelFormat.h`

`MeshVertex` is five floats. `static_assert` requires 20 bytes, which is the stride `drawSolid` warns about and then ignores. No runtime test.

### `include/ge/Pass.h`

Declares the move-only pass, `offscreenPass`, and `makePass`. No implementation. The host that ends the swapchain pass is elsewhere.

### `include/ge/Protocol.h`

Wire magics, `DeviceInfo`, `SafeAreaUpdate`, `ViewerLifecycle`, `SessionConfig`, and `kProtocolVersion` 9. `static_assert` covers `MessageHeader` (8 bytes) and two magics (202-204). No assert pins `sizeof(DeviceInfo)` or the other payloads against the spyder header the comment names. No unit test includes this file for layout. Nothing here is a test that cannot fail.

### `include/ge/RefreshRateBoost.h`

Declares the press counter. Platform bodies are the four TUs now read. The header has no logic.

### `include/ge/RenderHost.h`

Interface. `paused`, `drawSafeInsetsInPts`, and `uiSafeInsetsInPts` default to false or zeros (81-89). The comment at 63 still mentions `ServerWireBridge`. No logic that can pass a test. The host body is the already-read `DirectRenderHost`.

### `include/ge/Resource.h`

Declares `resource`, `shaderDir`, `renderShaderDir`. The comment at line 9 says Android prepends the bundle path. `src/Resource.cpp` 21-24 leaves the Android prefix empty so `SDL_IOFromFile` sees a relative asset path. The comment is stale. No test of either function.

### `include/ge/SdlContext.h`

Declarations for `EventWatchHandle` and `SdlContext`. No logic. The bodies are the unread `src/SdlContext.cpp` and `src/SdlContext_android.cpp`.

### `include/ge/SeatPolicy.h`

First attach is primary. `onDetach` returns true only when that seat leaves. `acceptDeviceInfo` and `acceptSafeArea` are `isPrimary`. `acceptSdlEvent` (58-63) drops every event from a non-primary seat, including the event type (`(void)ev`). `SeatPolicy_test.cpp` pins attach, detach, promote, and the drop. The cases can fail.

### `include/ge/SessionHost.h`

Public session types, now read in full. `Rect` is header-only; `Rect_test.cpp` is the suite. `shouldReportMetrics` (601-608) returns false for a non-positive fps and true on the first valid reading; `metrics_test.cpp` is the suite. `renderToPng` / `renderBatch` are declared here; the skip-and-count body is `SessionHost.mm`, already read. The immersive comment still names `Context::rect()` (739). The header no longer has that accessor. Nothing in this file turns a wrong rect or a missed metrics report into a pass.

### `include/ge/Signal.h`

`guardCallback` calls `fn` raw when diagnostics are off (62-64) or when the TU has no exceptions (76-78). Otherwise it logs and rethrows (68-73). `Signal_test.cpp` is the case already cited in ranked path 13. The template itself can fail to compile a missed rethrow; it does not swallow the exception.

### `include/ge/SokolContext.h`

Declarations. The banner still says macOS Metal only and that iOS and Android come later (4-5). `ready`, `onBackground`, and `captureNextFrame` match the platform TUs already read. No logic.

### `include/ge/StreamHostPolicy.h`

Header-only. A server build, or a missing pref path, uses `:memory:` (42-44). `sanitizeGameId` strips leading dots (63). `dumpSqliteMain` returns false on a null db or an empty serialize (93-98). `loadSqliteMain` returns false on a failed deserialize (117-119). The comment says unit tests drive these functions. Nothing in this header turns a failure into success.

### `include/ge/TextureEncoder.h`

Declares `textureToFile`. The body is the unread encoder TU. No logic here.

### `include/ge/TilePack.h`

Declares `TilePyramid::open`, `pump`, residency, and `resolve`. The comment says an invalid view happens only before `baseResident()`. `resolve` (`src/tilepack_load.cpp` 525) also returns invalid when no ancestor texture is resident, including a level-0 miss. The load tests do not call `resolve`.

### `include/ge/TilePackFormat.h`

On-disk structs with `static_assert` sizes 24, 32, and 16, plus `geTilePlaneTileCount` and `geTileEntryIndex`. `TilePackFormat_test.cpp` pins the index math. The asserts are compile-time.

### `include/ge/Tweak.h`

Header-only. `get`/`set` are atomic. `loadOverrides` opens sqlite and swallows a bad JSON row (216). `parseAndApply` returns false on bad JSON or an unknown name (288-305). `parseAndReset` treats any body that contains the substring `"all"` as reset-all (309-311). `allToJson` interpolates the name without escaping (278). The tweak tests already read can fail. The duplicate `using Color` alias (39 and 42) is the same type twice.

### `include/ge/VideoDecoder.h`

Declares `VideoDecoder` and `VideoFrame` plane layouts. No implementation. The three bodies are now read. `tools/ge-sources.mk` compiles only the Apple file. `VideoRoundtrip_test.cpp` is the desktop round-trip under ranked path 3.

### `include/ge/VideoEncoder.h`

Declares `encode`, `flush`, and `resize`. The comment (18-20) says the pixel path swaps RGBA to BGRA. The parameter is named `bgraPixels` (35). The body (`VideoEncoder_apple.mm` 191) names the same pointer `rgbaPixels` and swaps R with B. No separate test of that swap.

### `include/ge/ViewerMetrics.h`

Header-only. `fitContentRect` returns zeros for a non-positive window when the aspect or size is invalid (49-54). `mapWindowRectToContentInsets` returns empty insets when the surface or window is non-positive (77). A disjoint safe rect sets x0 and y0 to the full surface in points and leaves x1 and y1 zero (98-101). `snapshot` returns a zero window when `valid` is false (168). `applySafeArea` does not set `valid`. A DeviceClass outside 0..3 becomes Unknown (173-175). `src/ViewerMetrics_test.cpp` is already read and pins the letterbox and inset maps. Those checks can fail. Nothing here turns a wrong inset into a pass.

### `include/ge/WebSocketClient.h`

Public `WsConnection`. Adds `setRecvTimeout` (24). `src/bridge/WebSocketClient.cpp` includes this header and defines `setRecvTimeout` (248). `src/WebSocketClient.h` is a second declaration that nothing includes.

### `include/ge/WireSdlEvent.h`

`packSdlEvent` writes magic, `sizeof(SDL_Event)`, and the event bytes. `unpackSdlEvent` rejects a short buffer, the wrong magic, `length < sizeof(SDL_Event)`, or `n` shorter than the declared length, then copies `sizeof(SDL_Event)` only. `AccelSynth_test.cpp` round-trips through these. The cases can fail.

### `include/ge/appchannel.h`

Declarations. The comment at 11 says the channel waits for `spyder_version` and `accepted_methods`. The body only requires `spyder_version` (path 19). Public `flush` (78) is the bounded `flushFor`. The `flush` RPC uses the unbounded queue wait (path 19). Release builds are documented as no-ops (22-23). No logic beyond `kNominalStepDt`.

### `include/ge/audio.h`

Declares `registerDevice`, pause/resume, and the four lifecycle hooks. `Registration::operator bool` is `id_ != 0`. No other logic. `audio_test.cpp` is already read (ranked path 10).

### `include/ge/box2d_render.h`

`renderWhileAwake` registers `b2World_GetAwakeBodyCount(world) > 0`. `box2d_slice_test.cpp` drives that predicate across sleep. Nothing that cannot fail.

### `include/ge/box2d_slice.h`

Header-only. `worldGeometry` walks `b2World_OverlapAABB` and groups shapes by body (100-130). An unknown shape type becomes `"other"` (87-88). No `*_test` in this file. libge does not link box2d. Nothing that cannot fail.

### `include/ge/button.h`

Declarations plus `rectHitTest` and `setHitRect` (150-157). `highlighted` is `phase == PressedInside` (111). Bodies are in the already-read `src/button.cpp`. The button tests call `publishHitTarget`. Nothing new.

### `include/ge/debug.h`

Declarations. `segmentsForQuality` and `hudLabel` are the pure seams `debug_test.cpp` calls. `enabled()` is documented as latching `GE_DEBUG_OVERLAY` (45-47), matching `src/debug.cpp`. Bodies are in that file, already read. No logic here that cannot fail.

### `include/ge/gesture.h`

`isHorizontalSwipe` is `|dx| > threshold` and `|dx| > |dy| * dominanceRatio` (default 1.5). Vertical swaps the axes. `gesture_test.cpp` pins this. The cases can fail.

### `include/ge/hint.h`

Declarations and clip types. `Player::pointers` returns `states_` (189). `DevicePose` is in the API and the comment says no built-in clip emits it (76-77). Builders are declared; the already-read player tests pin tags and samples. Nothing that cannot fail in the header.

### `include/ge/hint_hand.h`

Declarations. `layoutPointingHand` is the CPU layout; `drawHand` is the GPU draw. `softReach` and `hardReach` are marked unused (62-63). The body is the unread `src/hint_hand.cpp`. No logic in the header.

### `include/ge/hint_input.h`

Declarations. `kSyntheticTouchId` is `0x53503247` (55). `isSyntheticFinger` is not inline. `InputDriver` is opt-in. The body is `src/hint_input.cpp`, read this pass. No logic in the header.

### `include/ge/iap.h`

Public catalogue, `owned`, `buy`, `restore`, and `testing::setOwned`. Lines 103-106 promise the cache is updated before the restore callback. Apple breaks that (finding). Lines 109-112 say platform testing calls are no-ops; `AppleStore::testingSetOwned` (182-184) only logs. No logic in the header.

### `include/ge/layout.h`

`gridX` and `gridY` are `margin + index * (size + gap)`, including a negative index. `layout_test.cpp` pins them. Nothing that cannot fail.

### `include/ge/log.h`

Declares `ge::log::install`. The body is another file. No logic here.

### `include/ge/long_press.h`

Declares `LongPressWatcher`. No logic. `src/long_press.cpp` and `src/long_press_test.cpp` are already read.

### `include/ge/manifest.h`

Declares `readBuildManifest` and `BuildManifest`. The comment says the result is cached and that a missing file is nullopt. The body is `src/manifest.cpp`, already covered by the second-parser finding. No logic in this header.

### `include/ge/metrics.h`

Declarations plus the `metric<T>` assignment, which writes only when the series is armed (105-107). The header says the surface is a no-op under `NDEBUG`. The body is the unread `src/metrics.cpp`. No other logic.

### `include/ge/ortho.h`

Inline. `letterbox` and `screenToContent` go through `contentVisible` (46-57), which divides by `screen.y` or `screen.x`. A zero screen is 0/0, and `letterbox` then divides by the visible width and height (65-68). `tilt` returns identity when the angle is under `1e-4` or `aspect <= 0` (113-115). `src/Ortho_test.cpp` pins positive sizes. It does not pass a zero screen. Not a cannot-fail test.

### `include/ge/png.h`

Declares `loadImage`, `imageFromSurface`, and `writePng`. Bodies are in `src/png.cpp`, already read. The premul-test finding stands. This header has no logic.

### `include/ge/sdl_input.h`

Declares `fromSdl`. `sdlPointerEventConverter` calls it with `ctx.fullRectInPts().size()` on every event. `src/sdl_input.cpp` and `sdl_input_test.cpp` are already read; the tests call `fromSdl`, not this lambda. The lambda has no branch.

### `include/ge/solid.h`

Declares `drawSolid`. The body warns and still draws when `vertex_stride != 20` (ranked path 4). No unit test calls it.

### `include/ge/sprite.h`

Declarations. `isNull` is `tex.id == SG_INVALID_ID` (46). `spriteReleaseCount` is the test seam (66). Bodies are in the already-read `src/sprite.cpp`. `sprite_test.cpp` pins the plan and the release count. Nothing new.

### `include/ge/svg.h`

Declarations. `SvgPixels::isNull` is `rgba.empty()` (26). `hitTestSvgAt` is documented as centre plus an 8-point ring (107-112). Bodies are in the already-read `src/svg.cpp`. The fingertip case that accepts either element is the existing medium finding. Nothing new in the header.

### `include/ge/text.h`

Declares `rasterizeTextToPixels`, `rasterizeTextToPixelsFromMemory`, and `rasterizeText`. `TextPixels::isNull` is `rgba.empty()`. The body is the already-read `src/text.cpp`. The font-skip finding stands. No new logic here.

### `include/ge/texture.h`

Declares `textureCandidatePaths`, `resolveTexturePath`, `loadTexture`, and `loadCube`. `GpuTexture::isNull` is `image.id == SG_INVALID_ID`. Path-order tests already cover `textureCandidatePaths`. The getex upload finding is in `src/texture_load.cpp`. No logic in this header beyond `isNull`.

### `include/ge/transform.h`

`frame` builds a basis from the rect. `frameCentered` calls `Rect::centered`. `frameRotated` rotates that frame by `angle` (65-80). `src/transform_test.cpp` is already read and has cases for angle 0 and a quarter turn.

### `ios/StoreKit.storekit`

Local-IAP template. Non-consumable `com.example.app.pro` and consumable `com.example.app.hints_10`. Comments say to copy it into the consuming app. The desktop local-IAP finding stands. No test loads this JSON.

### `sample/tiltbuggy/Makefile`

Includes `ge/Module.mk` and `fixtures/render.mk`. `update-baselines` re-runs two cells with `VR_UPDATE_MODE=1`, which blesses screenshots. It is not a prerequisite of `check`. No test of its own. Nothing that cannot fail, because it does not assert.

### `sample/tiltbuggy/fixtures/default.json`

Empty object. `manifest.json` names it as a render state. `render-test` is not on `make check` (finding above). The file itself has no assertion.

### `sample/tiltbuggy/fixtures/hint-double-tap.json`

Hint seek `{kind: double-tap, time: 0.76, from: [0.5, 0.55]}`. Render-golden input. Not on `make check`.

### `sample/tiltbuggy/fixtures/hint-drag-mid.json`

Hint seek `{kind: drag, time: 0.95, from: [0.3, 0.7], to: [0.7, 0.35]}`. Render-golden input. Not on `make check`.

### `sample/tiltbuggy/fixtures/hint-long-press.json`

Hint seek `{kind: long-press, time: 1.0, from: [0.5, 0.55]}`. Render-golden input. Not on `make check`.

### `sample/tiltbuggy/fixtures/hint-pinch-rotate.json`

Hint seek `{kind: pinch-rotate, time: 0.8, from/to}`. Render-golden input. Not on `make check`.

### `sample/tiltbuggy/fixtures/hint-pinch-zoom.json`

Hint seek `{kind: pinch-zoom, time: 0.75, from/to}`. Render-golden input. Not on `make check`.

### `sample/tiltbuggy/fixtures/hint-ring-tap.json`

Hint seek `{kind: tap, time: 0.62, style: ring}`. Render-golden input. Not on `make check`.

### `sample/tiltbuggy/fixtures/hint-swipe-mid.json`

Hint seek `{kind: swipe, time: 0.65, from/to}`. Render-golden input. Not on `make check`.

### `sample/tiltbuggy/fixtures/hint-tap-hover.json`

Hint seek `{kind: tap, time: 0.35}`. Render-golden input. Not on `make check`.

### `sample/tiltbuggy/fixtures/hint-tap-press.json`

Hint seek `{kind: tap, time: 0.52}`. Render-golden input. Not on `make check`.

### `sample/tiltbuggy/fixtures/manifest.json`

Lists twelve state files and `build/render/*.png` outputs, including the nine hint fixtures. The golden compare lives in `fixtures/render.mk`, already read, and is not a prerequisite of `make check`.

### `sample/tiltbuggy/fixtures/pro.json`

State `pro: true` and a buggy pose. Input to the headless render golden, which `make check` does not run.

### `sample/tiltbuggy/fixtures/render.mk`

Defines render-test (imgdiff vs committed goldens, RMS 0.03) and a separate update-render-goldens bless target. The comparison can fail. Neither target is a prerequisite of make bullseye or make check. Nothing tautological in the makefile itself.

### `sample/tiltbuggy/fixtures/tilted.json`

State with gravity and a buggy pose. Same render-golden input. No assertion in the file.

### `sample/tiltbuggy/fonts/LICENSE-Roboto`

Apache-2.0 text for the Roboto face, 201 lines. No test.

### `sample/tiltbuggy/fonts/README.md`

Names the web font files `fonts/sans-serif.ttf` and `fonts/sans-serif-bold.ttf` (Roboto, Apache-2.0) and says native builds ignore the directory. No test checks that those files resolve.

### `sample/tiltbuggy/icons/icon.svg`

1024 square icon: dirt field, ice pond, yellow buggy. No script, no test rasterizes this file.

### `sample/tiltbuggy/oracle/.gitignore`

Ignores `build/`. No logic.

### `sample/tiltbuggy/oracle/build.sh`

Compiles the Chipmunk oracle and links `harness.cpp` against a hardcoded checkout of ge and Chipmunk2D. `make -C $TB || true` (line 16) drops a Scene build failure; the following link then fails if `Scene.o` is missing. Not a `make` target. See the harness finding.

### `sample/tiltbuggy/oracle/harness.cpp`

Steps Chipmunk `OldSim` and box2d `Scene` on the same seeded gravity and prints divergence percentiles. `main` always returns 0 (finding). No assertion.

### `sample/tiltbuggy/oracle/oracle.cpp`

Headless Chipmunk copy of the 2013 buggy: walls, chassis, steering limits, groove wheels, tread sensors, ice and dirt grip deltas, four substeps per frame. Included by the harness. No test calls it from `ge/TEST_SRC`. The constants are not pinned against a frozen trace.

### `sample/tiltbuggy/shaders/simple.glsl`

Sokol-shdc vertex and fragment pair. Multiplies position by `u_modelViewProj` and writes the vertex colour. No branch. Skimmed in full; nothing to assert.

### `sample/tiltbuggy/src/Renderer.cpp`

Draws the arena, buggy, and title. A missing title font is logged and the text sprite stays null (139-146); the frame still draws. A null tile sprite is skipped (189). `orthoMetal` divides by the view extents (60). No unit test calls `drawFrame`. Render goldens are the existing missing-gate finding.

### `sample/tiltbuggy/src/Renderer.h`

Declarations for `init`, `drawFrame`, `titleBannerRectInPts`, and an optional `overlay`. No logic. The body is the unread renderer TU.

### `sample/tiltbuggy/src/Scene.cpp`

Box2D port of the 2013 Chipmunk car, now read in full. `step` (357-378) applies rear grip on the chassis, front grip on the steering body, then the rotary damper, four substeps. A non-positive `dt` steps once at 0. Grip is per-tread and clamped at 0 (306-316). `tweakGripScale` and `tweakCameraZoom` (51-52) are registered and never read; the comment says wiring them is a follow-up. No unit test calls `step`. The Chipmunk-versus-box2d harness that always exits 0 is the existing medium. Nothing here turns a wrong pose into a pass.

### `sample/tiltbuggy/src/Scene.h`

Declarations for `step`, pose, grip, and surfaces. `allowBuggySleep` defaults false (43) so a gravity change is not stuck on a sleeping chassis. The body is the unread `Scene.cpp`. No logic in the header.

### `sample/tiltbuggy/src/main.cpp`

Sample host, now read in full. The single-file `render` path returns 1 when the state file is missing or invalid (777-783). `--isolate` uses that path. The in-process `--batch` path does not (finding below). `reset_pose` and the title-tap handler swallow a failed pose `INSERT` and the RPC still returns `ok` (377-388, 485-492). The periodic writer logs the failure (585-586). The geometry slice sets both bounds axes from `halfExtent` (336-337) while the arena's x extent is `halfWidth`. `LOG_TARGET` is still described at 207-208; the app channel is the log path. No unit test of this file. The golden loop not being in `make check` is the existing high.

### `sample/tiltcal/Makefile`

Sample app `com.squz.tiltcal`. Sets `APP_CXXFLAGS := -DTILTCAL_LOCK=0` and includes `Module.mk`. No test target.

### `sample/tiltcal/src/main.cpp`

Sample, not a test. Includes `<bgfx/bgfx.h>` (10). `onRender` takes `(int w, int h)` (133) and clears magenta `0xff00ffff` (134). `orientation` is 0 (179). No assertions. `sample/tiltcal/Makefile` includes `Module.mk` and has no test target. The magenta clear is a diagnostic color, not the matrix detector. No gate runs this file.

### `scripts/apply-vendor-patches.sh`

`TARGETS` is empty (17-19). An empty map prints `OK no patches registered` and exits 0 (21-24) before it looks at `vendor/patches`. A mapped patch that neither applies nor reverse-applies sets status 1 (46-48). An unmapped name warns and continues. A missing submodule is `SKIP` and continues. No Makefile or workflow calls this script. Not a gate.

### `scripts/hooks/post-checkout`

Git LFS `post-checkout`. Fails if `git-lfs` is missing. No test gate.

### `scripts/hooks/post-commit`

Git LFS `post-commit`. Fails if `git-lfs` is missing. No test gate.

### `scripts/hooks/post-merge`

Git LFS `post-merge`. Fails if `git-lfs` is missing. No test gate.

### `scripts/hooks/pre-commit`

Rejects staged binaries and an unlanded bullseye.yaml. Runs verify-prebuilds.py only when relevant paths are staged; otherwise exits 0. Does not run unit tests. Honest for the checks it names.

### `scripts/hooks/pre-push`

Only `git lfs pre-push`. No test gate.

### `scripts/judge`

Extracts one bullseye block and asks `claude -p` to write `verdicts/<id>/<stamp>.md`. Exit 0 if any line is `VERDICT: CONFIRMED`. See finding. Not a `make` target.

### `scripts/t156-oracle`

Runs tiltbuggy direct and stream for shift, finger, and accel gestures, then compares traces. Host commands use `|| true`; a missing trace fails in Python. Plateau and peak equality are differential (finding). Latency, arm, ease, and reversal are absolute. Not a `make` target.

### `scripts/t163-oracle`

Requires two child traces, opposite dominant gx, three sensor events each, a survivor gap over 2000 ms, and two "spawned child" log lines. Unparseable JSON lines are skipped with no cap (finding). Not a `make` target.

### `shaders/test.wgsl`

WGSL pass-through position plus a uniform colour in the fragment. No branch. Skimmed in full. No test compiles it.

### `skills/onboard/SKILL.md`

Agent prose. Step 5 exports `ASC_KEY_ID`, `ASC_ISSUER_ID`, and `ASC_KEY_FILEPATH` (77-79). `tools/ship/preflight.sh` requires `APP_STORE_CONNECT_API_KEY_*` (103-110). Step 10 says a passing `make ship-preflight` means the machine is ready (156-160). That is advice. Preflight still exits 1 when it is blocked. Not a gate.

### `skills/release-notes/SKILL.md`

Skill prose: draft CHANGELOG bullets from `git log <last-tag>..HEAD`, grouped by target prefix, and print them. It does not write a file unless asked. No test.

### `skills/ship-status/SKILL.md`

Skill prose: read `build/ship/*/manifest.json` under multimaze2, yourworld2, and esfera2 and print a table. A missing repo or a bad JSON is a note, not an abort. No test. The expected field names are an example; the skill says to adapt if they differ.

### `skills/ship/SKILL.md`

Prose for `/ge:ship`. It tells the agent to run `make ship-preflight` and then `make ship-alpha`, `ship-beta`, or `ship-release`, and to stop on a non-zero make. Not a gate. No assertion.

### `src/AccelScreen_test.cpp`

Pins rotateAccelToScreen and pickScreenOrientation numerically. DirectRenderHost::updateParallax is not called. The case at 53-60 is titled a round trip and applies landscape once; the two CHECKs still pin (-y, x) and can fail.

### `src/AccelSynth_test.cpp`

Shift, finger, and primary-button arming pin absolute tilt and a signed gravity. Wire parity is pack/unpack of the same `AccelSynth` plus those absolute pins (see ranked path 2). The header scan rejects `GE_SERVER_BUILD` in `AccelSynth.h`. The iOS-sim `realSensorAvailable` case is `#if TARGET_OS_SIMULATOR`, so the desktop unit-test binary does not compile it. Nothing that cannot fail inside the cases.

### `src/Attitude.h`

Declares `AttitudeProvider` and `makeAttitudeProvider`. No logic. The parallax consumer is `DirectRenderHost::updateParallax` (now read); the platform TUs are not.

### `src/Attitude_android.cpp`

Caches `SDL_GetAndroidJNIEnv` and the activity local ref (27-28). The destructor calls `DeleteGlobalRef` on that local ref (36). `valid` polls `getAttitude()[F` and, on a null array, returns the previous cache (48). The comment names `Activity.java.in`, which is not in the tree; the template activity is `ge.GeActivity`. No desktop test constructs this file.

### `src/Attitude_apple.mm`

Under `TARGET_OS_IOS`, the constructor starts device motion at 60 Hz. `valid()` is `deviceMotion != nil`. The factory returns nullptr when motion is unavailable. Every other target, including the desktop unit-test build, returns nullptr (60-62), the same contract as the stub. No test constructs the Apple provider.

### `src/Attitude_stub.cpp`

`makeAttitudeProvider` returns null. Desktop parallax stays zero. No test.

### `src/CmdStream.cpp`

Writer, Reader, cache, synthetic scene, and LiveCapture. `Reader::decode` returns false on a short read (440) and on a missing BlobRef (424-426). `present` LZ4-compresses when smaller; the pixel round-trip is the existing finding. `LiveCapture::end` (782-791) returns an empty payload when the frame had no sprite run, after images may already have been written. `estimateH264FullRes` is an order-of-magnitude floor, not a measured bitrate. Recipe registration is a no-op while `g_imageRecipesEnabled` is false (609).

### `src/CmdStream_test.cpp`

Cache put/get, BlobRef miss, and recipe size budgets call production `Writer` / `Reader`. Present LZ4 does not compare pixels (finding). `skipVisit` walks opcodes so a layout drift fails `decode`. Image-recipe register/unregister pins the count. GPU replay is untested.

### `src/Context.cpp`

Session context: rects, metrics EMA, render-on-demand flags, session registry. `Context_test.cpp` pins the flag machine. `ptsPerPixel` (150) divides by `pixelsPerPt` with no zero guard; `fullRectInPts` (139) substitutes 1, and the host refuses a non-positive scale. `swapchainPass` (186-188) returns a no-op pass when no factory is installed. `requestRedraw` pushes one `SDL_EVENT_USER` per false-to-true edge.

### `src/Context_test.cpp`

Pins the metrics EMA, shouldReportMetrics, continuous-rendering flag, redraw coalescing through a real SDL_PollEvent, render triggers, framesPresented, and renderWhenStateChanges. Comments at lines 91-92 and 124-125 leave the host idle block untested. fps*frameTime==1 is an accessor identity beside numeric EMA pins. Nothing that cannot fail.

### `src/CubeSphere.cpp`

Face basis and the inverse (17-51). `tilePatchMesh` divides by `gridN` (77-78); zero is undefined. `tileAncestorRemap` subtracts the ancestor level with no check that it is coarser (132). `cubeFaceUVForDir` divides by the dominant axis (50). The file comment says `CubeSphere_test.cpp` round-trips the basis. A zero direction or a zero grid is not guarded here.

### `src/CubeSphere_test.cpp`

Round-trips face UV, lon/lat, tile index, and patch winding against absolute pins and a fixed RNG seed. Honest.

### `src/CutoutInsets.h`

Declares `queryDisplayCutoutInsets` in pixels. No logic. Android and stub TUs are unread.

### `src/CutoutInsets_android.cpp`

JNI `getDisplayCutoutInsets`. Missing env, activity, or method returns zeros (22-31). A thrown Java call returns zeros (34-39). A length other than 4 leaves zeros. No desktop test constructs this file. Zeros are also the honest desktop cutout.

### `src/CutoutInsets_stub.cpp`

`queryDisplayCutoutInsets` returns zeros. The comment says Apple uses `SDL_GetWindowSafeArea` instead. No test.

### `src/DampedRotation_test.cpp`

Axis, decay, framerate independence, camera basis, and the 12 rad/s release window are absolute pins. The 'drag sequence is deterministic' case compares two identical calls (see finding). Otherwise honest.

### `src/DeviceTier.cpp`

`tierFor` (37-39) and `levelCap` (42-48) are the pure rules `DeviceTier_test.cpp` pins. `queryDeviceTier` returns default Legacy when `!sg_isvalid()` (53-55), which is the safer cap (levelCap 0), then pushes `device_tier` on the app channel (67-72). `platformPhysRamBytes` is defined in the unread platform TUs. Nothing that cannot fail.

### `src/DeviceTier_android.cpp`

`platformPhysRamBytes` is `sysinfo` totalram times mem_unit, or 0 on failure. A 0 with ASTC becomes Capped via `tierFor`, which is the safer cap. No test calls `sysinfo`.

### `src/DeviceTier_apple.mm`

`platformPhysRamBytes` is `sysctlbyname("hw.memsize")`, or 0 on failure. The simulator reports the host Mac. No test.

### `src/DeviceTier_stub.cpp`

Returns 0. With ASTC, `tierFor` yields Capped; without it, Legacy. The comment matches the rule. No test.

### `src/DeviceTier_test.cpp`

tierFor / levelCap with injected RAM and ASTC. Does not test the host probe that supplies those inputs. The pure function can fail.

### `src/FileIO.cpp`

`openFile` resolves `ge::resource` and reads through `SDL_IOFromFile`. A missing file returns an istream with `failbit` set (85-89), not null. Seek adjusts for unread buffer bytes (41-43). No unit test opens a file through it.

### `src/FontLoader_android.cpp`

No `#if` of its own. `tools/ge-sources.mk` lists it under `GE_SRC_ANDROID` (85). Known logical names probe `/system/fonts` and throw when none are readable (65-77). A failed URI is cached and rethrown (92-95). `file:` is stored unchecked (108-109). No desktop test compiles this file. The existing font-skip finding is the desktop `text_test.cpp` path.

### `src/FontLoader_apple.mm`

Family map is Helvetica, Times New Roman, and Menlo (32-38). An unknown name is passed through. `CTFontCreateWithName` can substitute Helvetica; the code compares the family and the PostScript name and throws when neither matches (120-142). A requested symbolic trait whose `CTFontCreateCopyWithSymbolicTraits` returns null keeps the regular face and does not throw (145-151). A missing URL or PostScript name throws (157-161). A failed `CFURLGetFileSystemRepresentation` throws (165-171). A `file:` name stores the path with face index 0 and does not check that the file exists (211-212). Failures cache an empty `FontRef` and rethrow (216-219). Positive results are cached (222-224). No test is named in this file. The desktop font-skip finding is `text_test.cpp`, not this fallback.

### `src/FontLoader_web.cpp`

Emscripten only (19). `system:` names map to `fonts/<name>.ttf`, and a bold name also tries the regular file (47-53). A missing file throws (71-74). Failures are cached and rethrown (88-91). No desktop test compiles this file.

### `src/GlobeController_test.cpp`

Drag axis, onRedraw, flick inertia, and sim-clock vs wall-clock are real. Two cases sleep 50 ms and 1050 ms; they can fail, and they can flake if the machine stalls. Not a tautology.

### `src/H264Sps_test.cpp`

Frozen expected bytes vs withNoReorder. Does not decode a stream or measure decoder delay. The byte check can fail.

### `src/Immersive.h`

Declares `applyImmersive`. No logic. Platform TUs are unread. `SessionHost.mm` calls it with `config.immersive` (272) and forces it off in `renderBatch` (369).

### `src/Immersive_android.cpp`

JNI `applyImmersive`. A missing env, activity, or method returns after a warn or a cleared exception (19-36). A Java exception is described and cleared (39-41). No test calls it.

### `src/Immersive_apple.mm`

Imports UIKit with no guard. `tools/ge-sources.mk` lists it under `GE_SRC_IOS_IMMERSIVE` (127). `applyImmersive` sets `g_immersive` and swizzles `prefersStatusBarHidden`. A missing method returns (32-33). A class already swizzled is skipped (36). No test. Nothing that cannot fail.

### `src/Immersive_stub.cpp`

`applyImmersive` is empty. iOS and Android are other TUs, still unread. No test.

### `src/MemoryFootprint.cpp`

`notePeak` keeps max(current, kernel peak). `publishMemoryFootprint` emits perf counters and the `ge-memory` scope (session id `0xFFFFFFF0`). `sampleMemoryFootprintIfDue` is gated by the already-tested clock. A zero sample means not measured. The existing test's `touched > 0` fence is already noted. Nothing new that cannot fail.

### `src/MemoryFootprint_android.cpp`

Reads `Pss:` from `/proc/self/smaps_rollup` and, on 0, RSS from `/proc/self/statm`. A missing file or a bad `sysconf` returns 0, which the header defines as not measured. Desktop unit tests compile the Apple TU, not this one. Nothing that cannot fail.

### `src/MemoryFootprint_apple.mm`

`task_info(TASK_VM_INFO)`. Failure returns `{}`. Current is `phys_footprint` when the count covers rev1. Kernel peak is set only when rev3 is present and the peak is non-zero. The desktop unit test runs this TU on macOS. The existing `touched > 0` fence does not assert the sample.

### `src/MemoryFootprint_internal.h`

`FootprintSample`: 0 means this platform cannot measure. Declares `platformFootprintSample`. No logic.

### `src/MemoryFootprint_stub.cpp`

`platformFootprintSample` returns `{}`. Desktop and web stay at 0. The unit test does not treat 0 as a measured footprint. Nothing found.

### `src/MemoryFootprint_test.cpp`

Calls sampleMemoryFootprintIfDue, physicalFootprintBytes, publishMemoryFootprint. The touched>0 check is a compiler fence on the test buffer. Can fail; the 32 MB growth threshold can also flake.

### `src/Model.cpp`

Stores a mesh and a non-owning texture pointer. No test, no branch.

### `src/Ortho_test.cpp`

Letterbox, pixelOrtho, screenToContent, and tilt are pinned to clip coordinates, including a sign check that +x tilt shortens the right edge. `frame` is not involved. Honest. `static_assert`s on matrix elements fail the build.

### `src/Pass.cpp`

RAII pass: destructor runs `onEnd`. `offscreenPass` begins a sokol pass and ends it on destroy. No unit test calls it. `swapchainPass` in the host is the production caller.

### `src/Rect_constexpr_test.cpp`

Compile-time static_asserts over Rect, frame, DampedValue, DampedRotation. No runtime TEST_CASE; the TU fails to compile if constexpr or the pinned values break. Honest.

### `src/Rect_test.cpp`

Absolute pins for constructors, half-open contains, intersect, inset via `adjusted`, and fit/fill (including the 320×480-in-1024×768 rect). The `if (r) CHECK(true)` lines are redundant with the casts above them. Honest.

### `src/Resource.cpp`

Absolute paths pass through. Android prefix is empty (21-24). Emscripten uses `/`. iOS uses `SDL_GetBasePath`. Desktop walks one directory up, or returns empty when SDL returns null (34). `shaderDir` suffixes: no-sokol and Emscripten `-gles`, Android Vulkan `-spirv` else `-gles`, Apple empty. No unit test. The header comment overstates the Android prefix. Nothing that cannot fail.

### `src/RunDirect.h`

Type-erased `ServerHook` and the `runDirectHosted` declaration. No logic. The loop is `SessionHost.mm`.

### `src/SdlContext.cpp`

Desktop window. `SDL_Init`, `SDL_CreateWindow`, or `SDL_Metal_CreateView` failure throws (55-77). `nativeSurface` returns the Metal layer, or null. No unit test constructs it. Nothing that cannot fail.

### `src/SdlContext_android.cpp`

Fullscreen high-density window. Init or create failure throws (54-66). `nativeSurface` polls the Android window pointer for 500 ms and then logs and returns null (86-92). No test. Nothing that cannot fail.

### `src/SeatPolicy_test.cpp`

Primary attach, input authority, detach, and explicit promote. Honest. Does not drive ServerSession.

### `src/SessionHost.mm`

`ge::run` installs the log sink and app channel, then calls `runServer` or `runDirectHosted` by `GE_SERVER_BUILD`. The loop paces a server build to 60 fps (112-123), skips draw while paused (165-167) or when render-on-demand is idle (185-191), and still runs `onUpdate` after `applyTimeControl`. Orientation hints (258-268) are not checked against the constants by `check-ios-orientation-path.py`. `renderBatch` counts frames that captured and wrote a PNG and returns that count (392-406); a failed item is logged and skipped. It is not in `make unit-test` (existing finding).

### `src/Signal.cpp`

`shouldQuit` is always false on Android, iOS, and Emscripten (36-44, 61-66). `installCrashHandlers` returns immediately under Emscripten (132-136) and otherwise installs SEGV, ABRT, BUS, ILL, and FPE. The handler writes stderr, logs, calls the public `appchannel::flush()` (121), then re-raises (125-126). `Signal_test.cpp` checks stderr and the rethrow (path 13). Nothing that swallows the signal.

### `src/Signal_test.cpp`

guardCallback rethrow, and a fork death-test that the child dies with SIGABRT and stderr contains the fatal-signal line. Honest. Does not check the app-channel log path.

### `src/SokolContext.mm`

Metal context. `SDL_Init` or `sg_setup` failure returns early and later frames no-op when there is no drawable (205-207, 245-246). Release builds set `framebufferOnly = YES` (128), which the comment says blocks using the drawable as a blit source; the screenshot blit is the dev path (256-293). `onBackground` is empty; `onForeground` drops the drawable (314-318). No unit test calls `beginFrame`. `playerContentRotationCwDegrees` is not referenced.

### `src/SokolContext_android.cpp`

Android Vulkan-or-GLES glue, compiled only under `__ANDROID__`. Probe accept tries Vulkan and falls back to GLES (926-941). `SDL_Init` failure leaves `m` null (921-923). `sgFormat` maps an unknown VkFormat to RGBA8 (99). GLES readback ignores `glGetError` (232). Vulkan capture returns without calling the sink when the map fails (772-790). No desktop test constructs it. Ranked path 6.

### `src/SokolContext_web.cpp`

Emscripten WebGL2, compiled only under `__EMSCRIPTEN__`. Init failures log and return (73-133). `endFrame` `glReadPixels` and always calls the sink (195-207). Context-loss recovery is named as not implemented (17). No test. Ranked path 12.

### `src/StreamDbPolicy_test.cpp`

Path policy pins plus a real sqlite dump/load round trip through dumpSqliteMain / loadSqliteMain on a temp file. Honest.

### `src/TextureEncoder.cpp`

Cook body for `textureToFile`. `astcEncode` uses swizzle `ASTCENC_SWZ_R, ASTCENC_SWZ_G, ASTCENC_SWZ_B, ASTCENC_SWZ_1` (78), so ASTC alpha is forced opaque. ETC2 copies alpha (111-114). PNG writes four channels (129-131). `textureToFile` (259-276) dispatches on the suffix and throws on an unknown one. `astcEncode` throws on config, alloc, or compress failure (53-85). `writeSqtex` throws when the file cannot be opened or `!out.good()` (179-206). `downscale2x` with a zero width or height still emits a pixel, leaves `n` at 0, and divides (21-38). No test calls `textureToFile`. See path 4. `tools/texenc.cpp` returns 1 when this throws.

### `src/TilePackFormat_test.cpp`

Calls cookTilePack on a temp raw plane and checks magic, dense entry spans, exact r8 value 200, and u16 300 as RG8 bytes 44,1. The capped file must be a byte prefix of the full file except fileSize. ASTC payload bytes are not decoded. Honest for the layout and the uncompressed planes.

### `src/VideoRoundtrip_test.cpp`

VideoEncoder to VideoDecoder, checks an R/B channel on the first decoded frame. Honest on a machine with VideoToolbox. `if (got) return` keeps the first frame; it is not a skip of the assertion.

### `src/ViewerMetrics_test.cpp`

Letterbox and safe-inset mapping, including draw vs ui, plus Context rects after setDrawSafeInsets. Honest.

### `src/WebSocketClient.h`

Second `WsConnection` declaration. It has no `setRecvTimeout`. Nothing in the tree includes this header. `src/bridge/WebSocketClient.cpp` includes `<ge/WebSocketClient.h>`.

### `src/appchannel.cpp`

Debug-only (`#ifndef NDEBUG`, line 16). Release stubs (1362-1369) make `applyTimeControl` return `realDt` and `active()` false. `push` (286-291) returns when `live_` is false and drops the oldest frame at 4096. `live_` becomes true only when a result object contains `spyder_version` (441-446). `sendFrame` (470-481) returns when the msgpack body exceeds 16 MB and ignores a failed `writeAll`. `flush` (299-305) waits with no timeout; the `flush` RPC (652-654) uses it. `flushFor` (310-313) times out and does not take `sendMu_`. A failed dial warns and `stopSender()` (340-351). `registerBuiltins` (590-592) will not replace a method already registered. `tweak_set` returns `{}` if the name is gone before the second `allToJson` (631-633). `appchannel_test.cpp` and `appchannel_scoping_test.cpp` drive the descriptor builders and `invokeMethodForTest`. They do not open a socket. Ranked path 19. Not a new severity.

### `src/appchannel_internal.h`

Declarations for the descriptor builders, `invokeMethodForTest`, `perfAccumulate`, and `resolveSessionParam`. Comment at 90-95: an absent session param uses the sole live session; a missing, unknown, or ambiguous id throws. Bodies are in `src/appchannel.cpp`. The tests already call these helpers. Nothing that cannot fail in the header.

### `src/appchannel_scoping_test.cpp`

Drives `invokeMethodForTest` for pause, step, speed, slices, save/restore msgpack, perf windows, and hit-target normalisation, then two live `Context`s for session isolation (slices, perf, buttons, capture sinks, sensor latch, viewer bit, metrics scopes). Getters are checked to run on the pumping thread. `resetSensorControl` is called. Honest. The socket dial and screenshot readback are not in this file.

### `src/appchannel_test.cpp`

buildSliceDescriptors, buildHitTargetsPayload, and buildMethodDescriptors are the production helpers; msgpack type tags are pinned. The log-push case is not (see finding): it round-trips a JSON object the test built.

### `src/audio.cpp`

Two depths. Audio resumes only when both are zero (36, 141-147, 162-168). `pauseAll` pauses devices and does not bump a depth (104-108), so `state()` can stay Active. `onForeground` and `onAudioFocusGained` ignore an extra gain. `audio_test.cpp` pins the depth machine. Nothing that cannot fail.

### `src/audio_apple.mm`

iOS `AVAudioSession` observers, installed from `DirectRenderHost`'s constructor. Interruption resume is gated on `shouldResume` (66-78). Headphone unplug pauses and immediately resumes (95-99). `audio_test.cpp` does not call `installAppleAudioObservers`. The file is empty on non-iOS (`TARGET_OS_IOS`).

### `src/audio_test.cpp`

Focus state machine via ge::audio::testing::reset. Device id 0 avoids SDL. pauseAll/resumeAll with no devices only checks state stays Active. The state machine can fail; a real SDL device is untested.

### `src/box2d_slice_test.cpp`

Real b2World: names, shapes, bodyState, and renderWhileAwake across step-to-sleep and SetAwake. Honest.

### `src/bridge/H264Sps.cpp`

`withNoReorder` returns nullopt on a short buffer, a non-SPS NAL (141), or a failed parse (179, 212), and otherwise rewrites `bitstream_restriction` so `max_num_reorder_frames` is 0. `H264Sps_test.cpp` pins bytes. No test measures decoder delay (ranked path 3). Nothing that cannot fail in this file.

### `src/bridge/H264Sps.h`

Declares `withNoReorder` and says the caller sends the original when the parse fails. No logic.

### `src/bridge/ServerSession.h`

Declares the relay session: start, stop, capture, cmdstream frame brackets, arm state, and the SP2T working db. The banner (18-19) still says every attach fans one encoded world out to every wire. `start()` in the `.mm` does that only when `GE_BROADCAST=1`.

### `src/bridge/ServerSession.mm`

Mother process. `start` (681-704) opens one wire when `GE_WIRE_SESSION` is set, otherwise spawns a child per `player_attached` (`spawnChild` 319-351, `posix_spawn`, child env `GE_WIRE_SESSION`). `GE_BROADCAST=1` is the shared-world fan-out. `openWire` (215-261) sends `SessionConfig` on the new wire only, marks the first attach primary, and sets `forceColdStart` so the next cmdstream frame clears the blob cache for every wire in that process. `sendWire` / `onEncoded` (204-212) write every open wire. `sendArmState` (298-317) goes to the primary only. `closeWireForSession` (354-376) is a no-op when the wire is already gone. `dispatchPlayerMessage` drops non-primary SDL, DeviceInfo, and safe-area (472-502). Lifecycle (514-546) is not seat-filtered: any wire can inject background, back, memory, and audio focus. A failed spawn (345-348) only logs. `SeatPolicy_test.cpp` does not construct this type. `scripts/t163-oracle` is unwired (finding above).

### `src/bridge/SessionHost_server.mm`

`runServer` sets the macOS Accessory policy, parses `GE_SERVER` with `atoi` (76-84), builds one `ServerSession`, and calls `runDirectHosted` with a hidden window. A bad port becomes 0 and is not rejected. Not in the desktop unit suite. Per-session worlds live in `ServerSession.mm`, now read: the default is one child process per attach (`GE_BROADCAST=1` is the shared world).

### `src/bridge/VideoDecoder_android.cpp`

MediaCodec NV12 path. Not listed in `tools/ge-sources.mk` (only `VideoDecoder_apple.mm` at line 160), so no unit test links it. `deliverFrame` labels any buffer at least `width*height*4` bytes as BGRA before it considers NV12 (235-238). `queueNal` shrinks an oversized NAL to the input buffer and still queues it (193-196). Every input timestamp is 0 (205). The configure-failure warn says BGRA was rejected (105-106); both attempts requested NV12. `setParameterSets` stores a 1280x720 placeholder (356-357) and adds Annex-B start codes, while the comment at 87 says the csd buffers are raw.

### `src/bridge/VideoDecoder_apple.mm`

VideoToolbox decoder. Requests BGRA. `decode` strips one Annex-B start code (170-181) and returns after a log on every CoreMedia or VideoToolbox error (210-212, 240-242, 257-259). `VideoRoundtrip_test.cpp` drives this file: `REQUIRE(got)` and the R/B checks can fail. Nothing in this file turns a failed decode into a callback.

### `src/bridge/VideoDecoder_ffmpeg.cpp`

Whole file is `#ifdef __ANDROID__`. Not in `tools/ge-sources.mk`. `avcodec_alloc_context3` is used at line 50 with no null check. `setParameterSets` logs that the codec opened (125) even when `open()` returned false (123). `avcodec_send_packet` errors are logged five times and then ignored (158-162). `decode` returns immediately when the codec never opened (129). No test calls it.

### `src/bridge/VideoEncoder_apple.mm`

VideoToolbox H.264. `createSession` ignores `VTSessionSetProperty` results (62-84) and leaves `session` null on create failure (57-59); `encode` then returns. The RGBA path (191-208) swaps to BGRA. The header names that pointer `bgraPixels`. Keyframes rewrite SPS through `h264::withNoReorder` and warn once if that returns nullopt (142-151). `outputCallback` hands the callback a pointer into a local vector (171-172); the callback must copy before it returns. `VideoRoundtrip_test.cpp` is the desktop round-trip and does not measure Android delay (ranked path 3).

### `src/bridge/WebSocketClient.cpp`

Includes `<ge/WebSocketClient.h>` (4), not `src/WebSocketClient.h`. Client frames use a fixed mask `0x12,0x34,0x56,0x78` (119). The upgrade accepts any status line containing `101` (340) and does not check `Sec-WebSocket-Accept`. `recvFrame` rejects an over-cap length via `wsPayloadWithinCap` (194), which `wire_input_test.cpp` pins. `open_` is written on the read path and under `writeMtx_` on send/close, and `isOpen` reads it with no lock. No test drives `connectWebSocket`.

### `src/bridge/wire_input.h`

`decodeVideoStreamMessage` and `wsPayloadWithinCap` fail closed on a short header, `length < 5`, a length past the buffer, or a payload over `kMaxMessageSize`. `wire_input_test.cpp` already claims both. Nothing that cannot fail.

### `src/button.cpp`

Press, drift-in, drift-out, and release-inside fire. `onRedraw` runs when the phase changes (146, 156). `publishHitTarget` is per session, with session 0 kept for every reader (70-81). `button_test.cpp` and `appchannel_scoping_test.cpp` call the registry. Nothing that cannot fail.

### `src/button_test.cpp`

Press, drag-out, cancel, second finger, drift-in, group lock, and `onRedraw` transition counts are absolute. Honest. No GPU.

### `src/debug.cpp`

CPU queues for lines, tris, mesh, box, circle, point, and text, plus HUD placement. `enabled()` latches `GE_DEBUG_OVERLAY` (269), not the `DEBUG_OVERLAY` name in `AGENTS.md`. `debug_test.cpp` calls `setEnabled` and checks vertex counts, `segmentsForQuality`, and `hudLabel`. It does not call `flush`. `flush` (492) clears the queues when `sg_isvalid()` is false. `drawRun` (191-193) logs a stream overflow and returns, dropping that run. The cases that exist can fail. GPU present of the overlay is untested.

### `src/debug_test.cpp`

Enable flag, vertex counts, mesh index rejection, segmentsForQuality == 12, hudLabel strings, and per-session queues. flush() is not called. The file comment says device smoke covers flush; smoke-test.sh does not name the overlay. The cases themselves can fail.

### `src/gesture_test.cpp`

Swipe predicates with numeric pins and constexpr static_assert. Honest.

### `src/hint.cpp`

Builds tap, double-tap, long-press, swipe, drag, and pinch clips, and plays them in `Player::update`. `Player(Kind)` calls `makeClip` (306-307), which is why the Kind-versus-Clip case in `hint_test.cpp` cannot fail (finding). Tag fire is `e.t > from && e.t <= to` (372). The named cases in the test pin that. Nothing new that cannot fail.

### `src/hint_hand.cpp`

SDF hand. `layoutPointingHand` is the wrist math `hint_test.cpp` pins. `drawHand` is not called by that test. `ensureState` returns false when the shader id is invalid (79-81) and still sets `ready` after `sg_make_pipeline` without checking the pipeline id (97-100). More than 24 capsules is warned and truncated (305-308). A stream overflow drops the hand for that frame (332-334). No test draws the shader.

### `src/hint_input.cpp`

`isSyntheticFinger` is true for `kSyntheticFingerBase` through base+15 (21-23). `update` returns when `fullRectInPts` has a non-positive side (46) and does not lift fingers already down. Otherwise it maps area points onto the full surface and emits down, motion, and up through `sink` or `SDL_PushEvent` (39-40). `hint_input_test.cpp` captures the sink and pins positions. Nothing that cannot fail.

### `src/hint_input_test.cpp`

InputDriver sink captured directly, then one case routes events through ge::input::fromSdl into a real Button and requires fired==1. Positions are pinned. Honest. Does not open an SDL window.

### `src/hint_test.cpp`

Tag order, contact flags, unit-box bounds, swipe endpoints, pinch spread, and T180 wrist/palm distances are absolute. The Kind-vs-clip loop compares one `makeClip` to itself (finding). Hand SDF drawing is not called.

### `src/iap.cpp`

`StubStore` plus the mode dispatcher. Empty `GE_IAP_MODE` on iOS with a bundled storekit file selects stub (145-146); that is documented at 134-144, not a hidden branch. `restore` on the stub succeeds without a walk (79-80). `DebugPanel::rows` hardcodes non-consumable (finding). `iap_test.cpp` exercises this file. Apple and Android are other TUs.

### `src/iap_android.cpp`

Play Billing JNI store, compiled only under `__ANDROID__`. `buy` fails closed when the JVM or the product is missing (271-283). `restore` begins an entitlement walk (306). `nativeOnBillingReady` does nothing (454-458). Unmapped purchase updates are logged and dropped (511-513), which leaves `pendingBuys` holding the callback. The local-SKU remap (386-399) is the copy the desktop test asserts (finding). `testingSetOwned` warns and does not change the cache (110-115).

### `src/iap_apple.mm`

StoreKit 2 store, iOS only. Constructor primes the Keychain and starts the entitlement walk before `setCatalogue` (findings). `onTransactionUpdate` (387-389) drops an unmapped SKU without calling the pending buy callback. `testingSetOwned` / `testingClearAll` (182-187) log and do not change the cache. Keychain write failures only log (146-155). Desktop `makePlatformStore` returns null (477-478). Not in the desktop suite.

### `src/iap_apple.swift`

StoreKit 2 worker. `purchase` reports `userCancelled` and `pending` (100-103). An unverified transaction with a known sku reports `ok: false` and is not finished (168-179). `fetchProducts` only logs a missing product or a thrown `Product.products` (68-78); `buy` then fails with "product not yet fetched". `restore` is `AppStore.sync` then `onRestoreFinished` (132-143), before the cache walk (finding). Not compiled by the desktop tests.

### `src/iap_apple_bridge.h`

Obj-C protocols for the Swift bridge. No logic. The restore comment does not say the cache is updated first; the public header does.

### `src/iap_apple_local.swift`

`GE_IAP_MODE=local` starts `SKTestSession` when `StoreKit.storekit` is in the bundle. A missing file or a thrown session logs and falls through to the production bridge (75-91). Not compiled by the desktop tests. The `CHECK(true)` case remains the honesty defect (finding).

### `src/iap_entitlement_cache.h`

Clear-then-populate cache. `finishWalk` replaces the live set; `abortWalk` keeps it; `owned` stays on the old set during a walk. `iap_entitlement_cache_test.cpp` calls these. Nothing that cannot fail in the header.

### `src/iap_entitlement_cache_test.cpp`

EntitlementCache clear-then-populate, prune, credit. Honest for the platform-agnostic cache. StoreKit and Play Billing are not linked on desktop.

### `src/iap_internal.h`

Store interface and `makePlatformStore` declaration. No logic.

### `src/iap_local_test.cpp`

See finding: Android local SKU cases assert a test-local copy. Later cases exercise the stub store. Line 180 is CHECK(true).

### `src/iap_test.cpp`

StubStore catalogue, buy, consumable, restore, testing::setOwned, SkuMapping local-id continuity, DebugPanel rows and taps. Honest for the stub. Does not call AppleStore or AndroidStore. The idempotent setCatalogue case still checks products() lists the id.

### `src/layout_test.cpp`

Absolute gridX/gridY pins. One CHECK compares two differences of gridY with each other (redundant). The case can still fail on the absolute pins.

### `src/log.cpp`

`ge::log::install` installs stderr and, outside `NDEBUG` when `SPYDER_APP_CHANNEL` is set, `AppChannelLogSink`. The sink pushes `{ts, level, subsystem, format}` (84-89). `appchannel_test.cpp` round-trips a literal with those keys and never calls the sink (finding). Desktop release builds compile the sink out. No other test includes this file.

### `src/log_android.cpp`

Android-only (`__ANDROID__`, 13). Tag truncated to 23 characters (32-33). Levels map trace to VERBOSE through critical to FATAL (49-56). `autoDetectSubsystemAndroid` returns `{}` when JNI or the activity is missing (76). If `GetStringUTFChars` returns null it still calls `ReleaseStringUTFChars` (90-92). No test. Nothing that turns a failure into a pass.

### `src/log_apple.mm`

Compiled only for iPhone, tvOS, and watchOS (24). Formats into a buffer, strips a trailing newline, and logs `%{public}s` (65). Levels map debug/trace to DEBUG, info to INFO, warn to DEFAULT, err to ERROR, critical to FAULT (56-63). `autoDetectSubsystemApple` returns `{}` when `bundleIdentifier` is nil (80-83). Comment at 15-16 says `OS_LOG_DEFAULT` is filtered out of remote capture. No test. Nothing that turns a failure into a pass.

### `src/long_press.cpp`

Down locks one touch. Drift-out and Up call `cancel` without `onFire`. `update` fires once when `elapsed` crosses `thresholdSec`, and calls `onRedraw` while the timer is counting (48-54). `long_press_test.cpp` pins this. Nothing that cannot fail.

### `src/long_press_test.cpp`

Threshold, cancel, drift-out, second finger, re-press, and onRedraw while the timer runs. Honest.

### `src/main_test.cpp`

Doctest main only. Nothing to assert. The suite fails in other TUs.

### `src/manifest.cpp`

`extractStringField` and `parseManifest` are file-local (27-104). `readBuildManifest` (108-119) reads two paths once and caches the parse. `manifest_test.cpp` reimplements the parser and never calls this file (finding). `readManifestJson` (62-83) has no test.

### `src/manifest_test.cpp`

See finding: duplicated parser. Never calls ge::readBuildManifest.

### `src/metrics.cpp`

Per-scope ring. `write` returns when capture is not armed, the series is inactive, or the column is negative (198-202), and stores 0 for a non-finite value (203). `arm` drops unknown names and returns without arming when none match (243-252). `metrics_test.cpp` pins arm, isolation, wrap, and an unarmed count of 0. Those checks can fail.

### `src/metrics_test.cpp`

Arm, isolation, ring wrap, list, find. Unarmed assignment asserts count==0. Honest.

### `src/png.cpp`

`premultiplyRgba8InPlace` is file-local (30-45) and runs inside `imageFromSurface` (67) before `sg_make_image`. `loadImage` also registers encoded PNG bytes (145-151). `writePng` rejects null or non-positive size. `png_test.cpp` uses its own premul formula and calls `loadImage` only for a missing file (finding). GPU upload and `writePng` have no test.

### `src/png_test.cpp`

See finding: local premul formula. loadImage only for a missing file. imageFromSurface(nullptr) only.

### `src/render/AccelSynth.h`

Shift or primary-drag tilt, gravity emit, ease, and `GE_ACCELSYNTH_AUTODRIVE`. `AccelSynth_test.cpp` compares `handle` with pack/unpack and pins tilt. `update` (254-257) divides `nowTicks()` by `SDL_GetPerformanceFrequency` even when `setTickSource` replaced the counter. Production leaves the tick unset. `surfaceWidth` (361-368) returns 1 when no surface is pinned, so a finger delta is `dx * 1`. `armed()` also reads `SDL_GetModState` (169). Nothing in this header is a test that cannot fail.

### `src/render/DirectRenderHost.h`

Public host surface: pump, refresh, server frame sink, viewer metrics, arm sink. No logic. The implementation is `DirectRenderHost.mm`.

### `src/render/DirectRenderHost.mm`

Window, sokol pass, input, parallax, and server capture. Idle is `pumpEvents` 918-921 plus the skip in `SessionHost.mm`. A failed `GE_INPUT_SCRIPT` is logged and the run continues on live input (490-497), so a parity pair that both miss the file can still match. `GE_DATA_DIR` that cannot be created falls through to `:memory:` (546-548). Screenshot capture returns false on timeout or an empty frame (256-260, 279-283). `recordPresent` runs in the swapchain teardown (602) even when server pixel capture was skipped. Refresh-rate engage/release is 1087-1100. `updateParallax` (1367-1417) returns zero until the attitude provider is valid, then a 1 s EMA. No unit test constructs the host.

### `src/render/LifecycleInject.h`

Declares the atomics `DirectRenderHost.mm` drains. No logic.

### `src/render/RefreshRateBoost_android.cpp`

Press counter plus `GeActivity.setFrameRateBoost` over JNI, compiled for real only under `__ANDROID__`. A missing JNI env or method warns and returns (38-47). The counter still changes. `RefreshRateBoost_test.cpp` builds the desktop TU, so this JNI miss is untested. The counter cases can fail on desktop.

### `src/render/RefreshRateBoost_apple.mm`

On a physical iOS device with `maximumFramesPerSecond` above 60, holds a `CADisplayLink` at range min 80 (85-93). At 60 Hz or below it returns before creating the link (72), which avoids the invalid range that aborted 60 Hz devices. Simulator and macOS compile the empty boost (112-117). A thrown setter invalidates the link and warns once (95-102). The unit test does not construct this path.

### `src/render/RefreshRateBoost_desktop.cpp`

Counts presses and does not touch the display. Underflow sets a flag and does not decrement (28-32). This is the TU the unit test links. The count cases can fail.

### `src/render/RefreshRateBoost_test.cpp`

Press counter, background drain, desktop no-op engage/release. Honest for the counter. CADisplayLink and JNI are not this TU.

### `src/render/RefreshRateBoost_web.cpp`

The whole file is under `__EMSCRIPTEN__`. It counts presses and does not request a frame rate. `m_` is `new M` (23) and the destructor is default, so the counter object is not deleted. Desktop builds compile an empty TU. No test includes it.

### `src/render/RenderOnDemand.h`

`eventResumesRendering` is false only for `SDL_EVENT_SENSOR_UPDATE` (21-24). The host drops the redraw-wake sentinel before calling it. `render_on_demand_test.cpp` pins the sensor exclusion. The header itself can fail that pin.

### `src/render/ScreenshotBridge.h`

Declares `captureFrameRGBA`, the sync variant, and `deliverScreenshot`. The bodies are in `DirectRenderHost.mm`. No logic in the header.

### `src/render/SensorControl.cpp`

Per-session accel mode and latch. A sid-less call uses the only live session, else 0 (36-38). `resetSensorControl` clears the map (73-76). The standalone test is still not in `ge/TEST_SRC` (finding). This file is not what that finding misses; the gate is.

### `src/render/SensorControl.h`

Declares passthrough, override, and mute, plus the synthetic accel id. No logic. The implementation is still unread. `SensorControl_test.cpp` is not in `ge/TEST_SRC` (finding).

### `src/render/SensorControl_test.cpp`

See finding: standalone assert() main, not in ge/TEST_SRC.

### `src/render/SokolBackendGLES_android.c`

Builds `libgesokol-gles.so`. `ge_sokol_bind_gles` fills one `ge_sg_api` from `ge_sokol_fill.inc` and returns it. No branch. The null-check gate covers `sg_isvalid` and `sg_shutdown` only (finding).

### `src/render/SokolBackendVK_android.c`

`ge_sokol_vk_init_loader` (42-54) `dlopen`s `libvulkan.so` and fills `GE_VK_FUNCS`. A failed `dlopen` or `dlsym` returns and leaves the table null. `ge_sokol_bind_vk` (67-71) fills the dispatch table from this `.so`'s hidden sokol. No test calls either symbol. A null table is the crash ranked path 6 already names for an unbound `sg_*`.

### `src/render/ge_vk_loader.h`

The `GE_VK_FUNCS` list (58 commands) and the `ge_sokol_vk_init_loader` declaration. The comment says a new sokol `vk*` fails the link under `--no-undefined`. That flag is not in this header. No test.

### `src/render/shaders/ge_debug.glsl`

Sokol-shdc: MVP times position, passes the vertex colour through. No branch. `debug_test.cpp` does not compile or run it.

### `src/render/shaders/ge_hint.glsl`

SDF hand. The fragment loop indexes `dch[c]` with the capsule chain id (75-76) and `dch` has 8 slots (69). A chain id of 8 or more is out of range. No test compiles this shader. Not a gate.

### `src/render/shaders/ge_solid.glsl`

Sokol-shdc: MVP times position, fragment colour is the uniform. No branch. No test compiles it. `drawSolid` is untested (ranked path 4).

### `src/render/shaders/ge_sprite.glsl`

Sokol-shdc: MVP, pass UV and colour, `frag = tex * v_color`. No branch. `sprite_test.cpp` does not compile it.

### `src/render_on_demand_test.cpp`

Only calls eventResumesRendering for a sensor event and a finger event. Does not run the idle loop.

### `src/sdl_input.cpp`

Drops `SDL_TOUCH_MOUSEID`. Finger coordinates are denormalized by `surfaceSizePts`. Mouse coordinates are used as points. `sdl_input_test.cpp` pins this. Nothing that cannot fail.

### `src/sdl_input_test.cpp`

Finger denormalize, touch-synthetic mouse filtered, mouse points passed through. The mouse case creates a real SDL window and REQUIREs SDL_Init. Honest.

### `src/solid.cpp`

`drawSolid` builds three cull pipelines at stride 20. `vertex_stride != 20` logs and the draw still uses the pipeline stride (100-103, 130). `num_elements <= 0` or an invalid buffer returns. No unit test calls it.

### `src/sprite.cpp`

`planSpriteRun` (241-269) is what `sprite_test.cpp` pins. A `fullCap < 6` step emits the remaining vertices in one step (256-258), which need not be a multiple of 6; the tests do not pass that capacity. `drawRun` (186-234) is not called. Overflow logs and returns, so the rest of that run is dropped. `spriteFromRgba` returns an empty sprite when sokol is down (390).

### `src/sprite_internal.h`

Declares `planSpriteRun`. The body is the still-unread `src/sprite.cpp`. `sprite_test.cpp` pins the plan and does not call `drawRun`.

### `src/sprite_test.cpp`

Quad corners, UVs, colours, and `planSpriteRun` invariants (sum, whole quads, no drop) are absolute. `CHECK(true)` beside the move-only `static_assert`s does not fail (finding). `drawRun` is not called. T135 counts `spriteReleaseCount` with fake handles.

### `src/svg.cpp`

CPU raster, BGRA-to-RGBA swap (76-79), bounds, and `hitTestSvgAt` (235-266). The ring is east-first, which is what the gap case should pin and does not (finding). `registerSvgFontFace` returns false on an empty path (134). Upload and cmdstream registration sit behind `GE_PLAYER_NO_SOKOL` and are untested. Default font registration swallows a missing system font (32-35) so text can rasterise unstyled; the test's `REQUIRE` on an explicit face is a different path.

### `src/svg_test.cpp`

Solid red, clipPath, malformed SVG, and 50% premul are absolute pixel pins. The gap hit accepts either id (finding). Font measure cases fail closed when `registerSvgFontFace` rejects an empty path. GPU `rasterizeSvg` is not called.

### `src/text.cpp`

FreeType raster into premul RGBA, one face per thread over a process-wide byte cache. `nextUtf8` (98-130) accepts a well-formed sequence and yields U+FFFD after one bad byte. `rasterizeTextFace` indexes the bitmap as 8-bit gray (`srcRow[col]`, 213). `FT_LOAD_RENDER` defaults to gray. `text_test.cpp` checks ink, premul, UTF-8 width, and a reused face, and returns before `CHECK` when no font resolves (finding above). `rasterizeText` uploads with `spriteFromRgba` and, when recipes are on, registers the font bytes. Empty path and empty string return a null image without a skip.

### `src/text_test.cpp`

See finding: silent return when the system font is missing. Empty-font case always runs. Other cases are real when a font resolves.

### `src/texture_load.cpp`

Candidate order and `resolveTexturePath` are pure and tested for the strings. `decodeGetexBytes` fails closed on a short file. `expandPngGetex` keeps `sg_range` pointers across `vector::resize` (finding). `loadTexture` and `loadCube` need a live sokol context and are not called by the unit test. `loadImage` into a `GpuTexture` detaches the sprite handles (350-352) so the sprite destructor does not free them.

### `src/texture_load_test.cpp`

textureCandidatePaths / resolveTexturePath with an injected exists lambda. GPU upload is explicitly not in this file. Path order can fail.

### `src/tilepack_load.cpp`

`open` rejects a short header, bad magic, bad version, `planeCount` outside 1..8, a fileSize mismatch, a bad level/mip/tile/encoding, and an index past EOF. Entries past EOF become absent (407-413). `tilepack_load_test.cpp` pins those parses and asserts `pump` does nothing when `sg_isvalid()` is false (456). The reader `resize`s each mip to the uint32 stored in the blob (198) and does not cap that size by `e.size`. The tests use small honest mip sizes, so that allocate-before-read is untested. `uploadTile` drops a tile whose image or view is not `SG_RESOURCESTATE_VALID` (247-262). No test calls `uploadTile`.

### `src/tilepack_load_test.cpp`

`tileAncestorRemap` is checked against `tileRect` of the same module (a shared UV bug stays green; `TilePackFormat_test.cpp` holds the absolute tile-index pins). `open()` rejects a short header, bad magic, and a huge `planeCount`, and it counts bytes on a truncated pack. `fullyResident()` on a zero-byte pack is true because nothing is present; `bytesTotal() == 0` is the load-bearing check. `pump()` is asserted inert without sokol. GPU upload is untested.

### `src/transform_test.cpp`

frame corners, negative h, inverse, and a 90 degree frameRotated are absolute. frameCentered vs frame(Rect::centered) compares two builders (see the low finding). The other cases can still fail.

### `src/wire_input_test.cpp`

decodeVideoStreamMessage overflow, underflow, short payload, truncated header; wsPayloadWithinCap. Honest.

### `tools/AudioPlayer.cpp`

Constructor returns with `device == 0` after a failed `SDL_InitSubSystem` or `SDL_OpenAudioDevice` (59-70). `pause`, `resume`, and `handleCommand` then do nothing. `loadClip` logs and returns on a bad WAV (111-121) or MP3 (139-142). An unknown format warns (157-158) and leaves empty PCM. `handleCommand` returns when there is no device, the id is out of range, or PCM is empty (163-166). No test.

### `tools/AudioPlayer.h`

Declares load, command, pause, and resume. The body is `tools/AudioPlayer.cpp`, now read. No test in this header.

### `tools/TilePackWriter.cpp`

`cookTilePack` throws on a bad plane, a short raw file, a failed load, or a blob-size mismatch, and returns false from the catch (763-765). `astcEncode4x4` swizzles alpha to `ASTCENC_SWZ_1` (503), the same opaque cook as `TextureEncoder.cpp`. `TilePackFormat_test.cpp` checks r8 and rg8 bytes and does not decode ASTC. `runZcat` shells `gunzip -c` with the path in single quotes (78); a non-zero gunzip throws (88-89).

### `tools/TilePackWriter.h`

Declares `cookTilePack`. The comment says `TilePackFormat_test.cpp` calls it. The body is now read. No logic in this header.

### `tools/android-ndk.sh`

Sourced helpers. `ge_android_ndk_dir` returns 1 when no `$HOME/Library/Android/sdk/ndk/<major>.*` directory exists (36). `ge_android_ndk_host` returns 1 unless `bin/clang` is executable (52-58). Globs, not `ls`. The NDK discovery test is already in `make bullseye`. These functions can fail.

### `tools/android-template/.gitignore`

Ignores `.gradle/`, `build/`, `app/build/`, `app/.cxx/`, `app/src/main/assets/`, and `local.properties`. No test.

### `tools/android-template/app/build.gradle.in`

Release `signingConfig` is `signingConfigs.debug` (33). Nothing in this file reads `ANDROID_KEYSTORE_PATH`. `lint { abortOnError = false }` (59-61). Native STL is `c++_shared` (22). Play Billing 7.1.1. See ranked path 18.

### `tools/android-template/app/src/main/AndroidManifest.xml.in`

Template activity `ge.GeActivity`, launcher intent, `glEsVersion` 0x30000 required. The comment says the Android backend is OpenGL ES 3. Runtime selection is Vulkan or GLES. No icon attributes until `ge/app-icons`. No test.

### `tools/android-template/app/src/main/cpp/CMakeLists.txt.in`

Includes `cmake/android-arm64.cmake` (28). Shader langs include `spirv_vk` (53). Builds `gesokol-gles` and `gesokol-vk` as shared libraries and links both into `main` (99-119). The Vulkan library does not link `libvulkan` (107-117). No test. The 16 KB flag comes from the cmake file above.

### `tools/android-template/app/src/main/res/values/strings.xml.in`

One string resource, `app_name`, value `__APP_NAME__`. No test.

### `tools/android-template/build.gradle`

Buildscript classpath Android Gradle Plugin 8.9.2. Repositories are Maven Central and Google, for the buildscript and for all projects. No test.

### `tools/android-template/gradle.properties`

Sets the Gradle heap to 2048m, AndroidX, and the configuration cache. No test.

### `tools/android-template/gradle/wrapper/gradle-wrapper.properties`

Pins the wrapper distribution to Gradle 9.3.1. No test.

### `tools/android-template/gradlew`

Stock Gradle wrapper. A missing `java` calls `die` and exits 1 (73-84). `exec`s the wrapper main (160). Not a test. Nothing found.

### `tools/android-template/gradlew.bat`

Stock Gradle wrapper. A missing `java` command goes to `:fail` and `exit /b 1` (27-32, 81-85). Not a test. Nothing found.

### `tools/android-template/settings.gradle`

One line: `include ':app'`. No test.

### `tools/android-upload-keychain.sh`

`set -euo pipefail`. Missing account, `keytool`, or `security` exits 1 (39-60). `mint` refuses to replace an existing item unless `ANDROID_KEYSTORE_KEYCHAIN_REPLACE=1` (112-116). `export` exits 1 when the item is missing or the JSON envelope is not version 1 (195-198, 210-218), and prints the PKCS12 path and passwords (229-232). `fingerprint` greps `keytool -list` and appends `|| true` (246-250), so a missing fingerprint line still exits 0. Not a test. The signing hole is path 18.

### `tools/android-with-upload-key.sh`

`set -euo pipefail`. `--require` exits 1 when neither `ANDROID_KEYSTORE_PATH` nor `ANDROID_KEYSTORE_KEYCHAIN_ACCOUNT` is set (44-47). Without `--require`, a missing key still runs the command (40-58). A missing `android/` exits 1 (51-54). The EXIT trap deletes the temp PKCS12. `Module.mk` `ge/android-bundle` (1022) passes `--require`. Not a `make check` target.

### `tools/check-ios-orientation-path.py`

Seven substring checks on `player_orientation_ios.mm` and `SessionHost.mm`. One of them is an order comparison. The rest pass if the token remains in a comment (finding). Not a `make` target.

### `tools/check-ledger-parity.sh`

Fails when `bullseye.yaml` matches neither `HEAD` nor `master` and is not a blob `master` already contained (94-98, 138). A committed branch ledger exits 0 with a note (74-79). No ledger file, or no local `master`, exits 0 (56-62); that is the submodule case the comment names. `git cat-file ... || true` (93) can hide a cat-file error, and the following grep then does not match, so the script falls through to the fork failure. Fail-closed. Wired as `ledger-check`. Honest for the rule it states.

### `tools/check-release-surface.sh`

Compiles appchannel.cpp with and without -DNDEBUG and checks symbol presence plus size bands. See finding for nm || true and the size thresholds. Builds sample/tiltbuggy when the gate runs; this audit did not run it.

### `tools/depgraph.py`

Returns 1 when no includes are found (167-169) or when `dot` fails (189-190). A file that cannot be read is warned and omitted (72-74); the run can still exit 0 if other files had includes. Not a gate.

### `tools/ensure-prebuilt.sh`

Exits 0 when `verify-manifest.py` and `verify-cook.py` both succeed (73-76). Otherwise it runs a full `prebuild.sh` and fails if either check is still red (114-120), or if a vendor submodule is uninitialised (91-108). A stale tree that recooks cleanly is a pass of the build, which is the repair the script exists to do. See the unwired-cook finding for `GE_SKIP_ENSURE_PREBUILT` and for `test_verify_cook.py` not being on `python-test`. This file does not swallow a failed verify after the recook.

### `tools/ensure-sdl.sh`

`set -euo pipefail`. Exits 1 on a bad argument (33-36) or an unknown platform (48-50). `android-arm64` prints and exits 0 (42-46). Exits 0 when the seven archives already exist (72-74), with no content check. A dead lock pid is reclaimed (94-97). Timeout exits 1 (100-103). A missing SDL submodule exits 1 (127-143). After the cook, a still-missing archive exits 1 (150-153). Not a test. Freshness of an archive that exists is the documented gap, not a green gate.

### `tools/ge-sources.mk`

Compile manifest, now read in full. `GE_SRC_COMMON` includes `SensorControl.cpp` (60); the test file is still absent from `ge/TEST_SRC` (existing high). `iap_apple_local.swift` is intentionally absent (67-72). Android lists the dispatch shim and `ge_vkprobe.c` (96-97). The brokered list is the Apple encoder and decoder only (154-160); the Android and FFmpeg decoders are not here (path 3). Print targets restore `.DEFAULT_GOAL` (189, 209). `test_build_project.rb` stubs `print-direct-ios`, so this file's real list is not what that test prints. No test of this makefile.

### `tools/generate-android-upload-keystore.sh`

Three lines. `exec`s `android-upload-keychain.sh mint`. No logic of its own. That keychain script is a separate unread file.

### `tools/icon-gen.cpp`

CLI. Missing `--svg`, a non-svg suffix, or neither output directory returns 2 (330-349). An empty read returns 2 (352-355). A failed raster or write returns 1 (360, 364). iOS 1024 is flattened to RGB with no alpha (248). Android mipmaps stay RGBA. No test calls `main`. Wiring after this tool is the icon-wiring finding.

### `tools/imgdiff.cpp`

CLI. Exit 0 when RMS is within the threshold, 1 when above, 2 on bad args, a failed load, a dimension mismatch, or `!r.valid` (77-79). Default threshold 0.05 via `atof`; `--threshold=abc` becomes 0 and fails closed. Header says `matrix-test.sh` uses it. No unit test calls `main`. The invalid-compare path does not treat the images as identical.

### `tools/init-android.sh`

`set -euo pipefail`. Exits 1 when fewer than two arguments are given (17-21) or when `android/` already exists (46-48). `sed` substitutes package, name, and the relative ge path. A name containing `|` still exits 0 with a broken substitution. The `gradlew.bat` copy is `|| true` (63). Not a test.

### `tools/init-ios.sh`

`set -euo pipefail`. Exits 1 when fewer than two arguments are given (18-23) or when `ios/` already exists (45-47). `sed` substitutes bundle id, names, team, and the relative ge path into `project.rb.in` and `Info.plist.in`. A name containing `|` still exits 0 with a broken substitution. `Module.mk` 814 calls it from `ge/ios-init`. Not a test.

### `tools/ios-build/build_project.rb`

Xcode project generator, now read in full. Bad `signing` or `engine_mode` raises (142-151). A missing `ge-sources.mk` or a failed `print-direct-ios` raises (371-375). The shader phase exits 1 when `sokol-shdc` is missing (560-563) and omits `spirv_vk` (569); `Module.mk` includes it. `test_build_project.rb` pins the shorter list, which is what this iOS project compiles. The cook-verify phase exits 1 when `verify-cook.py` is missing and treats an unknown `PLATFORM_NAME` as `ios-arm64` (627-633). A resource path that does not exist is a warning and the project is still saved (443-445). `ruby-test` builds a temp project. Honest for the asserts that test names. The stubbed source list is the existing note on `tools/ge-sources.mk`.

### `tools/ios-build/test_build_project.rb`

Minitest against `GE::IOS::ProjectBuilder.generate` on a temp tree. Nested copy paths, shader-phase order, sokol-shdc backends (`metal_macos:metal_ios:metal_sim:glsl300es`), no bgfx, prebuilt vs source link, cook-verify phase, and signing modes are absolute asserts. `print-direct-ios` is a stub the test writes (37-41), so a wrong real `tools/ge-sources.mk` is not what this file checks. The builder's use of that printed list is. Wired as `ruby-test`. Honest for the xcodeproj it builds.

### `tools/ios-register-devices.sh`

`set -euo pipefail`. A bad UDID exits 1 (154-157). Empty discovery exits 1 (171-174). An empty list exits 1 (191-193). Missing ASC env exits 1 (209-215). `--list-only` and `--dry-run` exit 0 before the Apple call (196-198, 235-237). When `fastlane/Fastfile` is absent, registration is retried once with `-c "$GE_ROOT/fastlane/Fastfile"` (240-251). A second failure still fails the subshell, so the OK line (253) prints only after a registration returned 0. Python `sys.exit(1)` on bad JSON or an empty iOS list (69-71, 87). The script reads spyder fields `platform`, `uuid` or `udid`, and `alias` or `name`. The default team is `SWA3H3N7TW` when the env is unset (222). `eval` of the python exports writes a `.p8` from the JSON `key` when that file is missing (131-137). Not a test.

### `tools/ios-template/Info.plist.in`

Template plist. `UISupportedInterfaceOrientations` is landscape left and right only. The comment says that list and the orientation swizzle are both required. `CFBundleShortVersionString` is `1.0`. No test that a generated plist matches the game's orientation lock.

### `tools/ios-template/project.rb.in`

Template that constructs `GE::IOS::ProjectBuilder` with marketing version `0.1.0`, build `1`, and sources `src/*.cpp` plus `src/*.mm`. If the substituted team id is empty, `ENV.fetch('APPLE_TEAM_ID')` raises. No test in this file.

### `tools/land-ledger.sh`

`set -euo pipefail`. Exits 1 when `bullseye.yaml` is missing, `master` is missing, or `master` is checked out in another worktree (55-61). Exits 0 when the blob already matches (31-34) and also after it commits the ledger onto `master` (64-82). Not run in this audit. Not a test.

### `tools/lift-headers.sh`

`set -euo pipefail`. A missing vendor `include` exits 1 (42-51), except box2d, which fails later at `rsync` if the tree is absent (56). Deletes and rewrites `headers/`. Not a test. `headers/` is outside this audit's checklist.

### `tools/macos/build-deps.sh`

`set -euo pipefail`. A missing SDL submodule exits 1 (91-94). Dawn and SDL cmake failures abort. The freetype and harfbuzz copy skips a glob that matches nothing (165-168), and the script still prints Done (177-180). Historical Dawn cook. `docs/ge-remote.md` marks that path superseded. Not a `make check` target. Not a test.

### `tools/matrix-cell.sh`

The 24-cell runner `make check` actually invokes. Full read this pass. Missing refs, Android magenta skips, AccelSynth parse skips, rotation without reading orientation, physical reconnect skips, and the iOS-device screenshot skip were already findings. New this pass: `server_attached_sessions` aliases `current_sessions` so sim and desktop reconnect pass without a drop (finding); device crash counts read the Mac's DiagnosticReports (finding); a failed power-state probe is `warn_check` and the cell exits 0 (finding); bg/fg ignores a failed background command, and the device variant never backgrounds (finding). `|| true` on `check_*` does not clear `SUBCHECKS_FAILED`. Build helpers return 1 on a failed `make`. `check_reconnect_ios_device_player` is unused.

### `tools/matrix-test.sh`

Six-cell predecessor of `matrix-cell.sh`. A missing ref is `SKIP`, and `SKIP` does not set `any_fail` (720-736), so the script exits 0 (finding, under the missing-baseline section). `make check` does not run this file. Player cells run `( cd "$APP_DIR" && make ) || true` (480, 638); a missing binary then fails the session wait, a stale binary is what gets tested. iOS and Android cells `SKIP` when Xcode, adb, or a booted simulator is absent, and that skip is also exit 0 if every selected cell skips or passes.

### `tools/patch-dawn.py`

Rewrites Dawn Vulkan sources in place. `patch` returns false and warns when the expected text is absent (19-22). `main` ignores those returns and always prints "Dawn patches applied." (166), then the process exits 0. A missing file raises in `read_text` and does fail. A tree that no longer contains the snippets is reported as patched. See the finding. `docs/ge-remote.md` marks the Dawn path as superseded. Not a `make check` target.

### `tools/player_orientation.h`

C API: `playerForceOrientation`, physical and interface orientation, and the landscape-on-portrait rotation helpers. No logic. The rotation helpers have no caller in the tree.

### `tools/player_orientation_ios.mm`

`geSwizzleOrientationMethods` (86) replaces `prefersInterfaceOrientationLocked` and `supportedInterfaceOrientations`. `geLockMask` maps `SDL_ORIENTATION_LANDSCAPE` to `LandscapeRight` and the flipped constant to `LandscapeLeft` (46-54). `playerGetInterfaceOrientation` maps UIKit `LandscapeRight` back to `SDL_ORIENTATION_LANDSCAPE` (the mapping agrees with the comments at 174 and 190). Orientation 0 is a no-op (366). The timeout path freezes anyway (413-418). `playerContentRotationCwDegrees` and `playerApplyLandscapeOnPortraitChassis` are not defined here. The substring gate cannot see any of this (finding). No unit test calls the swizzle.

### `tools/player_orientation_stub.cpp`

`playerForceOrientation` is empty. Physical orientation returns 3 (portrait). Interface returns 0 (unknown). Content rotation returns 0. No test treats those constants as proof of a lock.

### `tools/prebuild.sh`

`set -euo pipefail`. `--libge-only` prints that partial cooks are removed and the script still cooks every archive (48-52). Unknown platform and a bad `GE_PREBUILD_OPT` exit 1 (150-152, 283-286). An NDK newer than the pin warns and continues (206-209). A missing NDK exits 1 (217-222). Empty `ge-sources.mk` output exits 1 (578-580). A failed compile job exits 1 (390-392). `write-manifest.py` and `write_cook_json` run after the archives (596-597). No test runs this script. This is the flag `docs/vendor-prebuilds.md` says is gone and the 2026-06-04 note says was added: the flag remains, and it does not cook a partial tree.

### `tools/rebuild-sdl-prebuilts.sh`

`set -euo pipefail`. Unknown platform exits 1 (49-52). A missing SDL submodule exits 1 (69-71). A half-written clone is removed and recloned (152-154). `submodule update` failure is `|| true` (162), so the cook continues. A missing Android NDK prints WARN and returns 0 (282-283), and the script still prints Done (367). A missing xcframework pair is skipped (308). The version `grep` is `|| true` (370). Not a `make check` target. `ensure-sdl.sh` only checks that the archives exist.

### `tools/render-on-demand-check.sh`

Desktop arm requires the binary, the `render-on-demand ON` line, and a flat `tick:` count. A count that stays 0 passes. CPU over 15% is a warning. `--device` prints spyder commands and exits 0 (finding). Not a `make` target.

### `tools/ship/build.sh`

`set -euo pipefail`. Missing `--tag`, `--lane`, or the ship env vars exits 1 (59-69). A fastlane failure trips the ERR trap (78-86). The last line lists `*.ipa` and, on failure, prints a note (130). That `|| echo` exits 0. Finding below.

### `tools/ship/manifest.sh`

`set -euo pipefail`. Writes `manifest.json` by interpolating the tag, SHA, branch, and lane into a heredoc (60-70). A missing `ios/Assets.xcassets` or Android `res` directory prints a skip and returns 0 (95-97, 138-139). Unknown arguments exit 1 (168-172). Not a test. A quote in the tag would make invalid JSON and still exit 0.

### `tools/ship/preflight.sh`

`set -uo pipefail` (no `-e`). Collects reasons and exits 1 with `BLOCKED` (196-201), or 0 with `READY` (193-195). A dirty tree fails (65-67). A ge submodule on a branch other than `master` or detached `HEAD` fails (90-91). A missing `ge/` is a skip (95-96), the standalone case the comment names. Missing required env vars and a missing `.p8` fail (112-123). Beta and release versions must be `MAJOR.MINOR.PATCH` (129-137). A failed `fastlane match` is recorded (167-170). An optional Xcode pin mismatch fails (182-183). Not a unit test. The exit code follows the collected reasons.

### `tools/ship/release.sh`

`set -euo pipefail`. An unknown lane or argument exits 1. Required env uses `:?`. `first_ipa` (43-50) returns 0 and prints nothing when the directory has no `.ipa`. Alpha `SHIP_DRY_RUN=1` exits 0 at 172-176 after `build_ipa` and before `first_ipa`, and the message says the build was built (finding). Beta and release pass `local_ipa` into `upload_testflight`; an empty path is fastlane's to reject under `set -e`. Both create and `git push` the tag before the IPA build (209-211, 278-280). A later build failure leaves that tag on origin. `next_build_number` turns a sqlite failure into 0 (100-102), so a query error looks like no builds and the number falls back to `git rev-list --count`. `next_beta_n` uses `git tag -l || true` (124). Empty output yields beta.1, and a later `git tag` of an existing name still fails under `set -e`. `ship_manifest_write` is called (159, 217, 286). This script does not parse that JSON.

### `tools/ship/worktree.sh`

`set -euo pipefail`. A missing tag is fetched, then `worktree add` fails the script if the tag is still absent (45-68). An existing worktree at the same SHA is reused and returns 0 without running submodule update (57-59). A SHA mismatch is force-removed (61-63). `ship_worktree_remove` returns 0 when the directory is unset or already gone (82-87). `--clean` ignores an unknown flag (124) and keeps the 14-day default. A standalone unknown argument exits 1 (172-174). Not a test.

### `tools/smoke-test.sh`

Stream relay, optional server pid, device, app, player session, logs. Empty server list and a missing session fail. Resolve, deploy-without-pid, list-apps, foreground, and log JSON take pass or warn, and warnings do not fail the script (finding). `--platform desktop` skips device checks and still requires a session. Not a `make` target.

### `tools/sokol-dispatch/gen.py`

Parses `SOKOL_GFX_API_DECL` out of `sokol_gfx.h` and emits the dispatch shim. Unparsed declarations abort (83). `NULL_SAFE_TEARDOWN` is only `sg_isvalid` and `sg_shutdown` (139). Every other forwarder calls through `g_ge_sg_api` with no null test (150-152). That is the generator the null-safety finding asked to change. No test runs `gen.py`. `nullsafe_test.c` calls the two guarded names only.

### `tools/sokol-dispatch/nullsafe_test.c`

Calls sg_isvalid and sg_shutdown on a null table and expects no crash. Honest for those two. See finding for the other forwarders.

### `tools/spyder-pool.yaml`

Three pool templates: iPhone 16 Pro and iPad Air 11-inch on iOS 18.4, and Pixel 9 Pro XL on `android-36` google_apis_playstore, each with `running_warm: 1`. No test that those device types exist. `make pool-init` is setup, not a gate.

### `tools/test-android-ndk.sh`

Plants a colorizing ls and fails if the control comes back clean. Bash 3.2 fixture fails if the shell is not 3.x. Greps Android scripts for $(ls). If no NDK is installed, the live ge_android_ndk_dir assertions are skipped with a warning and the script can still exit 0.

### `tools/test_verify_cook.py`

Subprocess tests of verify-cook.py: ok, missing cook, mismatch, orphan archive. Real. Not invoked by python-test.

### `tools/test_verify_manifest.py`

Subprocess of `verify-manifest.py` against a temp repo. Mismatch, missing script, submodule drift, ghost submodule, extra submodule, input drift, NDK r29, bad version, and empty `prebuilt/` all require a non-zero exit and a specific stderr needle. Happy path requires `manifest ok`. The manifest JSON is written by the test, which is the input, not a second parser. Wired from `python-test`. Honest. Archive byte hashes are explicitly out of scope (verify-cook).

### `tools/test_verify_prebuilds.py`

Real `git init` plus `verify-prebuilds.py`. Tracked `.a`, `.jar`, and `shaderc` fail; untracked archives and the gradle-wrapper jar pass; two offenders are both named. Wired from `python-test`. Honest.

### `tools/texenc.cpp`

CLI `ge-texenc in out`. `argc != 3` returns 2 (31-33). `stbi_load` failure or a non-positive size returns 1 (40-48). `textureToFile` throwing returns 1 (54-57). Success returns 0. No test calls `main`. `textureToFile` is now read: ASTC alpha is forced opaque (path 4).

### `tools/texpack.cpp`

CLI. Returns 2 when `argc != 2` (66-68) and 1 when the config cannot be opened, the JSON parse throws, or `cookTilePack` returns false (73-95). Returns 0 on success. No test calls `main`. The cook body is `tools/TilePackWriter.cpp`, now read. ASTC alpha is forced opaque (path 4).

### `tools/verify-cook.py`

Hashes each `REQUIRED_STEMS` archive and compares it to `cook.json`, and fails on a missing dir, a bad JSON file, an empty `archives` map, a hash mismatch, a disk orphan, or a cook entry with no file (52-104, 116-129). The stem tuple is the spec; a library nobody wrote into the tuple, the cook file, or the directory is invisible. `tools/test_verify_cook.py` drives this script and is not on `python-test`. The script itself fails when the recorded hashes disagree.

### `tools/verify-manifest.py`

Hashes the scripts and inputs named in `manifest.json`, checks submodule SHAs both ways, and checks the recorded Android NDK major. An empty `inputs` map adds no error (finding). Wired through `test_verify_manifest.py`.

### `tools/verify-prebuilds.py`

Fails when a tracked path matches the cook-binary suffixes under `prebuilt/`, `vendor/`, or `bin/`, plus `libge.a` and jars other than `gradle-wrapper.jar`. A `.a` anywhere else passes (finding). Wired through `test_verify_prebuilds.py` and `verify-prebuilds.yml`.

### `tools/visual-regression-baselines/README.md`

Says exit 0 is a baseline match or no baseline yet, WARN not FAIL (52). That is the missing-baseline finding. Baselines live in `~/.spyder/visualdiff/`, not this directory. Tolerance default 8 is documented, not computed here.

### `tools/visual-regression.sh`

See finding: spyder missing or diff exit 10 (no baseline) returns 0 via warn. A real mismatch returns 51.

### `tools/vkprobe/build-cli.sh`

Builds `build/ge-vkprobe-arm64` with the NDK clang and exits 0 when `--run` is absent (45). With `--run`, the device loop (47-54) ends in `adb shell /data/local/tmp/ge-vkprobe || true`. Exit 0 (accept) and exit 1 (GLES fallback, `ge_vkprobe.c` 301) both look like success, and so does a crash. An empty `adb devices` list also exits 0. Not a `make check` target. See the finding.

### `tools/vkprobe/ge_vkprobe.c`

`ge_vk_probe` rejects instance < 1.1 (153-157), a failed `vkCreateInstance`, missing 1.1 entry points, and zero devices. `eval_device` (90-135) rejects device API < 1.3, a missing `VK_EXT_descriptor_buffer`, a missing descriptorBuffer / bufferDeviceAddress / dynamicRendering / synchronization2 feature, or no graphics queue. Accepts if any physical device passes. `ge_vk_probe_surface` (214-273) requires present, an RGBA/BGRA format, opaque composite, and color-attachment usage. `calloc` results are not checked (100, 129, 188, 245). The CLI `main` (278-302) prints `GE_VK_VERDICT=` and returns 0 or 1. No unit test calls the probe. `build-cli.sh --run` ignores that return (finding below).

### `tools/vkprobe/ge_vkprobe.h`

Declares `GE_VK_ACCEPT = 0`, `GE_VK_REJECT = 1`, the result structs, `ge_vk_probe`, and `ge_vk_probe_surface`. No logic.

### `tools/web-template/CMakeLists.txt`

Fatals when `GE_ROOT`, `APP_ROOT`, `APP_NAME`, or `APP_SOURCES` is unset (28-31). Runs sokol-shdc for each `shaders/*.glsl` with `glsl300es` only (55). Links `pre.js` (86-89), which is path 17. Preloads `assets`, `data`, and `fonts` only when those directories exist (95-99). No test.

### `tools/web-template/pre.js`

Mounts IDBFS on `/libsdl` before `main`. A failed `FS.syncfs(true)` only `console.warn`s and still `removeRunDependency` (16-18), so the app starts on empty storage. Persist errors (28-30) are the same warn. A `syncing` flag drops a second persist. No test.

### `tools/web-template/shell.html`

HTML shell. One canvas `#canvas`, class `ge`, black page, `max-width`/`max-height` 100. `Module.canvas` points at that canvas. `{{{ SCRIPT }}}` is replaced at link time. No test.

### `tools/wire-icons.py`

`main` returns 0 (166-167). A missing plist, CMakeLists, or manifest is a skip (35-38, 86-89, 112-115). A plist with no `</dict>`, a CMakeLists with no `add_executable`, and a manifest with no `<application>` also return without failing the process (45-48, 96-99, 119-122). Finding below.

### `tools/write-manifest.py`

Writes `prebuilt/<platform>/manifest.json`. A missing depfile root returns 1 (236-242). A depfile path that does not exist is warned and omitted (265-267), then the manifest is still written and `main` returns 0 (317-324). The verifier then hashes only the keys that remain, which is the empty-inputs finding. `--merge-existing-inputs` copies old hashes with `setdefault` and does not re-read those files (270-274), so a later verify can still see a vendor edit against the preserved hash. Toolchain probes return `"<unavailable>"` on command failure (150-154, 206-207). The comment says that is not a fail-stop. An empty prebuilt directory can still write a manifest and return 0. This writer is not `ge::readBuildManifest` and is not the second-parser finding.

## Intake

Read against the tree on this branch. 44 findings: 37 confirmed, 5 partly confirmed, 2 already covered. No finding rejected as a whole. Reopened 🎯T124, 🎯T131.5, and 🎯T131 (its acceptance is "achieved when T131.1–T131.5 are achieved", and it requires the cross-platform present measurement). Filed 🎯T206–🎯T213. `bullseye_query` view `validate` reports no errors. Advisory graph warnings on 🎯T65, 🎯T128, 🎯T131, and 🎯T161 remain. 🎯T65.depends_on now lists 🎯T65.1–🎯T65.8 so the umbrella names its children; 🎯T65.1 stays achieved with that dependency cleared. 🎯T65 status is unchanged.

- A missing image baseline is a pass. Confirmed. `check_or_capture_ref` passes when the ref file is missing, and `visual-regression.sh` returns 0 when spyder is absent or `spyder diff` exits 10. 🎯T212.
- A broken magenta detector reports zero magenta. Confirmed. Both samplers turn a sampler exception into `0.0`, and the Android empty-video and zero-frame paths warn-pass. 🎯T212. 🎯T26 stays achieved: its acceptance is "no magenta flash", not a fail-closed detector.
- The standing gate does not run the hermetic render goldens, and CI does not run the unit suite. Partly confirmed. `make bullseye` does not depend on `render-test`. The CI half is already 🎯T182.3. 🎯T210.
- Android local IAP tests assert a copy of the remap. Confirmed. `iap_local_test.cpp` owns `resolveAndroidLocalSku`, and one case is `CHECK(true)`. 🎯T207.
- The build-manifest tests assert a second parser. Confirmed. `manifest_test.cpp` reimplements `extractStringField` instead of calling `src/manifest.cpp`. 🎯T207.
- SensorControl's test never runs in a gate. Confirmed. `SensorControl_test.cpp` is an `assert`/`main` program and is not in `ge/TEST_SRC`. 🎯T207.
- The cook verifier's tests are not in python-test. Confirmed. `python-test` runs the manifest and prebuilds tests only. 🎯T210.
- Text tests pass when the font is missing. Confirmed. The raster cases `return` from the `catch` and from a null face, which doctest counts as passed. 🎯T207.
- PNG premultiply tests reimplement the formula. Confirmed. `png_test.cpp` has its own premul helper; production premul lives in `src/png.cpp`. 🎯T207.
- Named reconnect cells record a pass without reconnecting. Confirmed. The physical player cells `warn_check` a reconnect they do not run. 🎯T212.
- NULL-safety covers two of the dispatch forwarders. Already covered. `NULL_SAFE_TEARDOWN` is `sg_isvalid` and `sg_shutdown`, which is 🎯T182.5.
- Release-surface size bands are executor-owned, and a failed nm can look like zero channel symbols. Partly confirmed. A failed `nm` with `|| true` takes the pass path. The 100000/50000 bands are left as written. 🎯T210.
- Two weak assertions inside otherwise real cases. Partly confirmed. The drag case compares two `DampedRotation`s given the same calls, and `sprite_test.cpp` has `CHECK(true)`. 🎯T207. Rejected clauses: the layout self-difference and the `frameCentered` twin sit next to absolute pins, and the `Rect` `CHECK(true)` is the report's own non-finding.
- The log-push test round-trips a message it wrote itself. Confirmed. The case builds the JSON it then encodes. 🎯T207. 🎯T119 stays achieved: its acceptance names that hand-built round-trip, and `log.cpp` does push `ts`.
- An unparseable AccelSynth sample is a pass. Confirmed. A `g=(...)` line that `sed` cannot parse is `warn_check` and returns 0. 🎯T212.
- A rotation round-trip passes when nothing rotated. Confirmed. The rotate commands are `|| true`, and the check only asks whether the sim or emulator is still running. 🎯T212.
- The Present "round-trip" never compares pixels. Confirmed. The visitor records width, height, and success, and discards the hash. 🎯T207.
- The SVG gap hit accepts either button. Confirmed. The east probe allows `left` or `right`. 🎯T207.
- Built-in hint playback compared with itself. Partly confirmed. `Player(Kind)` and `Player(makeClip(kind))` share one clip, so a wrong `makeClip` still matches. A dropped tag during `update` does fail the size check. 🎯T207.
- A judge confirms when any line says CONFIRMED. Confirmed. `scripts/judge` greps the whole reply for `^VERDICT: CONFIRMED$` and does not fail on a non-zero `claude`. 🎯T210.
- A torn per-session trace can drop the sample that would fail. Confirmed. `scripts/t163-oracle` continues on `JSONDecodeError` with no cap. The frozen cap of 2 is the one already in `scripts/t156-oracle`. 🎯T210. 🎯T163 stays achieved.
- Direct and stream peaks are compared to each other. Confirmed. Accel sequences are not pinned to the scripted `(-3.0, 0.5)`, `(-1.0, 0.2)`, `(0.0, 0.0)`, and a shift or finger pair of zeros satisfies the 2% cross-check. 🎯T210. 🎯T156 stays achieved.
- Smoke probes that did not run are passes, and warnings do not fail. Confirmed. Resolve codes other than 0/10/11/12, an empty deploy pid, a non-JSON log, and a warning that means the probe was skipped all leave the script at exit 0. 🎯T212.
- A manifest with no inputs is fresh. Confirmed. `verify-manifest.py` adds no error when `scripts` or `inputs` is missing or empty. 🎯T210.
- Archives outside four prefixes are not "prebuilts". Confirmed. A forbidden suffix is forbidden only under `prebuilt/`, `vendor/`, `bin/`, or the name `libge.a`. 🎯T210.
- A reconnect pass does not wait for a new server attachment. Confirmed. `server_attached_sessions` aliases `current_sessions`, and the desktop helper passes on a non-empty screenshot. 🎯T212. 🎯T25 stays achieved: its acceptance is that the cell's reconnect sub-check passes, not that the player reattaches.
- Device crash checks read the Mac's crash folder. Confirmed. The iOS device count is `ls` of `~/Library/Logs/DiagnosticReports`, and a failed Android `adb` makes the crash grep empty. 🎯T212.
- A failed power-state probe is a pass. Confirmed. Missing spyder, a non-zero probe, and an unrecognised state are `warn_check`. `unknown` stays a non-failure, and `display_off` / `asleep` still exit 50. 🎯T212. 🎯T33.4 stays set aside.
- Backgrounding that did not happen still passes. Confirmed. The background commands are `|| true`, and the iOS device variant passes on "process exists" without a terminate. The cold-launch "screenshot unavailable" pass is the same hole. 🎯T212.
- The render-on-demand device arm exits 0 without looking. Confirmed. `--device` prints SKIP and exits 0, and a desktop log with no `tick:` line counts as idle. Reopened 🎯T131.5 and 🎯T131. The script's exit-0 and missing-tick holes are also 🎯T212.
- The orientation proof is a substring search. Confirmed. Seven `in` tests can pass on a comment, and `freeze ON` also matches the timeout log. 🎯T210.
- The physics harness always exits 0. Confirmed. `study` and `batch` return 0, and `build.sh` hardcodes another checkout and `|| true`s the Scene build. 🎯T213.
- A cancelled Play Billing purchase finishes the buy callback. Partly confirmed. `USER_CANCELED` is already 🎯T65.8. `PENDING` never calls `nativeOnPurchaseUpdate`, and `nativeOnBillingReady` is empty. 🎯T211. Rejected clause: an acknowledge failure after `nativeOnPurchaseUpdate(sku, true)` is a follow-up, not a callback that reported a grant it did not have.
- An Apple entitlement walk that finishes before the catalogue does not erase the Keychain. Confirmed. The constructor starts the walk before `setCatalogue`, and `finishWalk` replaces the primed set with an empty pending set. 🎯T206. 🎯T126 stays achieved.
- Restore's callback runs only after the Apple cache walk finishes. Confirmed. `iap.h` requires the cache update first; `onRestoreFinished` calls the callback and then starts the walk. 🎯T206.
- A multi-mip PNG getex upload reads the buffer after it moves. Confirmed. `expandPngGetex` stores `sg_range` pointers into a vector that the next mip `resize` can reallocate. 🎯T209.
- An incremental header edit rebuilds the objects the unit suite links. Already covered. Engine `.d` files are written and not `-include`d, which is 🎯T182.1 and set-aside 🎯T100.
- A batch render exits 0 when a fixture state does not load. Confirmed. The `--batch` path swallows the load failure and still enqueues the item. Reopened 🎯T124.
- Debug panel rows report the catalogue type. Confirmed. `DebugPanel::rows` sets `Type::NonConsumable` for every product, and `LocalisedProduct` has no type field. 🎯T208.
- A Vulkan probe run cannot fail. Confirmed. `--run` executes the probe with `|| true`, and an empty device list exits 0. Exit 1 stays a successful script exit. 🎯T213.
- Icon wiring exits 0 when the files are missing. Confirmed. A missing or unpatchable plist, CMakeLists, or manifest returns false, and `main` returns 0. 🎯T213.
- A ship build with no IPA still exits 0. Confirmed. `ls` of `*.ipa` falls through to `echo`, which succeeds. 🎯T213.
- A missed Dawn patch still prints that the patches applied. Confirmed. `patch()` returning false does not stop `main` from printing the success line. 🎯T213.
- An alpha dry-run exits 0 without an IPA. Confirmed. `SHIP_DRY_RUN=1` exits 0 before `first_ipa`, and `first_ipa` returns 0 when nothing matches. 🎯T213.
