# Command-Stream Transport — a draw-call rung above video streaming

**Status:** Proposed (spike-pending). Captures a design conversation, 2026-06-29;
revised 2026-07-05 for the negotiated-ladder / spyder-relay model;
revised 2026-07-14 for **pass-through + cache MVP** (defer progressive/epoch optimisations).
**Targets:** 🎯T128 and its subgraph (see *Target subgraph* below).
**Supersedes in spirit:** the original Dawn-wire draw-call player documented in
`docs/ge-remote.md` (now historical).

---

## Summary

ge streams a session to the player as **H.264 video**: the server renders
headless, encodes (VideoToolbox / MediaCodec), and ships frames; the player
decodes and displays. This note proposes an **additional, more advanced rung** on
the streaming path that instead serializes the **render command stream** (sokol
`sg_*` calls plus a small set of higher-level ge verbs) and replays it on the
player's GPU.

The two are **rungs on a negotiated protocol ladder, not a replacement.** Player
and server jointly pick the most advanced protocol they *both* support. **H.264
video is the permanent universal baseline** — every player decodes it in hardware,
every server can encode it, and it is the *only* rung a non-sokol server (or a
player that can't replay) can use. The command stream is the top rung, selected
only when both ends qualify. The broker — **spyder, which is absorbing ged's
role — is agnostic to all of this and only relays bytes**; negotiation is
end-to-end between player and server (see *Protocol negotiation & the relay*).

The bet: **for ge's actual content profile — geometrically simple,
vector/text-heavy 2D/2.5D games served by a sokol-based ge server — the
command-stream rung is the preferred one when available**; video remains for
everything else. Two engine changes make that rung cheap enough to try now where
it wasn't before:

1. **sokol_gfx** collapses the render API to ~159 POD-descriptor C functions.
2. **The T107 dispatch shim** (`g_ge_sg_api`) already routes every `sg_*` call
   through a single installable function table — the exact seam a serializing
   "remoting backend" plugs into, structurally identical to the GLES/VK backends
   we already ship. T109 generalises that seam to interposable capture layers;
   this transport is the production instance of the capture layer.


## Reopen note — 2026-07-14 (OTA full-resolution bandwidth)

The H.264 stream path works on LAN and loopback, but **full-resolution
over-the-air delivery is the practical bottleneck**: tiled encode, soft MTU,
and Android decode costs still leave the Pixel/Wi-Fi path far from a crisp
native frame rate at full res. That is the product driver for reopening 🎯T128.

Command-stream (sokol) economics, restated:

| Phase | Cost shape |
|-------|------------|
| First connect / cold cache | Sizable: full shaders + assets (pass-through). **Cacheable** on the player. |
| Steady state / warm reconnect | Near-zero when assets are stable; draw lists only. |
| Large asset create/modify | One-time full-bytes hit (accepted; rare in practice). |
| H.264 (any reconnect) | Flat floor: keyframe cadence × resolution, even for a still scene. |

Spike 🎯T128.2 measures pass-through + cache against real Wi-Fi. Progressive /
epoch optimisations stay parked until the create-tax is proven painful.
H.264 remains the permanent baseline rung.


## MVP model — pass-through + cache (2026-07-14)

**Decision:** ship a *simple* command-stream first. Do not build the
priority-class / epoch / coarse-mip-first machinery up front.

### What the MVP is

1. **Pass-through.** Intercept `sg_*` (and thin ge framing) on the server via
   the T107 dispatch table, serialise POD descriptors + resource payloads, and
   replay them on the player. No reordering, no drop classes, no deferred LOD.
2. **Content-addressed cache on the player.** Large payloads (`sg_make_image`,
   buffers, shader bytecode, …) are keyed by content hash. On hit, the wire
   carries a short reference; on miss, full bytes. Cache is durable across
   reconnects/sessions on the device.
3. **Accept the create/update tax.** When a large asset is first created or its
   bytes change, the session pays full wire cost once. In the dev-preview loop
   that is rare enough that progressive delivery and epoch barriers are
   optimisations, not requirements.

### What the MVP is not

| Deferred (was in earlier design) | Why deferred |
|----------------------------------|--------------|
| Ephemeral / durable-required / durable-refinement classes + epoch barriers (T128.3) | Pass-through is ordered and complete; backpressure can drop *whole frames* later if measured |
| Coarse-mip-first progressive textures (T128.4) | Full texture on first miss is fine if create/modify is rare |
| Recipe verbs / SVG-on-wire (T128.7) | Flatten to sokol on the server for MVP |
| Block-compressed delayed LOD (T128.8) | Already declined for memory reasons |

The longer sections below (*Transport model — three priority classes*,
*Resource delivery*, *Asset taxonomy*) remain as **optional upgrade path**
after the spike proves pass-through + cache is enough (or shows a specific
create-tax problem).

### Spike implications (🎯T128.2)

Measure against H.264 on Wi-Fi:

- Cold connect (empty cache): time + bytes for first useful frame
- Warm reconnect: expect *mostly cache hits* + tiny draw-list traffic
- Steady state with little asset churn: per-frame cost ≈ draw commands only
- Deliberate large asset change: one-time spike (document; do not optimise away yet)

Go if warm/steady command-stream beats full-res H.264 OTA by a clear margin
even with occasional create-tax. No-go only if pass-through draw lists alone
are still too heavy, or create-tax is the common case (unlikely for tiltbuggy/
esfera-class content).

## Product context — this is (mostly) the dev/preview loop

Per 🎯T145, ge's **server streaming path is dev-only**: release (`NDEBUG`) builds
strip streaming + encode, and shipped games render direct-on-device
(`DirectRenderHost`). The streaming server is the *development* modality — drive
the game on your Mac, view and drive it on a device (the "ge Remote" use case in
`docs/ge-remote.md`), brokered by spyder. So the command-stream rung is first and
foremost about a **sharper, lower-latency dev-preview loop**, plus the genuine
option of command-stream anywhere both ends are ge/sokol. There is **no
production-server-cost story here** — the win is a per-session runtime property in
the dev loop (see *Where the win is*).

## Why now — what changed, what didn't

The original cost drivers for "video, not draw calls" were never "how do we
intercept draw calls." They were asset/shader distribution, unbounded
content-dependent bandwidth, the player ceasing to be app-agnostic, and the
maturity of the hardware video path. sokol changes the *interception* problem;
the rest are handled below:

- **Shaders are per-backend bytecode** (`sg_make_shader`). The player already
  advertises its backend (VK vs GLES, picked per device) — so "ship the right
  shader variant" reuses the existing negotiation. Shaders are KB, sent once.
- **Assets must live on the player** (`sg_update_image`/`sg_make_image`). MVP:
  pass-through full bytes + content-addressed player cache (see *MVP model*,
  *Caching*). Progressive mip delivery is an optional later upgrade.
- **Bandwidth is content-dependent.** Video's cost is *flat* (a keyframe-cadence ×
  resolution floor paid even on a still scene); command-stream cost *starts near
  zero and rises with per-frame change rate*. There is a crossover; ge's content
  sits well left of it. Reconnection — a first-class ge feature — sharpens this:
  every reconnect forces a fresh IDR keyframe in video; command-stream replay
  reconnects against a warm asset cache for a small delta.
- **Maturity** cuts the other way: the video pipeline is a black box we can't fix
  when VideoToolbox misbehaves; this protocol is ours end-to-end, and its safety
  surface is small (broker-relayed (ged→spyder) stream between *our* server and
  *our* player — "don't crash on a malformed stream from our own encoder," not
  "defend against adversarial GPU commands"; assert-and-abort is acceptable).

## Protocol negotiation & the relay

The transport is chosen by an **end-to-end capability handshake** between player
and server, not by the broker. Each side advertises what it can do; they intersect
and pick the highest common rung:

| Rung | Server must | Player must | Notes |
|---|---|---|---|
| **H.264 video** (baseline) | encode (VideoToolbox / MediaCodec) | decode (hardware) | Permanent floor. The only rung a **non-sokol** server can offer. Always supported both ends. |
| **Command stream** | render through ge's sokol path and serialise it | replay a ge/sokol command stream | Selected only when both ends qualify. Within it, ge **verbs** (SVG/text/image) are a further sub-negotiation, each with a sokol-flatten fallback. |

Three consequences of "most advanced both can operate on":

- **H.264 is retained permanently**, not as a mere churn fallback. spyder cannot
  assume a server uses sokol, some ge servers won't produce a serialisable command
  stream at all, and some players won't replay — so video is the universal interop
  floor by necessity. The command stream is strictly additive on top.
- **The broker is protocol-agnostic — so this needs no broker work.** ged's role
  is moving into **spyder**, which is "solely concerned with streaming bytes." It
  relays whatever the two ends negotiate and never inspects the protocol. Because
  the command-stream rung rides the *same byte pipe* H.264 already uses, adding it
  is a **pure ge-side (player + server) change with zero new spyder-side
  dependency** — the single biggest simplification the spyder-agnostic model buys
  us. (It is also compatible with an E2E-encrypted relay, which *couldn't* inspect
  the protocol anyway; see 🎯T11.)
- **Substrate-agnostic.** Negotiation is in-band and end-to-end, so the transport
  rides whatever byte pipe ge surfaces (ged today, spyder / pigeon tomorrow). This
  design does not block on the ged→spyder migration (🎯T145) completing.

## Where the win is — and isn't

When a session negotiates the **command-stream rung**, the serialising backend
touches no GPU: the server runs game logic, emits `sg_*`, and serialises — a
**null backend, no drawable, no encode** for that session. A command-stream dev
session therefore pays neither the GPU-render nor the H.264-encode cost on the dev
machine, and gains native-resolution quality on the device. That is the real,
modest win: less Mac CPU/fan in the dev loop, no VideoToolbox in the path, crisper
preview.

What it is **not**: a subsystem deletion. Because H.264 is retained (and because
the streaming path is dev-gated per 🎯T145 anyway), **the encoder and the
headless-GPU-render path stay compiled into ge** — a dev-stream server must still
encode for H.264-only players. The GPU-less-server idea only applies to a
hypothetical command-stream-only deployment that declines H.264 players; that is a
niche, not a goal. A real backend also stays available server-side for the offline
rasterising paths that need pixels — `renderToPng` / `renderBatch` (🎯T124
goldens) and `imgdiff`.

## The protocol is a ge API, not the sokol API

The remoting seam sits at **ge's own rendering API**, with the sokol command
stream as the universal substrate beneath it. The protocol has two registers:

- **High-level ge verbs** for cases where the *source representation* is
  dramatically smaller and/or higher-quality than the rasterised result (SVG,
  text, encoded images). A handful.
- **The sokol command stream** as the fallback for everything else (custom
  geometry, custom shaders, procedural textures). This is the vast bulk and
  needs no per-feature design.

### The governing invariant

> **Every ge verb is an optional optimisation with a mandatory sokol-flattening
> fallback.** For any verb a player doesn't understand, the server runs the local
> ge implementation and remotes the resulting sokol commands instead.

So verbs are negotiated per session (nested inside the transport-rung
negotiation), unknown verbs degrade to the frozen sokol base, and the protocol is
forward/backward compatible by construction. This is the same graceful-degradation
property that recurs throughout this design:

- **Whole ladder** — pick the most advanced rung both support; video is the floor.
- **MVP = zero verbs** = the all-flatten case of the verb model.
- **"Everything upfront" = the cap-wide-open case of LOD** (see *Resource
  delivery*).
- **Recipe-known → mip-first → video** is the same descending fallback for assets.

The MVP is therefore *on the path*, not throwaway: it is this architecture with
every optional knob at its trivial setting.

### Cost of moving the seam up (stated honestly)

The sokol seam is *frozen* (changes only on a sokol bump). A ge-API seam is a
*living* protocol that tracks ge's own evolution. Mitigation: most new primitives
just flatten to sokol and need no protocol change, so maintenance is proportional
to optimisation appetite, not API growth — but we do own a growing semantic
surface, versioned at the ge level (advertised in the handshake, like the
backend). Implementation-wise it **composes with** the dispatch shim: a thin
verb-emitting layer sits above the existing `g_ge_sg_api` forwarders; a primitive
either emits a verb or falls through to the sokol shim.

The player becomes "a ge runtime executing ge verbs" — it links the same
lunasvg / FreeType / SDL_image stack the app does, and stays **app-agnostic**: it
knows ge primitives, never the game's logic. (Aligns with 🎯T34: the player is a
regular ge app.)

## Transport model — three priority classes

A command stream is stateful and cumulative (resources created early are
referenced later), so it cannot be treated as homogeneous like a video stream.
Three classes, with different reliability and priority (an end-to-end concern; the
relay stays agnostic to them):

| Class | Contents | Semantics |
|---|---|---|
| **A — ephemeral** | per-frame draw lists (`begin_pass`…`commit`) | droppable under backpressure, latency-critical |
| **B — durable required** | handle creation, coarse texture mips (or whole small assets), dynamic-texture updates, geometry/shaders/pipelines | ordered, **must arrive before the dependent frame**, never dropped |
| **C — durable refinement** | finer texture mips, resources first used in later frames | best-effort, infinitely deferrable, **zero correctness impact** |

- **Epoch barriers** gate frames on **B only**, at *coarse* level: a frame
  unblocks as soon as its textures exist with *something* in them, then sharpens.
  This is what keeps first paint fast. C dropping is never wrong, only blurry.
- **Dependency-ordered delivery gated on the frame-1 working set.** The server
  records frame 1's command list, sees exactly which buffer/image handles its
  draws bind (directly, from `sg_apply_bindings` — no structural understanding of
  the data needed), ships *those* first (coarse for textures), trails the rest.
  Therefore **startup lag = frame-1 working set at coarse detail, decoupled from
  total content size.** A 500 MB-of-textures game starts in ~the time to ship
  frame-1 geometry + shaders + coarse mips, then sharpens.
- Transport shape: B and C want separate streams (QUIC stream priority, or a
  single WebSocket with chunked C-yields-to-B), so a large refinement upload never
  head-of-line-blocks a required byte. The byte pipe is broker-relayed today
  (ged, moving to spyder), with pigeon E2E-encryption on the roadmap (🎯T11).

## Resource delivery

Mechanism: **stable handle + progressive backing.** sokol resources are
handle-identified, so the contents behind a handle can be progressively populated
without the game or the recorded draw commands knowing. Three properties of the
sokol API *enforce* the invisibility (it is not a convention we maintain):

1. **Handle-identified** — the game holds an `sg_image`, never the bytes.
2. **Write-only / no readback** — there is no `sg_read_image`; nothing in the API
   lets a game observe "this texture isn't fully delivered yet."
3. **Usage-tagged** — `sg_image_desc.usage` already distinguishes `immutable` from
   `dynamic`/`stream` (the game fills this in for correctness), giving a *free*
   classifier: immutable-with-data → LOD-eligible asset; dynamic/stream → a live
   texture stream (full rate on B, or the high-churn content that belongs on
   video).

### Texture LOD is the only proxy

Only textures are big enough to gate startup, and they have a free coarse proxy
(a mip). **Meshes/geometry ship whole on B** — they are small (see below) *and*
not safely decimatable at the seam (see *Mesh structure*). LOD here buys
**bandwidth + first-paint, not VRAM** — and **memory is explicitly not a concern**
for this design; startup latency is the sole objective. That simplification is
load-bearing for the compressed-texture decision.

### Mesh structure — why meshes ship whole

At the sokol seam, `sg_make_buffer` hands the engine only: byte size, buffer type
(vertex/index/storage), `usage`, and the raw bytes. It does **not** carry the
vertex layout (stride/attribute formats — those live in the *pipeline*,
`sg_pipeline_desc.layout`), the index width (`index_type`), or the vertex count.
Full structure is *reconstructable by correlating* `make_buffer` + `make_pipeline`
+ `apply_bindings` + `draw`, but it is not handed over, and ge's own
`MeshVertex`/`Model` semantics live *above* the seam. Therefore generic mesh
decimation is not merely out of scope — **reconstructable ≠ safely-decimatable**
(UV/normal coherence, ordering); the failure mode is visible cracks. Meshes ship
whole.

Meshes are also the small side of the ledger: texture cost scales with **area**
(× maps for PBR); mesh cost with **vertex count**. A 1024² RGBA texture is 4 MB; a
mesh using it is tens-to-low-hundreds of KB. For ge (quads, a globe, a buggy
chassis) the gap is extreme. Both arguments point the same way.

### The giant-mesh boundary (non-goal)

A game shipping dense meshes (CAD / photogrammetry / micropolygon) would gate
first paint on geometry that is neither small nor safely decimatable at the seam.
The only fixes are app-provided mesh LODs (breaks invisibility) or eating the
latency. Out of scope; ge has no such content.

## Asset taxonomy and recipe verbs

ge's *largest* textures are mostly rasterised vector and text
(`ge::rasterizeSvg` / `rasterizeText` bake lunasvg/FreeType output into an
`sg_image`). ge knows their *source recipe*, so the cheapest delivery is to **ship
the recipe and rasterise on the player** — KB on the wire *and* native-resolution
crispness (the original motivation for considering draw-call streaming at all).
Three tiers under "minimise startup bytes":

1. **Meshes / geometry** — whole, on B. Small.
2. **Recipe-known textures (SVG, text, encoded images)** — ship the recipe,
   rasterise/decode on the player. Most of ge's texture footprint; collapses the
   dominant wire cost to KB and delivers native-res quality. Bypasses the mip
   machinery entirely.
3. **Opaque / procedural textures (no retained source)** — coarse-mip-first
   (above); the dynamic/churning ones stay on video.

Tier 2 needs an above-the-seam hook: "this `sg_make_image` came from
`rasterizeSvg`" is invisible to a generic sokol backend. In remoting mode ge's
rasterise/load functions register the *recipe* as the asset instead of
rasterising-then-uploading.

**Verb roadmap (fast-follows, not MVP):**

- **SVG** — especially the *interactive* `Document` case: ship the document once,
  then a stream of mutations (`applyStyleSheet`, `setAttribute`); the player
  re-rasterises at native res. Beats re-uploading a texture per state change.
- **Text** — string + font ref + size + colour → bytes, native-res. Pulls in
  **fonts as a cacheable asset**.
- **Image decode** — ship the encoded PNG/JPEG, decode on the player (size win,
  no resolution win).

`Sprite`/`SpriteBatch` (thin textured quads), the debug overlay, and any raw-`sg_*`
custom game rendering flatten to sokol — no verb.

**Day-one constraint on the spike:** design the asset-registration boundary to
carry a *recipe*, not just bytes, even though MVP ships no verbs — so verbs slot
in later without reshaping the asset path.

## Compressed textures — declined for MVP, probably indefinitely

Block-compressed formats (BCn/ASTC/ETC2) genuinely complicate delayed-LOD: 4×4
block granularity, degenerate sub-block mips, block-aligned partial updates,
per-backend transcode. **But that complexity exists in service of VRAM and
on-device upload efficiency** — which this design has explicitly deprioritised
(memory is not a concern; startup latency is). Coarse-mip-first nails startup
latency *regardless of format*. Decision tree:

1. **MVP-aligned: raw RGBA8 mips, coarse-first.** Universal on every sokol
   backend, no transcode, no block alignment, no degenerate-mip handling, no
   per-backend format matrix. The proven *policy* (below) applies directly; the
   block-format complexity simply doesn't exist. **Simpler than the Dawn-era
   pipeline**, which was paying for VRAM we no longer care about.
2. **If wire bytes ever bite: zstd the raw mip tails** — general-purpose,
   format-agnostic, no GPU-format coupling.
3. **Only if VRAM ever matters (it doesn't today): GPU block compression.** Then a
   genuinely new decision, because the sokol backend matrix (BC on desktop/Win/mac,
   ASTC on iOS/modern-Android, ETC2 baseline) is broader than the Dawn-era ASTC+ETC2
   pair — which points at **KTX2 / Basis Universal** (one universal source →
   transcodes to any GPU format, native progressive mips) over reviving the bespoke
   container. The astc-encoder and etcpak vendoring are still in-tree if we go
   bespoke instead.

## Caching — two caches, two purposes, one namespace

| Cache | Purpose | Key | Scope |
|---|---|---|---|
| **Player** | transmission dedup (save bandwidth) — "never receive the same bytes twice" | content hash of the delivered artifact | per-device, persistent on disk |
| **Server** | computation memoisation (save CPU) — "never compute the same derivation twice" | (source identity + derivation params) → output | per-server, amortised across players |

They are orthogonal (bandwidth vs CPU) and compose through **content-addressing**:
the *output content-hash* is simultaneously the server's stored-artifact identity
and the player's dedup/probe key. The server additionally keeps an *input-side
derivation key* (source + target format + mip + encoder settings + coarse-cap) to
answer "have I already computed this?" without recomputing.

**Consequence — work migrates server-side.** The Dawn era transcoded ASTC→ETC2
*on device*. The server already knows the player's backend (advertised), so it
derives the right format directly, computes it **once per (asset, format)**, and
serves every player of that backend class. Expensive derivations go from
O(players × assets × formats) to O(assets × formats). The player cache then shrinks
to pure final-artifact transmission-dedup.

**For static assets, the server "cache" is the offline bake we already own**
(`TextureEncoder` → `.getex`): pre-derive mip chains + per-backend variants at
asset-bake time and the server cache is *warm at boot*, zero runtime derivation.
Runtime server caching only earns its keep for what can't be pre-baked: procedural
textures and **verb-fallback rasterisations** (server rasterising an SVG/text verb
for a too-old player) — keyed by (recipe + params), amortised across sessions.

**Cold-server first-connect risk + mitigations.** Content-addressing the player
probe requires the server to *know the output hash*, i.e. to derive before probing —
so a cold server makes the *first* connection pay derivation on the critical
(startup) path. Mitigated, and the mitigations fall out of decisions already made:
(a) pre-baked static assets ⇒ cache warm at boot; (b) coarse mips are cheap to
derive inline on B, while the expensive compression is deferred to C and cached
for later players. Cost ordering and LOD structure reinforce each other:
cheap-coarse-inline, expensive-derivation-deferred-and-amortised.

**Free hygiene:** both caches are content-addressed immutable stores, so **neither
needs invalidation — only GC.** A changed source or bumped encoder version changes
the key and lands as a new entry; stale outputs are never served, they age out.

Existing target 🎯T3 (player sends a *preemptive* mip-cache manifest before
rendering) is the optimisation that layers on top of the baseline player cache —
reframed from the Dawn-wire model to the sokol command stream.

## Recovered prior art — the Dawn phase (Feb–Mar 2026)

This was built once, and far, then deleted in the bgfx migration — **except the
offline encoder and both compressors, which still build today.** The commit
messages are the rich record (mnemo predates good coverage here).

**What existed (read at peak `git show 5852849:<path>`):**

- **`.getex`/`.sqtex` container** — self-describing mip chain (magic-detected),
  ASTC 4×4 / ETC2 EAC RGBA8 / PNG-per-level. (`include/ge/GeTexFormat.h`,
  `src/TextureEncoder.cpp` — **still in tree**, deliberately outside `libge.a`.)
- **Compressors** — ARM astc-encoder (live submodule) + wolfpld/etcpak (vendored
  source) — **both still in tree**. No KTX2/Basis/zstd; bespoke container.
- **Runtime ASTC→ETC2 transcode + on-device cache** (`src/Texture.cpp`,
  `transcodeAstcToEtc2` / `transcodeCachePath`), including per-mip 4×4
  block-alignment padding for degenerate small mips. (`0c4d1e5`)
- **Deferred-LOD wire streamer** (`src/WireSession.cpp`,
  `SocketSerializer::Flush`): WriteTexture payloads over a 4 KB threshold dropped
  from the frame, the matching view's `baseMipLevel` bumped so the first frame
  paints from coarse mips; deferred mips queued **smallest-tail-first** (all
  textures sharpen together), streamed one-per-idle with a yield per mip (visibly
  sharpens, no snap). (`5c86c7d`→`65271d8`→`34524f7`→`d0db5d6`→`11795fd`→`594dfbf`)
- **Hash-probe cross-session mip cache** (`165ce28`): split each mip
  head(128 B IDs)/tail(pixels); server sends `head + fnv1a64(tail)` probe; player
  answers HIT (skip) / MISS (resend). **Measured 74 MB saved on warm connect.**

**Reusability:**

- *Lifts as-is (in tree):* astc-encoder + etcpak vendoring; `TextureEncoder.cpp` +
  `GeTexFormat.h` (renderer-agnostic container + box-filter mip-gen).
- *Lifts as algorithm (re-code for sokol):* transcode-on-load + content-addressed
  cache (pure CPU/fs; only the capability check changes); the hash-probe protocol;
  smallest-first priority queue + paced one-per-idle + yield-per-step; the
  coarse-first + view-rebind policy.
- *Dies (Dawn-specific):* the wire-command interception (hardcoded Dawn opcode/byte
  offsets) and **`MipTracker`'s view/bind-group fabrication + `SetBindGroup`
  rewriting** — the hardest, ugliest part — existed **only** because Dawn's wire
  model decouples upload from bind-group creation behind opaque ObjectIds. In a
  design where *we own the command vocabulary*, that problem dissolves: stream a
  coarse `sg_image`, then send a "replace/update image" verb the player applies in
  place. The worst part is the part we don't rebuild.

**Era boundaries:** start `785f7ea` (2026-02-03 "Migrate from bgfx to Dawn"),
removal `76bd346`→`0b65688`→`bf97631` (2026-03-23..04-12). Peak: `5852849`.

## The spike (🎯T128.2)

### Capture seam note (Apple)

Apple builds keep `SOKOL_IMPL` inline — there is **no** `g_ge_sg_api` on the
Metal path. The spike therefore:

1. Ships a **codec + content-addressed cache** (`ge::cmdstream`) with a
   synthetic tiltbuggy-like scene for cold/warm/create-tax measurement
   (class-1 oracle: `CmdStream_test.cpp`).
2. Uses **wire negotiation** (`DeviceInfo.capabilities` ∩ server rungs →
   best common `SessionConfig.transport`; cmdstream preferred over H.264;
   `TRANSPORT=h264` forces baseline) and a **SP2S spike frame** on negotiate so the
   player/relay path is live without a full GPU capture backend yet.
3. Leaves **live sokol capture** to `sg_install_trace_hooks` (Apple) / a null
   serialising `ge_sg_api` (Android dispatch, T128.6). Full GPU replay is the
   remaining residue of this spike.

spyder needs **no broker code change** for the rung; 🎯T97 is the class-1
proof that non-`SP2V` magics pipe and counter correctly.

### Synthetic go/no-go (2026-07-14, class-1)

Measured by `CmdStream_test` (tiltbuggy-like: 2×512² RGBA + mesh; vs H.264
estimate at 2048×1536):

| Path | Bytes |
|------|------:|
| Cold connect (full assets) | ~2.1 MB once |
| Steady warm frame (avg) | **~396 B** |
| Warm reconnect (refs) | **~456 B** |
| Create-tax (one texture rewrite) | ~1.0 MB once |
| 60 warm cmdstream frames | **~24 KB** |
| 60 H.264 full-res estimate | ~1.2 MB |
| One H.264 keyframe estimate | ~121 KB |

**Provisional GO** for pass-through + cache economics: steady-state and warm
reconnect crush full-res H.264; create-tax and cold dump are one-time costs in
the accepted class.

### Runnable interim on device (2026-07-14) — SP2S Present

Until full sokol capture/replay (T128.2.1 / T128.2.2), the multi-session server
ships a **framebuffer Present** over SP2S when cmdstream is selected
(player `kCapCommandStream`, unless `TRANSPORT=h264`):

- Capture sink is RGBA; Present tagged RGBA (wrong BGRA tag → blue dirt).
- LZ4 + content-addressed blobs; **identical frames are not sent** (player holds
  last texture).
- Player is still the SDL blit path (no local sokol).

**OTA (Pixel Tablet Wi‑Fi, 2048×1536 Present, LAN to Mac server):**

| Observation | Value |
|-------------|------:|
| Cold first Present | ~11 MB wire (LZ4 of full RGBA barely shrinks photographic frames) |
| Still scene (hash match) | **0 B** (server skip) / was ~55 B BlobRef before skip |
| Changing frames | ~11 MB each → ~2 fps if every frame differs |
| Colours | Correct after RGBA tag (brown dirt) |
| 16 KB page dialog | Fixed by restoring player T75 linker flag + `c++_static` |

**Implication:** Present is enough to prove negotiation, SP2S, cache, and device
playback. It is **not** the bandwidth win for motion — that still needs draw-list
remoting. Synthetic codec GO stands; OTA Present GO is only for still/dev
preview until T128.2.1/2.2 land.

Fan-out (T128.5 durable cache, T128.6 null GPU/encode, T128.9 finished
negotiation UX) proceeds on the synthetic GO; T128.3/T128.4 stay parked.

## Scope & non-goals

- **In:** an end-to-end-negotiated protocol ladder (H.264 baseline retained + a
  command-stream rung); MVP = pure sokol remoting, zero verbs, raw-RGBA mip-first
  delivery, content-addressed player + server caches; the broker (spyder) stays a
  protocol-agnostic byte relay.
- **Fast-follow:** SVG / text / image-decode recipe verbs (each with sokol-flatten
  fallback).
- **Out / non-goals:** removing or replacing the H.264 path (it is the permanent
  baseline); making the broker protocol-aware (spyder relays bytes, full stop);
  mesh LOD / progressive mesh; giant-mesh content; GPU block-compressed textures
  (deferred until VRAM is a felt constraint); VRAM residency management (memory is
  not a concern); a production-server-cost story (streaming is dev-gated per
  🎯T145); wire-mode parallax beyond what the player's local view transform gives
  for free.
- **Not a state-streaming design.** An adjacent option — stream *game state*,
  render on the player — was considered and set aside: it is smaller on the wire
  but requires the game's render code on the player, breaking app-agnosticism.
  This design keeps game logic on the server and moves only rasterisation.

## Open decisions

1. **Transport for B/C** — separate QUIC/pigeon streams vs one WebSocket with
   app-level interleave (the latter needs chunked C-yields-to-B).
2. **Coarse-cap value** — the size/byte budget that splits B-coarse from
   C-refinement (generous default; behaves as all-upfront below it).
3. **Epoch-barrier semantics** — confirmed gate on B-coarse, never on C.
4. **First verb after MVP** — interactive SVG document (highest value, exercises
   recipe + mutation-stream + native-res re-rasterise end-to-end) vs image-decode
   (trivial warm-up).
5. **Handshake shape** — how the capability advertisement is framed in-band so an
   agnostic relay passes it through untouched, and how the transport-rung and
   verb-set negotiations nest.

## Relation to existing targets

- **🎯T107 / T109** — the dispatch shim and its interposable-capture
  generalisation; this transport is the production capture layer.
- **🎯T145** — removal of the ged daemon; the broker role moves into **spyder**, a
  protocol-agnostic byte relay, and the streaming path is dev-only in release.
  Because spyder is agnostic, the command-stream rung needs no broker work and
  rides the same byte pipe as video; this design composes with T145 but does not
  block on it.
- **🎯T11** — pigeon transport; the command stream rides whatever byte pipe ge
  surfaces (ged → spyder → pigeon). Negotiation is end-to-end and compatible with
  an E2E-encrypted relay.
- **🎯T3** — preemptive mip-cache manifest; layers on the baseline player cache.
- **🎯T34** — player as a regular ge app; the replay player is one.
- **🎯T1** — Wasm server in player; in-process command routing is the same stream
  with no socket.
- **🎯T124 / T92** — `renderToPng` and the app-channel are also "serialise a ge
  frame," aimed at a PNG / an agent rather than a player; this transport sits at
  the same altitude, not in the sokol basement.

## Target subgraph

```
T128 (umbrella) ── converges on ──▶ T128.3, T128.4, T128.5, T128.6, T128.9
  T128.1  design note (this file)                     [contract-first]
  T128.2  spike + go/no-go              ← T128.1      [spike-then-decide]
  T128.3  transport priority classes    ← T128.2
  T128.4  resource delivery (mip-first) ← T128.2
  T128.5  player + server caching       ← T128.3      (blocks T3)
  T128.6  per-session no-encode runtime ← T128.3, T128.9
  T128.7  recipe verbs (fast-follow)    ← T128.4, T128.5
  T128.8  block-compressed LOD (deferred / set aside) ← T128.4
  T128.9  negotiated protocol ladder; spyder byte-agnostic ← T128.2
```

## References

- Historical: `docs/ge-remote.md` (the original Dawn-wire draw-call player).
- Dawn-era commits: format `77f9a21`; ASTC `8202b68`; ETC2 `f39d20a`;
  transcoder+cache `0c4d1e5`; deferral chain
  `5c86c7d`→`65271d8`→`34524f7`→`d0db5d6`→`165ce28`→`11795fd`→`594dfbf`; fixes
  `5139979`, `ce89a21`, `9054c8a`, `5852849`; removal `76bd346`, `0b65688`,
  `bf97631`.
- Still in tree: `src/TextureEncoder.cpp`, `include/ge/GeTexFormat.h`,
  `vendor/github.com/ARM-software/astc-encoder`, `vendor/github.com/wolfpld/etcpak`.

---

## Sizing policy — command-stream vs H.264 (🎯T204.4)

| Rung | Surface size | `pixelsPerPt` | Rationale |
|---|---|---|---|
| **Command stream (`SP2S`)** | Exact viewer pixel dimensions (`DeviceInfo.width × DeviceInfo.height`) via `SokolContext::setVirtualSize`, bypassing macOS `NSWindow` display-height clamping | Viewer's reported `pixelRatio` | Replay draws directly into the player's swapchain pixels with zero scaling; touch/mouse coordinates map 1:1. |
| **H.264 video (`SP2V`)** | Viewer aspect ratio capped at `GE_H264_MAX_EDGE` (default **2048 px** on the long edge; set `GE_H264_MAX_EDGE=0` for unclipped viewer size), rounded down to even dimensions for 4:2:0 | Scaled proportionally (`viewerPpt × surfaceW / viewerW`) | Explicit pixel budget keeps software/hardware H.264 encode/decode within 60 fps real-time envelope on 2560×1600+ tablets and high-DPI phones. |

## Parity oracle & per-backend tolerances (🎯T204.7)

`tools/parity-oracle.py` compares the server's local reference capture (`GE_PARITY_OUT_DIR` + `GE_PARITY_FRAME_SEQ` → `server_<seq>.png`) against the player's GPU readback of the same sequence number (`SPYDER_PARITY_OUT_DIR` + `SPYDER_PARITY_SEQ` → `player_<seq>.png`).

| Backend pair | Channel tol (LSB) | Max pixels > tol | Max mean diff | Min PSNR | Rationale |
|---|---|---|---|---|---|
| `metal` (Metal server → Metal macOS/iOS/Sim player) | ±2 | 0.10% | 0.50 | 45.0 dB | Same MSL dialect and Apple Metal rasterizer rules. Same-GPU Metal-to-Metal replays bit-exact (`max_diff=0`, `mean_diff=0.0000` on tiltbuggy 2360×1640); ±2 LSB allows cross-GPU filter/blend rounding between Mac and iPhone/iPad. |
| `vulkan` (Metal server → Vulkan Android player) | ±4 | 0.50% | 1.50 | 36.0 dB | Distinct GPU triangle-edge tie-break rules, SPIR-V math precision, and hardware ASTC/ETC2 block decoder rounding (±2–3 LSB). |
| `gles3` (Metal server → GLES3 Android fallback player) | ±6 | 1.00% | 2.50 | 32.0 dB | GLES3 shader precision qualifiers, BGRA↔RGBA upload swizzle, and ETC2/RGBA8 fallback texture decoding. |

Fault-injection verification (`GE_CMDSTREAM_FAULT=drop_draw|swap_texture|wrong_viewport` via `tools/parity-oracle.py --live-fault-test`) confirms all three failure classes fail the oracle (`PSNR 11.8–15.1 dB`, `65.8%–99.97%` pixels over tolerance) while clean Metal replay passes bit-exact (`0.0000` mean diff).

## Four-game 30 s capture coverage & server-mode quirks (🎯T204.1, 🎯T204.2)

Measured 2026-12-03 over `GE_CMDSTREAM_STRICT=1` against `spyder/bin/player` (Metal macOS, 30 s title + scripted main play loop, zero unsupported/dropped `sg_*` calls, zero player/server errors, all bit-exact `0.0000` Metal parity):

| Game | Cold connect | Steady state (60 fps) | Passes / Draws | Unsupported | Metal parity | Server-mode quirks |
|---|---|---|---|---|---|---|
| **tiltbuggy** | 1.77 MB (1 chunk, 8 blobs) | 18.9 KB/frame (~1.11 MB/s) | 1 / 6 | 0 | 0.0000 diff (2360×1640) | Landscape (`orientation=254`), `sensors=0x1` (accel; desktop Shift+drag forwards to host `AccelSynth`). Builds directly via `make server`. |
| **multimaze2** | 11.39 MB (23 chunks, 46 blobs) | 123.4 KB/frame (~7.23 MB/s) | 65 (offscreen) / 73 | 0 | 0.0000 diff (1640×2360) | Portrait (`orientation=3`), `sensors=0x1` (accel), heavy offscreen pass graph (floor lighting, visibility, shadow accumulation, composite). Quirk: `multimaze2/Makefile` hardcoded `APP_SHADERS := build/shaders/...` instead of `$(BUILD_DIR)/shaders/...` (tracked in `multimaze2` repo). |
| **esfera2** | 411.7 KB (1 chunk, 29 blobs) | 69.9 KB/frame (~4.09 MB/s) | 1 / 66 | 0 | 0.0000 diff (1640×2360) | Portrait/any (`orientation=0`), `sensors=0x0`, per-frame `sg_update_buffer` for sphere geometry & UI. Quirk: `esfera2/Makefile` uses `server:` for its Go matchmaking backend, hardcodes `-DGE_DIRECT_ONLY` in `CXXFLAGS`, and defines `APP_SRC`/`APP` after `-include ge/Module.mk` (tracked in `esfera2` repo; `ge/Module.mk` also provides `make ge/server`). |
| **yourworld2** | 257.5 MB (113 chunks, 109 blobs) | 29.2 KB/frame (~1.71 MB/s) post-pyramid load (18.5 MB/frame during initial tile stream) | 1 / 97–343 | 0 | 0.0000 diff (1640×2360) | Portrait (`orientation=3`), `sensors=0x0`, requires untracked `data/` assets (`world.getp`, `meshes.bin`, `textures/cubemap/`). `DeviceTier` honors player texture/RAM caps in cmdstream mode so phones use `Capped` tier and non-ASTC devices use `Legacy` tier. Builds directly via `make server` with zero changes to `yourworld2`. |

## Device matrix — `make stream-matrix` (🎯T204.8)

One command runs every game × device cell on real lab devices and writes a
dated table to `build/stream-matrix/<stamp>/table.md` (plus `table.json`, one
`<game>.<cell>.json` per cell, and each cell's server log and `PlayerFPS`
capture).

```bash
make stream-matrix                                    # 4 games × 7 cells
make stream-matrix GAMES=tiltbuggy CELLS="iphone android-phone"
```

`make stream-matrix` starts one detached cv workflow (`tools/stream-matrix.cv`,
driver `tools/stream-matrix.py`) and waits for it; an agent with a tool-call
time limit can run the same `cv -d -wait … -f tools/stream-matrix.cv
out=<dir> stream-matrix` itself and `cv -wait` the id. The servers build first
(`make ge/server` in each game, admitted on free capacity), then **each cell is
its own recipe in the machine-wide `lab` pool**, so cells never overlap with
each other or with other lab users.

A cell, under a spyder reservation it takes and always releases:

| Step | Check |
|---|---|
| Start `bin/<app>-server` with `GE_SERVER=<relay>` and a unique `GE_SERVER_NAME`; wait for it in `/stream/servers` | registered |
| `spyder launch-player <device> --server <name>` — spyder forwards its loopback relay to the device (`adb reverse`, iOS usbmux; spyder 🎯T257, released in v0.116.0) | player launched |
| Server log | `transport=cmdstream`, and no `falling back from cmdstream to H.264` |
| After warm-up, the player's own `PlayerFPS` lines for 30 s (`spyder log --follow`) | mean presented ≥ 55 fps, and `cmdstream=1` every second |
| Tap the middle of the screen (Android `spyder input-tap`; iOS `mobilecli io tap`) | server logs `glass press #N reached server` |
| Parity oracle (🎯T204.7) | **blocked on devices** — see below |
| Teardown | `spyder terminate-app` (drops the relay forward), SIGINT/SIGKILL the server's process group, `spyder release` |

Cells: `iphone` (Minicades Test iPhone), `ipad` (Jevons), `android-phone` (S24),
`android-tablet` (Pixel Tablet), `fold-emu-folded` / `fold-emu-unfolded` (AVD
`spyder_fold`, booted through `spyder emu boot` if not running, posture set by
`adb emu fold|unfold` before the player launches), and `fold-real`. Override a
device with `STREAM_MATRIX_DEVICE_<CELL>` and a game checkout with
`STREAM_MATRIX_DIR_<GAME>`. The real Pixel 11 Pro Fold is the owner's personal
phone: its cell is skipped, with the reason in the table, unless
`STREAM_MATRIX_REAL_FOLD=1` is set **and** spyder lists the device.

**Parity on devices is blocked.** spyder's player writes its frame for the
oracle only when `SPYDER_PARITY_OUT_DIR` and `SPYDER_PARITY_SEQ` are in its
environment, and uses the directory verbatim. `launch_player` injects only the
stream address and server name, and a phone has no host path to name. Until the
player accepts the parity request as a launch extra / Documents file and writes
into its own container (and the matrix pulls it), every device cell reports
parity as `blocked` and therefore cannot pass. The desktop oracle
(`tools/parity-oracle.py`) is unchanged.

**Fold emulator integration point.** The cells boot the existing `spyder_fold`
AVD (`STREAM_MATRIX_FOLD_AVD`). When `tools/spyder-pool.yaml` gains the
foldable template (🎯T204.6), point `STREAM_MATRIX_FOLD_AVD` at it (or change
`ensure_fold_emulator` to resolve the pool template by selector).


```

## Android hardware decode delay on ge's H.264 (🎯T128.10)

ge's VideoToolbox output has its SPS rewritten (`src/bridge/H264Sps.cpp`) to
declare no frame reordering. ffmpeg `trace_headers` on a capture of the
server's own stream reads `bitstream_restriction_flag = 1`,
`max_num_reorder_frames = 0`, `max_dec_frame_buffering = 1`.

**Method (2026-12-11).**
- The tiltbuggy server ran with `TRANSPORT=h264 GE_H264_DUMP=<file>` (dumps each frame exactly as sent) to a real player.
- The AVCC dump was converted to Annex B and muxed to MP4 (`ffmpeg -c copy`, 600 frames).
- It was decoded on each device with the ge-codec-probe `mcdec` tool, paced at 60 fps, with byte-buffer and surface output.
- Latency is decoder input to output per frame.

| Device | Decoder | Stream | p50 bytebuf | p95 | p50 surface |
|---|---|---|---|---|---|
| Pixel Tablet | c2.exynos.h264 | 2560×1600, 16 Mb/s | **14.9 ms** (was ≈119) | 26.0 | 10.0 |
| Pixel Tablet | c2.exynos.h264 | 1920×1200 | 12.7 ms | 22.7 | 8.8 |
| Galaxy S24 (SM-S921B) | c2.exynos.h264 | 2560×1600 | 11.5 ms | 13.6 | 8.2 |
| Galaxy S21 Ultra (SM-G9980) | c2.qti.avc | 2560×1600 | 31.4 ms | 44.2 | 27.0 |
| ROG Phone (ASUSAI2501C) | c2.qti.avc | 2560×1600 | 26.1 ms | 31.1 | 24.8 |
| Galaxy Tab A9 (SM-X110) | c2.mtk.avc | 1920×1200 (no 2560×1600 decoder) | 49.4 ms | 99.9 | 58.1 |
| Galaxy A23 (SM-A235F) | — | — | `mcdec` fails to configure any clip here (error 1100), including the 2026-12-01 reference clips | | |

The Tab A9's MediaTek decoder is slow but holds no reorder queue (≈3 frames
at 60 fps). Where H.264 delay matters, these devices take the command stream,
which every one of them negotiates.

## Touch-to-glass latency (🎯T128.11)

**Method.** `sample/tiltbuggy` with `AV_PULSE=tap` plays a tone, draws a
white flash and logs `AVPULSE … event_us=<Mac µs> cause=tap` on every finger
down. spyder's player with its touch probe on (`launch_player
touch_probe=true`, or the Android extra `SPYDER_TOUCH_PROBE=1`; spyder
bbcdcee3+) logs each finger down it sends with the OS event time
(`TOUCHPROBE down … event_us=`) and, for 600 ms after it, every presented
frame (`AVSYNC present seq= server_us= present_us= rung=`). Every frame
carries its server emit time in SP2F on both rungs (the H.264 rung since
this change: `VideoEncoder::Frame::captureUs`). The frame that shows a tap
is the first presented with `server_us` ≥ the tap's pulse; latency is its
`present_us` minus the touch's `event_us`, both on the device clock.
`tools/touch-latency.py <player log> <server log>` does the matching.

`present_us` is when the player presented the frame (command stream) or
uploaded it just before rendering (H.264), not when the panel lit it.
Display scan-out is not included.

**2026-12-11, Pixel Tablet (Android 17), adb-reverse relay to spyder :3030,
15 taps per rung, ge master after v0.95.0:**

| Rung | Touch → glass median | mean | p90 | min–max | touch → sent | pulse → emit |
|---|---|---|---|---|---|---|
| Command stream (Vulkan) | 78.1 ms | 74.3 | 93.7 | 48.8–98.1 | 3.0 ms | 0.1 ms |
| H.264 (2048×1280, 16 Mb/s) | 63.0 ms | 63.2 | 72.3 | 52.4–74.1 | 10.5 ms | 5.3 ms |

**Same day, over Wi-Fi:** pigeon's LAN path (`pigeon: session up … path lan`), with the relay leg as QUIC framed over TCP. 15 taps per rung:

| Rung | Touch → glass median | mean | p90 | min–max | touch → sent | pulse → emit |
|---|---|---|---|---|---|---|
| Command stream (Vulkan) | 51.6 ms | 60.9 | 94.9 | 34.1–122.1 | 1.3 ms | 0.1 ms |
| H.264 (2048×1280, 16 Mb/s) | 73.4 ms | 102.4 | 210.5 | 53.6–237.6 | 9.7 ms | 7.1 ms |

On Wi-Fi the H.264 tail is long: a 16 Mb/s keyframe-sized burst waits behind the radio. The command stream's frames are ~20 KB.

**iPhone 13 (iOS 27.2.1), spyder v0.124.0 `launch_player touch_probe=true`,
usbmux relay (USB), taps via WebDriverAgent, 15 per rung. Player log copied
from the app's `Documents/player.log`:**

| Rung | Touch → glass median | mean | p90 | min–max | touch → sent | pulse → emit |
|---|---|---|---|---|---|---|
| Command stream (Metal) | 63.2 ms | 61.7 | 75.0 | 48.3–81.0 | 15.7 ms | 0.1 ms |
| H.264 | 60.2 ms | 64.8 | 84.1 | 39.1–182.5 | 9.4 ms | 4.2 ms |

**iPhone 13 over Wi-Fi:** pigeon's LAN path (`path lan`), PlayerLand 5b18bcc0
with UIRequiresFullScreen, `SPYDER_TOUCH_PROBE=1` via devicectl. The relay leg
ran through the player's in-app USB tunnel only for pairing; the session moved
to the Wi-Fi LAN path. 15 taps per rung:

| Rung | Touch → glass median | mean | p90 | min–max | touch → sent | pulse → emit |
|---|---|---|---|---|---|---|
| Command stream (Metal) | 92.4 ms | 87.5 | 96.7 | 62.8–97.2 | 11.1 ms | 0.1 ms |
| H.264 | 116.6 ms | 124.0 | 243.3 | 53.2–331.3 | 7.3 ms | 4.5 ms |

Owed: the H.264 figures are retaken with the same tool after 🎯T128.10.

## Compressed blobs and the durable player cache (🎯T204.9, 🎯T128.5)

Protocol v11 (both repos, lockstep). Everything is gated on
`PlayerCapabilities.streamFeatures` (SP2K v2, 24 bytes; a v1 record parses
as 0), so an old player gets the v10 wire unchanged and an old server ignores
the new player messages.

| Bit | Player promise | Server behaviour |
|---|---|---|
| `kStreamFeatCompressedBlobs` | decodes `Op::BlobEx` / `Op::BlobChunkEx` | sends bodies as BlobEx/BlobChunkEx: LZ4 per blob (per 4 MB chunk) when it saves ≥ 1/32, `kBlobFlagPersist` on resource-creation assets |
| `kStreamFeatBlobInventory` | sends SP2H after SP2K | holds the first frame for the final SP2H; seeds its held-set with the hashes |
| `kStreamFeatBlobResend` | sends SP2R on a BlobRef miss | held-set ← inventory − lost, cold frame |

- **Hashes stay over raw bytes**, so BlobRef, the server held-set and the
  player cache are indifferent to compression. Blobs under 4 KB travel raw.
  Chunks are independent LZ4 blocks, compressed in parallel on the server.
- **Wire ops.** `BlobEx = 4`: `hash[16] u8 flags u32 rawSize u32 wireSize
  bytes[wireSize]`. `BlobChunkEx = 5`: `hash[16] u8 flags u32 totalRaw
  u32 rawOffset u32 rawLen u32 wireLen bytes[wireLen]`. Flags: bit0 LZ4,
  bit1 persist. `Reader::decode` hands them to visitors as `Blob` /
  `BlobChunk`, so replay code needed no new cases.
- **SP2H** (`0x53503248`) payload: `u32 magic u16 version u16 flags(bit0
  final) u32 count` + count × 16-byte hashes, ≤ 65,536 hashes per message.
  An empty store sends one empty final record. yourworld2's 6,221-blob
  inventory is 99.5 KB.
- **SP2R** (`0x53503252`) payload: same 12-byte header shape (no flags),
  ≤ 4,096 hashes.
- **Server held-set** (`cmdstream::Cache::markHeld`) no longer copies blob
  bodies. Before this change it kept a second copy of everything sent (~3 GB for
  yourworld2).

**Player store** (`spyder player/src/BlobStore.cpp`): `<SDL pref path
squz/spyder-player>/blobs/<hh>/<hash>.blob`. Each file has a 24-byte header
(`SPB2`, encoding, raw size, 64-bit checksum) and then the body, LZ4 when that is
smaller. Writes happen on a worker thread through a temp file and a rename. The
directory itself is the index: a scan of 6,221 files takes 65 ms. LRU order is
the file mtime. The budget is 4 GB on desktop and 512 MB on iOS/Android, in
on-disk bytes; `SPYDER_BLOB_CACHE_MB` overrides it and `=0` disables the store.
Hashes advertised in this session are pinned against eviction. A body that fails
its checksum is deleted and reported as a miss.

The first budget was 1 GB. yourworld2's desktop assets come to 3.0 GB raw and
1.9 GB stored, so 1 GB evicted the cubemap within the first session.
Re-hashing bodies with the 128-bit FNV on load ran at 0.77 GB/s, about 4 s for
3 GB, so the stored checksum replaced it.

**Misses never wedge the glass.** A packet that misses is only partly
applied, and the blob bodies later in it never reach the cache while the
server counts them as held. After a miss the player's Reader therefore skips
every packet until a cold frame arrives (FrameBegin flag bit0, which the
server's pre-packets now repeat). The gate expires after 2 s in case a pre-v11
server never answers. The server answers SP2R with a full cold restart whose
held-set is the inventory minus the lost hashes. SokolReplay closes a pass left
open by a failed packet. A cold re-emission creates a dynamic or stream image
empty and then replays its saved content as an update, which fixes a latent
late-joiner bug that the resync exposed.

### Measurements (2026-12-03, yourworld2, desktop player, loopback)

Run: dev relay `devrelay -addr 127.0.0.1:3141`; server `GE_SERVER=127.0.0.1:3141
bin/yourworld-server` (from the yourworld2 root); player `SPYDER_BLOB_CACHE_DIR=<dir>
bin/player --host 127.0.0.1 --port 3141 --name yourworld --geometry 744x1133`
for 40–45 s. Byte counts come from the server's `SP2S COLD frame wire=` line plus
the 2-second `SP2S steady` windows (frames × avg). "Loading" counts up to the
first window under 10 MB/s. Times are measured from the SessionConfig send. The
"before" server is ge 9369e3a. "Cold" means an empty store; "warm" is the next
connect with the same store.

| | cold frame on wire | loading phase on wire | loading done by | first 30 s on wire |
|---|---|---|---|---|
| before (no compression, no store) | 257.5 MB | 2,998 MB | +9.6 s | 3,049 MB |
| cold (LZ4, empty store) | 152.3 MB (raw 257.4) | 2,047 MB | +9.5 s | 2,089 MB |
| warm (same store) | 0.1 MB (81 refs) | 0.1 MB | +1.2 s | 52.4 MB |

- **Warm/cold:** 52.4 / 2,089 MB = **2.5 %** over the first 30 s. That 52.4 MB
  is the steady per-frame stream (~1.7 MB/s, about 29 KB/frame of updates and
  uniforms, which LZ4 does not shrink). Asset bytes fall from 2,047 MB to 0.1 MB.
- **Compression** saves 41 % of the cold frame and 32 % of the loading phase.
  Parallel chunk compression keeps the server's cold frame on time (+1.42 s
  against +1.54 s before; serial LZ4 took +2.44 s).
- **Loopback hides the bandwidth win.** The relay is not the bottleneck there:
  the glass reached steady 120 fps ~8 s after connect when cold and ~5.5 s when
  warm, the warm time going to disk loads on the render thread. At 25 MB/s
  (good Wi-Fi) the loading phase alone is ~120 s before, ~82 s compressed and
  ~0 s warm. Through a 2.5 MB/s public relay it is ~20 min before, ~14 min
  compressed and ~0 warm. These are estimates from the bytes, not measured
  link runs.
- **Resend path (live):** a corrupted 100.8 MB cubemap file produced one
  SP2R and one resync cold frame (the cubemap resent as 71.5 MB). The glass
  rendered the full globe at 60 fps within ~6 s, with no sokol validation errors.

### Device measurements (2026-12-10, yourworld2, Pixel Tablet and Jevons)

Glasses: the Pixel Tablet (`3419105H80658D`, Android 17, Mali-G710, Vulkan)
running spyder master `99a43232`'s debug APK, and Jevons (iPad mini A17 Pro,
iOS 27.2.1) running the PlayerPort build of 2026-12-04 from spyder master.
Server: yourworld2 `239d34e` built against ge `ce362cf` (`make server`).
Relay: the installed spyder daemon on 127.0.0.1:3030. Link: USB, by `adb
reverse` on Android and `ios-usbmux-relay` (🎯T257) on iOS. The macOS firewall
blocks an unsigned LAN forwarder, and the daemon listens on loopback only, so
no Wi-Fi run was possible without changing either.

Each run starts the server, waits for the mother process to construct its
world, launches the glass, and records for 600 s. "Cold" wipes the store
(Android: deletes `files/blobs`; iOS: reinstalls the app), and "warm" relaunches
the glass process against the store the cold run left. "Before" runs the same
server with `GE_CMDSTREAM_BASELINE=1`, which masks
`kStreamFeatCompressedBlobs | kStreamFeatBlobInventory` from the glass's
record: raw bodies and no inventory, the v10 blob wire. The relay column is the
spyder relay's own `bytes_s2p` for the session, not ge's count. Server
columns come from the `SP2S COLD` line and the `since_cold=` field of the
steady lines. "Loading done" is the first steady window whose average frame is
back under 100 KB. Scripts and raw logs: `measure.sh`, `summarise.py`,
`compare.py` (kept with the run directories outside the repo).

| Glass | Run | cold frame (raw → wire) | first 30 s on wire | loading done (seq, bytes) | relay, whole session | first frame on glass |
|---|---|---|---|---|---|---|
| Pixel Tablet | before | 258.4 → 258.5 MB | 430.9 MB | seq 70, 685.1 MB | 847.7 MB | +101 s |
| Pixel Tablet | cold | 258.4 → 152.4 MB (121 LZ4) | 197.0 MB | seq 42, 353.4 MB | 427.7 MB | +187 s |
| Pixel Tablet | warm | 0.10 MB (88 refs) | 0.38 MB | — | 111.2 MB | +123 s |
| Jevons | before | 258.5 → 258.5 MB | 484.8 MB | seq 316, 722.6 MB | 788.8 MB | +164 s |
| Jevons | cold | 258.5 → 152.3 MB (116 LZ4) | 196.2 MB | seq 48, 354.3 MB | 402.4 MB | +254 s |
| Jevons | warm | 0.12 MB (83 refs) | 0.60 MB | — | 170.3 MB | +101 s |

- **Warm/cold, the target's ≤ 5 %.** Over the first 30 s after the cold
  frame: Pixel 0.38 / 197.0 MB = **0.18 %**, Jevons 0.60 / 196.2 MB =
  **0.31 %**. At equal frame count (bytes until the warm run reaches the
  frame at which the cold run's loading finished): Pixel 1.52 / 353.4 MB =
  **0.43 %**, Jevons 2.45 / 354.3 MB = **0.69 %**.
- **The warm stores.** The Pixel's store opened with 1,793 blobs, 340 MB of
  its 512 MB budget; Jevons's with 1,288 blobs, 340 MB. Inventory on the wire:
  28.7 KB and 20.6 KB. No evictions, no SP2R, no player errors in any of the
  six runs.
- **Compression** cut the cold frame by 41 % on both glasses and the bytes up
  to loading-done by 48 % (Pixel) and 51 % (Jevons). Before, the first 30 s carried 431–485 MB;
  compressed, 196–197 MB.
- **Whole-session relay bytes are not a cache measure.** After loading, every
  frame costs about 30 KB (uniforms and per-frame buffer updates, which
  neither the store nor LZ4 removes). A warm session draws more frames in its
  600 s than a cold one that spends minutes loading, so its total (111–170 MB)
  is mostly frames, not assets.
- **Times are host-bound, not link-bound.** The Mac ran these at a load
  average of 500–950 (other work), so a session's child process took 40–90 s
  to build its world and the server produced 2–15 frames per second. The
  compressed cold runs reached the glass later than the uncompressed ones
  because the starved server took longer to produce and compress the cold
  frame (4 min on Jevons), not because the link was slower. The warm first
  frame (+101–123 s) is the same start-up cost with no asset transfer. A
  quiet host is needed for meaningful time figures; the byte figures do not
  depend on it.
- **A crash found on the way.** The first Pixel attempt aborted the player
  (`_sg_is_valid_attachment_depth_format` assertion in `sg_make_image`). The
  headless server's dummy backend reported ASTC 5x5–12x12 as sampleable, so
  yourworld2 chose its ASTC 8x8 cubemap pack, and the player's sokol has no
  such enum (it ends at ASTC 4x4). Formats after ASTC 4x4 sRGB are now
  unsampleable on a headless server (`GE_CMDSTREAM_LAST_PIXEL_FORMAT` in
  `src/render/SokolBackendDummy.c`, checked by `make sokol-record-test`), and
  yourworld2 picks its ASTC 4x4 cubemap. Shipping ASTC 8x8 needs a wire
  capability bit and a sokol update in the player.

Not measured: a Wi-Fi or other bandwidth-limited link, and glass times on a
quiet host.
