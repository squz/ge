# ge/ Engine Module

`AGENTS.md` is the canonical repository instructions, shared across agent
runtimes. `CLAUDE.md` is a one-line `@AGENTS.md` import so Claude Code reads the
same content without a duplicated copy to keep in sync — edit guidance **here**,
not in `CLAUDE.md`.

**IMPORTANT: When creating any artefact — code, targets, documentation, plans, tests — always consider whether it belongs in `ge/` (general-purpose engine, usable by any app) or in the parent project (game-specific logic). If unsure, ask before creating it.** Anything concerning the player, wire protocol, engine infrastructure, or engine design belongs in `ge/`, not the consuming project. **Device inventory, launch, reservations, app inspect/tweak/logs, and the dev stream *relay* belong in [spyder](https://github.com/marcelocantos/spyder) — not here.** The old `ged` daemon has been removed (🎯T145 / Plateau P).

Reusable rendering engine built on sokol_gfx + SDL3 (migrated from bgfx — 🎯T38). Consumed as a git submodule; build integration via `Module.mk`.

homebrew_tap: disabled
<!-- ge is a library consumed via git submodule; no binary to ship through brew. -->
profile: game
<!-- interactive rendering + streaming; "tests pass" doesn't guarantee visual correctness. -->

## Architecture (Plateau P — closed)

| Layer | Owner | Role |
|---|---|---|
| Simulation, render, encode, wire schema, app-channel **client** | **ge** | Engine |
| Inventory, launch, reserve, inspect, tweak, logs, dashboard, stream **relay** | **spyder** | Dev control plane |

### Project vs ge (do not rediscover)

| Concern | Owner |
|---------|--------|
| Game logic, assets, `APP_SRC` / `APP_NAME` | **Project** |
| Build products, server packaging, player, iOS/Android ship, stream host identity | **ge (`Module.mk`)** |
| Inventory, launch, stream **relay** | **spyder** |

Projects implement `ge::run({...})` only. They do **not** invent dual-host packaging, Dock policy, or “is this streaming?” branches.

### Products (Module.mk)

| Command | Binary | What it is |
|---------|--------|------------|
| `make` / `make game` | `bin/<app>` | Windowed **game** (direct device) |
| `make server` | `bin/<app>-server` | **Console stream host** (different build, `-DGE_SERVER_BUILD`) |
| `make run-server` | runs server | Runtime relay via env `GE_SERVER=host:port` (default `127.0.0.1:3030`) |
| stream player | spyder `bin/player` | Stream glass lives in **spyder** (`make player` there); protocol-only |

These are **totally different builds**, not one binary with a mode flag. App **source** is shared; packaging and host entry (`runServer` vs windowed) are ge’s.

**Multi-session is per-session state (🎯T163).** The stream server serves
multiple clients, EACH with its own game world/Context/durable state. If you
find a single shared world mirrored to N glasses, that is an interim defect —
never re-document it as the design, and never write "single-world game" seat
policy into contracts or code comments as if it were intended.

**Direct:** `ge::run` → windowed `DirectRenderHost`. App-channel when `SPYDER_APP_CHANNEL` is set.

**Stream:** server binary dials spyder’s relay; player attaches. Server is a
console stream host (stdio/logs + relay), not a Dock game app.

**Headless by default (🎯T128.6).** A server process that serves only
command-stream sessions has no window (hidden or otherwise), no AppKit, no
CAMetalLayer and no Metal device: `sg_*` is recorded for the wire and lands in
sokol's dummy backend (`src/render/SokolBackendDummy.c`), which answers queries
as the Mac's Metal backend would. That covers the mother process (it never
streams — each glass gets its own child, 🎯T163) and every child whose glass
negotiated the command stream; `ServerSession::decideHeadless` logs the choice.
Only a child serving an **H.264** session brings up a hidden window + Metal to
render and encode, and it exits with its session. Also GPU-backed: legacy
`GE_BROADCAST=1`, the parity oracle (`GE_PARITY_OUT_DIR`), and
`GE_SERVER_HEADLESS=0` (debug override). A headless child cannot fall back to
H.264 mid-session, so it checks every registered shader against the glass's
backend before choosing headless. App-channel screenshots return nothing from
a headless server (there are no pixels). Proof while streaming:
`make headless-server-check MATCH='bin/<app>-server'` (no GPU user client, no
window, no GPU memory, no Metal in a `sample`).

**Dial-in (dev builds).** `make ge/android` bakes spyder's standing address
(`spyder dial-in-address`: this Mac's tailnet name, port 3033; override with
`GE_SPYDER_DIAL=host:port`, disable with `GE_SPYDER_DIAL=`) into the debug
build only, through `android-shared/ge-dev.init.gradle` — no game edits its
build files, and the tailnet name is never committed. Beside it goes the
public half of this Mac's app-channel key (`spyder app-channel-key`; override
with `GE_SPYDER_KEY=<64 hex>`): whoever answers at the address has to sign
with the private half before it is served anything but `ping` and the
self-updater, so a stranger answering for the tailnet name cannot drive the
app or open its microphone (`src/peer_proof.h`; which peer gets what:
`docs/commentary.md`, "Who may open it"). A build with an address and no key
fails: the installed spyder must know `app-channel-key`, and the running one
must be new enough to sign, or the app says "Mac not recognised" and answers
-32005. `make ge/android` fails, before the cook, when it finds no address
(`spyder` cannot find it inside an agent's write guard: pass
`GE_SPYDER_DIAL=`), when the address is not `host:port`, or when there is no
key; only an explicit, empty `GE_SPYDER_DIAL=` builds without. Release targets
drop an exported `GE_SPYDER_DIAL`. The app then opens the
ordinary app channel to spyder on every start and redials when it drops, so
agents find and drive it through spyder's MCP exactly as a launched app. A
launch's `SPYDER_APP_CHANNEL` is served first, for about a second when the
dial-in leg waits behind it: a launch that cannot connect does not hold the
standing channel off. Debug builds also get INTERNET
(without it every Android app-channel socket fails with EPERM). The code that
turns launch extras and the dial address into the process environment is
`ge.GeDevBridge`, in the debug source set `android-shared/src/debug/java`,
and launch extras pass two gates there (`ge.GeLaunchEnv`). First, who
launched: `GeActivity` is exported, so any app on the phone can start it with
extras; only a launch the system attributes to `com.android.shell` (spyder's
`am start --es`, a person at adb) keeps any, so no other app can aim the app
channel at its own listener, switch the store backend (`GE_IAP_MODE`) or set
anything else. Below API 30 the system's referrer can be spoofed, so a device
older than that honours no launch extra at all (logged once; lab runs that
need a launch channel or env need API 30+). Launch extras are applied once
per process: the environment is process-wide, and a configuration-change
relaunch recreates the activity with whatever intent `onNewIntent` last
stored, which another app could have sent. Second, which names, from the shell: string extras with
upper-case names that are not engine-owned and not on the denylist
(loader/runtime `LD_`, `ANDROID_`, `DEX2OAT`, `JAVA_`, graphics and window
`SDL_`, `VK_`, `EGL_`, `PATH` and friends); a denylist alone is not the
guarantee, the first gate is. The extras of one launch (`SPYDER_APP_CHANNEL`,
`GE_AUDIO_MUTED`) are served once: spyder stamps each `am start` with a fresh
`SPYDER_LAUNCH_ID`, and Android relaunching a task with its original intent
brings the same stamp back, so a stale channel neither stalls nor mutes. The
self-updater talks only to the baked dial-in spyder; after an update it
reopens the app, and when Android 14+ refuses that from the background (it
does, without a word) posts "Updated — tap to reopen" (debug manifest
`POST_NOTIFICATIONS`, asked for once and never in a process the shell
launched; spyder grants it to lab devices when it installs or launches a
debug build, by hand `adb shell pm grant <package>
android.permission.POST_NOTIFICATIONS`); the run's mute rides the
reopen in a token only the app can read;
`ge.GeActivity` finds it by name, so release builds have none of it. iOS and
Android Debug link the `-debug` cooks; Release links the NDEBUG cook.

Release artifacts carry none of this, and Gradle itself enforces it:
`android-shared/ge-release-check.gradle` (applied by the app template and by
`ge-dev.init.gradle`) gives every release-type variant, flavours included,
`geReleaseClean<Variant>Apk`/`…Bundle`, which run
`tools/check_android_release_clean.py` on that variant's exact APK and AAB;
`assemble<Variant>`/`bundle<Variant>` fail with it. It fails on
`android:debuggable` (or a resource reference it cannot resolve), INTERNET and
`POST_NOTIFICATIONS` unless the game's own manifest declares them (a malformed
source manifest is a finding), `REQUEST_INSTALL_PACKAGES`, the dial and key resources, the dev bridge and self-updater
classes, app-channel and store-test strings in native code, a missing
manifest/dex/arm64 library, and `GE_SKIP_ENSURE_PREBUILT=1`. A release type
also refuses `-DGE_ANDROID_DEBUG_PREBUILT=ON`, `GE_SKIP_ENSURE_PREBUILT` and a
`libge.a` with development strings at CMake configure; iOS Release builds and
archives refuse such a `libge.a` in the "Verify prebuilt cook" phase.

**Do not start `ged`.** Use spyder for control-plane work.

## Human moments (agent behaviour)

The human is product owner + taste oracle + irreversible-ops authority.
Agents implement, verify, and document.

Interrupt the human only for:
- irreversible shared-state ops (squash-merge to default branch, `gh release`, store submit)
- product / taste judgment (feel, UX, ship / no-ship)
- secrets, accounts, or physical device unlocks the agent cannot do
- blocked after three failed automated attempts at the same step

Do **not** interrupt for "should I run tests?", "is the binary up?", or "what is next?" — use smoke/oracles and bullseye first.

After a device smoke script passes and a visual question remains, state what already passed, then ask one concrete question.

### The intent ledger has one writer: master's `bullseye.yaml` (🎯T188)

ge is worked from many worktrees at once, and every one of them carries its
own `bullseye.yaml`. Bullseye mints ids against **the copy it is pointed at**,
so two agents filing from two checkouts on the same day allocate the *same*
id to different targets, and a frontier read from a stale copy offers work the
owner has already cancelled. That happened on 2026-09-20: the id 🎯T185 named
two unrelated targets, and the primary checkout's frontier still advertised
🎯T181.1 (Mode A publish) as ready three weeks after the owner cancelled it.

Rules:

- **`master:bullseye.yaml` is the ledger.** Any other copy is a working draft
  until it lands there.
- **File and read from a checkout whose `bullseye.yaml` matches master**, or
  land your ledger change on master in the same session that files it. Do not
  leave a filed target sitting uncommitted in a worktree.
- **Use the id the tool returns.** Never predict the next id by reading the
  file — another worktree may be minting the same one right now.
- **Ledger writes are tool-only** (`bullseye commit` / `bullseye apply`, or the
  bullseye MCP tools). Do not hand-edit `bullseye.yaml`. After resolving a
  genuine merge conflict in it by hand, run
  `bullseye commit --op rehash --reason "..."` so the banner hash matches.
- Git merges this file cleanly: target bodies auto-merge and only the banner
  `content_hash` conflicts. A fork of the ledger is a merge, not a rewrite —
  keep both sides' attestations verbatim.

**The rules above are enforced, not merely stated (🎯T200).** They were
written here on 2026-09-21 and held for under an hour — three actors re-forked
the ledger the same evening, one of them the product owner who had just
attested the fork was closed, and two of them filed the *same* defect minutes
apart because neither filing was visible to the other. Assume you will forget
this page too:

| Mechanism | Catches |
|---|---|
| `make ledger-check` (a prerequisite of `make bullseye`, so `/cv` runs it) | A filing left in a working copy. Needs no commit — which is what the 2026-09-21 case needed, since none of the three re-forkers committed anything. |
| `scripts/hooks/pre-commit` | Committing other work while an unlanded filing sits unstaged. |
| `bullseye` itself (`code=unsafe_repo`) | A write into a detached-HEAD checkout. Already upstream; the two above cover the named-branch case it misses. |
| `make ledger-land` | The remedy — forwards this checkout's ledger onto master from any worktree, without checking master out or disturbing any working tree. |

A checkout sitting at an older commit, and a feature branch carrying its own
filings, both pass: the ledger riding the commit that changes it is the
documented lifecycle, and a check that cries wolf is a check people bypass.
The one hard failure is ledger content that exists in **no commit at all**.

## Consumer DX contract

Games that consume ge (esfera2, multimaze2, yourworld2, …) should keep their
agent entrypoints (`AGENTS.md` / `CLAUDE.md`) and README aligned with this file:
primary modality is **direct** `ge::run`; control plane is **spyder**; no `ged`.
File engine targets in the standalone ge workspace (`~/work/github.com/squz/ge`),
not the submodule pin. Bump the submodule only to a **released** ge tag unless
actively co-developing an unreleased engine feature.


## ge Claude Code Plugin

ge ships a Claude Code plugin that exposes four skills for shipping ge-consumer apps.

**Installation (one-time per checkout):**

```bash
cd ~/work/github.com/squz/<game>   # the consuming app's repo, not ge itself
make ship-init
```

This symlinks `~/.claude/plugins/ge` → the ge submodule root. Restart Claude Code
after running it. The skills are then available as `/ge:*` commands.

**Skills:**

| Skill | Description |
|---|---|
| `/ge:ship` | Conversational orchestrator — ask alpha/beta/release intent, run preflight, dispatch to `make ship-alpha/ship-beta/ship-release`. Never bypasses the make substrate. |
| `/ge:release-notes` | Draft CHANGELOG bullets from `git log <last-tag>..HEAD`, grouped by 🎯T-prefix. Idempotent. |
| `/ge:ship-status` | Read `build/ship/*/manifest.json` across squz game repos and emit a portfolio table (repo, lane, version, timestamp, SHA). |
| `/ge:onboard` | Walk a new engineer from zero to a shippable machine state: clone, fastlane, ASC API key, match passphrase, plugin install, cert verify. |

**Plugin location:** `.claude-plugin/plugin.json` at the ge repo root; skills
live under `skills/{ship,release-notes,ship-status,onboard}/SKILL.md`.

## Integrating ge into a New App

### Minimal Example

A complete ge app needs three things: a `Makefile`, a `main.cpp`, and game logic.
Ship/stream/server products come free from `Module.mk` — do not copy packaging into the game.

**main.cpp** — the standard entry point pattern:

```cpp
#include <ge/SessionHost.h>

int main() {
    MyState state;  // Persistent game state (survives reconnects)

    ge::run([&](ge::Context ctx) -> ge::RunConfig {
        auto app = std::make_shared<MyApp>(ctx);

        return {
            .onUpdate   = [&, app](float dt) { app->update(dt, state); },
            .onRender   = [&, app](const ge::Context& c) { app->render(state, c); },
            .onEvent    = [&, app](const SDL_Event& e) { app->event(e, state); },
            .onShutdown = [&, app]() { app->shutdown(); },
        };
    });
}
```

Key points:
- **`ge::run(Factory)`** runs the direct host (local window / mobile surface). Optional **server-mode** builds dial spyder's stream relay instead of presenting a local player window.
- **State lives outside the factory** so it persists across session reconnects when streaming
- **App resources are created per session** (each reconnect gets a fresh `Context`)
- The factory callback receives a `ge::Context` (rects, device class, DB) and returns a `RunConfig`
- `RunConfig` uses designated initializers: `onUpdate`, `onRender`, `onEvent`, `onShutdown`
- `onRender(const Context&)` is called each frame. The Context exposes three rects (`drawSafeRectInPts`, `uiSafeRectInPts`, `fullRectInPts`) — all in point space (🎯T60). The game must consciously pick the right one for each piece of work; there is no shortcut `width/height` to dodge the question. The engine refreshes them all before each call (the host's per-frame refresh runs before `onRender`). Future per-frame state (parallax delta, tilt, …) joins `Context`, not the signature. **🎯T101:** open this frame's render pass at the top of `onRender` with `auto p = c.swapchainPass();` *before any draws* — the returned `ge::Pass` holds the swapchain pass open for its lifetime and, on destruction, ends the pass + commits + presents. Open any `ge::offscreenPass` blocks before it.
- `ge::run` blocks until SIGINT or the host exits
- Ctrl+C terminates the process gracefully
- **Dev control plane:** start [spyder](https://github.com/marcelocantos/spyder); launch/inspect via `app_exec` (or REST/CLI). Set `SPYDER_APP_CHANNEL` (or let spyder inject it) for tweaks/logs/state.

**Makefile** — minimal integration:

```makefile
BUILD_DIR := build
CXX := clang++

-include ge/Module.mk
ge/Module.mk:
	git submodule update --init --recursive

CXXFLAGS := -std=c++20 -O2 $(ge/INCLUDES)
SDL_CFLAGS := $(shell pkg-config --cflags sdl3 2>/dev/null)
SDL_LIBS := $(shell pkg-config --libs sdl3 2>/dev/null)
FRAMEWORKS := -framework Metal -framework QuartzCore -framework Foundation \
              -framework VideoToolbox -framework CoreMedia -framework CoreVideo

SRC := src/main.cpp src/MyApp.cpp
OBJ := $(SRC:%.cpp=$(BUILD_DIR)/%.o)
APP := bin/myapp

COMPILE_DB_DEPS += $(SRC) Makefile

$(APP): $(OBJ) $(ge/LIB)
	@mkdir -p $(@D)
	$(CXX) $(OBJ) $(ge/LIB) $(ge/SDL_LIBS) $(FRAMEWORKS) -o $@

$(BUILD_DIR)/%.o: %.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(SDL_CFLAGS) -c $< -o $@
```

### Running Your App

```bash
# Control plane (once per machine)
brew services start spyder   # or: spyder serve

# Direct modality — local window + app-channel when spyder launches the app
make && bin/myapp

# Optional server-stream modality (server-mode build + spyder relay + native player)
# See sample/tiltbuggy and spyder docs/streaming-data-plane-plan.md
```

Inspect/tweak/logs: spyder `app_exec` builtins (`app_tweak_*`, `app_log_get`, `app_screenshot`, …) or the spyder dashboard. No second daemon.

### What ge Gives You

| Concern | ge handles it | You write |
|---------|--------------|-----------|
| Rendering backend | sokol_gfx — Metal on Apple, Vulkan with GLES3 fallback on Android (🎯T107), WebGL2 on web (🎯T157) | sokol_gfx (`sg_*`) draw calls in `onRender` |
| H.264 encoding (server-mode / dev stream) | `VideoEncoder_apple.mm` (VideoToolbox) | Nothing |
| H.264 decoding (native player) | `VideoDecoder_apple.mm` (VideoToolbox) | Nothing |
| Frame loop | `ge::run` with delta timing + signal handling | `onUpdate(dt)` + `onRender(const Context&)` callbacks |
| Input (direct) | SDL events on the local host | `onEvent(e)` callback |
| Input (stream) | Player sends events over the wire; server applies | same `onEvent` |
| App-channel client | msgpack RPC dial-out when `SPYDER_APP_CHANNEL` is set | optional app methods / tweaks |
| Dev control plane | **spyder** (not ge) | register MCP / brew service |
| Asset loading | `ge::loadManifest<T>()` for meshes + metadata | manifest.json + data files |
| Mobile builds | iOS/Android consumer templates under `ge/tools/` | app-specific wiring |

## Module.mk Integration

There is no standalone build. The parent Makefile includes `ge/Module.mk`, which provides variables, pattern rules, and generic targets. The parent defines a few variables before the include, extends shared variables with `+=` after it, and writes its own link rules using the exported `ge/` variables.

### Prerequisites

The parent must define these **before** the include:

| Variable | Purpose | Example |
|----------|---------|---------|
| `BUILD_DIR` | Output directory for all build artifacts | `build` |
| `CXX` | C++ compiler | `/usr/bin/clang++` |

These are referenced **after** the include but must be defined before any rules run:

| Variable | Purpose | Example |
|----------|---------|---------|
| `CXXFLAGS` | C++ flags (must include `$(ge/INCLUDES)`) | `-std=c++20 -Wall $(ge/INCLUDES)` |
| `SDL_CFLAGS` | SDL3 header search path | `-I/opt/homebrew/include` |

### Including Module.mk

Use `-include` (with leading dash) so the first clone works before the submodule exists, paired with a rebuild rule that auto-clones:

```makefile
-include ge/Module.mk

ge/Module.mk:
	git submodule update --init --recursive
```

Make will see that `ge/Module.mk` is missing, run the rebuild rule to clone, then restart and re-read the now-present file.

### Exported Variables

Engine-internal variables use the `ge/` prefix. These are read-only — the parent references them but does not modify them.

| Variable | Contents |
|----------|----------|
| `ge/INCLUDES` | `-I` flags for engine + vendor headers (sokol, SDL3, spdlog, asio, etc.) |
| `ge/SRC`, `ge/OBJ` | Engine source files and derived objects |
| `ge/LIB` | Static library path (`$(BUILD_DIR)/libge.a`) |
| `ge/SDL_LIBS` | SDL3 static libraries (SDL3, SDL3_image, SDL3_ttf, freetype, harfbuzz, etc.) |
| `ge/TEST_SRC`, `ge/TEST_OBJ` | Unit test sources and objects |
| `ge/TEST_LINK_DEPS` | Objects and archives outside `libge.a` that `ge/TEST_OBJ` needs (TilePackWriter, TextureEncoder, astcenc, etcpak). A consumer linking ge's tests into its own binary lists this as a prerequisite and on the link line. |
| `ge/TRIANGLE_OBJ` | Triangle library object — **opt-in; not linked into `libge.a`**. Commercial builds should not reference this without first reading NOTICES.md's Triangle section (restrictive license; commercial distribution requires arrangement with the author). |
| (player) | owned by spyder — not a ge product |

### Shared Variables

Module.mk provides sensible defaults for project-wide variables. The parent extends these with `+=`:

| Variable | Default | Parent extends with |
|----------|---------|---------------------|
| `CLEAN` | `bin build` | Additional directories for `make clean` |
| `COMPILE_DB_DEPS` | `$(ge/SRC) $(ge/TEST_SRC) ge/Module.mk` | App sources and Makefile |

Example:

```makefile
# After the -include ge/Module.mk line:
COMPILE_DB_DEPS += $(SRC) Makefile
```

### Build parallelism (🎯T196)

ge adds `-j<ncpu>` to your build as a **default, never an override** (a cold
clone compiles SDL and ~300 objects; serial is unusable). It adds nothing when
you have already chosen, so ge's choice can always be told apart from yours:

| You do | Result |
|--------|--------|
| `make -j1`, `make --jobs=4`, `MAKEFLAGS=-j2 make`, or run under an outer make's jobserver | your choice wins; ge adds no `-j` |
| `make ge/JOBS=2` | ge's default becomes 2 |
| `ge/JOBS := 1` in your Makefile, before the include | ge's default becomes 1 (serial) |
| `ge/JOBS :=` (empty) before the include | ge adds no `-j`: serial unless the caller passes one |
| nothing | `-j$(ncpu)` (`ge/NCPU`) |
| nothing, where make's command line cannot be read (a sandbox) | serial, with a warning: ge cannot rule out `-j1`. Choose with `-jN` |

`make ge/jobs` prints which of these is in force. If a build fails only in a
fresh parallel tree, try `make -j1` first: if serial passes, the cause is a
missing prerequisite in a consumer rule (typically an object that needs a
generated header it does not declare), not ge's parallelism. The logic is
`tools/jobs.mk` (GNU Make 3.81 on macOS hides `-j` from `$(MAKEFLAGS)`, so
`tools/jobs-chosen.sh` reads the parent's command line and `$MAKEFLAGS` from the
environment).

**One compile budget.** `GE_COMPILE_BUDGET` (default: `ge/NCPU`; an explicit
`-jN` or `ge/JOBS` sets it) is the most compilers ge runs at once, whatever the
nesting. Under make it is make's jobserver, shared by make's own compiles, tool
scripts (`tools/compile-budget.sh`, `tools/compile_budget.py`) and sub-makes.
Each script runs under a holder, which ends only when no compile of the script is
left, so make never reuses a dead recipe's slot too early; a broker process alone
takes and returns its jobserver tokens, so a job or script that is killed loses
none (`tools/compile_budget.py`).
A recipe that runs a script which fans out must carry `$(ge/JOBSERVER)`, or make
closes the jobserver and the script falls back to its own pool of that size. A
new fan-out uses `run_job`/`wait_jobs` or `compile_budget.run`, and a cmake build
uses `ge_cmake_build` (`tools/cmake-build.sh` from a recipe); a Python program
calls `compile_budget.hold()` first; never the CPU count, and never `-j` under a jobserver. `make compile-budget-test` checks
it. Separate gates each have their own budget; gradle and xcodebuild size
themselves.

**Shell scripts run under macOS's own bash, 3.2.** `make macos-bash-test` checks
every tracked one: no `mapfile`, `declare -A` or `${x^}`, and under `set -u` an
array that may be empty expands as `${a[@]+"${a[@]}"}`.

### Generic Targets

Module.mk defines these targets so the parent doesn't need to:

| Target | Action |
|--------|--------|
| `clean` | `rm -rf $(CLEAN)` |
| `compile_commands.json` | Generate clangd compile database from `$(COMPILE_DB_DEPS)` |
| `ge/ios` | Build the iOS simulator app — a dev build (`GE_IOS_PURPOSE=dev`, id `APP_ID.dev`); `ge/ios-release` is its Release sibling (🎯T252) |
| `ge/android` | Build the Android debug APK |
| `web` | Build the browser app — `<app>.html/.js/.wasm` via Emscripten + WebGL2 (🎯T157; see [`docs/web-platform.md`](docs/web-platform.md)) |
| `ge/app-icons` | Expand `icons/icon.svg` into iOS + Android icon resources (🎯T50) |
| `ge/dev-icons` | The same icons with the dev badge, for `.dev` installs (🎯T252) |
| `ge/texenc` | Build `bin/ge-texenc` (PNG → ASTC/ETC2/PNG getex cook tool) |

### Compressed texture cook (🎯T167 — pipeline half)

ge ships `bin/ge-texenc` and **pattern rules** so every consumer encodes GPU assets the same way. **Runtime load / platform pick is a separate surface** (same target’s load half); this section is cook-only.

**What gets produced** (output extension selects the encoder — see `ge::textureToFile`):

| Output | Encoding | Typical use |
|--------|----------|-------------|
| `*.astc.getex` | mipmapped ASTC 4×4 | iOS device, modern Android |
| `*.etc2.getex` | mipmapped ETC2 RGBA8 | iOS Simulator baseline |
| `*.png.getex` | mipmapped PNG blobs | universal / web-oriented pack |

**Consumer workflow:**

```makefile
# After -include ge/Module.mk
CUBEMAP_PNG  := $(wildcard data/textures/cubemap/face_*.png)
CUBEMAP_ASTC := $(CUBEMAP_PNG:.png=.astc.getex)
CUBEMAP_ETC2 := $(CUBEMAP_PNG:.png=.etc2.getex)

# Depend on cooked outputs from data / android / ios targets:
data: $(CUBEMAP_ASTC) $(CUBEMAP_ETC2)
```

Make then runs `bin/ge-texenc $< $@` via the pattern rules `%.astc.getex: %.png` (and etc2/png.getex siblings). No per-game encoder binary.

**Exported cook variables** (read-only): `ge/TEXENC`, `ge/ASTCENC_LIB`, `ge/ETCPAK_LIB`, `ge/TEXTURE_ENCODER_OBJ` — for advanced precompute tools that want to link the encoder without re-declaring astcenc.

**Runtime load (same 🎯T167):**

```cpp
#include <ge/texture.h>

// Stem or concrete path — ge picks .astc.getex / .etc2.getex / .png.getex / .png
// based on what the live sokol backend can sample and what files exist.
ge::GpuTexture tex = ge::loadTexture("data/textures/globe");
ge::GpuTexture cube = ge::loadCube("data/textures/cubemap/face_"); // face_0..5
// bind tex.view / cube.view; destroy() or let dtor free
```

Platform matrix (default preference order when files exist):

| Backend / platform | Preference |
|--------------------|------------|
| iOS device / modern Android (ASTC sampleable) | `.astc.getex` → `.etc2.getex` → `.png.getex` → `.png` |
| iOS Simulator / GLES without ASTC | `.etc2.getex` → `.png.getex` → `.png` |
| Web / no block-compress | `.png.getex` → `.png` (or ETC2 if advertised) |

**Packaging:** ship only the encodings each target needs. Device APKs/IPAs should include `*.astc.getex` (and optional ETC2 for sim builds) and **exclude** source globe PNGs when getex packs exist. Desktop can keep PNGs for the authoring loop. Android `syncAssets` example: `exclude '**/*.png'` under `data/textures/cubemap` and `world_*.png`, keep `*.getex`.

### App icons (🎯T50)

ge ships a build-time tool, `bin/ge-icon-gen`, that takes one source SVG and writes both platforms' app-icon resource layouts. SVG → PNG rasterization runs through `ge::rasterizeSvgToPixels` (T42) so the output is sharp at every size — no resampling artefacts.

**Why SVG → PNG and not native vector?** iOS accepts vector via PDF (Xcode 11+) and Android via VectorDrawable XML (API 26+). Neither accepts plain SVG, both conversions are lossy for the SVG features designers actually use (gradients, masks, filters, text). Rasterizing once at each platform-required pixel grid is predictable, lossless from the SVG, and saves ~10–50 KB per app — trivial for a game binary.

**Consumer workflow:**

1. Author `icons/icon.svg` in your project root. Square aspect, full-bleed (no transparent margins — iOS expects opaque content; Android launcher applies its own mask).
2. Run `make ge/app-icons`. This does two things in one shot:
   - Runs `bin/ge-icon-gen` to write `ios/Assets.xcassets/AppIcon.appiconset/` and `android/app/src/main/res/{mipmap-*,drawable,mipmap-anydpi-v26}/`.
   - Runs `tools/wire-icons.py` to idempotently patch the consuming project's `ios/Info.plist` (adds `CFBundleIconName=AppIcon`), `ios/CMakeLists.txt` (appends the `Assets.xcassets` block, target auto-detected from `add_executable`), and `android/app/src/main/AndroidManifest.xml` (adds `android:icon` and `android:roundIcon` on `<application>`). All three patches are no-ops if the wiring is already present, so re-running the target is safe.

   That's it — no separate `ge/ios-init` re-run or manual manifest edit required. Targets built afterwards pick up the icon automatically.

**What gets generated:**

- iOS: `Assets.xcassets/AppIcon.appiconset/icon.png` (1024×1024) + `Contents.json`. Single-source mode (Xcode 15+) — Xcode generates the smaller per-size icons automatically at build time. The icon is written as **opaque RGB with no alpha channel** (🎯T138): App Store Connect / Transporter validation rejects a marketing icon that carries *any* alpha channel, even one whose pixels are all opaque, so ge-icon-gen flattens it. This is the only iOS icon (single-source), so it covers the whole iOS surface; the Android round / adaptive icons keep their alpha (they need transparent corners / a masked foreground).
- Android legacy: `mipmap-{m,h,xh,xxh,xxxh}dpi/ic_launcher.png` and matching `_round.png` at 48 / 72 / 96 / 144 / 192 px.
- Android adaptive: `drawable/ic_launcher_foreground.png` (432×432, full-bleed master SVG) + `drawable/ic_launcher_background.xml` (solid color from `ge/APP_ICON_BG_COLOR`, default white) + `mipmap-anydpi-v26/ic_launcher.xml` and `_round.xml` adaptive manifests.

**Override knobs in `Module.mk`:**

| Variable | Default | Purpose |
|---|---|---|
| `ge/APP_ICON_SVG` | `icons/icon.svg` | Source SVG path |
| `ge/APP_ICON_IOS_OUT` | `ios/Assets.xcassets/AppIcon.appiconset` | iOS output dir |
| `ge/APP_ICON_ANDROID_RES_OUT` | `android/app/src/main/res` | Android `res/` dir |
| `ge/APP_ICON_BG_COLOR` | `FFFFFF` | Adaptive-icon background hex (no leading `#` — Make eats it as a comment; the tool prepends `#` itself) |
| `ge/APP_ICON_IOS_INFOPLIST` | `ios/Info.plist` | Info.plist patched by `wire-icons.py` |
| `ge/APP_ICON_IOS_CMAKELISTS` | `ios/CMakeLists.txt` | CMakeLists patched by `wire-icons.py` |
| `ge/APP_ICON_ANDROID_MANIFEST` | `android/app/src/main/AndroidManifest.xml` | AndroidManifest patched by `wire-icons.py` |

**Constraints:** SVG-only input. PNG / JPEG sources are rejected with a clear error pointing at SVG. Multi-size resampling of raster sources is not supported — author the icon as SVG.

**Limitations not covered yet:** explicit `icons/icon-foreground.svg` + `icons/icon-background.svg` for split adaptive-icon control on Android (today: full-bleed master goes into the foreground, background is a solid color). iOS 18 light/dark/tinted variants. iOS animated app icons. All deferable to future targets when a real consumer needs them.

### Android Activity (🎯T41)

ge ships a canonical Android Activity (`ge.GeActivity`) at `android-shared/src/main/java/ge/GeActivity.java`. Consumer apps reference it directly from their AndroidManifest.xml (`android:name="ge.GeActivity"`); no per-app Activity subclass is needed. Gradle source-includes the file from the engine submodule:

```gradle
sourceSets {
    main {
        java.srcDirs = [
            "${rootDir}/<ge-rel-path>/android-shared/src/main/java",
            "${rootDir}/<ge-rel-path>/vendor/github.com/libsdl-org/SDL/android-project/app/src/main/java"
        ]
    }
}
```

`tools/init-android.sh` (`make ge/android-init`) writes the manifest and gradle config above and **does not** scaffold an `app/src/main/java/.../Activity.java` — the per-app Activity tree is gone.

`GeActivity` contains all the SDLActivity boilerplate the engine relies on: `getLibraries()` (returns `{"SDL3", "main"}`), display-cutout listener + `getDisplayCutoutInsets()`, sensor-fused attitude listener + `getAttitude()`, and `applyImmersive()`. Adding new engine-side hooks (more JNI helpers, new lifecycle behavior) only requires bumping the engine submodule pointer in the consumer; consumer apps inherit the change without editing Java.

**Apps that need custom Activity behavior** can subclass `ge.GeActivity` in their own `app/src/main/java/<package>/` tree, add `'src/main/java'` back to `java.srcDirs`, and point the manifest at the subclass. Zero-customization is the supported default — reach for a subclass only when the engine surface genuinely doesn't suffice.

### 16 KB page alignment (🎯T75)

**Every ge Android build produces 16 KB page-aligned shared libraries.** This is a hard contract, not a per-app opt-in: Google Play rejects submissions whose `.so` files are not 16 KB-aligned (Android 15+ devices ship 16 KB memory pages; Android 16 hard-blocks installs of 4 KB-aligned apps with an "ELF alignment check failed" system dialog).

**Two enforcement sites — both required:**

| Path | How the flag is applied |
|------|-------------------------|
| **Game consumers** (tiltbuggy, multimaze2, …) | `include("${GE_ROOT}/cmake/android-arm64.cmake")` appends `-Wl,-z,max-page-size=16384` to `CMAKE_SHARED_LINKER_FLAGS` before `add_library(main SHARED …)` and before SDL `add_subdirectory()`. |
| **Stream player** (spyder repo, not ge) | Owned by spyder's `player/` tree; it carries the same `-Wl,-z,max-page-size=16384` inline in its own CMake (lean CMake — no libge.a) and uses `ANDROID_STL=c++_static` so NDK r27's 4 KB `libc++_shared.so` is not packaged. ge neither builds nor ships it. |

The Pixel "ELF alignment check failed" dialog came back twice (2026-07-11, 2026-07-14) when the player's CMake was rebuilt without that flag. Whoever edits the player CMake must keep it; the contract is stated here because ge defines it.

**Why an explicit flag rather than relying on the NDK default:** NDK r28+ links 16 KB-aligned by default, but r27 and earlier default to 4 KB, and it is the consumer's *Gradle* build — not ge's `prebuild.sh` — that chooses the NDK linking the final `.so`. The explicit flag makes the contract NDK-version-independent. (The prebuilt `libge.a` and vendor `.a` static archives have no PT_LOAD segments, so alignment only matters at this final `.so` link.)

**Verify** after any Android consumer APK build (spyder's player has its own `check-16kb.sh`):

```bash
# Any .so:
llvm-readelf -lW <lib>.so | grep LOAD
# every PT_LOAD segment must show Align 0x4000 (16384)
```

`llvm-readelf` ships with the NDK (`<ndk>/toolchains/llvm/prebuilt/*/bin/`) and Homebrew LLVM.

### Developer Setup

`ge/init` installs common prerequisites (Homebrew packages, Git LFS, VS Code settings, compiledb). The parent's `init` target should depend on it and expand the `ge/INIT_DONE` canned recipe at the end:

```makefile
.PHONY: init
init: ge/init
	@echo "── Project setup ──"
	# ... project-specific steps ...
	$(ge/INIT_DONE)
```

### Linking

Link the app against `$(ge/LIB)` and SDL:

```makefile
$(APP): $(APP_OBJ) $(ge/LIB)
	$(CXX) $(APP_OBJ) $(ge/LIB) $(ge/SDL_LIBS) $(FRAMEWORKS) -o $@
```

The `FRAMEWORKS` variable should include VideoToolbox, CoreMedia, CoreVideo, Metal, QuartzCore, and Foundation on macOS/iOS.

There is no player target in ge: `make player` exits 1 by design.
The stream player lives in the spyder repo (see "Player" below).

## Module Structure

| Directory | Contents |
|-----------|----------|
| `include/` | Public headers (one per class) |
| `src/` | Implementation files + test files (`*_test.cpp`) |
| `tools/` | Build, cook, ship and check tooling (`ge-texenc`, `ge-icon-gen`, `ensure-prebuilt.sh`, `matrix-cell.sh`, …), the iOS orientation swizzle (`player_orientation_ios.mm`), `ios-template/` / `android-template/` / `web-template/` (sources of `make ge/ios-init` etc.) |
| `docs/` | Design notes and audits; `docs/historical/` is tombstoned material (e.g. `formal-ged/`, TLA+ of the removed `ged`), never a live gate |
| `vendor/` | Other third-party dependencies: spdlog, linalg.h, earcut.hpp, doctest, Triangle, asio, SQLite3 |

**Note:** SQLite3 is compiled into `libge.a` (from the vendored amalgamation `vendor/src/sqlite3.c`). Do not add `-lsqlite3` to link lines — it's already included.

### ge/SRC (files compiled into libge.a)

| File | Purpose |
|------|---------|
| `ge/src/Resource.cpp` | Asset path resolution |
| `ge/src/FileIO.cpp` | Platform-agnostic file I/O |
| `ge/src/WebSocketClient.cpp` | WebSocket client (stream relay) |
| `ge/src/SokolContext.mm` | sokol_gfx device setup and frame management (Apple); `ge/src/SokolContext_android.cpp` on Android |
| `ge/src/Signal.cpp` | SIGINT / graceful shutdown |
| `ge/src/SessionHost.mm` | `ge::run()` — sideband connect, session lifecycle |
| `ge/src/sprite.cpp` | `ge::Sprite::draw` + `ge::SpriteBatch` (lazy textured-quad program) |
| `ge/src/svg.cpp` | `ge::rasterizeSvg*`, `ge::renderSvgDocument`, font registration |
| `ge/src/png.cpp` | `ge::loadImage` (PNG / JPEG / etc. → Sprite via SDL3_image) |
| `ge/src/text.cpp` | `ge::rasterizeText` (FreeType) |
| `ge/src/VideoEncoder_apple.mm` | H.264 encoding via VideoToolbox |
| `ge/src/VideoDecoder_apple.mm` | H.264 decoding via VideoToolbox |
| `ge/src/audio.cpp` | `ge::audio` — device registry + pause/resume state machine (🎯T7) |
| `ge/src/audio_apple.mm` | iOS AVAudioSession interruption + route-change observers (🎯T43) |
| `ge/tools/player_capture_apple.mm` | Player screen capture backend (Apple) |

## H.264 Streaming Protocol

The server and player communicate over WebSocket (brokered by **spyder's stream relay**) using binary-framed messages.

### Connection Flow

```
Player → relay:    DeviceInfo   (dimensions, pixel ratio, device class, safe area)
relay → player:    StreamStart  (relay signals player to begin receiving H.264 frames)
Server → relay:    VideoStream  (encoded H.264 NAL units, each frame as one message)
relay → player:    VideoStream  (relay forwards frames to the player)
Player → server: SdlEvent     (input events forwarded back to the server)
Player → server: SafeAreaUpdate (on orientation change)
relay → player:    StreamStop / SessionEnd (on server disconnect)
```

### Steady-State Messages

```
Server → relay → player:  MessageHeader{kVideoStreamMagic} + H.264 NAL data
Player → server:        MessageHeader{kSdlEventMagic} + SDL_Event structs (input)
Player → server:        MessageHeader{kSafeAreaMagic} + SafeAreaUpdate (on resize)
Server → player:        MessageHeader{kAspectLockMagic} + AspectLock (optional)
```

### Key Constants (`Protocol.h`)

| Constant | Value | Purpose |
|----------|-------|---------|
| `kProtocolVersion` | 12 | Protocol version for compatibility checking |
| `kMaxMessageSize` | 512 MB | Maximum single message size |
| `kDeviceInfoMagic` | `0x53503244` | "SP2D" — player → server: player dimensions/class |
| `kSdlEventMagic` | `0x53503249` | "SP2I" — player → server: SDL input event |
| `kSessionEndMagic` | `0x5350324D` | "SP2M" — relay → player: server disconnected |
| `kServerAssignedMagic` | `0x5350324E` | "SP2N" — relay → player: assigned server name |
| `kCommandStreamMagic` | `0x53503253` | "SP2S" — server → player: cmdstream ops (T128) |
| `kSqlpipeMsgMagic` | `0x53503254` | "SP2T" — bidirectional sqlpipe messages |
| `kVideoStreamMagic` | `0x53503256` | "SP2V" — server → player: H.264 NAL units |
| `kStreamStartMagic` | `0x53503257` | "SP2W" — relay → player: start streaming |
| `kStreamStopMagic` | `0x53503258` | "SP2X" — relay → player: stop streaming |
| `kSafeAreaMagic` | `0x53503245` | "SP2E" — player → server: safe area update |
| `kLifecycleMagic` | `0x5350324C` | "SP2L" — player → server: viewer lifecycle |
| `kAspectLockMagic` | `0x53503260` | "SP2`" — server → player: lock aspect ratio |
| `kSessionConfigMagic` | `0x53503243` | "SP2C" — server → player: session requirements |
| `kArmStateMagic` | `0x53503241` | "SP2A" — server → primary glass: AccelSynth arm state (🎯T158) |
| `kFrameMetaMagic` | `0x53503246` | "SP2F" — server → player: per-frame emit metadata (🎯T159) |
| `kPlayerCapsMagic` | `0x5350324B` | "SP2K" — player → server: graphics/transport capability record (🎯T128.9.1) |
| `kBlobInventoryMagic` | `0x53503248` | "SP2H" — player → server: content hashes the player's durable cache holds (🎯T204.9) |
| `kBlobResendMagic` | `0x53503252` | "SP2R" — player → server: BlobRef misses to resend (🎯T204.9) |
| `kPerfReportMagic` | `0x5350325A` | "SP2Z" — server → player: per-second production stats + clock echo (🎯T220) |
| `kPerfPingMagic` | `0x5350327A` | "SP2z" — player → server: clock-offset probe (🎯T220) |
| `kAudioMagic` | `0x5350324F` | "SP2O" — server → player: Opus game audio (🎯T218; only to players advertising `kStreamFeatAudio`) |
| `kMotionSampleMagic` | `0x53503251` | "SP2Q" — player → server: gyroscope / attitude sample (🎯T219.1; gated on `kStreamFeatMotion`) |
| `kGlassEffectMagic` | `0x53503255` | "SP2U" — server → player: device effect request (🎯T219.2/.5) |
| `kGlassEffectReplyMagic` | `0x53503275` | "SP2u" — player → server: device effect reply (🎯T219.5) |
| `kTextInputControlMagic` | `0x5350324A` | "SP2J" — server → player: text-input start/stop + area + keyboard hints (🎯T219.3) |
| `kTextInputEventMagic` | `0x5350326A` | "SP2j" — player → server: committed / composition text (🎯T219.3) |
| `kIapRequestMagic` | `0x53503250` | "SP2P" — server → primary glass: IAP buy / restore / cancel (🎯T219.4, gated on `kStreamFeatIap`) |
| `kIapResultMagic` | `0x53503270` | "SP2p" — primary glass → server: IAP result for a request id (🎯T219.4) |

### Address Resolution (server-mode / stream)

Server-mode builds dial **spyder's stream relay** (not a local ge daemon). Typical env:
1. `GE_SERVER` / stream host:port injected by the launch path (see sample/tiltbuggy)
2. Local default when developing against a loopback spyder: `127.0.0.1:3030`

Players attach through the same relay. The **spyder player** (checkout
`https://github.com/marcelocantos/spyder`, `make player` there → `bin/player`)
is the stream glass.
ge and spyder couple **only through protocols** (stream wire + app channel),
not by linking each other's libraries.

## Player

The stream player is owned by **spyder**. It receives encoded frames from a
server-mode ge app via spyder's opaque stream relay, decodes them, and
forwards input over the wire. It has no app-specific code — any ge server
that speaks the wire works.

### Reconnection

The player retries on disconnect with exponential backoff: 10ms initial, doubling to 2000ms cap, reset on success. This means you can restart the server and the player will reconnect automatically.

### Audio Lifecycle (iOS / Android) (🎯T7 / 🎯T43)

ge provides a centralized audio control API (`<ge/audio.h>`) that automatically pauses all registered SDL audio devices when the app is backgrounded or loses audio focus, and resumes them when it returns to the foreground or regains focus.

**`ge::audio` API (🎯T7 + 🎯T43):**

```cpp
#include <ge/audio.h>

// Register a device — engine pauses/resumes it automatically.
SDL_AudioDeviceID dev = SDL_OpenAudioDevice(...);
auto reg = ge::audio::registerDevice(dev);  // RAII; keep alive

// Query state:
ge::audio::FocusState s = ge::audio::state();  // Active or Paused
```

The `Registration` RAII handle unregisters the device when dropped. `AudioPlayer` (wire-mode player) calls `registerDevice` itself, so no action is needed for wire-mode audio. Direct-mode apps that open their own SDL audio device call `registerDevice` once in their audio init.

**What the engine handles automatically (no game code required):**

| Event | iOS | Android |
|---|---|---|
| App backgrounded | `SDL_EVENT_DID_ENTER_BACKGROUND` → `onBackground()` | `WINDOW_FOCUS_LOST` / `WINDOW_MINIMIZED` → `onBackground()` |
| App foregrounded | `SDL_EVENT_DID_ENTER_FOREGROUND` → `onForeground()` | `WINDOW_RESTORED` / `WINDOW_FOCUS_GAINED` → `onForeground()` |
| Phone call / alarm (T43) | `AVAudioSessionInterruptionNotification` Began → `onAudioFocusLost()` | `AudioManager.OnAudioFocusChangeListener` LOSS → `onAudioFocusLost()` |
| Call ends / resumable (T43) | Notification Ended + shouldResume → `onAudioFocusGained()` | `OnAudioFocusChangeListener` GAIN → `onAudioFocusGained()` |
| Headphones unplugged (T43) | `AVAudioSessionRouteChangeNotification` OldDeviceUnavailable → brief pause + resume | (handled by Android OS / AudioManager) |

The two "silence reasons" (background + focus lost) are independent: both must clear before audio resumes. iOS audio-focus integration installs `AVAudioSession` notification observers in `DirectRenderHost`'s constructor via `ge::audio::installAppleAudioObservers()`. Android routes audio focus through `GeActivity.java`'s `OnAudioFocusChangeListener` → `nativeOnAudioFocusChange()` JNI → atomic drained by `pumpEvents()`.

Desktop builds are unaffected: SDL does not fire background/foreground events on macOS/Linux/Windows, and there is no audio focus concept.

**Streamed sessions (🎯T218).** A server build never plays audio on the host. `runServer` forces SDL's `dummy` audio driver before anything can open CoreAudio, and `src/bridge/StreamAudio.cpp` taps every logical playback device the game opens (registered via `ge::audio::registerDevice`, or found by an id scan), sums each 10 ms mix, paces it to real time and Opus-encodes it (CELT low-delay, 48 kHz stereo, 96 kb/s; libopus is vendored for server builds only). Each `SP2O` packet carries `samplePos`, the block's slot on the server's real-time mix schedule (same clock as `FrameMeta.serverUs`), and the newest frame seq; the spyder player schedules every block at `serverUs` + one playout lag: the frames' emit-to-present lag when the audio arrives in time for it, otherwise its 90th-percentile arrival lag plus a 10 ms margin and the output path. Game code is unchanged: open and register SDL audio exactly as for a direct build. The player's background and audio-focus loss reach the server as `kLifeBackground` / `kLifeAudioLost`, which pause the game's registered devices here as before. `tools/host-audio-clients.c` checks that no server pid is a CoreAudio client; `sample/tiltbuggy` `AV_PULSE=1` is the A/V sync probe.

### Dashboard

Use **spyder's** embedded dashboard (`http://127.0.0.1:3030/dashboard` when `spyder serve`
is running) for tweaks, logs, state, and screenshots. The historical `ged` dashboard SPA
(`ge/web/`) was removed with 🎯T145.

### Mobile Builds

Native mobile **player** packaging remains a follow-on (formerly 🎯T34, parked at Plateau P).
Direct-mode consumer apps on iOS/Android are the primary ship path.

### iOS code signing — development vs ship (🎯T110)

Two signing paths, deliberately separate. `build_project.rb` owns the `CODE_SIGN_*` settings — **never hand-edit signing into the generated xcodeproj.**

- **Signing and identity are separate.** `GE_IOS_SIGNING` (`appstore` default, or `development`) says how the build is signed. `GE_IOS_PURPOSE` (`store` or `dev`) says what it is for, and the app's id, name, icon and entitlements follow only that (🎯T252, below). Development signing must state its purpose; `build_project.rb` refuses to guess.
- **Development — `make ge/ios-device`** (install on your own test devices). Debug build with `GE_IOS_SIGNING=development GE_IOS_PURPOSE=dev` → **Automatic** signing + **Apple Development** (no match, no shared secret), paired with `xcodebuild -allowProvisioningUpdates`. Each developer signs with **their own** cert; iOS devices accumulate multiple dev certs fine, so "different developers, different certs" is a non-problem at the dev layer (match would be *worse* here — shared secret, single point of failure). Sim builds (`make ge/ios`) don't sign.
- **Prebuilt freshness + co-cook:** `make ge/ios`, `ge/ios-device`, `ge/ios-release`, `ge/ios-device-release`, `ge/android`, `ge/android-release`, `ge/android-bundle`, and `make web` run `tools/ensure-prebuilt.sh` for the platform they link (🎯T181.3). Mobile builds do this right after the `ios/` or `android/` scaffolding guard. The gate also runs the WebGL smoke test in Chrome and requires Node.js 22 or later. Archives are **not committed** (Phase 1 LFS exit), so a fresh clone cooks once and then builds; `GE_SKIP_ENSURE_PREBUILT=1` opts out. Freshness is two separate questions with two separate tools — `tools/verify-manifest.py` (were these archives cooked from the sources on disk now? scripts, submodule SHAs, inputs, NDK pin) and `tools/verify-cook.py` (do the `.a` on disk match `cook.json`?). **Two identity files, two owners (🎯T187/🎯T194):** `prebuilt/<platform>/manifest.json` is *tracked* and tree-derived (script/submodule/input hashes — nothing machine-specific), so a cook of a clean checkout rewrites it byte-for-byte and leaves the tree clean; `prebuilt/<platform>/cook.json` is *gitignored*, beside the archives, and holds the machine-local half (flags, toolchain, archive hashes, `manifest_sha256`). A commit that changes a cook input (a source or header the cook reads, `tools/prebuild.sh`, a submodule pointer) **must refresh the committed manifests in the same commit**: `make cook-identity && git add prebuilt/*/manifest.json` (re-hashes, no cook; add `tools/prebuild.sh --identity-only <platform>` when a source newly includes a header). Enforced by `scripts/hooks/pre-commit` (staged tree), CI (`verify-manifest.py --rev HEAD`) and `make cook-identity-check` (a `make bullseye` prerequisite). `make cook-identity-check` re-hashes what a manifest lists; it cannot see a source or header the manifest lacks, so `make cook-identity-drift` (also a `make bullseye` prerequisite) re-derives every committed manifest, debug and `web-wasm` included, with `tools/prebuild.sh --identity-only` (syntax-only compiles; needs the iOS SDK, NDK r27 and Emscripten; the tree is left as found) and fails on any difference, naming the repair. `make release-libge-markers` (also a prerequisite) compiles libge's release (NDEBUG) objects for `ios-arm64` and `android-arm64` with `tools/prebuild.sh --scan-markers` and fails when they carry any marker from `tools/check_android_release_clean.py` `NATIVE_MARKERS` or the iOS `DEV_MARKERS` in `tools/ios-build/build_project.rb`, so a development read that survives `NDEBUG` stops at the gate, not at a TestFlight upload. A third, `tools/verify-prebuilds.py`, answers only "is anyone committing binaries?" and is **not** a freshness gate. It **auto-refreshes with a full co-cook** when stale. Partial `--libge-only` cooks are removed — they desynced libge from vendor libs. **Every native entry point cooks, not just `make` (🎯T192/🎯T193):** a raw `xcodebuild` on a generated project runs `ensure-prebuilt.sh` + `ensure-sdl.sh` for the slice it builds in its first build phase ("Verify prebuilt cook"), and a raw `./gradlew` in a consumer's `android/` does the same from `cmake/android-arm64.cmake` at CMake configure — both fast-exit when fresh, both fail naming the exact command, and both honour `GE_SKIP_ENSURE_PREBUILT=1` (logged, a `WARNING` on Android) as the explicit opt-out in Debug; release lanes and release-type builds refuse it. **Link-time refusal is platform-symmetric:** Android via `cmake/android-arm64.cmake` → `verify-cook.py`; iOS via the Xcode "Verify prebuilt cook" script phase generated by `tools/ios-build/build_project.rb` (runs every build, even when Xcode is opened without Make). Do not hand-copy archives into `prebuilt/` — the gate will fail.
- **Vendor SDL archives are a second tree with its own cook (🎯T190 / 🎯T195):** `vendor/sdl3/lib/<platform>/` holds SDL3 + SDL3_image + SDL3_ttf + freetype/harfbuzz/plutosvg/plutovg, is never committed, and is cooked by `tools/rebuild-sdl-prebuilts.sh <platform>` through `tools/ensure-sdl.sh`. The desktop link rules carry `$(ge/SDL_LIBS)` as a prerequisite and a pattern rule cooks a missing archive, so plain `make` in a recursive clone with **zero** archives compiles, cooks SDL and links with no hand-run script; the iOS lanes call `ensure-sdl.sh` next to `ensure-prebuilt.sh` because they link that tree through xcodebuild's `LIBRARY_SEARCH_PATHS`, and Android needs neither (cmake builds SDL from the submodule). Unlike `prebuilt/`, this tree has **no staleness oracle** — `ensure-sdl.sh` only asks whether the archive exists, so re-cook by hand after bumping the SDL submodule. See [`docs/vendor-prebuilds.md`](docs/vendor-prebuilds.md) → "Two archive trees, two cooks".
- **Archive — `make ge/ios-archive`** (TestFlight / App Store export). A store build whatever it is signed with: `GE_IOS_PURPOSE=store`. On a machine with no `match AppStore` profile run `GE_IOS_SIGNING=development make ge/ios-archive` and let `xcodebuild -exportArchive -allowProvisioningUpdates` re-sign it. The lane reads the id back from the `.xcarchive` before anything exports (`check_app_identity.py --lane store ios-xcarchive`), so an archive that came out as `APP_ID.dev` fails at build time with a message naming the cause. **Export has one door:** `make ge/ios-export` (archive, then `tools/ios-export.sh`) reads the archive's id before `xcodebuild -exportArchive` and any `.ipa` it writes after; the fastlane lanes `build_ipa` and `upload_testflight` read the IPA's id; `tools/check_ios_upload_paths.py` (in `make python-test`, and for a game in its gate) fails a repo that exports or uploads anywhere else. It reads every tracked text file (not just lane files; `docs/`, `test/` and shell scripts without an extension included) and matches the verbs as words, with or without parentheses: `-exportArchive`, `altool`, `iTMSTransporter`, `upload_to_testflight`, `upload_to_app_store`, and `pilot`, `deliver`, `gym`, `build_app` on a `fastlane` command line (`spyder fastlane -- pilot`, `bundle exec fastlane deliver`, `fastlane run …`) or as a Ruby call. Inside a Fastfile each verb is allowed only in its lane — `gym` in `build_ipa` (identity check after), `pilot` in `upload_testflight` (identity check before), `deliver` in `submit_release` (with `skip_binary_upload: true`) — and the audit fails a wrapper or helper that does not read the id back. Prose (`.md`) and the ledgers are not read; a command assembled from a variable is not visible to it.
- **Ship — `make ge/ios-device-release`** (TestFlight / App Store). Release build, default `GE_IOS_SIGNING=appstore` → **Manual** + **Apple Distribution (Squz)** + the **match**-installed `match AppStore <bundle>` profile. The Distribution cert is the one identity that genuinely must be shared, so it lives in match (`fastlane/Fastfile`, credentials injected into the fastlane child by spyder). See [[project_squz_cert_policy]].

### Dev builds beside the store apps (🎯T252)

A build installed from a developer machine is a second app, so it never replaces the Play or App Store install. The identity follows **what the build is for**, stated by the lane, never how it is signed; it is derived in ge and no game configures it. A store archive or export is a store build even when development-signed (a machine with no `match` profile signs the archive for development and lets the export re-sign it), so it keeps the store id, name, icon and the game's full entitlements. Only a dev install is `.dev`.

| | Store / Play / TestFlight | Dev install |
|---|---|---|
| Lanes | `make ge/android-bundle`, `ge/android-release`, `ge/ios-device-release`, `ge/ios-archive`, fastlane `build_ipa` | `make ge/android` (debug), `ge/android-release-dev`, `ge/ios-device`, `ge/ios-device-release-dev`, lab and matrix installs |
| Id | `APP_ID` | `APP_ID.dev` |
| Name | `APP_DISPLAY_NAME` | `APP_DISPLAY_NAME Dev` |
| Icon | `icons/icon.svg` | same art plus an orange disc, white wrench and thin dark ring at the top-right |

- **Android:** `tools/android-dev-identity.gradle`, applied at the end of the app's `build.gradle` (the template does; a game that forked its gradle file adds `apply from: "${rootDir}/../ge/tools/android-dev-identity.gradle"` below its `android { }` block). The `debug` and `releaseDev` build types get `applicationIdSuffix ".dev"` and the generated name. `releaseDev` is the release build signed by the local debug key, for release timing on a lab device. Release and the AAB keep the bare id. Configuration fails when a variant's id is on the wrong side.
- **iOS:** `build_project.rb` derives `APP_ID.dev`, the name and `AppIconDev` when the purpose is `dev` (`GE_IOS_PURPOSE=dev` or `purpose: :dev`; it needs development signing). The purpose is `store` otherwise, and it is the default under App Store signing. Development signing with no stated purpose is an error that names both answers: a lane that signs for development either installs on a device (`dev`) or archives (`store`), and guessing wrong either way puts the wrong app on a phone or in the store. A game with a dev and a store project side by side names one with `xcodeproj:` / `GE_IOS_XCODEPROJ` (a file name inside `ios/`). Simulator builds (`make ge/ios`) keep the store id: no store app is installed there. The name goes into a generated copy of `Info.plist` under `ios/.ge-dev/`, because a literal `CFBundleDisplayName` in the game's plist wins over a build setting.
- **Icons:** `make ge/dev-icons` (a prerequisite of the dev lanes) runs `bin/ge-icon-gen --badge` into `android/app/build/generated/geDevIcons/res` (a res source of the `debug` and `releaseDev` build types, under `build/` so nothing generated lands in the game's own `src/debug/res`) and `ios/Assets.xcassets/AppIconDev.appiconset` (generated-only, so it ignores itself in git). The store icons stay clean. The badge sits inside the 66 dp adaptive-icon circle on Android and inside the squircle on the iOS master. A game with no `icons/icon.svg` has no badge and is told apart by name.
- **Collision check:** every lane above, fastlane's `build_ipa` included, ends with `tools/check_app_identity.py`, which reads the id back from the built artifact (`aapt2`, `bundletool`, `Info.plist`, the `.ipa`'s `Payload/*.app`, an `.xcarchive`'s app and its own record of it). The archive check runs before export. A store APK is checked by the exact file the recipe just built (it clears the previous `app-release*.apk` first), never the newest in a directory. A dev artifact whose id is not `APP_ID.dev` fails; so does a store artifact whose id is not `APP_ID`. The Android check also fails when a `ContentProvider` authority is not under the artifact's own id. There is no variable that puts the store id back on a dev install: test the real id through Play internal testing or TestFlight.
- **Lab:** `tools/matrix-cell.sh` installs `releaseDev` / debug APKs and the development-signed `.app` and drives them by `APP_ID.dev`. `tools/smoke-test.sh --install` reads the id from the artifact and refuses any whose id does not end in `.dev` (an iOS simulator `.app` is exempt: no store app lives there). The iOS device liveness, soak, bg/fg and terminate checks find the process by the installed app's own bundle path (`ios_device_app_pids`), never by a name guessed from the id. A process list that cannot be read (devicectl failure, malformed JSON, a missing field) is an error, never "not running". The terminate step reads the pid once and signals that pid only (`ios_device_signal_pid`): SIGTERM, then SIGKILL for a process that outlives it, and the process must be observed gone either way. The app running again under another pid is reported as a replacement and is never signalled.
- **Entitlements:** a game passes its entitlements file to `ProjectBuilder` as `entitlements:` (path relative to `ios/`). A store build (any signing) uses it as it is. A dev install uses a copy under `ios/.ge-dev/` without the store app's identity-bound keys (`DEV_DROPPED_ENTITLEMENTS`: universal-link domains, push, groups, iCloud containers, keychain groups, Apple Pay merchants, pass types), so a `.dev` install does not claim what belongs to the store app. A game that wants one of them on its dev install names its own file in `dev_entitlements:`.
- **First `.dev` build on iOS:** Automatic signing with `-allowProvisioningUpdates` registers the `.dev` App ID and its profile. If Xcode has no Apple ID session the build fails at signing; sign in once.

### Android Play ship

Generic process lives here, not in consumer repos:

- Play Console first session (create app, listing rules, IAP product registration, compliance, org vs personal): [`docs/play-console.md`](docs/play-console.md)
- Upload keystore, signed AAB, Play App Signing: [`docs/android-release.md`](docs/android-release.md)
- License testers: [`docs/iap-testing.md`](docs/iap-testing.md)

`make ge/android-bundle` produces the signed AAB. The `ge/android-init` template signs release with the upload key from `ANDROID_KEYSTORE_*` (never the debug key), reads `android/version.properties`, and leaves ge::iap's `ge.IapBridge` + Play Billing out unless `geIap=true` is in `android/gradle.properties` (`make ge/android-init IAP=1`) — 🎯T225. The upload private key lives in the macOS keychain (service `play-upload`); ge does not choose the keychain *account* — that is the organisation slug (`ANDROID_KEYSTORE_KEYCHAIN_ACCOUNT` / game `STUDIO`). Do not keep a persistent `.jks` on disk. The consuming **game** keeps package id, Console app id, listing copy, SKUs, and store assets. Catalogue, pricing, and review waits are human-owned — do not invent SKUs or submit store metadata without explicit approval.

**The Apple model in one line:** a *certificate* says **who** signed; a *provisioning profile* says **what that signature may do** (which app, which devices — or any device for App Store — which entitlements). The cert's display name (`Apple Development: MARCELO CANTOS`) names the *member*; the `TeamIdentifier` (`SWA3H3N7TW`) is what attributes the build to **Squz**. They are not the same entity — a dev cert under Team Squz is still a Squz build.

**A new device needs one-time enrollment (headless).** `-allowProvisioningUpdates` reuses *already-registered* devices but will **not** enroll a brand-new UDID (`error: Device … isn't registered`). Enroll without Xcode:

```bash
# Discovers connected devices (spyder inventory, else xctrace) and registers
# their hardware UDIDs with the Developer Portal via the ASC API key.
make ge/ios-register-devices

# Or one explicit device:
make ge/ios-register-devices UDID=00008110-… NAME="iPhone 13"

# Or enroll then build in one shot:
REGISTER_DEVICES=1 make ge/ios-device
```

Requires the same ASC API key env as ship (`APP_STORE_CONNECT_API_KEY_*`, or `~/.appstoreconnect/api_key.json` — see `docs/release-setup.md`). Uses fastlane lane `register_dev_devices` (ge `fastlane/Fastfile`). Enrollment is **once per device, ever** — re-runs are add-only no-ops for known UDIDs. Use **hardware** UDIDs (`00008110-…`), not CoreDevice UUIDs from `devicectl`.

**Deployment floor is iOS 16.3** (`build_project.rb` default). Dropping to iOS 15 buys ~2–4% of old/weak/low-spend devices and costs `@available` guards around the iOS-16+ orientation-lock stack — not worth it.

**Installing to a device:** modern devices via `spyder deploy_app` (or Apple `devicectl`, iOS 17+ only); iOS ≤16 devices use go-ios's lockdown path (spyder's high-level deploy/launch/screenshot assume the iOS-17 RemoteXPC tunnel — gap tracked as spyder 🎯T78). Spyder is the usual *installer*, not a dependency of the signing/enrollment path.

### iOS orientation lock (iPadOS 26+)

**Locking iPad orientation is a TWO-knob setup, and you need both:**

1. **`Info.plist` — `UISupportedInterfaceOrientations`** narrows the *set* iOS will rotate to at launch. Narrow this to the orientations you want allowed.
2. **`SessionHostConfig.orientation` — non-zero** tells the engine to call `playerForceOrientation()`, which activates the `prefersInterfaceOrientationLocked` swizzle (Apple TN3192) and freezes the UI in whatever orientation iOS picked at launch.

`Info.plist` *alone* is **not** enough on iPadOS 26+ — the OS treats every iPad app as resizable under multitasking, so the swivel gesture would re-rotate you mid-play. The swizzle *alone* without a narrowed plist locks "whatever orientation the user happened to be holding the device in at launch," which is also rarely what you want. Ship both.

This was the takeaway of a long debugging session in v0.1.0 (see commit `e0da016`, "Revert Info.plist portrait-only experiment", for the failed plist-only attempt; and `5c2f2a5` for the swizzle that completed the picture, tested on iPadOS 26.4). Things that *also* don't work alone and have all been tried: `UIRequiresFullScreen`, `SDL_HINT_ORIENTATIONS`, `requestGeometryUpdate`, `setNeedsUpdateOfSupportedInterfaceOrientations`. The full list is in the banner comment at the top of `tools/player_orientation_ios.mm`.

**No lock: the plist decides (🎯T120).** With `SessionHostConfig.orientation = 0` a direct iOS app follows its `Info.plist` `UISupportedInterfaceOrientations` (the `~ipad` / `~iphone` variant where present): list several and UIKit rotates among them, so an iPad app listing all four free-rotates. ge sets `SDL_HINT_ORIENTATIONS` from the plist before the window opens (`playerPlistOrientationHint`, logged as `orientation: no lock; following Info.plist (…)`), because SDL otherwise infers the orientations from `SessionHostConfig.width/height` (a 1024×768 config silently locked landscape). Consumers do **not** set `SDL_HINT_ORIENTATIONS` themselves; one that does keeps its own value. Releasing a lock at run time (`Context::requestOrientation(0)`, or `LargeScreenOrientation::Free` on a large screen) also returns to the plist list. A non-zero `orientation` behaves exactly as before (both knobs above).

**Status bar (🎯T162).** A direct iOS app shows no status bar by default — no plist key, no code. `SessionHostConfig.showStatusBar = true` keeps it (the opt-out); `immersive = true` hides it regardless. The template plist also sets `UIStatusBarHidden` so the launch screen has no bar. An app that sets `UIViewControllerBasedStatusBarAppearance = NO` in its plist has taken the bar out of ge's hands (the plist's `UIStatusBarHidden` then decides). Android's bars still follow `immersive` only.

**Why three stream players (🎯T154.3).** Knob 1 is **out-of-band packaging** — it cannot be parameterized by game/engine C++ at attach time. A single "don't-care" player (all four orientations in the plist) plus SessionConfig/runtime lock is **not** enough as the sole packaging for portrait- or landscape-locked games: launch can settle in the wrong orientation class, DeviceInfo aspect disagrees with content, and the player letterboxes until (or even after) rotation. That is why the spyder repo ships **three iOS player products** with the **same code**, different plists / bundle IDs (they are built and released there, not by ge):

| Target | Bundle ID | Plist orientations | Use for |
|---|---|---|---|
| **Player** | `com.spyder.player` | all four (don't-care) | free-rotate games; diagnostic attach |
| **PlayerLand** | `com.spyder.player.land` | landscape L+R only | landscape / AnyLandscape games (e.g. TiltBuggy) |
| **PlayerPort** | `com.spyder.player.port` | portrait + upside-down only | portrait-locked games |

Build them from the spyder checkout (`player/ios`; see its README). Match the **packaging** variant to the game's orientation class; SessionConfig still supplies knob 2 over the wire.

**How games request the lock:**

- **Direct-render apps** (`DirectRenderHost`-mode, e.g. TiltBuggy): set `SessionHostConfig.orientation = wire::kOrientationPortrait` (or whichever `wire::kOrientation*` constant matches the game's intent). The engine calls `playerForceOrientation` from `DirectRenderHost::send` automatically. The orientation stub/swizzle is linked into `libge` (v0.3.0+), so apps don't need to add anything to their build. Direct apps also own their own Info.plist (same knob-1 rule).
- **Player apps** get knob 2 for free — `wire::SessionConfig.orientation` from the server triggers `playerForceOrientation()` over the wire. Knob 1 is whichever of Player / PlayerLand / PlayerPort you installed.

**Authoritative orientation locks (🎯T36, v0.31.0+).** Each `wire::kOrientation*` constant now produces a specific runtime behaviour:

| Constant | iOS effect |
|---|---|
| `kOrientationPortrait` | UI locked to Portrait (home indicator at bottom) |
| `kOrientationPortraitFlipped` | UI locked to PortraitUpsideDown |
| `kOrientationLandscape` | UI locked to LandscapeRight (SDL convention; home indicator on left) |
| `kOrientationLandscapeFlipped` | UI locked to LandscapeLeft |
| `kOrientationAnyLandscape` | UI locked at launch to whichever landscape iOS picks; user can't rotate mid-play. Use for tilt games where the player flips the device freely. |

The engine narrows supported orientations at runtime via the swizzle (knob 2). The **packaging** plist's `UISupportedInterfaceOrientations` is still the launch set (knob 1). Prefer packaging that already matches the game class so launch DeviceInfo aspect is correct; a mismatched plist logs a loud `SPDLOG_WARN` — the override may still work but you get launch flicker and often letterbox.


## Public API

- **Dropship v1** (`<ge/dropship.h>`) — optional, app-compiled signed operations and installation-bound entitlement overrides. See [docs/dropship.md](docs/dropship.md).

### Session Host

- **`ge::run(Factory, SessionHostConfig)`** (`SessionHost.h`) — Blocks until SIGINT or all sessions end. Runs the direct host (or server-mode stream under `GE_SERVER_BUILD`), sets up sokol_gfx rendering, and drives the factory callbacks. The factory receives a `ge::Context` and returns a `RunConfig`. `SessionHostConfig` controls default dimensions, headless mode, and app identity for the persistent database path. When it returns, the game is shut down and its window destroyed. **On iOS ge then ends the process** at the moment the app's `main` returns to SDL's launcher (`src/RunEnd_ios.mm` wraps `-postFinishLaunch` of both SDL launch delegates, the one place `main` is called from; `make run-end-test` fails if SDL grows another): SDL's UIKit launcher keeps a process alive after `main` returns, and a live process with no window is a black screen until the player swipes the app away. Everything `main` does on its own thread after `ge::run` completes first, nested run loops included; work only handed off (a main-queue block, another thread) is not waited for, `atexit` handlers and static destructors do not run, and the exit status is always 0. A durable save is finished before `main` returns, and also made at backgrounding, since iOS usually ends an app by suspend and kill. Any `SDL_EVENT_QUIT` reaches this, and SDL raises one for SIGTERM (`devicectl device process terminate`, spyder's app stop). Other platforms already end with `main` (`src/RunEnd_stub.cpp`).
- **`ge::renderToPng(Factory, SessionHostConfig, prepare, outPath)` / `ge::renderBatch(Factory, SessionHostConfig, items)`** (`SessionHost.h`, 🎯T124) — Headless one-shot render of a restored game State to a PNG, with no device, spyder, or window in the loop. Builds a hidden `DirectRenderHost` (`SessionHostConfig.hidden` → off-screen drawable), runs the factory once, calls `prepare()` to set up the frame's State, renders one frame through the **unchanged** `onRender` / `swapchainPass()` path (capturing the swapchain to RGBA instead of presenting), and writes the PNG via `ge::writePng`. `renderBatch` amortises host + factory across many `RenderItem{prepare, outPath}` with per-item error capture (one bad fixture doesn't sink the run) and returns the count rendered; `renderToPng` is the single-item case. The reused host is leak-free — a batch frame is byte-identical to a fresh single render of the same State. **Determinism contract:** same State + same `SessionHostConfig` size ⇒ byte-stable PNG — gate any render-liveness animation behind a flag the render path disables (`sample/tiltbuggy`'s `Renderer::setDiagnosticSpin(false)`). Consumer apps parse their own `render` verb before `ge::run`; tiltbuggy is the reference (`render --state <file|-> --out <png> [--batch <manifest>] [--isolate] [--size WxH]`, plus a `make render-test` / `make update-render-goldens` golden loop over committed `fixtures/`). `ge::writePng(path, rgba, w, h)` (`png.h`) is the standalone RGBA8 → PNG writer.
- **`ge::Context`** — Platform context passed to the factory once at session start and to `onRender` each frame. Provides `drawSafeRectInPts()` / `uiSafeRectInPts()` / `fullRectInPts()` (rect accessors in point space, 🎯T60, see `ge::Rect`), `drawSafeInsetsInPts()` / `uiSafeInsetsInPts()` (per-edge `SafeAreaInsets` in pt — 🎯T37 — reach for these only when aligning against a specific chrome edge), `deviceClass()`, `pixelsPerPt()` / `ptsPerPixel()` / `deviceUiScale()` (sizing scalars, below), `parallax()` (device-tilt parallax, see `SessionHostConfig.parallaxFactor`), and `db()` (the engine-managed sqlpipe database). The safe rect is *advisory*, not a clip region — games are free to draw anywhere on the surface but should keep the gameplay grid inside the safe rect so chrome doesn't intrude on it. Cheaply copyable (shared_ptr internals); accessors return live values that the engine updates before each callback. **🎯T60 migration**: pre-T60 `drawSafeRect()` / `uiSafeRect()` / `fullRect()` were renamed to `*InPts()` — consumers must update at compile time; no silent fallback exists.
- **Sizing scalars on `Context`** — Two distinct axes for cross-device sizing:
  - `pixelsPerPt()` / `ptsPerPixel()` — physical-size axis. 1pt is OS-calibrated (1/163" on iPhones, 1/132" on iPads, etc.) so the same pt count yields a similar physical mm at the device's typical viewing distance. iPhone @3x: 3.0; iPad @2x: 2.0; desktop: 1.0. Use for **touch targets, body text, fixed-feel chrome** — anything where the constraint is "must be at least N physical mm". Reciprocal pair.
  - `deviceUiScale()` — form-factor axis. Sublinear scale: `sqrt(short_side_mm / 65mm)` where 65mm is the iPhone-Pro-Max-class reference. 1.0 on the reference phone, ~1.55 on an 11" iPad. Use for **chrome icons, headlines, presentation art** that should *grow* on tablets without blowing up linearly. Returns 1.0 on desktop and 1.0 in wire mode if the player's `pixelRatio` is unknown.
  - Typical use: `touch_px = 44 * ctx.pixelsPerPt()` for a fixed-physical button; `gear_px = 28 * ctx.pixelsPerPt() * ctx.deviceUiScale()` for chrome that scales sublinearly with form factor.
- **System Back (`RunConfig::onBackPressed`, 🎯T44)** — **`GeActivity` is the only owner of Android's Back** (button, gesture or key; `handleBack` in `GeActivity.java`). It gives each press to exactly one taker:
  - `RunConfig::onBackPressed` (`bool()`, on the game thread, once per press) when the game sets it. Return true if the press was used (opened a pause menu, closed a dialog, went back a screen). Return false at the game's first screen; ge then leaves the game.
  - Nobody while the game is starting (until the factory returns) or shutting down: Back does nothing.
  - Otherwise ge leaves the game: the player returns to the app that opened it (else home) and the game stays as it was. This needs the activity to be the root of its own task, so keep `android:launchMode="singleInstance"` (the template has it). In a game that shares its caller's task ge closes the game instead and logs a warning, because Android cannot show the caller and keep the game.
  - **Do not read Back as an SDL key.** A game gets no `SDL_SCANCODE_AC_BACK` for it; move that code to `onBackPressed`. The one exception is a game with no `onBackPressed` that sets `SDL_HINT_ANDROID_TRAP_BACK_BUTTON`: each Back then arrives as one `SDL_SCANCODE_AC_BACK` press and release, and never leaves the game.
  - Keep `android:enableOnBackInvokedCallback="true"` in the manifest (the template has it) so Android 13 to 15 deliver Back the way 16 does. Without it, and on Android 12 and older, Back arrives as `KEYCODE_BACK`; `GeActivity` takes that before SDL's view and the result is the same. Check both with `tools/back-cell.py`.
  - iOS has no system Back, so the callback never fires there.
- **OS memory-pressure warnings (`RunConfig::onMemoryWarning`, 🎯T45)** — Fires when iOS sends `UIApplicationDidReceiveMemoryWarningNotification` (always Critical) or Android sends `onTrimMemory(level)` (mapped to `Low` / `Moderate` / `Critical` via the engine's collapse of the five Android buckets — `RUNNING_MODERATE`→Low, `RUNNING_LOW`/`UI_HIDDEN`/`BACKGROUND`/`MODERATE`→Moderate, `RUNNING_CRITICAL`/`COMPLETE`→Critical). The engine drops its own caches first; the game's response is layered on top. Recommended action: drop high-cost caches (texture mips, audio decoders, font glyph atlases) in proportion to the level. Both events fire on the game thread (the engine drains a pending atomic in `pumpEvents`, same pattern as back-press).
- **Performance metrics (`RunConfig::onMetrics` + `ge::Metrics`, 🎯T111)** — Opt-in callback for adapting the running render path to measured performance. `ge::Metrics` is an extensible bundle — `float fps` (smoothed frames/sec) first, `float frameTime` (seconds, `== 1/fps`) second; future fields (dropped frames, GPU time, render backend, resident memory) join it with default initialisers, so existing `const Metrics&` handlers keep compiling. Fires on the game thread *between frames* (after the per-frame refresh, before `onRender`) so a decision taken in the handler applies to the next frame's draw. Cadence is one knob — `SessionHostConfig.metricsReportThreshold` (relative fraction, default `0.1`): fire when smoothed fps deviates from the last *reported* value by ≥ the threshold; `0` ⇒ every frame; a baseline report fires on the first valid reading (gating against the last *reported* value, not the last frame, means no chatter at a boundary). The metric is an EMA of the run-loop `dt` — the same value the debug overlay's FPS readout shows — so it reads validly on desktop / wire / iOS / Android alike, `0` only before the first timed frame. **ge reports, the app decides:** the engine never steps quality, shows UI, or disables a visual; the consumer owns the decision *and the hysteresis*. The correct sticky pattern is a two-threshold band — drop at a low fps, restore only above a *higher* fps, and remember you simplified — so a recovery caused by simplifying doesn't snap back to the expensive path. For passive display only, `Context::fps()` / `Context::frameTime()` poll the same EMA (e.g. a HUD counter); don't drive adaptation off a polled read inside `onRender` — that stateless `if (fps < x) simplify()` is exactly the snap-back antipattern the callback exists to avoid.
- **Render-on-demand (`Context::setContinuousRendering` / `requestRedraw`, 🎯T132)** — Opt-in; ge renders every frame by default. `ctx.setContinuousRendering(false)` tells the run loop to stop drawing a *static* screen: it renders only when input arrives or `requestRedraw()` is called, and idles (blocks on `SDL_WaitEventTimeout` at ~0% CPU, never busy-spins) in between — so a still menu / level-picker costs ~no GPU / present / battery. The first input event resumes rendering on the next frame (no dropped interaction); `requestRedraw()` is thread-safe — call it from a timer / async / IAP callback to wake the idle loop and draw one frame. Both are `const` (they mutate shared per-session state), so they work on the `const Context&` `onRender` / `onEvent` receive. The consumer owns the policy of *when* the screen is static (a dirty flag, box2d body-sleep, etc.). Direct-mode (desktop / iOS / Android) only — the brokered/streaming path is unaffected (🎯T34). Backward compatible: never call it and every frame renders exactly as before. A continuous sensor stream (accelerometer / gyro, 🎯T134) does **not** force a redraw on a static screen — it isn't discrete input, and on a physical device an always-on accelerometer would otherwise render every sample; if you want sensor-driven redraws in on-demand mode, call `requestRedraw()` from `onEvent`.
- **Render-on-demand convenience layer (🎯T131)** — built on T132 so ge *assembles* the "render this frame?" decision and the app writes little-to-no on/off logic. One redraw bit, two ways to raise it: `requestRedraw()` (the *edge* — discrete transitions; any number of calls per frame from any thread coalesce to one wake + one frame, no central collector) and **`Context::addRenderTrigger(pred)`** (the *level* — a predicate ge polls each frame; the loop renders while any trigger is true and idles when all are false, drawing the settling frame on the way down). Built-ins so the common sources cost ~no code: **`ge::box2d::renderWhileAwake(ctx, world)`** (`<ge/box2d_render.h>`, 🎯T131.2 — render while the b2 world has an awake body; island-sleep is velocity-thresholded, hence noise-immune), and ge's interactors self-invalidate — **`ge::Button` / `ButtonGroup` / `LongPressWatcher` / `GlobeController` gained an `onRedraw` sink** (🎯T131.3) fired on visible-state transitions (edge) or while active (level — a long-press timer, globe inertia), so wiring `widget.onRedraw = [ctx]{ ctx.requestRedraw(); }` once gives correct on-demand feedback with zero render-control code; raw `DampedValue` / `DampedRotation` expose `isMoving()` for a one-line `addRenderTrigger`. **`Context::renderWhenStateChanges(genFn)`** (🎯T131.4) is the zero-bookkeeping tier for discrete-state screens (menus): provide an O(1) generation counter that changes when render-relevant State changes (the `tweak::generation()` pattern), ge renders only on a change and idles when stable — render must be a pure function of State with no ambient time (the 🎯T124 contract); incidental fields (timestamps) must be excluded or it never idles. **`Context::framesPresented()`** (🎯T131.5) is the monotonic present counter — flat ⇒ idle, advancing ⇒ rendering — the ground-truth that presents fell to ~0/sec (onMetrics / `fps()` go *stale*, not zero, when idle). `sample/tiltbuggy` demonstrates it end-to-end under `RENDER_ON_DEMAND=1` (box2d-awake trigger; held still → buggy sleeps → idles at 0% CPU; a tilt wakes it via `Scene::wakeBuggy` + `requestRedraw`); `tools/render-on-demand-check.sh` is the desktop idle check (device arms via spyder `app_perf_get frames_presented`). Brokered streaming quiet-when-static is emergent (the detection is server-side) and gated on 🎯T34, not built here.
- **Device-tilt parallax (`parallax()` + `SessionHostConfig.parallaxFactor`, 🎯T9)** — Reproduces the Apple Spatial Scenes effect: subtle device tilt drives a parallax offset that the game applies to its scene. Set `SessionHostConfig.parallaxFactor` > 0 to opt in (the same float controls both opt-in and sensitivity, scaling the engine's screen-XY delta before exposure). The engine maintains a 1.0 s EMA baseline so sustained tilts settle to the new neutral; `Context::parallax()` returns the recent delta as `la::float2{rotX, rotY}` in radians, suitable for `cameraOffset += ctx.parallax() * depth;` or feeding a small rotation matrix. Sensor source: iOS `CMMotionManager.deviceMotion.attitude` (sensor-fused, captures vertical-axis twist that gravity alone misses); Android `Sensor.TYPE_GAME_ROTATION_VECTOR` via JNI to the activity's `getAttitude()` (gyro+accel, no magnetometer — the EMA absorbs whatever heading reference Android picks). Desktop is a no-op (returns `{0, 0}`). **Stream mode (🎯T219.1):** the glass samples the same attitude source and sends it as SP2Q `MotionSample` (with its live display orientation) at `SessionHostConfig.motionHz` (0 = 60 Hz); the server runs the identical filter (`src/render/ParallaxFilter.h`) over it, so `Context::parallax()` matches what a direct host on the glass would compute. `parallaxFactor > 0` adds `wire::kSensorAttitude` to the `SessionConfig` the glass receives.
- **Gyroscope (`wire::kSensorGyroscope`, 🎯T219.1)** — Add it to `SessionHostConfig.sensors` to receive rotation rate (rad/s, screen frame) as `SDL_EVENT_SENSOR_UPDATE`. Tell it from the accelerometer with `ge::sensorEventType(e) == SDL_SENSOR_GYRO` (`<ge/SensorEvent.h>`) — not `SDL_GetSensorTypeForID`, which cannot resolve a streamed sample's sensor id. Direct mode opens the device's SDL gyro; a stream server gets the glass's gyro over SP2Q (`<ge/MotionStream.h>`), framed by the glass's orientation and tagged `ge::kStreamGyroWhich`. Games that never ask for it see only the accelerometer, as before.
- **`ge::Rect`** — `{ x, y, w, h }` float rectangle. Returned by `Context::drawSafeRectInPts()`, `Context::uiSafeRectInPts()`, and `Context::fullRectInPts()` (all in point space per 🎯T60; +y points down per SDL screen-coord convention). The Rect type is **direction-agnostic** (caller decides what +y means) and **sign-honest** (methods compute their formulas as written; signed-area rects produce well-defined non-conventional results rather than asserting). Corner accessors are direction-agnostic: `x0y0()`, `x1y0()`, `x0y1()`, `x1y1()` — first index is position along x (0 = origin, 1 = far), second along y.
  - **Constructors:**
    - `Rect{x, y, w, h}` — 4 floats directly.
    - `Rect{{.origin = {1, 2}, .size = {3, 4}}}` — `OriginSize` tagged ctor.
    - `Rect{{.a = {1, 2}, .b = {5, 6}}}` — `Corners` tagged ctor (sign-preserving; `Rect{Corners{a, b}}.normalized()` is the order-independent bbox of two points).
    - Designated init disambiguates the two tagged forms — `Rect{{1, 2}, {3, 4}}` is a deliberate compile error.
  - **Math** (v0.8.0+): `size()`, `halfExtents()`, `center()`, `area()` (signed `w * h`), `aspect()`, `empty()` (true iff `w == 0 || h == 0`; signed-area rects are *not* empty), contextual-`bool` (`if (r) ...` = non-empty) and `operator!()`, `contains(point)` (half-open `[x,x+w) × [y,y+h)`), `contains(other)`, `intersects(other)`, `intersect(other)`, `bbox(other)`, `translated(la::float2)`, `withOrigin(la::float2)` / `withSize(la::float2)`, `adjusted(Rect)` (component-wise add of all four fields — composes with the `Corners` ctor to express inset/outset/per-edge mutate as `r.adjusted({{.a = {l, t}, .b = {-r, -b}}})`), `scaled(ScalingVec)` / `scaled(ScalingScalar)` (pivot scaling around a normalized rect-local center, default `{0.5, 0.5}`), `normalized()` (positive-w/h form of a possibly-signed rect; preserves the region), `operator*(float)` / `operator/(float)`, `operator==/!=`, `Rect::centered(c, sz)`, `fitInside(la::float2 content)` (CSS `object-fit: contain` — largest sub-rect of `*this` with content's aspect ratio, centered; letterboxes / pillarboxes), `fillInside(la::float2 content)` (CSS `object-fit: cover` — smallest rect with content's aspect that covers `*this`, centered; overflows on the non-binding axis). Half-open hit-test matches point coords. There is **no `inset` / `outset` family of methods** — `adjusted + Corners` is the unified primitive, and `Context::drawSafeRectInPts` / `uiSafeRectInPts` use it internally to apply `SafeAreaInsets`.
- **linalg aliases in `ge::la`** — `ge/Linalg.h` re-exports the full `linalg::aliases` set into `ge::la` and is included by every public ge header, so games can write `ge::la::float2` / `ge::la::float4x4` / `ge::la::int3` no matter which ge header they pulled in. The sub-namespace is deliberate: keeps linalg's 96 aliases out of `ge::`'s autocomplete and preserves a clean visual marker at use sites that the type came from linalg, not ge proper. `using namespace ge::la;` brings the short forms in unqualified for game code that wants them.
- **`ge::ortho`** (🎯T54) — 2D projection builders. `ge::ortho::letterbox(content, screen)` returns a `float4x4` that maps content-space onto clip space, preserving content's aspect ratio (the dominant axis fills the screen; the opposite axis is *extended* so content drawn outside the nominal `(0..content)` rect lands in the letterbox/pillarbox bars — useful for backdrop bleed). `pixelOrtho(w, h)` is the no-aspect variant: `(0..w, 0..h)` directly to clip space, top-left origin / +Y down. `screenToContent(screenPt, content, screen)` is the inverse of `letterbox` for hit-testing under a letterboxed projection.
- **`ge::gesture`** (🎯T55) — Pure-math swipe predicates. `isHorizontalSwipe(dx, dy, threshold, dominanceRatio = 1.5f)` returns true iff `|dx| > threshold` AND `|dx| > |dy| * dominanceRatio`. `isVerticalSwipe` is the axis-swapped sibling. No platform / SDL deps; consumer accumulates per-frame deltas and decides routing.
- **`ge::layout`** (🎯T58) — Grid-row and grid-column position helpers. `gridY(rowIdx, rowH, gap, topMargin)` and `gridX(colIdx, colW, gap, leftMargin)` return positions for fixed-row stacks; both honor negative indices.
- **`ge::Button` and `ge::ButtonGroup`** (`<ge/button.h>`) — Standard touch/click button interactor with iOS-style press semantics: tap down inside highlights, drag outside un-highlights, drag back in re-highlights, release inside fires, release outside doesn't. `Button` is rendering-agnostic — consumer supplies a `hitTest` predicate (`ge::rectHitTest(rect)` for the common case, or a lambda wrapping `lunasvg::Document::elementFromPoint`, or anything else) and queries `highlighted()` from the render loop (or wires `onHighlightChange` for one-shot side effects). `tracking()` reports whether a press is in flight. `ButtonGroup` borrows a `vector<Button*>` and routes `PointerEvent`s through them with single-button-lock semantics: once a button starts tracking, all subsequent events for any finger are claimed by the group until that button returns to idle. `ge::PointerEvent` is the engine's pre-converted pointer event (`{kind, pos, id}`); SDL → PointerEvent conversion is done by `ge::input::fromSdl` (see next).
- **`ge::input::sdlPointerEventConverter(const Context&)`** + **`ge::input::fromSdl(const SDL_Event&, la::float2)`** (🎯T59, 🎯T60, `<ge/sdl_input.h>`) — Convert SDL pointer events to `ge::PointerEvent` in **point space** (🎯T60). The primary surface is `sdlPointerEventConverter(ctx)` — returns a callable bound to `ctx` that reads `ctx.fullRectInPts().size()` per call so surface-size changes (resize, orientation) are picked up automatically. `fromSdl` is the underlying free function (used by tests and callers without a Context); its second arg is `surfaceSizePts`. Returns `std::optional` — `nullopt` for non-pointer events, touch-generated mouse events (`SDL_TOUCH_MOUSEID`) and mouse-generated fingers (`SDL_MOUSE_TOUCHID`). The host converts Android mouse pixels to points before dispatch, so mouse coordinates are already in point space; touch coords are denormalized against `surfaceSizePts`. Mouse synthesizes a single virtual finger ID (`ge::kMouseId`); touch propagates `SDL_TouchFingerEvent::fingerID` verbatim. Consumers wiring `ge::Button` / `ge::ButtonGroup` use this once at their dispatch site instead of rewriting the SDL boilerplate.
- **`ge::LongPressWatcher`** (🎯T65.6, `<ge/long_press.h>`) — Long-press gesture detector for "secret" / debug triggers (e.g. a long-press in the top-right corner reveals the IAP debug panel). Rect-region + threshold + onFire callback. `handleEvent(PointerEvent)` from the dispatch site, `update(dt)` each frame; fires exactly once per held press after `thresholdSec`. Single-touch by design (mirrors `ge::Button`). Re-press after fire fires again on the next threshold crossing. Drift-out cancels without firing — the discipline is "hold still", not "drift in". Wiring for the IAP debug panel is a few lines in the consumer's `#ifndef NDEBUG` block: instantiate watcher + `ge::iap::DebugPanel`, route pointer events through both, render the panel's `rows()` with the game's own UI primitives.
- **`ge::SafeAreaInsets`** — Direction-agnostic per-edge insets (`y0`, `y1`, `x0`, `x1`, in **point space** after 🎯T60) describing the device chrome (camera notch, Dynamic Island, system gestures, home indicator). In ge's SDL screen-coord (y-down), `y0` = top, `y1` = bottom, `x0` = left, `x1` = right. Most games consume `Context::drawSafeRectInPts()` / `uiSafeRectInPts()` instead — the rect API is the natural shape. Reach for `Context::drawSafeInsetsInPts()` / `uiSafeInsetsInPts()` (🎯T37 + 🎯T60) only when the task is "align flush with a specific chrome edge". All four edges are 0 on platforms with no safe-area concept (desktop) and on wire-mode sessions until the player→server safe-area plumbing lands (🎯T37 follow-up). On iOS / Android, populated from `SDL_GetWindowSafeArea` in `DirectRenderHost` (SDL returns pts; no conversion needed).
- **`ge::RunConfig`** — Render loop callbacks: `onUpdate(dt)`, `onRender(const Context&)`, `onEvent(SDL_Event)`, `onShutdown()`.
- **`ge::Factory`** — `std::function<RunConfig(Context)>`.

### High refresh rate during press (🎯T63)

`DirectRenderHost` automatically requests the display's maximum refresh rate whenever a touch or mouse-button press is in flight, and releases it when all presses end. This keeps ProMotion / VRR displays (iPad mini A17 Pro, etc.) in their high-refresh state so button-highlight feedback appears within ≤1 vsync of the Down event — not after a slow-to-recover 60 Hz cycle.

**Mechanism:** `DirectRenderHost` holds one `ge::RefreshRateBoost` (internal, `include/ge/RefreshRateBoost.h`). The counter increments on every `SDL_EVENT_FINGER_DOWN` / `SDL_EVENT_MOUSE_BUTTON_DOWN` and decrements on Up / Cancel. SDL_TOUCH_MOUSEID synthetic mouse events are excluded (they duplicate finger events). On background transition (focus lost / hidden / minimized) the counter is drained to zero.

**Platform details:**
- **iOS/iPadOS** — a `CADisplayLink` with `preferredFrameRateRange(min=80, max=device_max, preferred=device_max)` is added to the run loop on 0→1 and invalidated on 1→0. CADisplayLink's presence alone is enough to hold the display at high refresh; its callback is a no-op. API-guarded: `preferredFrameRateRange` requires iOS 15+; falls back to `preferredFramesPerSecond` on older OS.
- **Android** — calls `GeActivity.setFrameRateBoost(bool)` via JNI, which uses `Surface.setFrameRate(maxFps, FRAME_RATE_COMPATIBILITY_DEFAULT)` on API 30+; no-op on older devices.
- **macOS / desktop** — no-op. Desktop displays don't VRR-throttle on idle.

Consumer apps require no code changes — the boost is entirely engine-internal.

### Rendering

- **`ge::Pass`** (`Pass.h`, 🎯T101) — move-only RAII render pass. `Context::swapchainPass()` returns this frame's swapchain pass — its ctor acquires the drawable + opens the pass, its destructor ends the pass + commits + presents; call it once at the top of `onRender` before any draws and hold it for the frame. `ge::offscreenPass(const sg_pass&)` wraps an offscreen render-to-texture pass the same way (open it *before* the swapchain pass). Exactly one swapchain pass per frame. The old loop-driven `beginFrame`/`endFrame` bracket is gone: the host now exposes a per-frame `refreshFrame` (Context update, no pass) and the consumer owns the pass via `swapchainPass()`. **Migration:** every consumer adds `auto p = c.swapchainPass();` at the top of `onRender`. The server-mode host (`ServerSession`) opens the same `swapchainPass()` path under a hidden window.

### Android renderer backend: Vulkan with GLES fallback (🎯T107)

On Android, ge selects **Vulkan or GLES3 at runtime**, per device. Full reference: [`docs/android-renderer-backend.md`](docs/android-renderer-backend.md).

- **Why two backends.** sokol_gfx picks its backend at *compile time* (`SOKOL_VULKAN` xor `SOKOL_GLES3`), so the two implementations can't share one library. Vulkan is preferred where the device clears sokol's capability bar; GLES3 is the universal fallback (every Android GPU runs it).
- **Plugin/dispatch architecture.** `libge.a` carries a generated **dispatch shim** (`tools/sokol-dispatch/`): each of the 150 `sg_*` is a forwarder through `g_ge_sg_api`. Each backend is its own `.so` — `libgesokol-gles.so` / `libgesokol-vk.so` — built from `src/render/SokolBackend{GLES,VK}_android.c` with `SOKOL_IMPL` + `-fvisibility=hidden`, exporting one symbol `ge_sokol_bind_<backend>()` that *returns* its `sg_*` table. Both `.so` are linked into `libmain.so`; `SokolContext_android` binds exactly one. **App code is unchanged and backend-agnostic** (call sites stay `sg_*`; the asymmetry is link-time symbol resolution). Apple keeps `SOKOL_IMPL` inline (single Metal backend, no dispatch).
- **Selection.** `SokolContext_android`'s ctor runs `ge_vk_probe` (`tools/vkprobe/ge_vkprobe.c` — instance ≥1.1, device ≥1.3, `VK_EXT_descriptor_buffer` + `descriptorBuffer`/`bufferDeviceAddress`/`dynamicRendering`/`synchronization2`, graphics+present queue) and binds Vulkan, or falls back to GLES3 (probe REJECT, or any VK bring-up failure). Decision + reason logged at startup.
- **VK glue lives in libge** (`SokolContext_android.cpp`, `VkM`): instance/device/swapchain/acquire/present + `vkCmdCopyImageToBuffer` screenshot readback — all Vulkan **1.0 core + KHR** (exported by the API-26 `libvulkan.so` stub, so libge links them directly). The `.so`'s sokol IMPL needs 1.1/1.2/1.3 core, resolved at runtime via a volk-style loader (`src/render/ge_vk_loader.h`, `dlopen(libvulkan.so)` + `vkGetInstanceProcAddr`), so the `.so` has no hard libvulkan link.
- **Shaders.** `GE_SHDC_LANGS` (in `Module.mk`, `tools/prebuild.sh`, and the consumer `CMakeLists.txt.in`) **must include `spirv_vk`** — without it `*_shader_desc(sg_query_backend())` returns NULL on a Vulkan device and `sg_make_shader` aborts.
- **Vendored sokol patch.** `sokol_gfx.h`'s `_sg_vk_init_caps` casts `maxPerStageDescriptor*` (often `0xFFFFFFFF`) to `int` → `-1`, breaking all shader validation. ge patches it to min-in-`uint32`-then-cast. **Re-apply on any sokol bump** (search `🎯T107 ge patch`); TODO upstream.
- **Validated** on Adreno 830 (the device a prior *bgfx* Vulkan experiment crashed — sokol's command pattern does **not** reproduce that driver bug; see `docs/papers/adreno-830-bgfx-vulkan-crash.md`, now historical), Xclipse 940, Tensor G2 (all Vulkan), and Mali fallbacks (GLES).

### Sprites, transforms, and SVG (🎯T42, 🎯T47, 🎯T48, 🎯T49, 🎯T50, 🎯T51)

ge has a small, unified surface for "rasterize/load → texture → draw". One `Sprite` struct, one transform primitive (`ge::frame(Rect)`), four rasterization sources.

#### `Sprite` and `ge::frame` — the universal pair

- **`ge::Sprite`** (`<ge/sprite.h>`) — `{ sg_image tex; sg_view view; int width, height; }`, **move-only and owning (🎯T135)**: the destructor frees `tex` + `view`, and move-assignment frees the slot's previous resources before adopting the new ones — so re-rasterizing a slot (`m->badge = rasterizeSvg(...)`) releases the old image/view instead of orphaning them into sokol's small pools (image 128 / view 256). An orphan-per-reassign is what eventually exhausted the pool and aborted in `sg_make_view` — multimaze2's tap-correlated iPhone-13 SIGABRT. Copying is **deleted** (prevents a double-free of the shared handles); pass by `const&` (`draw` / `SpriteBatch::addSprite` do) and `std::move` to transfer ownership. Release is guarded on `sg_isvalid()`, so a Sprite outliving the sokol context (post-`sg_shutdown`, or a headless unit test) is a safe no-op. The output of every "X to texture" factory in ge: SVG (one-shot or live document), PNG, text, anything else. Sprite's model space is the unit square `(0..1, 0..1)` with the source image filling it (u=v=0 at top-left, u=v=1 at bottom-right).
- **`Sprite::draw(mvp)`** — submits a unit-square quad covering the sprite. `mvp` is the model-view-projection matrix (unit square → clip space, e.g. `la::mul(worldToClip, ge::frame(rect))`). Premultiplied-alpha blend is baked into the pipeline. The frame's `ge::Pass` (🎯T101) must already be open; the draw submits into the active sokol pass. Compose with linalg rotation / scaling matrices for non-axis-aligned placement.
- **`ge::frame(Rect)`** (`<ge/transform.h>`) — returns a `la::float4x4` that maps the unit-square local space to the rect in parent space. Origin in the translation column, `Rect.w` / `Rect.h` as the x / y basis. **Negative `h` flips the y basis** — that is how a y-up parent space tells `frame` to put unit y=0 at the top. No separate y-up / y-down API.
- **`ge::frameCentered(center, size)`** / **`ge::frameRotated(center, size, angle)`** (🎯T56, `<ge/transform.h>`) — sister builders parameterised by center + size. `frameCentered` is `constexpr` and matches `frame(Rect::centered(c, s))`. `frameRotated` adds a rotation by `angle` radians around `center` (positive = standard 2D-math CCW; CW on-screen with top-left origin); non-`constexpr` because `std::sin/cos` aren't `constexpr` until C++26 — same caveat as `DampedRotation::matrix()`.
- **Rect-to-rect mapping** is just composition — `la::mul(frame(b), la::inverse(frame(a)))`. Use `la::mul`, not `operator*`; linalg deprecates the latter for matrices.
- **Hit testing** falls out of inversion — apply `la::inverse(modelToWorld)` to a parent-space point to get unit-square coords, then scale by `sprite.width` / `sprite.height` to get source-image pixel coords (e.g. for `lunasvg::Document::elementFromPoint`).

#### Sources of a `Sprite`

- **`ge::rasterizeSvg(svg, w, h)`** (`<ge/svg.h>`) — rasterize an SVG string via lunasvg.
- **`ge::rasterizeSvgToPixels(svg, w, h)`** (`<ge/svg.h>`) — same but returns CPU-side `SvgPixels { rgba, width, height }` (premul RGBA8). Useful for unit tests and offline image processing.
- **`ge::renderSvgDocument(lunasvg::Document& doc, w, h)`** (`<ge/svg.h>`) — render an existing `lunasvg::Document` into a Sprite. For the **interactive flow**: hold the Document alive, mutate via lunasvg's API (`applyStyleSheet`, `getElementById`, `setAttribute`, `elementFromPoint`, `querySelectorAll`, …), call this to re-rasterize after state changes. `<ge/svg.h>` re-exports `<lunasvg.h>` so consumers get the full lunasvg surface via the same include.
- **`ge::loadImage(path)`** (`<ge/png.h>`) — load PNG / JPEG / BMP / etc. via SDL3_image. Path resolved via `ge::resource` (iOS bundle / Android APK / desktop fs). Premultiplies alpha before upload.
- **`ge::imageFromSurface(SDL_Surface*)`** (🎯T57, `<ge/png.h>`) — same post-load path as `loadImage` but starts from an in-memory `SDL_Surface*`. Useful for surfaces that don't come from a file (procedural bitmaps, in-process SVG rasterization output, asset data fetched over the wire). *Takes ownership* of the surface — destroys it before returning. `nullptr` input is safe (returns null `Sprite`).
- **`ge::rasterizeText(text, font, sizePt, color)`** (`<ge/text.h>`) — single-line text via FreeType. `font` is a `FontRef` from `ge::resolveFont`. Premul output. Single line / no wrapping today.

ge ships [lunasvg](https://github.com/sammycage/lunasvg) (with its bundled plutovg) as the canonical SVG rasterizer. SDL_image's built-in nanosvg path can't render text or `clipPath`; ge bypasses it. See [NOTICES.md](NOTICES.md) for the license chain (lunasvg + plutovg + FreeType-derived raster code + stb_*).

**Lunasvg features supported:** path, rect, circle, ellipse, polygon, polyline; fills (solid, linearGradient, radialGradient, pattern); strokes; clipPath; mask; gradients; opacity; nested groups; transforms; `<text>` (basic); CSS via `applyStyleSheet`; CSS selectors via `querySelectorAll`; hit testing via `elementFromPoint`. **Not** a SVG 2 / animation engine — no SMIL, no scripting.

#### `ge::SpriteBatch` — batched draws

`<ge/sprite.h>` also provides `ge::SpriteBatch` for high-volume sprite rendering. `addSprite(modelToWorld, sprite, color)` queues a quad with the matrix applied to the unit-square corners on the CPU; `submit(view)` flushes runs of same-texture sprites in one draw call per (texture, view) pair. Premultiplied-alpha blend by default; override via `setBlendState`. UV sub-rect overload supports atlasing.

#### `ge::drawSolid` — solid-color mesh fill

`<ge/solid.h>` draws an **indexed** triangle mesh with a flat unlit colour: MVP × `float3` position in the vertex stage, constant premultiplied colour in the fragment stage. No textures, lighting, or normals. The only caller is yourworld2's carousel silhouettes. The landed pipeline is fixed at a **20-byte stride** (`ge::MeshVertex`), uint16 indices, and three cull pipelines; `src/solid.cpp` ignores a different `vertex_stride` after a warning. That is not a general material-on-mesh surface — see [`docs/api-audit-2026-12.md`](docs/api-audit-2026-12.md). Colour is straight-alpha `ge::Color` (premultiplied in the draw path). Cull mode selectable (`BACK` / `FRONT` / `NONE`).

#### Patterns

**Static SVG sprite (e.g. tiltbuggy's icy pond):**

```cpp
// Init:
auto pondSvg = R"SVG(<svg xmlns="..." width="384" height="256">…</svg>)SVG";
ge::Sprite pond = ge::rasterizeSvg(pondSvg, 384, 256);

// Per frame, in y-up world:
auto p = c.swapchainPass();  // open at top of onRender
const auto m = ge::frame(ge::Rect{
    -0.24f, +0.45f,   // x = left, y = top in y-up (larger y)
     0.48f, -0.20f,   // w positive, h NEGATIVE for y-up
});
pond.draw(la::mul(worldToClip, m));   // mvp = the game's world-to-clip ∘ model

// Shutdown:
if (pond.tex.id != SG_INVALID_ID) sg_destroy_image(pond.tex);
```

**Interactive SVG panel (CSS + hit testing):**

```cpp
auto doc = lunasvg::Document::loadFromData(svgBytes);
doc->applyStyleSheet("button.active { fill: #FFA000 }");
auto sprite = ge::renderSvgDocument(*doc, 1024, 256);

// Per frame: auto p = c.swapchainPass(); sprite.draw(la::mul(worldToClip, panelModelToWorld)); as above.

// On tap (parent-space coords → unit-square via inverse, then to image pixels):
const auto inv     = la::inverse(panelModelToWorld);
const auto unit    = la::mul(inv, la::float4{tap.x, tap.y, 0, 1});
auto el = doc->elementFromPoint(unit.x * sprite.width,
                                unit.y * sprite.height);
if (el && el.getAttribute("id") == "btn-play") { /* … */ }

// On state change:
doc->getElementById("btn-play").setAttribute("class", "active");
if (sprite.tex.id != SG_INVALID_ID) sg_destroy_image(sprite.tex);
sprite = ge::renderSvgDocument(*doc, 1024, 256);
```

**SVG `<text>` and fonts** — SVGs that use `<text>` need fonts registered with lunasvg's font cache. ge handles this in two layers:

- **Lazy default registration.** On the first `rasterizeSvg*` / `renderSvgDocument` call, ge calls `ge::resolveFont("system:sans-serif")` / `serif` / `monospace` (regular and bold each) and feeds the paths to lunasvg.
- **App overrides** — call `ge::registerSvgFontFace(family, bold, italic, FontRef)` before the first rasterize, or alongside it. The path most polished games take — ship your own face, point `<text font-family="...">` at it, render. ge does NOT bundle a default TTF (no asset bloat; no engine-imposed typography).

**Apple TTC limitation** — Apple's first-party fonts (SF Pro, Helvetica, HelveticaNeue) ship as `.ttc` collections; lunasvg's public C API drops the TTC face index, so requesting bold on an Apple system font yields synthetic **faux-bold** rather than the designed Bold cut. Custom fonts (separate `.ttf` per weight) and non-Apple platforms are unaffected. Dev-time only; ship custom fonts for production typography. Upgrade path if it bites: 5-line patch to lunasvg's wrapper to thread the ttcindex through to plutovg's existing `plutovg_font_face_load_from_file(path, ttcindex)`.

### Gesture hints (🎯T170)

Hand-gesture hint animations as a service: ge owns the skeletal dynamics
(timing, easing, choreography, event tags) and ships a default renderer;
games put their own "meat on the bones" or take the default hand.

- **`ge::hint::Player`** (`<ge/hint.h>`) — the rendering-agnostic core. A
  gesture `Kind` (Tap, DoubleTap, LongPress, Swipe, Drag, PinchZoom,
  PinchRotate) + `Params{from, to, loop, speed, loopGap}` compiles to a
  keyframed `Clip`; `update(dt)` advances it and `pointers()` exposes
  per-frame `PointerState{pos, contact, press, opacity}` in **unit gesture
  space** (0..1 square, y-down — the consumer maps it onto any screen rect).
  Trajectory is a runtime parameter, never baked: a swipe hint runs from
  *this* card to *that* slot. Motion is interpolated continuously, so a
  ProMotion display gets 120 Hz motion from the same clip.
- **Event tags** — `onTag` fires `hint::tag::contact / release / apex /
  holdStart / pinchStart / pinchEnd` at exact timeline moments, *after*
  pointer states refresh — so a `contact` handler reading `pointers()` sees
  the touch at its position and can spawn the game's own ripple/flash. Tag
  order and timing are locked by unit tests (`src/hint_test.cpp`).
- **`ge::hint::drawHand(ctx, player, areaPts)`** (`<ge/hint_hand.h>`) — the
  default renderer: a white-fill / black-outline / sticker-halo cartoon hand
  re-derived from the skeleton every frame as an SDF capsule union in a
  fragment shader (`src/render/shaders/ge_hint.glsl`). Fingers blend
  smoothly into the palm (smooth-min); interior finger-separator strokes
  fade with depth into the palm field ("lines that stop short"); fingertip
  squashes on contact; fwidth AA at any scale. No textures, no atlas, no
  cooked assets. Two pointers ⇒ a pinch hand (index + thumb) that rotates
  with the pointer pair. Look knobs are Tweaks under `hint.*`
  (`hand_size_pt`, `smooth_k`, `outline_w`, `halo_w`, `stroke_w`,
  `stroke_fade`, `hover_scale`).
- **Two consumption tiers**, both demonstrated in `sample/tiltbuggy`:
  `HINT=<kind>` (tap, double-tap, long-press, swipe, drag, pinch-zoom,
  pinch-rotate) loops the default hand over the playfield; add
  `HINT_STYLE=ring` for the data-only tier (the app draws pointer dots +
  tag-triggered ripples with its own SpriteBatch art — no ge hand).
- **Input driving (🎯T177, strictly opt-in)** — `ge::hint::InputDriver`
  (`<ge/hint_input.h>`) is a second consumer of the same timeline: it
  diffs pointer states into synthetic SDL finger events (down/motion/up,
  pinch = two fingers) through the app's normal event path, so a demo
  exercises production input handling with zero correlation code and no
  drift from the drawn gesture. Synthetic events carry
  `kSyntheticTouchId` + reserved finger ids (`isSyntheticFinger`) so
  games can filter consequences. Presentation NEVER implies driving —
  attach a driver only when the demo's effects are acceptable/revertible
  (tag-orchestrated snapshot-at-contact / restore-after-release);
  `cancel()` lifts held fingers on interruption. tiltbuggy demo:
  `HINT=tap HINT_DRIVE=1` presses the real title-reset Button each loop.
  The scenario layer above (steps, anchors, verdicts, interruption
  policy) is 🎯T178.
- **Render-on-demand**: gate redraws on `player.active()` (tiltbuggy wires
  `ctx.addRenderTrigger`); `drawHand` draws nothing while fully faded
  (loop gap), and a finished non-looping player reports `active() == false`.
- **Goldens**: `sample/tiltbuggy/fixtures/hint-*.json` seek a non-looping
  player to a fixed time via the 🎯T124 headless path; `make render-test`
  enforces the committed look in CI.
- **🎯T170.1 (future)**: the track payload is deliberately extensible so a
  device-pose track (tilt-the-phone hints) joins the same timeline/tag
  machinery without an API break.

### Foldables (🎯T227)

ge reports, the game decides. Full platform findings (what Android and iOS
allow, what was observed on the Pixel Fold AVD and the iPhone Duo simulator,
what is untested): [`docs/foldables.md`](docs/foldables.md).

- **`RunConfig::onLayoutChange(const Context&, LayoutChange)`** — the layout
  pass. Fires on the game thread before `onRender` whenever surface size,
  display size, safe insets, `deviceClass`, `pixelsPerPt`, orientation or the
  fold changed, and once at start (`LayoutChange::Initial`); the bits say
  what. Recompute layout here and keep `onRender` a pure draw. Fold / unfold,
  rotation, multi-window and a glass resize under stream all arrive here.
  `Context::layoutGeneration()` advances with each pass.
- **`Context::orientation()`** (`ScreenOrientation`), **`Context::fold()`**
  (`Fold{state, vertical, separating, angleDeg, boundsInPts}` — the crease in
  surface points; `FoldState::None` on non-foldables, cover screens and
  stream), **`Context::displaySizeInPts()`** (the screen; larger than the
  surface means multi-window or letterboxing).
- **`deviceClass()` follows the screen:** Tablet when the platform says so or
  the screen's short side is ≥ 600 pt, so a foldable's inner screen is a
  Tablet and its cover screen a Phone, letterboxed or not.
- **`Context::requestOrientation(wire::kOrientation*)`** changes the lock at
  run time (0 releases). **`SessionHostConfig.largeScreenOrientation`** is
  the declarative default: `Lock` (keep the lock everywhere), `Free` (lock
  on phone-sized screens only) or `Rotate` (below).
- **Rotated presentation (🎯T231, `LargeScreenOrientation::Rotate`):** a game
  that keeps one aspect is never shown in the other. When the surface comes
  out against the lock by `rotateMinAspect` (default 1.25; the Pixel Fold's
  1.2 stays unrotated, the TriFold and iPhone Duo rotate), ge renders the
  frame offscreen and draws it turned a quarter, bottom on the edge gravity
  points to. The game sees the frame everywhere: Context, events, sensors,
  parallax, and raw SDL geometry calls (`ge/present_sdl_redirect.h`, force-
  included into game code; ge's own sources build with
  `-DGE_BUILDING_ENGINE`). `Context::presentRotation()` and
  `LayoutChange::Presentation` report it; `ge/presentation.h` and
  `(SDL_Name)(…)` reach the physical window. App-channel screenshots and
  injected fingers are in the frame. Android holds a large screen in the
  shape it has (`USER_LANDSCAPE` / `USER_PORTRAIT`, re-asked if a frame comes
  out letterboxed) so the player can turn the device; iOS keeps the lock.
  System UI and device screenshots stay physical. Android sensor data is
  framed by the display's raw rotation (landscape-natural screens were a
  quarter off before).
- **Android:** the hinge comes from Jetpack WindowManager via
  `ge.GeWindowLayout` (source set `android-shared/src/window/java` plus
  `androidx.window` 1.5.1, both in the template's `build.gradle`; without
  them the app builds and reports no hinge). The manifest template declares
  `android:appCategory="game"` (Android 16+ ignores locks on large screens
  for everything else) and `density` in `configChanges`. Consumers with an
  existing `android/` tree add these three by hand.
- **iOS 27.1+:** `UIHingeInteraction` on SDL's root view and the view's
  division reserved region (the crease). The Duo's inner screen does not
  honour orientation locks; there is no game exemption.
- **Checks:** `src/LayoutState_test.cpp`, `src/PresentRotation_test.cpp`;
  `tools/fold-cell.sh rotate` → `tools/rotate-cell.py` (🎯T231); matrix cells
  `cell.android-emu-fold-dist` and `cell.ios-sim-duo-dist`
  (`tools/fold-cell.sh` → `tools/fold-check.star`, which reads the app's
  `layout` state slice after each posture change; `sample/tiltbuggy`
  publishes one).

### Debug overlay (🎯T97)

`<ge/debug.h>` — an opt-in, flag-toggleable debug-render layer. Accumulate
diagnostic primitives anywhere in the frame, then `flush` once after the scene.
While the overlay is disabled, every accumulation call is a cheap no-op and
`flush` does nothing, so call sites stay unconditional — flipping `enabled()` at
runtime lights the whole layer up without touching the surrounding draw code.
The public surface names no rendering backend (coords are `ge::la` vectors,
colours are `ge::Color` — straight-alpha RGBA `float4`, same as `ge::rasterizeText`);
internally it's two sokol pipelines (line list + triangle list) sharing one
program + stream buffer, mirroring `ge::Sprite` (which packs to ABGR at upload).

- **`ge::debug::enabled()` / `setEnabled(bool)`** — runtime on/off. First query
  latches the `DEBUG_OVERLAY` env var (`1/true/yes/on` → enabled), else off.
- **`ge::debug::line` / `tri`** — ad-hoc world-space primitives (`la::float2` or
  `la::float3`), transformed by the `worldToClip` passed to `flush`.
- **Submit-mesh convention — `ge::debug::mesh(verts, indices, wireColor=magenta, fillColor={})`**
  (`verts` / `indices` are `std::span` — pass a `vector`, `array`, or C-array) —
  hand the same indexed triangle mesh you draw with your own pipeline; while
  enabled, ge overlays a wireframe (every edge) in `wireColor` and/or a
  translucent fill ("sector tinting") in `fillColor`. A `ge::Color` with alpha 0
  skips that layer — so the default is a magenta wireframe with no fill; pass a
  `fillColor` for a tint, or both for filled-and-outlined (fill under wire) in one
  call. Out-of-range indices and a non-multiple-of-3 tail are skipped with a warning.
- **`ge::debug::box(rect, wireColor=magenta, fillColor={})`** — convenience
  shape built from `line`/`tri`, same two-colour convention (alpha-0 skips a
  layer); an axis-aligned `ge::Rect` in the z=0 plane.
- **`ge::debug::circle(center, radius, wireColor=magenta, fillColor={}, quality=0.5pt, minVerts=0)`**
  — you specify a **quality** (max on-screen polygon↔circle gap in pt), not a
  vertex count; the engine resolves the count at `flush` against `worldToClip`,
  so circles stay smooth zoomed in and cheap zoomed out. The polygon is
  *balanced* (vertices ~quality outside, edge midpoints ~quality inside),
  halving the count vs. an inscribed polygon. `minVerts` floors the count (hard
  floor 3). Like `point`, it adds a `circleItemCount` until flushed.
  `ge::debug::segmentsForQuality(radiusPt, qualityPt, minVerts)` exposes the
  policy for callers tessellating their own arcs.
- **`ge::debug::point(pos, color=magenta)`** (`la::float2` / `la::float3`) — a
  position marker held at a **fixed perceptual size** (`kPointSizePt`, 2 pt
  across) however far `worldToClip` zooms, so point clouds stay legible. Drawn
  as a tiny filled disc — internally a fixed-pt `circle` run through the shared
  `expandCircle` tessellator with a ≥8-vertex floor (so it reads round even
  tiny), not a bespoke quad. `pos` is projected through `worldToClip`; at
  `flush` the world radius that yields `kPointSizePt` pt is solved and the disc
  expanded (like `text`), so it adds a `pointItemCount`, not tri/line verts,
  until flushed. Single fill layer (alpha-0 = no-op). Reach for `circle` instead
  when you want a dot that scales with the world.
- **`ge::debug::text(posPx, str, color)`** — single-line monospace HUD text in
  framebuffer-pixel space (top-left origin), independent of `worldToClip`.
- **`ge::debug::flush(const Context&, worldToClip)`** — draw + clear everything
  queued, into the active render pass; call once per frame after the scene. When
  the overlay is enabled, `flush` also draws a smoothed FPS readout in the
  top-right corner, even if no other debug primitives were queued. GPU resources
  are created lazily on first enabled flush.
- **Perf HUD strip (🎯T173)** — `hudEnabled()` / `setHudEnabled(bool)` (latches
  `GE_PERF_HUD`; independent of the debug-draw layer), `setHudPlacement(anchor,
  offsetPt, maxWidthPt = 0)` (four corners, inset from the safe area, +
  `HudAnchor::Custom` absolute pt position; wider than `maxWidthPt` is drawn
  smaller to fit —
  imperative plain stores, safe to call every frame), `setHudProvider(fn)`
  (game segments appended after the engine dt/fps), `hudLabel(dt, fps, extra)`
  (pure composition, unit-tested). Drawn by `flush` over a translucent backing
  box; while the HUD is on it replaces the legacy bare FPS readout. See
  `agents-guide.md` → "Perf HUD strip" for the consumer example.
- **Per-session scoping (🎯T174)** — the primitive queues, the debug-draw
  enable, and the HUD config are per-session state carried by the `Context`;
  the host binds the session around game callbacks and `flush(ctx, …)`
  re-binds from its Context, so a multi-session server keeps each stream's
  debug content separate. Free functions need no Context parameter;
  direct-mode games see no change. GPU pipelines stay process-global (shared
  sokol device). The full process-global audit lives in
  `docs/globals-audit.md`; remaining latent items are 🎯T175/🎯T176.

`sample/tiltbuggy` demonstrates all three surfaces end-to-end (sector-tinted
playfield, buggy-chassis wireframe, tilt HUD); run it with `DEBUG_OVERLAY=1`.

### Protocol

- **`Protocol`** (`Protocol.h`) — Wire protocol structs (`DeviceInfo`, `SafeAreaUpdate`, `AspectLock`, `MessageHeader`) and magic number constants. Header-only.

### Assets

- **`ManifestSchema`** (`ManifestSchema.h`) — JSON-serializable types: `MeshRef`, `ModelDef<Meta>`, `ManifestDoc<Meta>`. Templated on application-specific metadata.
- **`ModelFormat`** (`ModelFormat.h`) — `ge::MeshVertex` struct (x, y, z, u, v).

### Animation

- **`GlobeController`** (`GlobeController.h`) — Encapsulates `DampedRotation` + drag state + input source arbitration (mouse vs finger). `event()` handles SDL touch/mouse events, `update(dt)` flushes drag accumulation and applies inertia. Supports two-finger pinch-rotate (log-scale zoom delta via `consumePinchDelta()`, rotation around camera view axis). `setSensitivity()` and `setDamping()` for runtime tuning. `pinching()` getter for pinch state. Release velocity is the original's 0.02 s sample window, so a stationary hold (including one that never ticks, because the frame loop slept) leaves no residual momentum. **Camera-agnostic (🎯T122/T123):** `setCameraBasis(right, up, view)` declares the consumer's world-space camera axes — horizontal drag spins about `up`, vertical about `right`, two-finger twist about `view`. Defaults to the Z-up convention (tiltbuggy: `{1,0,0}, {0,0,1}, {0,1,0}`); a Y-up consumer (esfera) sets `{1,0,0}, {0,1,0}, {0,0,-1}`, with no per-app axis literals. Header-only.
- **`DampedRotation`** (`DampedRotation.h`) — Quaternion orientation + angular velocity with exponential decay. Supports screen-space drag, inertia, framerate-independent damping (`damping^(60*dt)`). `applyDrag(dx, dy, sensitivity, screenUp, screenRight)` / `updateVelocityFromDrag(...)` take the consumer's camera basis (🎯T122/T123) — horizontal drag rotates about `screenUp`, vertical about `screenRight`; both default to the Z-up convention so existing callers are unchanged. Release speed is displacement over the newest samples in a 10-deep ring, stopping at the first sample more than 0.02 s older (the iOS original's `EAGLView.mm` `touchesEnded` rule), so a stationary hold does not keep the pre-hold flick. `setDamping()` for runtime tuning. `isMoving()` checks if velocity is above threshold. `matrix()` returns the 4x4 rotation matrix for rendering.
- **`DampedValue`** (`DampedValue.h`) — 1D value + velocity with exponential decay.
- **`DeltaTimer`** (`DeltaTimer.h`) — Frame delta-time helper.

### Tweak System

- **`Tweak<T>`** (`Tweak.h`) — Generic runtime-tunable parameter with atomic `shared_ptr` for lock-free reads. Specialized types: `EnumTweak` (int with named labels for dropdown UI), `Vec2Tweak` (float2 with per-axis screen direction via `Dir` enum), `AxisTweak` (float with drag axis vector encoding direction+sensitivity), `Color` (float4 alias). Database: `loadOverrides()` opens SQLite DB and applies saved values, `save()` persists a tweak, `resetOne()`/`resetAll()` restore defaults. JSON API: `allToJson()` emits name, value, default, and type-specific metadata; `parseAndApply()` sets a value from JSON; `parseAndReset()` resets by name or all. Global generation counter (`generation()`) increments on every `set()` for change tracking. Header-only, in `tweak::` namespace.

### Audio (🎯T7 / 🎯T43)

- **`ge::audio`** (`<ge/audio.h>`) — Engine-driven pause/resume for SDL audio devices. See the "Audio Lifecycle" section above for the full description. Key surface:
  - `registerDevice(SDL_AudioDeviceID)` → RAII `Registration`; unregisters on drop.
  - `pauseAll()` / `resumeAll()` — manual control (engine uses automatically).
  - `setOutputMuted(bool)` / `outputMuted()` — test output suppression without pausing playback or changing saved music preferences. Instrumented Spyder launches default to muted output; store builds use `GE_AUDIO_MUTED=1`; `GE_AUDIO_MUTED=0` opts out and `=1` also mutes without Spyder. Spyder can call engine methods `audio_set_muted` and `audio_status`. Device gains restore on unmute or unregistration. Applies to direct-mode desktop, simulator, emulator and device output.
  - `state()` → `FocusState::Active` or `FocusState::Paused`.
  - `onBackground()` / `onForeground()` / `onAudioFocusLost()` / `onAudioFocusGained()` — engine-internal lifecycle hooks called by DirectRenderHost and AVAudioSession observers.

### Device effects: haptics, links, share, clipboard, review (🎯T219.2 / 🎯T219.5)

- **`<ge/haptics.h>`** — `ge::haptics::impact(Impact)`, `notification(Notification)`, `selection()`.
- **`<ge/system_ui.h>`** — `ge::openURL(url)`, `ge::share(text, url)`, `ge::requestReview()`, `ge::clipboard::setText(text)`, `ge::clipboard::getText(cb)`.

They act on the device the player holds. A **direct** build performs them natively (iOS: UIFeedbackGenerator, UIActivityViewController, SKStoreReviewController; Android: `ge.GeDeviceEffects` — Vibrator / view feedback and the ACTION_SEND chooser, no Play review; URL and clipboard through SDL; desktop logs haptics / share / review). A **server** build has no native path at all: every call becomes an SP2U message to the session's primary glass, gated on `kStreamFeatGlassEffects`; without the bit the call logs a warning and returns false, and nothing happens on the Mac. `clipboard::getText` is asynchronous in both builds: the callback runs once, on the game thread, from a later frame's pump (`detail::drainEffectCallbacks` in the run loop), with `std::nullopt` on empty / unreadable / 5 s timeout.

Raw SDL calls are covered in server builds: `Module.mk` force-includes `ge/server_sdl_redirect.h`, which renames `SDL_OpenURL`, `SDL_SetClipboardText`, `SDL_GetClipboardText` and `SDL_HasClipboardText` to the forwarding versions. A synchronous `SDL_GetClipboardText` there returns only the session's mirror (the last text it set on, or read from, the glass) — never the Mac clipboard. A link-time override is impossible (SDL's dynapi object defines every public symbol) and runtime interposition of LaunchServices / NSPasteboard is fragile, hence the compile-time rename.

The spyder iOS player writes the glass clipboard local-only (`UIPasteboardOptionLocalOnly`): with a normal write, Universal Clipboard hands the text to a Mac on the same Apple ID, which is usually the stream server host. A USB-attached development iPad still has its pasteboard mirrored to its paired Mac by CoreDevice (`com.apple.coredevice.dtpasteboardd.sync` on the Mac's pasteboard) — Xcode tooling, not ge; check for that type before blaming the server when a clipboard check on the Mac fails.

`sample/tiltbuggy` plays an impact haptic on wall hits (always) and, with `GLASS_FX_DEMO=1`, runs clipboard set → clipboard get → haptic → share → review → open URL, one per playfield tap (`GLASS_FX_DEMO=auto`: once, on a timer, for a glass a script cannot tap).

### Platform

- **`Resource`** (`Resource.h`) — `ge::resource(path)` resolves asset paths. Returns the path unchanged on desktop; prepends the iOS app bundle `Resources/` directory on iOS. Header-only.
- **`SdlContext`** (`SdlContext.h`) — RAII SDL3 window creation. Only the Android implementation (`SdlContext_android.cpp`) is compiled; no desktop implementation exists. pImpl.
- **`Signal`** (`Signal.h`) — SIGINT handler registration for graceful shutdown.

### Logging (🎯T66)

`ge::run` installs a platform-native spdlog sink at startup so consumer
apps' `SPDLOG_INFO` / `WARN` / `ERROR` calls surface uniformly without
per-app sink wiring. Consumers write normal spdlog macros and capture
from the host with platform tooling:

| Platform | Sink                | Capture |
|---|---|---|
| iOS / iPadOS / tvOS / watchOS | `os_log_with_type` via `os_log_create(<bundle-id>, "ge")` | `spyder log <udid> --process <CFBundleExecutable>` (live, `--follow`); Xcode Console over USB. |
| Android  | `__android_log_print` with tag = `<package-name>` (truncated to 23 chars) | `adb -s <serial> logcat -s <package-name>` or `spyder log <serial>`. |
| Desktop  | spdlog default colour-stderr (unchanged) | stderr. |

spdlog → native level mapping:

| spdlog       | Apple `os_log_type_t`     | Android `__android_log_print` priority |
|---|---|---|
| trace, debug | `OS_LOG_TYPE_DEBUG`       | `ANDROID_LOG_VERBOSE` / `ANDROID_LOG_DEBUG` |
| info         | `OS_LOG_TYPE_INFO`        | `ANDROID_LOG_INFO`    |
| warn         | `OS_LOG_TYPE_DEFAULT`     | `ANDROID_LOG_WARN`    |
| err          | `OS_LOG_TYPE_ERROR`       | `ANDROID_LOG_ERROR`   |
| critical     | `OS_LOG_TYPE_FAULT`       | `ANDROID_LOG_FATAL`   |

**Why this lives in ge.** Apple's privacy-by-default unified-log behaviour
hides `os_log` arguments as `<private>` unless every format specifier
carries `%{public}`, and entries logged via `OS_LOG_DEFAULT` (no named
subsystem) are filtered out of remote capture entirely. Apps that rolled
their own `NSLog`-based sink ended up emitting nothing visible. ge's
sink works around both: it creates a named subsystem with the consumer
app's bundle ID and passes the spdlog-rendered payload as one
`%{public}s` argument, so every value is visible without per-call
`%{public}` boilerplate at the call site.

- **`ge::log::install(subsystem = "")`** (`log.h`) — idempotent. Called
  automatically from `ge::run`; consumers don't invoke it directly.
  Empty `subsystem` auto-detects: `[[NSBundle mainBundle] bundleIdentifier]`
  on iOS, `Activity.getPackageName()` via SDL's JNI bridge on Android,
  falls back to `"ge"` otherwise.

### Crash diagnostics (🎯T136)

When a consumer's callback crashes inside the direct run loop, ge emits a
last-gasp record through the **same app-channel logger spyder drains**
(`app_log_get` / log capture) before the process dies — so the failure mode is
visible without pulling and hand-symbolicating device IPS crash files (the
archaeology that diagnosing 🎯T135's SIGABRT required). Two halves, both
enabled by default and installed by `runDirect`:

- **Uncaught exceptions** out of `onUpdate` / `onRender` / `onEvent` are caught,
  logged via the app-channel logger (`SPDLOG_CRITICAL` → `AppChannelLogSink`,
  flushed), and **re-thrown** — so the OS crash report (→ `std::terminate` → the
  SIGABRT handler below) is unchanged; ge adds the trace, it doesn't swallow the
  crash. The wrap is `ge::guardCallback` (`<ge/Signal.h>`).
- **Fatal signals** — `SIGSEGV` / `SIGABRT` / `SIGBUS` / `SIGILL` / `SIGFPE` —
  get a handler (`ge::installCrashHandlers`) that writes the signal + a
  best-effort `backtrace_symbols_fd` dump to stderr (async-signal-safe first),
  forwards it through the app-channel logger, then restores the default handler
  and **re-raises** so the OS still writes its own crash report (`.ips` on
  Apple, tombstone on Android, core on Linux). Unlike the SIGINT/SIGTERM
  graceful-quit handlers (desktop-only), these are active on iOS/Android too —
  exactly where the only trace otherwise is an IPS file.

**Opt-out:** `SessionHostConfig.crashDiagnostics` (default `true`). Set `false`
for a tool/test that wants raw aborts and untouched exception propagation;
`runDirect` gates both halves on it via `ge::setCrashDiagnosticsEnabled`. The
brokered/streaming path is out of scope (it has its own try/catch). Not gated by
`NDEBUG`: the exception wrap is zero-cost when nothing throws, and the native
`os_log` / `logcat` / stderr sinks make the report useful in release too even
though the app-channel push itself compiles out.

### App Channel (🎯T92)

Dev-only bidirectional MessagePack-RPC channel to spyder's `app_*` MCP tools
(≥ v0.53.0), making every ge app agent-drivable: pause/step/speed, input
injection, state query + save/restore, screenshot, clean quit, structured
log + perf push. Activated when `SPYDER_APP_CHANNEL` is `host:port` (🎯T119; the
old `LOG_TARGET` plain-text sink is gone — spyder v0.58.0 dropped its listener,
and the app-channel is the only log path). `ge::run` dials it automatically.
Entire feature compiled out under `NDEBUG` (same gate as T83) — no socket, no
msgpack, no handlers in release. **Full reference: `agents-guide.md` → "Agent-drivable app channel".**

**State slices are ge's blessed telemetry/metadata pipe (🎯T115).** Apps
`registerStateSlice(name, getter)` for any number of app-defined slices (ge
hard-codes none); spyder ≥ v0.56.0 discovers them (`app_state_slices`), pulls one
(`app_state{slice}`), or watches a slice evolve over an `app_input` sequence
(`app_state_capture_*` — a spyder-side poller of the existing `state_query`, so no
extra app-side method is needed). A recommended geometry/physics slice shape
(`bodies` with pos/vel, `constraints` with rest/current length, `sensors` with
distance-to-nearest) lets spyder render/compare physics uniformly across games —
a convention, not a requirement. `sample/tiltbuggy` ships a `geometry` slice as
the in-repo proving ground. Consumers may also volunteer a representative
`example` payload per slice (optional third arg to `registerStateSlice`, 🎯T116),
emitted in the hello as a `{name, example}` descriptor (spyder ≥ v0.57.0) so an
agent gets a filter-writing template at connect time; slices without one keep the
compact bare-string form. **box2d consumers** populate a physics slice in one
line with `ge::box2d::worldGeometry(worldId)` (header-only `<ge/box2d_slice.h>`,
🎯T117) — it walks the whole `b2World` via `b2World_OverlapAABB` and emits the
geometry schema (body names → `id`s, shape outlines under `shapes`);
`ge::box2d::body(label, id)` is the curated single-body form. `libge` stays
box2d-free (the header is consumed only by apps that already link box2d). See
`agents-guide.md` → "State slices" for the schema and the iOS
local-network-permission gotcha.

- **`<ge/appchannel.h>`** — `registerMethod`, `installFromEnv`, `push`,
  `active`, `applyTimeControl` (run-loop pacing), `perfEmit` (custom perf
  counter), `registerStateSlice` / `registerStateSerializer` (consumer state
  registry — register *before* `ge::run`; getters run on the game thread),
  `pumpMainThreadTasks` (run-loop drains marshalled state tasks). **🎯T175:
  every session-varying piece (slices, serializers, extras, time control,
  perf counters, task queues, sensor authority, capture sinks, viewer
  lifecycle, metrics resolution, button hit-targets) is per-session** —
  Context-less calls mean the sole live session (registrations before
  `ge::run` become process defaults every session inherits); Context
  overloads scope to one session; dev RPCs address a session with an
  optional `{"session": <id>}` (ids advertised in the hello, minted by
  `Context::sessionId()`). Full classification: `docs/globals-audit.md`.
  Transport in
  `src/appchannel.cpp`; per-platform screenshot readback in
  `SokolContext::captureNextFrame` (Metal blit on Apple, `glReadPixels` on
  Android) bridged via `src/render/ScreenshotBridge.h`.

- **`<ge/MemoryFootprint.h>`** — `physicalFootprintBytes` / `physicalFootprintPeakBytes`.
  Apple uses `task_info(TASK_VM_INFO)` `phys_footprint` (jetsam's number) and
  folds in `ledger_phys_footprint_peak`. Android uses `smaps_rollup` Pss, or
  `statm` RSS if that file is missing. Other platforms return 0, meaning not
  measured. `publishMemoryFootprint` records `mem_footprint_bytes` and
  `mem_footprint_peak_bytes` on the perf counters and on metrics scope
  `ge-memory` (dump with `{"instance":"ge-memory"}`). The debug perf push
  samples them about once a second. The query functions stay in release
  builds; `perfEmit` does not. Platform code is
  `MemoryFootprint_{apple,android,stub}.*`, not ifdefs in the shared file.

### I/O

- **`FileIO`** (`FileIO.h`) — `ge::openFile(path)` returns a `std::unique_ptr<std::istream>`. Uses `SDL_IOFromFile` internally for platform-agnostic file access (Android APK assets, iOS bundles, normal filesystem).
- **`WebSocketClient`** (`WebSocketClient.h`) — Async WebSocket client used by server-mode / player wire paths to connect to the stream relay (spyder). pImpl.

### Video

- **`VideoEncoder`** (`VideoEncoder.h`) — H.264 encoder interface. Platform implementation: `VideoEncoder_apple.mm` (VideoToolbox). Used internally by `SessionHost` when running headless. pImpl. Keyframes carry the SPS rewritten by `src/bridge/H264Sps.cpp` to declare no frame reordering (VUI `max_num_reorder_frames = 0`); without it Android hardware decoders hold about 7 frames, ~120 ms on the Pixel Tablet (🎯T128.10).
- **`VideoDecoder`** (`VideoDecoder.h`) — H.264 decoder interface. Platform implementation: `VideoDecoder_apple.mm` (VideoToolbox). Used by the player. pImpl.

### IAP (🎯T65)

In-app purchases with one cross-platform surface: games register a catalogue, query `owned()` in O(1), call `buy()` with a callback. Same code compiles on macOS (StubStore), iOS (StoreKit 2, T65.2), and Android (Play Billing, T65.3) without `#ifdef`.

```cpp
#include <ge/iap.h>

ge::iap::setCatalogue({
    {.id = "pro",      .type = ge::iap::Type::NonConsumable},
    {.id = "hints_10", .type = ge::iap::Type::Consumable},
});

if (ge::iap::owned("pro")) { /* gate */ }

buyButton.onFire = [] {
    ge::iap::buy("pro", [](ge::iap::Result r) {
        if (r.ok) celebrate();
    });
};
restoreButton.onFire = ge::UserGesture::bind([](const ge::UserGesture& gesture) {
    ge::iap::restore(gesture, [](ge::iap::Result) {});
});
```

Never call `restore()` at launch. Call it only when the player taps Restore
Purchases. Catalogue registration reconciles ownership silently. On iOS,
explicit restore calls `AppStore.sync()`, which can ask for the Apple password.

Bind only the Restore action. The same adapter works for a custom menu's
`std::function<void()>`. GE invokes the bound action only during synchronous
finger or mouse down/up dispatch to `RunConfig::onEvent`. Forward the gesture
by const reference through helpers, including `DebugPanel::onForceRestore`.
Never retain it or defer the call. The completion callback can still run later.
GE rejects its own injected input, including app-channel taps, hints and
InputScript. It cannot tell which control a tap targeted or distinguish
OS-level automation from a player. See [IAP testing](docs/iap-testing.md)
when migrating a journey that taps Restore.

**Backend selection** at process startup from `IAP_MODE`:

| Mode | Backend | When |
|---|---|---|
| `stub` (default on desktop) | `StubStore` — in-memory entitlement set, no platform calls | CI, unit tests, headless server runs |
| `local` | `.storekit` (iOS) / `android.test.*` (Android) — real framework, fake products | Fast dev iteration (T65.4) |
| `platform` (default on mobile) | Real StoreKit / Play Billing | Release. Sandbox vs production decided by binary signing, not by code |

**Stream-server builds confirm purchases on the glass (🎯T219.4).** In a `make server` build (`GE_SERVER_BUILD`) `GE_IAP_MODE` is ignored and ge::iap uses the *glass store* (`src/iap_glass.cpp`): `buy` / `restore` travel to the session's primary player as SP2P (`wire::IapRequest` — request id, local product id, type, title, price) and the player answers with SP2p (`wire::IapResult` — Purchased / Cancelled / Failed + reason, or Restored + the product ids). spyder's generic player is not the game's store listing, so it shows a native sheet clearly labelled **"Simulated purchase — no charge"** (iOS `UIAlertController`, Android `AlertDialog`, desktop SDL message box) with the product's title, price and id and Buy / Cancel; no money changes hands. Nothing is granted on the server without a Purchased answer, and a player that did not advertise `PlayerCapabilities.streamFeatures & kStreamFeatIap` makes `buy` / `restore` fail with a clear error. Per session (🎯T163): each `ServerSession` binds its session id; the Context-less API acts on the sole bound session (as the app-channel does, 🎯T175.1) and fails rather than guess when there is none or several. Ownership is the session's in-memory entitlement set; the **player keeps the ledger** (`<game>.db.iap` beside its durable db), and `restore` reconciles the session's set to it clear-then-populate (🎯T126 semantics). Callbacks fire on the game thread (posted via `SDL_RunOnMainThread`); a request still open when the session ends is cancelled on the glass and its callback dropped. `Product.title` / `Product.price` (optional) supply the simulated listing — StubStore's `products()` reports them too. Proving ground: `TILTBUGGY_IAP=1` adds Buy Pro / Restore buttons to `sample/tiltbuggy`; the `iap` state slice shows `pro` + the last outcome.

**Product IDs are local.** Game registers `"pro"`, ge prepends the bundle ID to form the platform SKU `com.squz.tiltbuggy.pro`. The same string is what gets registered in App Store Connect and Play Console — no separate mapping table.

**Explicit per-platform SKU override (🎯T67).** Legacy / migration apps that can't fit the auto-prefix convention pass an optional `sku` field on `Product`:

```cpp
ge::iap::setCatalogue({
    // Greenfield product — auto-prefix:
    //   iOS     → com.squz.tiltbuggy.pro
    //   Android → com.squz.tiltbuggy.pro
    {.id = "pro", .type = ge::iap::Type::NonConsumable},

    // Legacy product — explicit verbatim SKUs on each platform:
    {
        .id   = "allpacks",
        .type = ge::iap::Type::NonConsumable,
        .sku  = ge::iap::SkuMapping{
            .apple   = "com.squz.multimaze.allpacks",
            .android = "com_squz_multimaze_allpacks",
        },
    },

    // Mixed mode — iOS inherits legacy, Android is greenfield (auto-prefix):
    {
        .id   = "grandmaster_pack",
        .type = ge::iap::Type::NonConsumable,
        .sku  = ge::iap::SkuMapping{.apple = "com.squz.multimaze.grandmaster.001"},
    },
});
```

Game-side code keeps using the local id everywhere — `owned("allpacks")`, `buy("grandmaster_pack", ...)`, `testing::setOwned("allpacks", true)`. The mapping mechanic is hidden from the testing API and from `StubStore`'s entitlement index; only `AppleStore` and `AndroidStore` consult it when forming the platform SKU sent to the store and when reversing a transaction-update back into a local id.

**Testing surface** (`ge::iap::testing::setOwned`, `clearAll`) is authoritative on StubStore, no-op on platform stores. Used by unit tests and the in-engine debug menu (T65.6) for inner-loop iteration without touching a real store.

**Server-side receipt validation is intentionally not provided.** Modern frameworks return signature-verified transactions (StoreKit 2 JWS, Play Billing signed receipts); ge writes only verified entitlements to the cache. The JWS floor covers replay, bundle-ID-binding, and account-binding for the threat model that paid non-consumable unlocks against casual game audiences actually face. Add server-side validation when shipping subscriptions or high-value-currency consumables.

**Purchases are state, not callbacks (🎯T242).** Both platform stores drive one state machine, `EntitlementLedger` in `src/iap_ledger.h`, and hold no purchase state of their own. Its rules:

- The owned set is persisted (Apple: Keychain; Android: `ge_iap_entitlements` in internal storage, `src/iap_entitlement_file.h`) and primed before gameplay, so `owned()` is right on frame 0 and offline.
- A verified purchase credits and persists at once, including one nobody is waiting for: an approved Ask to Buy or pending payment on `Transaction.updates` / `onPurchasesUpdated`, or a buy whose callback died with the process. A revocation removes and persists at once.
- Launch, resume and reconnect reconcile with one store query. A failed or timed-out query (`kQueryTimeoutMs`) keeps the set, though verified revocations it did deliver still apply. A Restore sync or StoreKit walk that succeeds after its deadline starts one more walk. No query runs before `setCatalogue` maps ids (🎯T206).
- **Ownership is removed only on an explicit fact (🎯T247).** Silence proves nothing: an empty or partial answer, an unreadable store and a timed-out walk remove nothing. On Apple the facts are a verified latest transaction with a revocation date or `isUpgraded`; a past expiry date is not one (a renewal may not have synced, or the clock is ahead), so **a lapsed subscription stays owned on a device that cached it** until ge judges expiry from a verified StoreKit subscription status, which a game shipping subscriptions needs first; no walk prunes by omission, the one after a Restore included, because it may be answering for another Apple Account. A complete confirmed Play answer is itself the fact, being Play's only revocation signal, so it prunes. Storage reads are three-way (stored, empty, unreadable): an unreadable store (a Keychain or file error) is never saved over, is retried on resume, reconnect and every save (each blocked save is logged), and is merged once readable, unless a confirmed Play answer has arrived meanwhile, which is newer. Damaged content (a file that is not ge's, a Keychain item that is not UTF-8) is moved aside (`<file>.damaged`, account `entitlements.damaged`) and the store starts fresh.
- Every `buy` / `restore` and every query and sync carries an id through the platform bridge and back. At most one query is outstanding, with any number of waiters. An answer whose id is not the outstanding one changes nothing, so a late callback cannot complete a newer request.
- On Android, Play can connect before it has loaded a newly installed app (🎯T243). `PlayQueryGate` waits up to 10 seconds for product details while connected, then permits a provisional query. The timeout starts at dispatch. Product details trigger an authoritative query immediately and supersede any provisional request. A provisional result can grant purchases. An empty provisional result makes Restore report that the store is unavailable. Repeated provisional answers preserve cached credits regardless of elapsed time. The cache lives outside Android backups.
- On Play and StoreKit, check `ownership(id)` to distinguish Checking, Owned, Unowned and Unavailable (🎯T244). Before selling a non-consumable, ge checks ownership including the direct bundle IDs the game lists in `Product::coveredBy`. An inconclusive check returns `ownershipUnconfirmed` without opening checkout. Use `Result::alreadyOwned` to distinguish recovery from payment and `owned(id)` to decide access.
- Android: a buy still open when the activity resumes settles by ownership after the resume reconcile (`"interrupted"` if not owned). `ITEM_ALREADY_OWNED` reconciles and answers by ownership. Acknowledgements retry with backoff until Play confirms (`playbilling::AckTracker`). Every Play call and the product map run on the UI thread, and consumer callbacks run on the game thread (`SDL_RunOnMainThread`).
- **Android: the Play connection has one owner, keyed on the live listener (🎯T245).** The bridge's logic is plain Java run on a desktop JVM (`PlayBillingCore`, behind `PlayPort`); `IapBridge` is glue that implements `PlayPort` over `BillingClient` and JNI and posts every Play callback to the main looper in the order Play issues it. Play Billing 8's lifecycle (read from the 8.0/8.3 AAR bytecode): `onServiceDisconnected` does not unbind, and Android later reconnects the same binding and calls the *same* listener's `onBillingSetupFinished`; a second `startConnection` on a client that is ready by then (a rebind's setup can finish between the caller's look at the state and the library's lock) answers the new listener OK and leaves the old `ServiceConnection` bound, so later disconnects reach a listener nobody listens to; on a CONNECTING client it answers an error, and on an ended one SERVICE_DISCONNECTED for ever; and a rebind's setup that finishes on a binding already unbound still sets the client CONNECTED, which can leave a client CONNECTED with nothing bound (`isReady()` false, no callback ever) or with no OK for the live listener. All of these are a first connection's leftovers meeting a second `startConnection`, so **a `BillingClient`'s connection is single-use**: the bridge calls `startConnection` once per client, when the client is new (`PlayBillingCore.startNewClient` is the only call, and `PlayConnection.attach` refuses a client it has seen). Android's rebind is reused as it is, through the live listener's own OK; every other reconnect is `endConnection()` and a new client, and CLOSED is permanent, which silences the old client's callbacks and setup tasks. Ending a client while its purchase sheet is up can lose the sheet's result; the resume reconcile settles that buy by ownership. Behind that rule the bridge still treats CONNECTED-but-not-ready as broken and replaces the client, believes an OK only if the client is ready when it is handled, replaces a client that stays CONNECTED for 3 s without the live listener's OK, and while up and in the foreground (never in the background) checks `isReady()` every 2 s. `PlayConnection` keys every listener callback on the link (listener) registered with the current client: only the live link's callbacks count, in any order, and a link is replaced only with its client, so client, `ServiceConnection` and link stay one to one. Each OK on the live link — first connect, Android's rebind, or a reconnect never preceded by a heard disconnect — starts a connection epoch: products are fetched in full, queries sent afresh, `billingReady` reported. Everything a request learns belongs to its epoch: product fetches, acknowledgements (handed back for retry when the epoch ends), purchases queries (`PlayQueryGate` reads the connection, keeps no copy, and parks a send whose epoch ended), and whether Play has loaded the app. Authority is by construction: a query is authoritative only when sent with the `CatalogueProof` of its own epoch (minted only from product details of that epoch), and native believes an answer in full only when `playbilling::QueryBasis` shows the query's epoch, its proof's epoch and the newest epoch Java reported ready are the same; there is no boolean to pass instead. In-flight hints never gate new work: a launch replaces a flow left open (the ledger admits one buy at a time), and a recreated activity of the same class replaces the one captured at construction (Play's proxy activity does not). `tools/PlayBillingSim.java` is a fake Billing 8 (auto-rebind on the same listener and both `startConnection` races included); `tools/PlayBillingPropertyTest.java` drives the whole bridge through seeded random interleavings and checks after every event that no paid non-consumable is pruned, no acknowledgement is lost, no client is started twice and every replaced client is ended, no answer from a Play that has not loaded the app is taken as complete, the bridge's view follows the client's within 5 s, at most one purchase flow is open and no buy or query is answered twice, then that a calm spell converges. Assumptions it rests on: Play posts a service's disconnect before anything the restarted service answers, and every request answers within its 30 s library timeout. Known limit: a Play flow's `USER_CANCELED` that arrives after the resume reconcile has already settled the buy reports `"interrupted"`, because the flow carries no id. On the native side, a call that never reaches Java answers its own request as failed.
- `ge::iap::onEntitlementsChanged` fires on the game thread whenever `owned()` answers change.

`src/iap_ledger_test.cpp` pins the review findings as sequences, plus a randomized walk over event orderings checked against a model of the store.

**Store builds carry no test-store switch.** A mobile Release build (NDEBUG, iOS or Android, not a stream server) defines `GE_IAP_STORE_BUILD` (`src/iap_internal.h`). It always uses the platform store, and `GE_IAP_MODE`, the bundled-.storekit stub rule and the local stores are compiled out. `make release-surface-test` checks this per TU.

**Apple backend uses StoreKit 2 (🎯T68).** `iap_apple.mm` (C++) drives a Swift worker (`iap_apple.swift`, class `GEStoreKit2BridgeImpl`) via the Obj-C protocols declared in `iap_apple_bridge.h`. The Swift side handles:

| StoreKit 2 surface | What ge gets |
|---|---|
| `Transaction.updates` listener | Live purchases (Ask to Buy approvals, cleared pending payments, other devices) and revocations, credited and persisted before they are finished |
| `Transaction.currentEntitlements` | The reconcile query: launch, foreground, reconnect, and restore |
| `Transaction.latest(for:)` | Check missing cached purchases for a verified refund, revocation or upgrade missed while the app was closed |
| `Product.purchase()` + `VerificationResult` | On-device JWS signature verification; `.unverified` transactions are logged and dropped |
| `AppStore.sync()` | The Restore Purchases path (App Store Review §3.1.1 still requires the button) |

The bridge is wired into the iOS Xcode project via CMake (`enable_language(Swift)` + `XCODE_ATTRIBUTE_SWIFT_OBJC_BRIDGING_HEADER` pointed at `src/iap_apple_bridge.h`). `iap_apple.mm` instantiates the Swift class via `NSClassFromString(@"GEStoreKit2BridgeImpl")` so no autogenerated `<Target>-Swift.h` import is needed in C++. Macros and Module.mk are unaffected — macOS desktop builds compile `iap_apple.mm` to a `makePlatformStore() returns nullptr` stub and skip the Swift file entirely.

**Adding new SK2 surface:** extend the `GEStoreKit2Bridge` / `GEStoreKit2Listener` protocols in `iap_apple_bridge.h`, add the Swift implementation in `iap_apple.swift`, route from C++ in `iap_apple.mm`. The protocol-typed `id<GEStoreKit2Bridge>` keeps C++ type-checked.

**LocalStore mode on iOS (🎯T65.4).** When `IAP_MODE=local`, `iap_apple.mm` instantiates `GEStoreKit2LocalBridgeImpl` (from `iap_apple_local.swift`) instead of `GEStoreKit2BridgeImpl`. The local bridge starts an `SKTestSession` pointed at `StoreKit.storekit` in the app bundle, then delegates all product/purchase calls to the production bridge — the session intercepts StoreKit calls globally. Consumer setup:

1. Run `make ge/storekit-init` to copy `ge/ios/StoreKit.storekit` into `ios/StoreKit.storekit`.
2. Edit the file to match your `setCatalogue()` registration (remember: ge auto-prefixes local IDs, so `"pro"` → `"com.squz.mygame.pro"`).
3. In Xcode: **Build Phases → Copy Bundle Resources** → add `StoreKit.storekit`.
4. In Xcode: **Build Phases → Link Binary With Libraries** → add `StoreKitTest.framework`, set to **Optional**.
5. Set `IAP_MODE=local` in the Xcode scheme environment variables.

See `docs/iap-testing.md` for the full LocalStore walkthrough and Android `android.test.*` SKU mapping.

- **`<ge/iap.h>`** — Public surface. `Type`, `Product` (incl. optional simulated-listing `title` / `price`, 🎯T219.4), `SkuMapping`, `LocalisedProduct`, `Result`, `setCatalogue`, `owned`, `products`, `buy`, `restore`, `testing::setOwned`, `testing::clearAll`.

### Testing

- **`ImageDiff`** (`ImageDiff.h`) — `imgdiff::compareCPU()` for pixel-level RMS comparison.

## Tests

Unit tests use doctest. `ge/src/main_test.cpp` provides the test runner; other `*_test.cpp` files register test cases.

```bash
make unit-test    # Build and run ge unit tests
```

## Namespaces

- `ge::` — Engine types and functions (`run`, `Context`, `RunConfig`, `resource`, `MeshVertex`)
- `wire::` — Protocol constants and structs (`DeviceInfo`, `MessageHeader`, `kVideoStreamMagic`, etc.)
- `tweak::` — Tweak system (`Tweak<T>`, `EnumTweak`, `Vec2Tweak`, `Color`)
- `imgdiff::` — Image comparison utilities
- Top-level — `DampedRotation`, `DampedValue`, `DeltaTimer`, `SdlContext`

## Working with Agents

### Modifying the engine

Changes to `ge/` affect all apps that consume it. After modifying the
stream wire (`include/ge/Protocol.h` / server encoder), rebuild the
server here and the spyder player there so both sides stay compatible:

```bash
make server
# in spyder: make player
```

### Modifying the player

Player sources live in the **spyder** repo under `player/`. Do not add
player code back into ge.

### Modifying the streaming protocol

Protocol changes land in `include/ge/Protocol.h` (the single source of truth) and in the server side here (`src/bridge/ServerSession.mm` and friends); spyder's player vendors its own copy of the header, and `make protocol-parity-test` (`tools/check-protocol-parity.sh`) fails on any drift between the two. Bump `kProtocolVersion` in `Protocol.h` on a breaking change; `make docs-protocol-test` then fails until the constants tables in this file and `STABILITY.md` are updated to match.

### Adding a new public API class

1. Header in `include/ge/ClassName.h`
2. Implementation in `src/ClassName.cpp` (or `.mm` for ObjC++)
3. Use pImpl for classes that pull in sokol/SDL/asio headers (see parent project's AGENTS.md for pImpl guidelines)
4. Add to `ge/SRC` in `Module.mk` if it's a new source file
5. Update this AGENTS.md's Public API section

### Mobile smoke testing

**Before asking the user whether something is rendering on a mobile device, exhaust all programmatic checks first.** The user cannot easily tell you what's on screen during an automated workflow — treat "ask user to look at device" as a last resort, not a first step.

The smoke test script uses the **spyder CLI** for all device-side operations. Spyder must be installed and `spyder serve` must be running (or auto-started) before running the script. After building and deploying to a device/simulator, run:

```bash
# Named device (inventory alias). Without --install the id to look for is
# yours to name: a dev install is APP_ID.dev (🎯T252).
ge/tools/smoke-test.sh --device Pippa --bundle-id com.squz.yourworld2.dev

# Selector predicate — any booted iPad sim running iOS 18+
ge/tools/smoke-test.sh --device platform=ios-sim,model=ipad,os>=18 --bundle-id com.squz.yourworld2.dev

# Selector predicate — Android emulator
ge/tools/smoke-test.sh --device platform=android-emu --bundle-id com.squz.yourworld2.dev

# Desktop player (no device checks)
ge/tools/smoke-test.sh --platform desktop --bundle-id com.squz.yourworld2.dev

# Sole connected device (errors if multiple)
ge/tools/smoke-test.sh --bundle-id com.squz.yourworld2.dev
```

The `--device` flag accepts any spyder selector:
- **Inventory alias**: a name registered in `~/.spyder/inventory.json` (e.g. `Pippa`).
- **Selector predicate**: comma-separated `key=value` pairs understood by `spyder reserve --on`
  (e.g. `platform=ios-sim,model=ipad`, `platform=android,os>=12`).
- **Raw UUID / serial**: passed directly to spyder subcommands.

Use `--install <path>` to ensure the device runs the latest build. This performs an atomic
terminate → install → launch → verify-pid via `spyder deploy`:

```bash
# Deploy latest iOS build before testing
ge/tools/smoke-test.sh --device Pippa \
    --install ios/build/xcode/Debug-iphoneos/YourWorld.app

# Deploy iOS Simulator build
ge/tools/smoke-test.sh --device platform=ios-sim,model=ipad \
    --install ios/build/xcode/Debug-iphonesimulator/YourWorld.app

# Deploy Android APK (a dev build: `make ge/android`)
ge/tools/smoke-test.sh --device platform=android-emu \
    --install android/app/build/outputs/apk/debug/app-debug.apk
```

Without `--install`, the script checks passively (is the app installed? is it in the foreground?). **Always prefer `--install`** after a rebuild to avoid debugging stale binaries.

The script checks, in order:

1. **spyder stream relay reachable** — port listening, `GET /stream/servers` responds, game server listed
2. **Game server running** — process alive (if `--server-pid` given)
3. **Device reachable** — `spyder devices` / `spyder resolve` confirms device found and connected; branches on spyder exit codes (11 = not found, 12 = not connected, 40 = trust not granted, 41 = developer mode off, 42 = locked)
4. **App deployed and running** — with `--install`: `spyder deploy` (atomic terminate→install→launch→PID-verify); without: `spyder list-apps` + `spyder device-state` for foreground app
5. **Player connected** — polls spyder `GET /stream/servers` for session counts (up to `--timeout` seconds)
6. **Player logs** — `spyder log <device>` filtered to error/fatal/crash; falls back to `~/Library/Logs/DiagnosticReports` crash scan

Each check prints PASS/FAIL/WARN. The script exits non-zero if any check fails. **Do not ask the user about visual output until this script passes.** If it fails, read the spyder exit code in the FAIL message and branch accordingly:

| Exit code | Meaning | Action |
|-----------|---------|--------|
| 10 | spyder daemon unreachable | Run `spyder serve` |
| 11 | device not in inventory | Check alias spelling; run `spyder devices` |
| 12 | device not connected | Plug in / boot the device |
| 20 | app not installed | Re-run with `--install` |
| 21 | install failed | Check signing / provisioning profile |
| 22 | launch failed | Check bundle ID; look at crash logs |
| 24 | PID verify failed | App crashed at startup — check logs |
| 30 | timeout | Increase `--timeout` or check device health |
| 40 | trust not granted | Accept the "Trust this Computer" dialog |
| 41 | Developer Mode off | Enable in iOS Settings → Privacy & Security |
| 42 | device locked | Unlock the device |

Only after the smoke test passes and the problem is still unclear, ask the user what they see — but state what you already verified: "Smoke test passed (spyder stream relay connected, player session active, no crash reports) — can you confirm whether the globe is rendering?"

**Device preference**: When the user tells you which device to test on (e.g. "use Pippa"), save it to auto-memory so you remember across sessions. Always pass the preferred device via `--device`. If the smoke test fails because that device isn't found, tell the user which device was expected and list the devices that *are* available (the script prints them via `spyder devices`), then ask how they'd like to proceed.

### Clean exit on a physical iPhone or iPad (matrix cells)

`check_clean_exit_ios_device` reads the app's pid once, sends that pid SIGTERM (`devicectl device process terminate`, whose exit status says only whether the signal was delivered) and watches the process list for up to 5 s. It fails when the process is still listed, when the signal could not be delivered, when the list cannot be read, and when the app is running again under another pid. It then SIGKILLs a survivor by the same pid and says in the failure whether that cleanup worked. A ge app that outlives SIGTERM has ended its run loop and destroyed its window but kept its process: the player sees a black screen. Do not relax this to "terminate, escalating to SIGKILL"; only `check_bgfg_ios_device`, which needs the app gone and judges something else, escalates (`ios_device_terminate_app`). The check also fails on a new crash report. The desktop, simulator and Android clean-exit checks follow the same rule: the app must be seen gone after the request (`check_clean_exit_desktop` fails a SIGTERM survivor instead of killing it and passing; the simulator and Android checks read the process list after `simctl terminate` / `am force-stop` and fail when it cannot be read).

### Post-run device power state check (matrix cells)

Soak-style matrix cells call `spyder device_power_state <device>` after all sub-checks complete (🎯T33.4). This guards against a class of false-pass where the device auto-locked during the soak — rendering the soak result meaningless.

Qualifying cells: all `*-device-*` and `*-emu-*` player cells (🎯T25 reconnect), `android-emu-*-dist` (🎯T28.4 AccelSynth), and any future cell with a soak phase longer than 60 s.

**Exit-code semantics**:
- Exit `0` — all sub-checks passed and device was `awake` post-soak (or state was `unknown`, which is no-signal).
- Exit `1` — one or more sub-checks failed (normal cell failure).
- Exit `50` — all sub-checks passed, but `device_power_state` returned `display_off` or `asleep`. The soak ran against a sleeping device; its result is unreliable. CI should report this as "FAIL (device fell asleep)" rather than a plain pass or fail.

**State handling**:
- `awake` → pass, no action.
- `unknown` → warn but do not fail; `unknown` means tunneld was unavailable or developer mode was off — absence of evidence, not evidence of absence.
- `display_off` / `asleep` → exit 50.

The probe uses spyder's DVT Screenshot instrument, which does not itself reset the idle timer, so calling it at the end of a soak does not make the test self-defeating.

### Visual regression

ge uses spyder's `screenshot` + `diff` commands to catch rendering regressions in matrix cells. Two cells wire in visual regression checks today:

- `ios-sim-tablet-dist` — after the soak + bg/fg pass, before `check_clean_exit`
- `android-emu-tablet-dist` — same position

The check is implemented in `ge/tools/visual-regression.sh` (sourced by `matrix-cell.sh`). It calls `spyder screenshot <device>` to capture the current screen, then `spyder diff` to compare against the stored baseline.

**Where baselines live**: spyder stores baselines in `~/.spyder/visualdiff/<suite>/<case>/` on the developer's machine. They are **not** committed to ge's source tree — binary PNG baselines require their own large-binary git practice, and spyder's own data directory is the canonical location. The trade-off is that baselines are not visible in PR diffs; a note in the PR body explains the baseline-storage choice.

- Suite: `ge-tiltbuggy`
- Case: the matrix cell name (e.g. `ios-sim-tablet-dist`, `android-emu-tablet-dist`)

**Updating baselines**: after a deliberate rendering change, run:

```bash
cd sample/tiltbuggy
make update-baselines
```

This re-runs the two cells with `VR_UPDATE_MODE=1`, which calls `spyder baseline_update` instead of `spyder diff` at the capture point, writing a new PNG to `~/.spyder/visualdiff/ge-tiltbuggy/<cell-id>/...`.

**Pixel tolerance**: the default is `VR_PIXEL_TOLERANCE=8` (on a 0–255 scale). To override for a specific run:

```bash
VR_PIXEL_TOLERANCE=12 make cell.ios-sim-tablet-dist
```

Or when updating baselines:

```bash
VR_PIXEL_TOLERANCE=12 make update-baselines
```

**Exit code 51**: a visual regression mismatch causes the cell to exit with code 51 (deliberately outside spyder's reserved 10–42 range). The artifact directory for the cell contains `vr-<cell>-report.json` (spyder's diff report) and `vr-<cell>-<ts>.png` (the captured screenshot) for inspection.

**Coexistence with imgdiff**: ge's `imgdiff` utility (built by `make ge/imgdiff`) performs byte-exact RMS comparison against committed reference images in `test/refs/`. The two systems complement each other: spyder diff for high-level visual regression (full-frame, device-level screenshots), imgdiff for pixel-exact comparison of specific rendered outputs. Neither replaces the other.

**spyder not installed**: if `spyder` is not in `PATH`, the visual regression check emits a WARN (not a FAIL) and the cell continues. This keeps the cell runnable in environments without spyder. Install spyder and run `spyder serve` before relying on visual regression in CI.

### Spyder pool (one-time setup)

The matrix's iOS sim and Android emu cells pay a ~10–30 s boot cost when no pre-warmed instance exists. `tools/spyder-pool.yaml` commits pool templates for the three matrix platforms so spyder keeps ready instances around.

**One-time setup** (per developer machine, requires spyder v0.17.0+):

```bash
make pool-init
```

This symlinks `tools/spyder-pool.yaml` to `~/.spyder/pool.yaml`, restarts the spyder daemon, and warms one instance per template (~30–60 s total). The symlink means any future changes to `tools/spyder-pool.yaml` take effect on the next daemon restart without re-running `pool-init`.

**Drain** (optional — frees emulator resources when not in use):

```bash
make pool-drain
```

This shuts down all pool instances and removes the symlink.

**Pool templates** (defined in `tools/spyder-pool.yaml`):

| Template | Platform | Device | Runtime |
|----------|----------|--------|---------|
| `ios-phone` | iOS sim | iPhone 16 Pro | iOS 18.4 |
| `ios-tablet` | iOS sim | iPad Air 11-inch (M4) | iOS 18.4 |
| `android-phone` | Android emu | Pixel 9 Pro XL | android-36, google_apis_playstore |

The pool is transparent to the matrix — cells acquire a device normally, and spyder's resolver prefers a warm pool instance over creating a fresh one.
