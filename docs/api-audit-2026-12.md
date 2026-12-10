# Public API audit — niche-tailored surfaces (🎯T153)

Snapshot of `include/ge/` at **v0.92.0** (`7a12b7b`, 2026-12-10). This is a
classification, not a rewrite. Follow-on work is named in
[§5](#5-proposed-targets). Nothing here changes a signature.

Call sites were read in the app trees, not in each app's `ge/` submodule:

| Tree | What was searched |
|---|---|
| `~/work/github.com/squz/yourworld2` | `src/`, `tools/` (not `ge/`) |
| `~/work/github.com/squz/multimaze2` | `src/` (not `ge/`) |
| `~/work/github.com/squz/esfera2` | `src/`, `tools/` (not `ge/`) |
| this repo | `sample/tiltbuggy`, `sample/tiltcal`, `src/`, `tools/` |

"Engine" below means a hit only under ge's own `src/` or `tools/`.

## How a surface is classed

| Class | Meaning |
|---|---|
| **Core** | A consumer-agnostic primitive. A game can ignore it; the shape is not one game's edge case. |
| **Specialised** | A real engine service (streaming, IAP, globe spin, tile packs, dev channel) whose specialisation is the feature. One current caller does not by itself make it niche. |
| **Over-specific** | A public type or function whose shape is one consumer's data layout, memory policy, or a leftover the rest of the API has already replaced. |

Dispositions: **keep** (label stays), **generalise** (a proposed target in §5; the current shape stops being the frozen contract), **park** (remove from the public surface; a target only when one is not already filed).

## 1. Inventory

### Session host

| Surface | Class | Callers | Disposition |
|---|---|---|---|
| `SessionHost.h` — `ge::run`, `Factory` | Core | all four apps, both samples | keep. **Stable**. |
| `Context` rects, scalars, `deviceClass`, `swapchainPass` | Core | all four | keep. **Stable**. |
| `Context::db()` (`sqlpipe::Database`) | Specialised | engine | keep. Already **Needs review** (facade vs sqlpipe). |
| `Context` fold / orientation / `presentRotation` / `onLayoutChange` / `largeScreenOrientation` | Specialised | engine; apps see it through `Context` | keep. **Fluid** (v0.92.0). |
| `Context` parallax, render-on-demand, `fps` | Specialised | tiltbuggy, yourworld2 (parallax art) | keep. **Needs review** / **Fluid** as catalogued. |
| `RunConfig` `onUpdate` / `onRender` / `onEvent` / `onShutdown` | Core | all four | keep. |
| `onBackPressed`, `onMemoryWarning`, `onMetrics` | Specialised | yourworld2 uses `metrics.h` (the other metrics API; see below) | keep. **Needs review**. |
| `SessionHostConfig` | Core, with raw `uint8_t` sensors/orientation | all four | keep. Byte fields already a pre-1.0 gap. |
| `Rect`, `SafeAreaInsets` | Core | all four | keep. |
| `renderToPng` / `renderBatch` | Specialised headless render | tiltbuggy fixtures, engine | keep. **Stable**. This is the supported one-shot path. esfera2 `tools/snapshot.cpp` still drives `SokolContext` itself (see below). |
| `Signal.h` | Core | engine (`ge::run`) | keep. |
| `log.h` | Core | engine, installed by `ge::run` | keep. |
| `metrics.h` (`ge::metrics::Scope`, NDEBUG no-op ring) | Specialised dev capture | yourworld2 `Application.cpp`, `MetricsHitch_test.cpp` | keep. Do not merge with `RunConfig::onMetrics`. One is a quality callback on the game thread; the other is an app-channel ring compiled out of release. Same word, two jobs. |
| `MemoryFootprint.h` | Specialised | engine perf push | keep. **Stable** for the query. |
| `presentation.h`, `present_sdl_redirect.h` | Specialised rotated presentation | engine, force-included into game TUs | keep. **Fluid**. |
| `server_sdl_redirect.h` | Specialised glass-forward of SDL URL/clipboard | server builds | keep. **Fluid**. |
| `RenderHost.h` | Specialised host interface | engine | keep. **Fluid**. |
| `SokolContext.h` | Specialised device | engine; esfera2 `tools/snapshot.cpp` constructs one and calls `beginFrame` / `endFrame` / `captureNextFrame` | keep. The header banner still says "macOS Metal only. iOS / Android come later". That sentence is stale (Android and the null backend are live). The type stays public because the host and `GE_SERVER_BUILD` null backend are built on it. Apps that want a PNG use `renderToPng`. |
| `RefreshRateBoost.h` | Specialised, engine-owned | `DirectRenderHost` only | keep. Not a consumer API. Leaving the header public is how the platform `.cpp` files share the type. |
| `ViewerMetrics.h` | Specialised stream letterbox | engine server host | keep. `fitContentRect` repeats the aspect-fit branch that `Rect::fitInside` also expresses, in window pixels, then maps chrome into content insets. The job is the stream host's window-to-content map. Folding the four-line branch into `Rect` would not remove a niche type. |
| `StreamHostPolicy.h` | Specialised durable-db paths | engine | keep. |
| `SeatPolicy.h` | Specialised multi-session seats | engine | keep. |

### Input

| Surface | Class | Callers | Disposition |
|---|---|---|---|
| `button.h` (`Button`, `ButtonGroup`, `PointerEvent`) | Core | multimaze2, tiltbuggy | keep. |
| `sdl_input.h` | Core | multimaze2, tiltbuggy | keep. |
| `gesture.h` | Core | multimaze2 | keep. |
| `long_press.h` | Core | tests only | keep. The header's example is the IAP debug panel (🎯T65.6). The signature is a rect, a threshold, and a callback. No product instantiates it. The example did not distort the type. |
| `layout.h` `gridX` / `gridY` | Core | `layout_test.cpp` only | keep. Twenty lines of arithmetic. Not in the STABILITY catalogue; that is an omission, not a niche. |
| `InputScript.h` | Specialised parity-oracle tape | engine injection; yourworld2 `tests/tapes/` is the same text format | keep. The format is shared with the spyder player on purpose. |
| `AccelScreen.h` | Core | engine (`MotionStream.h`, direct host) | keep. Portrait is identity; the other three orientations are a 2×2 rotate. The comment records an iPad mini mis-report found in yourworld2 (2026-11-12). The function is the general fix. |
| `SensorEvent.h` | Specialised | tiltbuggy | keep. Distinguishes a streamed gyro from the accelerometer. |
| `MotionStream.h` | Specialised SP2Q | engine | keep. **Fluid**. |
| `text_input.h` | Specialised | tiltbuggy `TextFieldDemo` | keep. **Fluid**. |
| `WireSdlEvent.h` | Specialised pack/unpack | engine | keep. |

### Rendering

| Surface | Class | Callers | Disposition |
|---|---|---|---|
| `Pass.h` | Core | multimaze2, engine | keep. **Stable**. |
| `sprite.h` (`Sprite`, `SpriteBatch`, `spriteFromRgba`) | Core | yourworld2, multimaze2, tiltbuggy | keep. **Stable**. `Sprite::draw` is a unit-square textured quad. |
| `transform.h` | Core | multimaze2, tiltbuggy | keep. |
| `ortho.h` | Core | all three games, tiltbuggy | keep. `ortho::tilt` is the presentation-tilt fold (identity at zero). multimaze2 `MazeRenderer.cpp` and tiltbuggy `Renderer.cpp` both pass `Context::presentationTilt()`. Justified inside the ortho header. |
| `svg.h`, `png.h` | Core | yourworld2, multimaze2, tiltbuggy; esfera uses neither directly | keep. |
| `text.h` `rasterizeText` | Core | yourworld2, tiltbuggy. multimaze2 has its own `Text.cpp` on `FontLoader` | keep. Single-line is a limit, not a one-game mesh spec. |
| `solid.h` `drawSolid` | **Over-specific** | yourworld2 carousel only | **generalise**. §3. |
| `debug.h` | Specialised overlay + HUD | yourworld2, multimaze2, tiltbuggy | keep. `debug::mesh` is a CPU-span overlay (wire and tint), flushed later. It is not a scene material. **Fluid** for the HUD; the draw layer is exercised. |
| `hint.h`, `hint_hand.h`, `hint_input.h` | Specialised gesture service | yourworld2, tiltbuggy | keep. **Fluid** (🎯T170 / 🎯T177). Two consumers. The public hand layout is the documented "bones" for a custom renderer. |
| `Linalg.h` | Core | all four | keep. |
| `CmdStream.h`, `CmdStreamSg.h`, `SokolRecord.h`, `PlayerCaps.h` | Specialised command stream | engine, tests | keep. **Fluid**. Engine-internal in practice. Not one game's mesh path. |

### Assets

| Surface | Class | Callers | Disposition |
|---|---|---|---|
| `ModelFormat.h` `MeshVertex` (20 bytes) | Core interchange | yourworld2 cook and carousel | keep. **Stable**. Data-breaking to change. The draw path that *assumes* this stride is the over-specific part (§3), not the struct. |
| `ManifestSchema.h` | Specialised | yourworld2 | keep. **Needs review** for the `nlohmann::json` default. Already a pre-1.0 gap. Not re-filed. |
| `manifest.h` `readBuildManifest` | Specialised ship provenance | engine (`manifest.cpp`). No app caller. Distinct from `ManifestSchema` | keep. |
| `texture.h`, `GeTexFormat.h` | Core load / `.getex` | yourworld2 loads; encoder is the cook | keep. **Stable**. |
| `TextureEncoder.h` | Specialised cook | yourworld2 `tools/precompute.cpp`, `bin/ge-texenc` | keep. |
| `CubeSphere.h` | Specialised globe tiling math | yourworld2 `TileGlobe.h` | keep. Basis **Stable** because cooked `.getp` packs depend on it. One caller does not make the face basis a silhouette helper. |
| `TilePack.h`, `TilePackFormat.h` | Specialised resident pyramid | yourworld2 `TileGlobe` opens `data/world.getp`. Planes it asks for are `"rgb"`, `"id"`, `"sdf"` (`TileGlobe.cpp`) | keep. Format **Stable**. Loader **Fluid** while yourworld2 is the only consumer (already the catalogue's words). `planeIndex(const char*)` is not hard-coded to those three names. |
| `DeviceTier.h` | **Over-specific** policy on top of a caps query | yourworld2 only | **generalise** the policy. §4. |
| `Model.h` | **Over-specific** (dead) | none. Does not compile | **park**. Already 🎯T182.6. §4. |

### Animation

| Surface | Class | Callers | Disposition |
|---|---|---|---|
| `GlobeController.h` | Specialised | yourworld2 `State.h`, esfera2 `app.h`. Not tiltbuggy | **keep**. **Stable** stands. Two globe apps share drag, inertia, and pinch. 🎯T122/T123 already pulled the camera basis out (`setCameraBasis`). The default basis comment still names tiltbuggy's Z-up axes; tiltbuggy does not include this header. Stale comment, not a second controller. Origin: `087cf0f` (2026-02-11). |
| `DampedRotation.h`, `DampedValue.h` | Core | esfera2 (rotation), multimaze2 (value), `GlobeController` | keep. Namespace gap already listed. Do not fold them into `GlobeController`. |
| `DeltaTimer.h` | Core | no call site outside the header and `AGENTS.md` | keep. Unused is not the same as niche. |
| `FrameLog.h` | **Over-specific** (dead) | no call site | **park**. §4. |

### Platform, device effects, I/O, video

| Surface | Class | Callers | Disposition |
|---|---|---|---|
| `Resource.h`, `FileIO.h`, `FontLoader.h` | Core | yourworld2, multimaze2, esfera2 (`Resource`, `audio`), tiltbuggy | keep. |
| `SdlContext.h` | Specialised window | engine | keep. **Needs review** (top-level; Dawn comment). Already a gap. |
| `audio.h` | Core | yourworld2, esfera2, tiltbuggy | keep. |
| `haptics.h`, `system_ui.h` | Specialised glass effects | tiltbuggy `GlassFx.cpp` (the proving sample) | keep. **Needs review**. The calls are impact / share / clipboard / review, not a buggy-shaped struct. |
| `WebSocketClient.h` | Specialised relay client | engine | keep. **Stable**. |
| `VideoEncoder.h`, `VideoDecoder.h` | Specialised | engine bridge | keep. **Needs review** (platform guard). Already a gap. |

### IAP, app channel, wire, tooling, box2d

| Surface | Class | Callers | Disposition |
|---|---|---|---|
| `iap.h` | Specialised | multimaze2 `IapService.cpp`, tiltbuggy demo | keep. `DebugPanel` is state plus row actions; the game draws it. No product instantiates the panel (tests do). The shape is a catalogue mirror, not a yourworld widget. `rows()` hard-coding `Type::NonConsumable` is 🎯T208, not a generalisation. |
| `appchannel.h` | Specialised dev channel | yourworld2, multimaze2, esfera2, tiltbuggy | keep. Compiled out under `NDEBUG`. |
| `Protocol.h` | Core wire | every server/player path | keep. Version **Fluid**. Individual message structs stay as catalogued. |
| `Tweak.h` | Specialised live parameters | yourworld2, multimaze2, tiltbuggy | keep. **Stable**, except `db()` **Fluid**. |
| `ImageDiff.h` | Specialised test tool | `tools/imgdiff.cpp` | keep. |
| `box2d_render.h` | Specialised optional header | tiltbuggy | keep. One predicate: render while a b2 world has an awake body. ge does not link box2d. |
| `box2d_slice.h` | Specialised optional header | tiltbuggy, multimaze2 `Telemetry.cpp` | keep. The geometry JSON is the shared spyder slice, used by two games. |

### Catalogue drift

`STABILITY.md` listed `ge::PlayerRender` and `ge::PlayerWireBridge` as **Fluid** public types. Neither name exists under `include/` or `src/` at this commit. The player is spyder's. That subsection was corrected with this audit. No replacement type is proposed.

## 2. What was looked at and kept on purpose

These look single-purpose and are not over-specific:

- **Globe spin** is one controller because yourworld2 and esfera2 both spin a sphere. The axis convention is already a parameter.
- **Cube-sphere packs** are a format plus a resident loader. The single caller is recorded as **Fluid**. The leaf-drop *policy* is the niche, and it lives in `DeviceTier`, not in `TilePyramidOptions.levelCap` (that field is a plain int).
- **`MeshVertex`'s 20 bytes** are the asset record yourworld2 cooks. Changing it breaks files. `drawSolid` treating that record as the only legal vertex layout is a different decision.
- **`long_press` and `layout`** have no product caller. Their signatures are general. Deleting them would be hygiene, not a generalisation, and is not proposed.

## 3. Worked example — `ge::drawSolid`

### What landed

`29af298` (2026-07-13), "ge::drawSolid unlit solid-color mesh fill". The header
(`include/ge/solid.h`) calls it a generic building block: position at byte 0,
any stride, uint16 indices, one colour, one cull mode.

The pipeline does not do that. `src/solid.cpp` builds three pipelines
(back / front / none) with the stride fixed:

```cpp
pd.layout.buffers[0].stride = 20;          // MeshVertex
pd.index_type = SG_INDEXTYPE_UINT16;
pd.depth.compare = SG_COMPAREFUNC_ALWAYS;
pd.depth.write_enabled = false;
```

The comment above that assignment says the stride is the MeshVertex size
"so country meshes work". `drawSolid` then warns if `vertex_stride != 20`
and discards the argument (`(void)vertex_stride` at the end of the function).
Depth is always, writing is off, winding is CCW, blend is premultiplied.
Cull is not a state; it selects one of the three pipelines.

### The niche

The only call site is yourworld2's carousel, white country silhouettes:

```cpp
// src/Application.cpp — solid white silhouettes, original solid={1,1,1}
ge::drawSolid(cellMVP,
              m->meshVbuf, int(rp.vtxOffsetBytes),
              int(sizeof(ge::MeshVertex)),
              m->meshIbuf, int(rp.idxOffset), int(rp.nIdx),
              {1.f, 1.f, 1.f, 1.f},
              SG_CULLMODE_BACK);
```

Sparse islands in the same cell do not use `drawSolid`. They are baked to a
dot sprite and drawn with `texturedRect`. POI cells are an atlas sub-rect.
So the free function is the path for "this country has a MeshVertex range".

yourworld2 also builds its own sokol pipelines for the globe, atmosphere,
starfield, POI, loupe, and UI (`Application.cpp`, `TileGlobe.cpp`,
`ui/Draw.cpp`). multimaze2 builds visibility, marble, ball-light, floor-light,
and composite pipelines (`src/*Renderer.cpp`). esfera2 builds UI and scene
pipelines (`src/ui.cpp`, `src/scene.h`). None of them call `drawSolid`.

### Neighbours, and why they are not the general form

| Surface | What it actually draws |
|---|---|
| `Sprite::draw(mvp)` | A unit-square textured quad. Premultiplied blend, same family as the solid blend. No indices, no caller vertex buffer. |
| `ge::debug::mesh` | CPU spans of `float2` or `float3` plus uint16 indices, queued and flushed as a debug overlay (wire and optional tint). Not the scene pass. The comment says to hand it the mesh you already draw with your own pipeline. |
| `MeshVertex` | The 20-byte on-disk / in-buffer record. A layout, not a draw. |
| App `sg_make_pipeline` | Where every non-trivial mesh goes today. |

There is no public type that means "this vertex layout, this shader, this
index range". `drawSolid` is that type for one layout and one shader, with
the layout argument ignored.

### General construct

A small draw: vertex layout (stride, attribute formats) + a material
(shader, uniforms, cull, blend, depth) + an index range into caller-owned
`sg_buffer`s. The flat colour is one material. `drawSolid` can stay as a
wrapper that selects that material and the MeshVertex layout, so the
carousel call does not have to move on the same day.

Out of scope for that construct: absorbing multimaze's lighting shaders or
esfera's scene shaders. The type has to accept a caller-supplied shader
description so those pipelines are not a second design later. `Sprite` stays
a quad. `debug::mesh` stays an overlay of CPU spans.

### Cost

| | |
|---|---|
| Generalise | A pipeline cache keyed by layout and material. Medium. sokol bakes stride into the pipeline, which is why three cull modes are three pipelines today. The cache is the whole design. yourworld2 keeps working if the wrapper remains. |
| Keep | Zero now. The next mesh that is not 20-byte `MeshVertex` copies the `sg_make_pipeline` block, which is what the other three apps already did. The header's "any stride" sentence stays false. |

**Disposition: generalise.** Proposed target in §5. `STABILITY.md` no longer
marks `drawSolid` **Stable**. It is **Needs review** until that target lands
or is explicitly rejected.

## 4. Other over-specific surfaces

### 4.1 `DeviceTier` level policy

Origin: `928309a` (2026-07-27), 🎯T168, together with the `.getp` pack.

`queryDeviceTier()` reports physical RAM, ASTC, and ETC2. That report is
reusable. yourworld2 uses `tier.physRamBytes` to pick a cubemap face size
(`yw::cubemapFaceFor` in `Application.cpp`). That half should stay.

The enum and `levelCap()` are yourworld2's pack policy, compiled into ge:

- `tierFor` (`src/DeviceTier.cpp`) ignores ETC2. No ASTC means `Legacy`, at any RAM size.
- `kFullTierMinRamBytes` is 5.5 GiB (`5 GiB + 512 MiB`).
- `levelCap`: `Full` → `-1` (every level), `Capped` → `levelCount - 2` (drop the leaf, clamp at 0), `Legacy` → `0`.
- The only caller is `Application.cpp`: `tg->init(tier.levelCap(kWorldPackRgbLevels))` with `kWorldPackRgbLevels = 4`, and only when `tier.tier != Legacy` and `data/world.getp` is present.

`TilePyramidOptions.levelCap` is already the loader's input. The engine does
not need a second function that means "yourworld's world pack drops a level
under 5.5 GiB". A second pyramid (different level count, ETC2 leaves, a
tighter budget) cannot reuse `levelCap()` without inheriting that cliff.
Tests in `DeviceTier_test.cpp` pin the cliff, so moving it is a deliberate
change, not a silent one.

| | |
|---|---|
| Generalise | `queryDeviceTier` keeps RAM and format flags, including the command-stream override (`detail::setStreamPlayerTierOverride`). yourworld2 computes the int it already passes to `TileGlobe::init`. Small. The app change is the policy moving back next to `cubemapFaceFor`, which is already app-side. |
| Keep | The next pack consumer inherits a 5.5 GiB leaf-drop named as if it were a device fact. **Needs review** already, which is why this audit does not pretend the label was **Stable**. |

**Disposition: generalise.** The caps query stays. The cliff does not.

### 4.2 `FrameLog`

Origin: `f803835` (2026-04-13), "Frame pacer, triple readback buffer,
diagnostic logging".

`include/ge/FrameLog.h` is a top-level class template. The constructor
starts a thread that `SDL_Delay`s 2000 ms, swaps the buffers, and calls the
analyse function. `running` is a plain `bool` written from the destructor
and read from that thread. Nothing in ge, yourworld2, multimaze2, esfera2,
or either sample includes it. `STABILITY.md` lists it as **Needs review**
and, in the pre-1.0 gaps, as a type to *move into `ge::`*.

Frame timing now has a home: `RunConfig::onMetrics` and `Context::fps`
(🎯T111, `DirectRenderHost` records the EMA) and `appchannel::perfEmit`
(dev counters, including the memory footprint). Namespacing `FrameLog`
would freeze a logger with one hard-coded interval and no caller.

| | |
|---|---|
| Generalise | Not worth a third metrics API. |
| Park | Delete the header once nothing references it (nothing does). Cheap. |
| Keep and namespace | What the old gap asked. Rejected. It preserves a data race and an unused thread. |

**Disposition: park.** Proposed target in §5, because the gap currently
says the opposite.

### 4.3 `Model`

`include/ge/Model.h` includes `<ge/Mesh.h>`. `Mesh.h` is not in the tree.
The last commit that touched that path is `bf97631` (2026-04-12), "Remove
Dawn/WebGPU". `src/Model.cpp` defines `Model::Model(Mesh, const Texture*)`
and is not in `ge/SRC` (`Module.mk` has no `Model.cpp`). On a
case-insensitive volume `<ge/Texture.h>` is `texture.h` (`GpuTexture`),
which has no `isValid()` of the kind `Model` calls. No app includes
`Model.h`.

The job this type had — a mesh paired with a texture — is done by
`GpuTexture`, caller-owned `sg_buffer`s, and `ManifestSchema.h`'s
`ModelDef<Meta>` (yourworld2's cook uses `ModelDef`, not `Model`).

**Disposition: park.** Do not file a new target. 🎯T182.6 (entropy audit
ENT-006, still `identified`) already says: `Model.h` does not compile;
remove it; `AGENTS.md` must not present it as a live type. This audit
agrees and stops describing a `Texture*` lifetime fix as the open design
question. That fix assumed the type was real.

### 4.4 Examined, not filed

| Surface | Why it is not a follow-on |
|---|---|
| `GlobeController` | Two consumers. Basis already parameterised. **Stable** stays, as a keep. |
| `TilePyramid` / `CubeSphere` / `.getp` | Format and loader are the feature. Single consumer is already **Fluid**. |
| `ortho::tilt` | Shared by multimaze2 and tiltbuggy. Identity when there is no synth tilt. |
| `SokolContext` vs `renderToPng` | esfera2's snapshot tool is a direct-device bypass. The supported one-shot is `renderToPng`. Hiding `SokolContext` breaks the host and the null backend. Not proposed. |
| `ge::metrics::Scope` vs `onMetrics` | Different jobs. Merging them is rejected. |
| `iap::DebugPanel`, `LongPressWatcher` | No product caller. Signatures are general. |
| `ViewerMetrics::fitContentRect` | Stream inset mapping. The duplicated aspect-fit branch is not a second public letterbox. |
| `ManifestSchema` `nlohmann` default, video platform guards, `Context::db()`, top-level `Damped*` / `SdlContext` | Already pre-1.0 gaps. Not restated as new targets. |

## 5. Proposed targets

The parent files these. This audit does not edit `bullseye.yaml`.

### 5.1 Generalise — mesh draw

**Name.** A public indexed-mesh draw takes a vertex layout and a material.
`ge::drawSolid` is the flat-colour preset, not the primitive.

**Acceptance.**

- A caller can draw an indexed triangle list whose stride is not 20 without a warning, and without a pipeline baked to `MeshVertex`.
- A `MeshVertex` buffer drawn with the flat-colour preset still premultiplies straight-alpha colour and still selects back, front, or no cull. yourworld2's carousel call (`Application.cpp`, `sizeof(ge::MeshVertex)`, `SG_CULLMODE_BACK`) keeps working through the preset or a one-line wrapper.
- `src/solid.cpp` no longer ignores `vertex_stride`. `include/ge/solid.h` no longer says any stride works while the pipeline is fixed at 20.
- `Sprite::draw` remains a unit-quad. `ge::debug::mesh` remains a CPU-span overlay. The new type's documentation says so.
- The material argument accepts a caller-supplied shader description. This target does not port multimaze2 or esfera2 shaders onto it.
- `STABILITY.md` marks the preset **Stable** only after the layout is real. Until then it stays **Needs review**.

### 5.2 Generalise — device tier without a pack policy

**Name.** `queryDeviceTier` reports RAM and texture-format caps. How many
cube-sphere levels to load is the caller's number.

**Acceptance.**

- `queryDeviceTier()` still reports `physRamBytes`, `astc`, and `etc2`, including `detail::setStreamPlayerTierOverride` for a command-stream session.
- `kFullTierMinRamBytes` and `DeviceTierInfo::levelCap()` are not ge's decision. `TilePyramidOptions.levelCap` remains the loader input.
- yourworld2, the only caller, passes the cap it wants into `TileGlobe::init` (today: `tier.levelCap(4)`). The 5.5 GiB leaf-drop, if it survives, lives next to `cubemapFaceFor` in that app.
- A unit test locks the caps rule as a pure function of RAM and format flags and does not expect "drop the leaf".
- `STABILITY.md` does not describe the 5.5 GiB cliff as engine policy.

### 5.3 Park — remove `FrameLog`

**Name.** `FrameLog` is not a public type. Frame timing stays on
`onMetrics` and `appchannel::perfEmit`.

**Acceptance.**

- `include/ge/FrameLog.h` is gone. No translation unit includes it.
- `STABILITY.md` does not list `FrameLog` as a type to move into `ge::`.
- `make unit-test` still passes. No consumer at the v0.92.0 pins includes the header (checked 2026-12-10).

### 5.4 Explicit reject — no new `Model` target

Removal of `Model.h` / `Model.cpp` is 🎯T182.6. Filing another target
would fork that work. The contract text in `STABILITY.md` and `AGENTS.md`
now says the header is not a supported surface, which is what this audit
can change without doing T182.6's deletion.

## Contract edits in this change

| Place | Change |
|---|---|
| `STABILITY.md` `drawSolid` | **Stable** → **Needs review**. Stride lock named. |
| `STABILITY.md` `Model` | Lifetime-fix wording replaced. Points at 🎯T182.6. |
| `STABILITY.md` `FrameLog` | Gap no longer says "move into `ge::`". |
| `STABILITY.md` `DeviceTier` | Caps vs leaf-drop split. Cliff is not frozen. |
| `STABILITY.md` player subsection | `PlayerRender` / `PlayerWireBridge` removed from the catalogue. They are not in the tree. |
| `AGENTS.md` | `drawSolid` paragraph matches the pipeline. `Model` bullet no longer describes a live type. |

Labels left **Stable** on purpose: `GlobeController` (keep, two callers),
`MeshVertex` and the `.getp` / `.getex` layouts (data contracts),
`Sprite`, `Pass`, `ge::run`.
