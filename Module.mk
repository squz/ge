# ge engine module
# Included by a consuming project's Makefile.
#
# Typical usage — a minimal app Makefile looks like:
#
#   ge          := ge
#   APP_NAME    := mygame
#   APP_SRC     := src/main.cpp src/Scene.cpp
#   APP_SHADERS  = $(BUILD_DIR)/shaders/simple.h   # `=`: Module.mk sets BUILD_DIR
#
#   -include $(ge)/Module.mk
#   $(ge)/Module.mk:
#           git submodule update --init --recursive
#
# Module.mk derives the binary path ($(APP)=bin/$(APP_NAME)), object list,
# link rule, compile rule, default `all` target and `run`/`clean`.
#
# The `ge` variable is the relative path from the app Makefile to the ge
# repository root. Submodule apps use the default `ge := ge`. In-tree
# samples that live inside the ge repo set it to `../..` etc.
#
# Output paths under $(BUILD_DIR) always use a literal `ge/` namespace
# so objects land in sane locations regardless of where `$(ge)` points.
ge ?= ge

# ────────────────────────────────────────────────
# Build configuration (app-overridable)
# ────────────────────────────────────────────────

# 🎯T92.2.2 Server build variant: `make GE_SERVER=1` compiles ge::run to the
# hidden-window streaming path (-DGE_SERVER_BUILD, below) and emits a distinct
# binary (bin/<app>-server) into a distinct object dir (so its SessionHost.o,
# built with the flag, never clobbers the desktop build's). Plain `make` is the
# desktop/windowed build. The app source is identical in both.
BUILD_DIR ?= build$(if $(GE_SERVER),-server)
CXX       ?= clang++
CC        ?= clang

# ────────────────────────────────────────────────
# make controls
# ────────────────────────────────────────────────

# Parallelism: a default, not a command (🎯T196). Honours -j / MAKEFLAGS and
# `ge/JOBS`; see tools/jobs.mk and AGENTS.md ("Build parallelism").
include $(ge)/tools/jobs.mk

# ────────────────────────────────────────────────
# Variables exported to parent
# ────────────────────────────────────────────────

ge/INCLUDES = \
	-I$(ge)/include \
	-I$(ge)/vendor/include \
	-I$(ge)/vendor/github.com/gabime/spdlog/include \
	-I$(ge)/vendor/github.com/libsdl-org/SDL/include \
	-I$(ge)/vendor/sdl3/include \
	-I$(ge)/vendor/github.com/erincatto/box2d/include \
	-I$(ge)/vendor/github.com/chriskohlhoff/asio/include \
	-I$(ge)/vendor/github.com/marcelocantos/deepparser/src \
	-I$(ge)/vendor/github.com/sammycage/lunasvg/include \
	-I/opt/homebrew/opt/freetype/include/freetype2 \
	-DSQLITE_ENABLE_SESSION -DSQLITE_ENABLE_PREUPDATE_HOOK -DSQLITE_ENABLE_DESERIALIZE \
	-DLUNASVG_BUILD_STATIC \
	-I$(ge)/vendor/github.com/floooh/sokol \
	-I$(ge)/tools/sokol-dispatch/generated \
	$(if $(GE_SERVER),-I$(ge/ASTCENC_DIR)/Source -DGE_HAS_ASTCENC) \
	$(if $(GE_SERVER),-I$(ge)/vendor/github.com/xiph/opus/include)

# The backend translation units under src/render supply SOKOL_IMPL.
# T38: bgfx/bx/bimg vendor compile retired; the empty ge/BGFX_* shim
# variables were removed in the 🎯T98 cleanup (an undefined make variable
# expands to nothing, so any external Makefile that still referenced them
# is unaffected).

# SDL3 libraries (static, vendored)
ge/SDL3_LIB = $(ge)/vendor/sdl3/lib/macos-arm64/libSDL3.a
ge/SDL3_IMAGE_LIB = $(ge)/vendor/sdl3/lib/macos-arm64/libSDL3_image.a
ge/SDL3_TTF_LIB = $(ge)/vendor/sdl3/lib/macos-arm64/libSDL3_ttf.a
ge/FREETYPE_LIB = $(ge)/vendor/sdl3/lib/macos-arm64/libfreetype.a
ge/HARFBUZZ_LIB = $(ge)/vendor/sdl3/lib/macos-arm64/libharfbuzz.a
ge/PLUTOSVG_LIB = $(ge)/vendor/sdl3/lib/macos-arm64/libplutosvg.a
ge/PLUTOVG_LIB = $(ge)/vendor/sdl3/lib/macos-arm64/libplutovg.a
ge/SDL_LIBS = $(ge/SDL3_LIB) $(ge/SDL3_IMAGE_LIB) $(ge/SDL3_TTF_LIB) $(ge/FREETYPE_LIB) $(ge/HARFBUZZ_LIB) $(ge/PLUTOSVG_LIB) $(ge/PLUTOVG_LIB)

# 🎯T190 / 🎯T195 — cook the vendor SDL archives on demand.
#
# Phase 1 of the LFS exit (97f244c) deleted every vendor/sdl3/lib/**/*.a and
# put nothing in their place: prebuilt/ gained tools/ensure-prebuilt.sh, this
# set gained nothing. A consumer with zero archives could build iOS and
# Android and then died on the desktop link with seven
# "no such file or directory". These rules give the desktop (and iOS) legs
# the same cook-what-you-link contract.
#
# Make runs the recipe once per missing archive, and under -j concurrently;
# ensure-sdl.sh takes a mutex and fast-exits when the set is already there,
# so one cook serves all seven.
$(ge)/vendor/sdl3/lib/macos-arm64/lib%.a:
	$(ge/JOBSERVER)@$(ge)/tools/ensure-sdl.sh macos-arm64

$(ge)/vendor/sdl3/lib/ios-arm64/lib%.a:
	$(ge/JOBSERVER)@$(ge)/tools/ensure-sdl.sh ios-arm64

$(ge)/vendor/sdl3/lib/ios-arm64-simulator/lib%.a:
	$(ge/JOBSERVER)@$(ge)/tools/ensure-sdl.sh ios-arm64-simulator

# macOS frameworks needed by any ge desktop app (SDL3 + sokol/Metal + VideoToolbox +
# CoreMotion). Apps can extend via FRAMEWORKS += ... after the include.
ge/FRAMEWORKS = \
    -framework Metal -framework MetalKit -framework QuartzCore \
    -framework Cocoa -framework IOKit -framework CoreFoundation \
    -framework Carbon -framework CoreAudio -framework AudioToolbox \
    -framework CoreHaptics -framework GameController -framework CoreVideo \
    -framework ForceFeedback -framework AVFoundation -framework CoreMedia \
    -framework UniformTypeIdentifiers -framework CoreGraphics \
    -framework VideoToolbox -framework CoreMotion -framework StoreKit

# Core engine sources — pulled from the canonical manifest at
# tools/ge-sources.mk so Module.mk and tools/prebuild.sh stay in sync.
# Module.mk targets a macOS desktop / Apple consumer, hence the
# DIRECT_APPLE_DESKTOP rollup; the BROKERED suffix layers on the
# wire/networking sources when a consumer builds in non-direct mode.
include $(ge)/tools/ge-sources.mk

# Prefix every relative path with $(ge)/ so existing $(ge/SRC_*) consumers
# keep working without each having to learn the new file's path style.
ge/SRC_DIRECT   := $(addprefix $(ge)/,$(GE_SRC_DIRECT_APPLE_DESKTOP))
ge/SRC_BROKERED := $(addprefix $(ge)/,$(GE_SRC_BROKERED))

# T38: brokered streaming sources still reference bgfx and are not being
# ported in this phase. Direct-only build for libge.a until the bridge
# subsystem is ported.
# 🎯T128.2.2: Server builds add recording and a headless backend to the shared dispatch path.
ge/SRC_SERVER_SOKOL := $(if $(GE_SERVER), \
	$(ge)/src/SokolRecord.cpp \
	$(ge)/src/render/SokolBackendDummy.c \
	$(ge)/tools/sokol-dispatch/generated/ge_sokol_record_table.c)

# 🎯T218: server builds capture game audio and Opus-encode it for the player.
ge/SRC_SERVER_AUDIO := $(if $(GE_SERVER),$(ge)/src/bridge/StreamAudio.cpp)

ge/SRC = $(ge/SRC_DIRECT) $(ge/SRC_BROKERED) $(ge/SRC_SERVER_SOKOL) $(ge/SRC_SERVER_AUDIO)

ge/OBJ = $(patsubst $(ge)/src/%.cpp,$(BUILD_DIR)/ge/src/%.o,$(filter $(ge)/src/%.cpp,$(ge/SRC))) \
         $(patsubst $(ge)/src/%.mm,$(BUILD_DIR)/ge/src/%.o,$(filter $(ge)/src/%.mm,$(ge/SRC))) \
         $(patsubst $(ge)/src/%.c,$(BUILD_DIR)/ge/src/%.o,$(filter $(ge)/src/%.c,$(ge/SRC))) \
         $(patsubst $(ge)/tools/%.cpp,$(BUILD_DIR)/ge/tools/%.o,$(filter $(ge)/tools/%.cpp,$(ge/SRC))) \
         $(patsubst $(ge)/tools/%.mm,$(BUILD_DIR)/ge/tools/%.o,$(filter $(ge)/tools/%.mm,$(ge/SRC))) \
         $(patsubst $(ge)/tools/%.c,$(BUILD_DIR)/ge/tools/%.o,$(filter $(ge)/tools/%.c,$(ge/SRC)))
ge/LIB = $(BUILD_DIR)/libge.a

# Desktop player (H.264 receiver). Built on demand via `make player`.
# Stream player is owned by spyder (protocol-only coupling); ge builds no
# player binary. tools/player_orientation_* stay for DirectRenderHost.

# Small helper CLIs, built on demand.
ge/IMGDIFF = bin/imgdiff

# sokol-shdc shader cross-compiler (vendored binary; macOS-arm64 host only
# for now — Linux/Windows hosts would point at a different bin/<host>/ dir).
# Parent lists desired `.h` outputs (e.g. `$(BUILD_DIR)/shaders/simple.h`);
# Module.mk's pattern rules generate them from matching `.glsl` sources.
ge/SOKOL_SHDC = $(ge)/vendor/github.com/floooh/sokol-tools-bin/bin/osx_arm64/sokol-shdc

# Target shader languages emitted into each generated header. sokol-shdc
# bakes all listed backends into one sokol_shader_desc — at runtime
# sokol_gfx picks the right one based on sg_query_backend(). The set is
# the union of every backend SokolContext.mm / SokolContext_android.cpp
# can pick: Metal on macOS + iOS device + iOS simulator, GLES3 (GLSL
# 300 es) on Android GLES.
#
# metal_sim (🎯T84) is mandatory: the Apple-Silicon iOS Simulator reports
# SG_BACKEND_METAL_SIMULATOR from sg_query_backend(), a distinct enum from
# SG_BACKEND_METAL_IOS. Without a metal_sim slot the generated
# <name>_shader_desc() returns NULL for that backend and sg_make_shader
# aborts ("Assertion failed: (desc)") on the first SpriteBatch::submit.
ge/SOKOL_SHDC_LANGS ?= metal_macos:metal_ios:metal_sim:glsl300es:spirv_vk

# Parent defines its shader source directory (default `shaders`).
ge/SHADER_DIR ?= shaders

# ge's own internal render shaders. Consumers depend on $(ge/RENDER_SHADERS)
# so the headers exist on disk at compile time — the sprite/render code
# `#include`s them out of build/ge/shaders/.
# T38: ge_compose.* dropped (compose pass stripped from DirectRenderHost).
# ge_sprite.h (ge::Sprite/SpriteBatch) + ge_debug.h (🎯T97 ge::debug overlay) +
# ge_solid.h (ge::drawSolid unlit mesh fill), each generated from the matching
# .glsl in $(ge/RENDER_SHADER_DIR).
ge/RENDER_SHADER_DIR = $(ge)/src/render/shaders
ge/RENDER_SHADERS = \
	$(BUILD_DIR)/ge/shaders/ge_sprite.h \
	$(BUILD_DIR)/ge/shaders/ge_debug.h \
	$(BUILD_DIR)/ge/shaders/ge_solid.h \
	$(BUILD_DIR)/ge/shaders/ge_hint.h

# Android shader variants — no longer separated (sokol-shdc bakes all
# backends into one header per shader). Kept as aliases of the base set
# so existing references in this Makefile and consumer Makefiles continue
# to expand to the same target list.
ge/APP_SHADERS_SPIRV    = $(APP_SHADERS)
ge/RENDER_SHADERS_SPIRV = $(ge/RENDER_SHADERS)
ge/APP_SHADERS_GLES     = $(APP_SHADERS)
ge/RENDER_SHADERS_GLES  = $(ge/RENDER_SHADERS)

# Texture encoder (used by precompute tools + ge-texenc, NOT part of libge.a)
ge/TEXTURE_ENCODER_SRC = $(ge)/src/TextureEncoder.cpp
ge/TEXTURE_ENCODER_OBJ = $(BUILD_DIR)/ge/src/TextureEncoder.o

# Offline ASTC / ETC2 libraries for ge-texenc (and consumer precompute tools).
# Not linked into libge.a — cook path only (🎯T167).
ge/ASTCENC_DIR = $(ge)/vendor/github.com/ARM-software/astc-encoder
ge/ASTCENC_SRC = $(filter-out $(wildcard $(ge/ASTCENC_DIR)/Source/astcenccli_*.cpp),$(wildcard $(ge/ASTCENC_DIR)/Source/*.cpp))
ge/ASTCENC_OBJ = $(patsubst $(ge/ASTCENC_DIR)/Source/%.cpp,$(BUILD_DIR)/ge/vendor/astcenc/%.o,$(ge/ASTCENC_SRC))
ge/ASTCENC_LIB = $(BUILD_DIR)/ge/libastcenc.a
# Disable x86 SIMD; enable NEON on arm64 hosts (Apple Silicon / Android NDK cook).
ge/ASTCENC_SIMD = -DASTCENC_SSE=0 -DASTCENC_AVX=0 -DASTCENC_POPCNT=0 \
	$(if $(filter arm64 aarch64,$(shell uname -m 2>/dev/null)),-DASTCENC_NEON=1,-DASTCENC_NEON=0)
ge/ASTCENC_CXXFLAGS = -std=c++17 -O2 $(ge/ASTCENC_SIMD) -I$(ge/ASTCENC_DIR)/Source

ge/ETCPAK_DIR = $(ge)/vendor/github.com/wolfpld/etcpak
ge/ETCPAK_SRC = $(wildcard $(ge/ETCPAK_DIR)/*.cpp)
ge/ETCPAK_OBJ = $(patsubst $(ge/ETCPAK_DIR)/%.cpp,$(BUILD_DIR)/ge/vendor/etcpak/%.o,$(ge/ETCPAK_SRC))
ge/ETCPAK_LIB = $(BUILD_DIR)/ge/libetcpak.a
ge/ETCPAK_CXXFLAGS = -std=c++20 -O2 -I$(ge/ETCPAK_DIR)

# Box2D v3 physics library (C code)
ge/BOX2D_DIR = $(ge)/vendor/github.com/erincatto/box2d
ge/BOX2D_SRC = $(wildcard $(ge/BOX2D_DIR)/src/*.c)
ge/BOX2D_OBJ = $(patsubst $(ge/BOX2D_DIR)/src/%.c,$(BUILD_DIR)/ge/vendor/box2d/%.o,$(ge/BOX2D_SRC))
ge/BOX2D_CFLAGS = -I$(ge/BOX2D_DIR)/include -I$(ge/BOX2D_DIR)/src -O2 -std=c17

# SQLite3 (C code, vendored amalgamation — used by Tweak.h)
ge/SQLITE_SRC = $(ge)/vendor/src/sqlite3.c
ge/SQLITE_OBJ = $(BUILD_DIR)/ge/vendor/sqlite3.o

# Triangle library (C code, used by build-time precompute tools in
# consuming projects). OPT-IN ONLY — not linked into libge.a. Reference
# $(ge/TRIANGLE_OBJ) in your link line explicitly to pull it in.
#
# LICENCE WARNING: Triangle is NOT permissively licensed. Commercial
# distribution requires direct arrangement with Jonathan Shewchuk
# (jrs@cs.berkeley.edu). See NOTICES.md "Triangle (J. R. Shewchuk)"
# for the full terms and the three options if you're shipping a paid
# product. Safe default for commercial builds: do not reference
# $(ge/TRIANGLE_OBJ) anywhere in your Makefile.
ge/TRIANGLE_SRC = $(ge)/vendor/src/triangle.c
ge/TRIANGLE_OBJ = $(BUILD_DIR)/ge/vendor/triangle.o
ge/TRIANGLE_CFLAGS = -O2 -I$(ge)/vendor/include -DTRILIBRARY -DREAL=double -DANSI_DECLARATORS -DNO_TIMER

# lz4 compression (C code, used by sqlpipe)
ge/LZ4_SRC = $(ge)/vendor/src/lz4.c
ge/LZ4_OBJ = $(BUILD_DIR)/ge/vendor/lz4.o

# libopus (xiph/opus, BSD-3-Clause; NOTICES.md) — 🎯T218: a server build
# Opus-encodes the game's audio for the player. Server builds only. Float
# build, portable C (no SIMD dispatch); the source lists are the library's
# own manifests.
ifdef GE_SERVER
ge/OPUS_DIR = $(ge)/vendor/github.com/xiph/opus
-include $(ge/OPUS_DIR)/celt_sources.mk
-include $(ge/OPUS_DIR)/silk_sources.mk
-include $(ge/OPUS_DIR)/opus_sources.mk
ge/OPUS_SRC = $(addprefix $(ge/OPUS_DIR)/,$(CELT_SOURCES) $(SILK_SOURCES) \
	$(SILK_SOURCES_FLOAT) $(OPUS_SOURCES) $(OPUS_SOURCES_FLOAT))
ge/OPUS_OBJ = $(patsubst $(ge/OPUS_DIR)/%.c,$(BUILD_DIR)/ge/vendor/opus/%.o,$(ge/OPUS_SRC))
ge/OPUS_CFLAGS = -std=c11 -O2 -DOPUS_BUILD -DUSE_ALLOCA -DHAVE_LRINTF -DHAVE_LRINT \
	-I$(ge/OPUS_DIR)/include -I$(ge/OPUS_DIR)/celt -I$(ge/OPUS_DIR)/silk \
	-I$(ge/OPUS_DIR)/silk/float

$(BUILD_DIR)/ge/vendor/opus/%.o: $(ge/OPUS_DIR)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(ge/OPUS_CFLAGS) -MMD -MP -c $< -o $@
endif

# lunasvg + bundled plutovg (vendored from sammycage/lunasvg).
#
# lunasvg is the canonical SVG rasterizer used by `ge::rasterizeSvg`. It depends
# on plutovg for 2D rendering; lunasvg ships its own pinned plutovg as a nested
# subdirectory and we compile that copy rather than the SDL3-prebuilt
# libplutovg.a (which is a much older 0.0.x release used by SDL_ttf for color
# emoji glyphs, see vendor/sdl3/lib/macos-arm64/libplutosvg.a). The two are not
# symbol-compatible; to avoid clashes at app link time, lunasvg's plutovg is
# kept namespace-isolated — see the rename header / `-include` flag below
# (added in T42.2 when the public API ships).
ge/LUNASVG_DIR = $(ge)/vendor/github.com/sammycage/lunasvg
ge/PLUTOVG_DIR = $(ge/LUNASVG_DIR)/plutovg

ge/LUNASVG_SRC = $(wildcard $(ge/LUNASVG_DIR)/source/*.cpp)
ge/LUNASVG_OBJ = $(patsubst $(ge/LUNASVG_DIR)/source/%.cpp,$(BUILD_DIR)/ge/vendor/lunasvg/%.o,$(ge/LUNASVG_SRC))

ge/PLUTOVG_SRC = $(wildcard $(ge/PLUTOVG_DIR)/source/*.c)
ge/PLUTOVG_OBJ = $(patsubst $(ge/PLUTOVG_DIR)/source/%.c,$(BUILD_DIR)/ge/vendor/plutovg/%.o,$(ge/PLUTOVG_SRC))

ge/LUNASVG_CXXFLAGS = -O2 -std=c++17 -fvisibility=hidden \
    -DLUNASVG_BUILD -DLUNASVG_BUILD_STATIC -DPLUTOVG_BUILD_STATIC \
    -I$(ge/LUNASVG_DIR)/include -I$(ge/LUNASVG_DIR)/source -I$(ge/PLUTOVG_DIR)/include
ge/PLUTOVG_CFLAGS = -O2 -std=c11 -fvisibility=hidden \
    -DPLUTOVG_BUILD -DPLUTOVG_BUILD_STATIC \
    -I$(ge/PLUTOVG_DIR)/include -I$(ge/PLUTOVG_DIR)/source

# deepparser / liteparser (C code, used by sqlpipe for query analysis).
# sqlpipe >=0.29 needs deepparser's sqldeep AST extensions (not sqliteai liteparser).
ge/LITEPARSER_DIR = $(ge)/vendor/github.com/marcelocantos/deepparser/src
ge/LITEPARSER_SRC = $(addprefix $(ge/LITEPARSER_DIR)/,arena.c liteparser.c lp_tokenize.c lp_unparse.c parse.c)
ge/LITEPARSER_OBJ = $(patsubst $(ge/LITEPARSER_DIR)/%.c,$(BUILD_DIR)/ge/vendor/liteparser/%.o,$(ge/LITEPARSER_SRC))

# Vendor C++ libraries (compiled into libge.a)
ge/VENDOR_CPP_SRC = $(ge)/vendor/src/sqlpipe.cpp
ge/VENDOR_CPP_OBJ = $(patsubst $(ge)/vendor/src/%.cpp,$(BUILD_DIR)/ge/vendor/%.o,$(ge/VENDOR_CPP_SRC))

# Test sources
ge/TEST_SRC = \
	$(ge)/src/main_test.cpp \
	$(ge)/src/manifest_test.cpp \
	$(ge)/src/DampedRotation_test.cpp \
	$(ge)/src/DeviceTier_test.cpp \
	$(ge)/src/GlobeController_test.cpp \
	$(ge)/src/hint_test.cpp \
	$(ge)/src/hint_hand_art_test.cpp \
	$(ge)/src/hint_input_test.cpp \
	$(ge)/src/Rect_test.cpp \
	$(ge)/src/Rect_constexpr_test.cpp \
	$(ge)/src/svg_test.cpp \
	$(ge)/src/png_test.cpp \
	$(ge)/src/texture_load_test.cpp \
	$(ge)/src/TextureEncoder_test.cpp \
	$(ge)/src/tilepack_load_test.cpp \
	$(ge)/src/CubeSphere_test.cpp \
	$(ge)/src/TilePackFormat_test.cpp \
	$(ge)/src/text_test.cpp \
	$(ge)/src/sprite_test.cpp \
	$(ge)/src/appchannel_test.cpp \
	$(ge)/src/appchannel_dialin_test.cpp \
	$(ge)/src/commentary_commands_test.cpp \
	$(ge)/src/commentary_clip_test.cpp \
	$(ge)/src/commentary_detect_test.cpp \
	$(ge)/src/engine_overlay_test.cpp \
	$(ge)/src/review_test.cpp \
	$(ge)/src/tts_state_test.cpp \
	$(ge)/src/commentary_test.cpp \
	$(ge)/src/peer_proof_test.cpp \
	$(ge)/src/devupdate_test.cpp \
	$(ge)/src/appchannel_scoping_test.cpp \
$(ge)/src/metrics_test.cpp \
	$(ge)/src/MemoryFootprint_test.cpp \
	$(ge)/src/box2d_slice_test.cpp \
	$(ge)/src/transform_test.cpp \
	$(ge)/src/Ortho_test.cpp \
	$(ge)/src/gesture_test.cpp \
	$(ge)/src/layout_test.cpp \
	$(ge)/src/button_test.cpp \
	$(ge)/src/long_press_test.cpp \
	$(ge)/src/sdl_input_test.cpp \
	$(ge)/src/iap_test.cpp \
	$(ge)/src/iap_ledger_test.cpp \
	$(ge)/src/iap_play_billing_test.cpp \
	$(ge)/src/iap_local_test.cpp \
	$(ge)/src/iap_glass_test.cpp \
	$(ge)/src/audio_test.cpp \
	$(ge)/src/debug_test.cpp \
	$(ge)/src/Context_test.cpp \
	$(ge)/src/render_on_demand_test.cpp \
	$(ge)/src/Signal_test.cpp \
	$(ge)/src/render/RefreshRateBoost_test.cpp \
	$(ge)/src/render/SensorControl_test.cpp \
	$(ge)/src/wire_input_test.cpp \
	$(ge)/src/text_input_test.cpp \
	$(ge)/src/VideoRoundtrip_test.cpp \
	$(ge)/src/H264Sps_test.cpp \
	$(ge)/src/StreamPerf_test.cpp \
	$(ge)/src/GlassPace_test.cpp \
	$(ge)/src/CmdStream_test.cpp \
	$(ge)/src/CmdStreamSg_test.cpp \
	$(ge)/src/Etc2Decode_test.cpp \
	$(ge)/src/AccelScreen_test.cpp \
	$(ge)/src/LayoutState_test.cpp \
	$(ge)/src/PresentRotation_test.cpp \
	$(ge)/src/SystemEdgeGuard_test.cpp \
	$(ge)/src/BackPresses_test.cpp \
	$(ge)/src/AccelSynth_test.cpp \
	$(ge)/src/SeatPolicy_test.cpp \
	$(ge)/src/PlayerCaps_test.cpp \
	$(ge)/src/MotionStream_test.cpp \
	$(ge)/src/effects_test.cpp \
	$(ge)/src/ViewerMetrics_test.cpp \
	$(ge)/src/StreamDbPolicy_test.cpp
ge/TEST_OBJ = $(patsubst $(ge)/src/%.cpp,$(BUILD_DIR)/ge/src/%.o,$(ge/TEST_SRC))

# Shared variables (parent can += to extend)
CLEAN = bin build
COMPILE_DB_DEPS = $(ge/SRC) $(ge/TEST_SRC) $(ge)/Module.mk $(APP_SRC) Makefile

# ────────────────────────────────────────────────
# Default compile/link flags (app-overridable)
# ────────────────────────────────────────────────

# Engine-managed base flags. Apps that want to extend CXXFLAGS keep these by
# default (via `CXXFLAGS ?=` below) or reference $(ge/CXXFLAGS_BASE) explicitly
# when constructing their own.
# Server builds also force-include ge/server_sdl_redirect.h (🎯T219.5) so raw
# SDL_OpenURL / clipboard calls in engine and app code act on the glass, never
# on the server host's browser or clipboard.
# Every build force-includes ge/present_sdl_redirect.h (🎯T231): while ge
# presents a game rotated, raw SDL geometry calls in game code describe the
# frame the game draws. Engine objects compile with -DGE_BUILDING_ENGINE,
# which leaves the header inert, and so does GE_SERVER_BUILD.
# A server build is one whatever the consumer does with CXXFLAGS: ge's own
# compile rules add these after $(CXXFLAGS). esfera2 replaces CXXFLAGS (and
# adds -DGE_DIRECT_ONLY), so its `make ge/server` produced a windowed game
# under the -server name that never dialled the relay (found by
# make stream-matrix, 🎯T204.8). Repeating -DGE_SERVER_BUILD or the
# force-include for a consumer that keeps ge/CXXFLAGS_BASE is harmless.
ge/SERVER_FLAGS = $(if $(GE_SERVER),-DGE_SERVER_BUILD -UGE_DIRECT_ONLY -include $(ge)/include/ge/server_sdl_redirect.h)
ge/CXXFLAGS_BASE = -std=c++20 -O2 -g $(ge/INCLUDES) -I$(BUILD_DIR)/ge/shaders -I$(BUILD_DIR)/$(ge/SHADER_DIR) -include $(ge)/include/ge/present_sdl_redirect.h $(if $(GE_SERVER),-DGE_SERVER_BUILD -include $(ge)/include/ge/server_sdl_redirect.h)

CXXFLAGS   ?= $(ge/CXXFLAGS_BASE) -Isrc
SDL_CFLAGS ?= -I$(ge)/vendor/sdl3/include
FRAMEWORKS ?= $(ge/FRAMEWORKS)

# ────────────────────────────────────────────────
# App convention — parent declares APP_NAME / APP_SRC / APP_SHADERS
# ────────────────────────────────────────────────

# Derived from the parent's APP_NAME and APP_SRC. The parent can override
# $(APP) (e.g. to change the binary location) or $(APP_OBJ) (unusual) before
# the include.
APP         ?= bin/$(APP_NAME)$(if $(GE_SERVER),-server)
APP_OBJ     ?= $(patsubst %.cpp,$(BUILD_DIR)/%.o,$(APP_SRC))

# 🎯T221: every generated shader header lives under $(BUILD_DIR), because
# that is where the pattern rules below write them and where the compile
# line's -I$(BUILD_DIR)/$(ge/SHADER_DIR) looks. A literal `build/shaders/x.h`
# works for the desktop build only: `make server` sets BUILD_DIR=build-server,
# finds no rule for build/shaders/x.h and stops ("No rule to make target").
# Write the entries as $(BUILD_DIR)/shaders/<name>.h, assigned with `=` (or
# after BUILD_DIR is set) so the reference expands per build.
ge/APP_SHADERS_OUTSIDE_BUILD_DIR = $(filter-out $(BUILD_DIR)/%,$(APP_SHADERS))
ifneq ($(strip $(ge/APP_SHADERS_OUTSIDE_BUILD_DIR)),)
$(error APP_SHADERS entries outside BUILD_DIR=$(BUILD_DIR): $(ge/APP_SHADERS_OUTSIDE_BUILD_DIR). Write them as $$(BUILD_DIR)/shaders/<name>.h (🎯T221))
endif

# Display name used for iOS / Android bundles and Xcode targets/schemes.
# Defaults to APP_NAME; set to a Pascal-cased variant if you want a pretty
# string on the home screen while keeping a lowercase binary name.
APP_DISPLAY_NAME ?= $(APP_NAME)

# Stripped form of APP_DISPLAY_NAME (no spaces). Used as the Xcode
# target / scheme / xcodeproj file basename — mirrors init-ios.sh's
# APP_BIN_NAME computation so the Module.mk iOS rules can address the
# right .xcodeproj without re-running the init script.
NULL  :=
SPACE := $(NULL) $(NULL)
APP_BIN_NAME = $(subst $(SPACE),,$(APP_DISPLAY_NAME))

# The project file ios/project.rb writes, and so the file every iOS recipe below
# compiles: GE_IOS_XCODEPROJ when set (a game keeps its store project apart from
# the dev one so parallel targets cannot clobber each other), else the default.
ge/IOS_XCODEPROJ = $(if $(strip $(GE_IOS_XCODEPROJ)),$(strip $(GE_IOS_XCODEPROJ)),$(APP_BIN_NAME).xcodeproj)

# Extra static libs/objects the app needs beyond the ge engine (e.g. ship a
# specialized third-party library). Defaults to Box2D since many ge apps use
# it and its link cost is negligible for those that don't.
APP_LIBS    ?= $(ge/BOX2D_OBJ)

# ────────────────────────────────────────────────
# Rules
# ────────────────────────────────────────────────

# Default target — `make` with no args builds the windowed game.
# Parent can declare its own `all:` BEFORE the include to win.
#
# Products are **ge-owned** names. Projects should not invent GE_SERVER=1
# packaging; use `make server` / `make run-server`.
# Player glass: spyder repo (`make player`), not here.
.PHONY: all game server run run-server
all: game

# Which parallelism decision is in force (🎯T196): see tools/jobs.mk.
.PHONY: ge/jobs
ge/jobs:
	@echo "ge/JOBS=$(ge/JOBS) (ncpu $(ge/NCPU)); -j chosen by caller: $(if $(filter-out none,$(ge/JOBS_CHOSEN)),$(if $(filter unknown,$(ge/JOBS_CHOSEN)),unknown (make's command line is unreadable here),yes) - ge adds none,no - $(if $(strip $(ge/JOBS)),ge adds -j$(strip $(ge/JOBS)),ge/JOBS is empty: ge adds none))"
game: $(APP)

# Console stream host — totally different build (build-server/, -DGE_SERVER_BUILD,
# bin/$(APP_NAME)-server). Recursive make isolates variables cleanly; passing
# BUILD_DIR=build-server on the command line also protects consumers whose
# Makefile sets BUILD_DIR with `=` rather than `?=`.
.PHONY: ge/server
server ge/server:
	$(MAKE) GE_SERVER=1 BUILD_DIR=build-server APP_NAME=$(APP_NAME) ge=$(ge) bin/$(APP_NAME)-server

# Relay address is *runtime* env (spyder), not a build mode. Default local daemon.
run-server: server
	GE_SERVER=$${GE_SERVER:-127.0.0.1:3030} ./bin/$(APP_NAME)-server

# Default link rule. Parent can override by declaring its own $(APP) rule.
# The app's own lists expand when the rule runs ($$ + .SECONDEXPANSION), not
# here: a consumer that sets APP_SRC / APP_SHADERS / APP_LIBS after including
# this file (esfera2) otherwise gets empty prerequisites, and a clean
# `make ge/server` links before any object exists (🎯T221).
.SECONDEXPANSION:
$(APP): $$(APP_OBJ) $$(APP_SHADERS) $(ge/RENDER_SHADERS) $(ge/LIB) $$(APP_LIBS) $(ge/SDL_LIBS)
	@mkdir -p $(@D)
	$(CXX) $(APP_OBJ) $(ge/DS_OBJ) $(APP_LIBS) $(ge/LIB) $(ge/SDL_LIBS) $(FRAMEWORKS) -o $@
	$(if $(ge/DS_STAMP),@mkdir -p $(dir $(ge/DS_STAMP)) && echo $(ge/DS_MODE) > $(ge/DS_STAMP))

# App objects — .cpp files under src/ compile into $(BUILD_DIR)/src/*.o.
$(BUILD_DIR)/src/%.o: src/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(ge/SERVER_FLAGS) $(SDL_CFLAGS) -MMD -MP -c $< -o $@

# 🎯T221: an app object may #include a generated shader header (its own from
# APP_SHADERS, or ge's), so the headers are made before any app object
# compiles; a prerequisite on the link rule alone orders nothing in a parallel
# clean build. Order-only, as for $(ge/OBJ) below: the -MMD .d files carry the
# real header dependency for incremental builds. This is a recipe-less rule on
# the object list, not a change to the pattern rule above, so a consumer's own
# $(BUILD_DIR)/src/%.o rule still wins. It covers the app's objects when
# APP_SRC is set before the include (the documented convention).
$(APP_OBJ): | $(APP_SHADERS) $(ge/RENDER_SHADERS)

# Convenience: build and run.
run: $(APP)
	./$(APP)

# Engine + render + bridge objects (.cpp)
$(BUILD_DIR)/ge/src/%.o: $(ge)/src/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(ge/SERVER_FLAGS) -DGE_BUILDING_ENGINE $(SDL_CFLAGS) -MMD -MP -c $< -o $@

# Engine + render + bridge objects (.mm)
$(BUILD_DIR)/ge/src/%.o: $(ge)/src/%.mm
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(ge/SERVER_FLAGS) -DGE_BUILDING_ENGINE $(SDL_CFLAGS) -MMD -MP -c $< -o $@

# Engine C objects (.c) — e.g. SokolBackendDummy.c
$(BUILD_DIR)/ge/src/%.o: $(ge)/src/%.c
	@mkdir -p $(dir $@)
	$(CC) -std=c11 -O2 -g $(ge/INCLUDES) -MMD -MP -c $< -o $@

# sprite.cpp #includes the sokol-shdc-generated ge_sprite.h, so the render
# shader headers must exist before any engine object compiles. The $(APP)
# link rule lists $(ge/RENDER_SHADERS), but lib-only consumers (e.g. the
# unit-test target, which builds $(ge/LIB) without $(APP)) never trigger
# that rule and would fail a clean build with "ge_sprite.h not found".
# Order-only so regenerating a shader doesn't force a full engine rebuild —
# the -MMD .d files capture the real header dependency for incremental builds.
$(ge/OBJ): | $(ge/RENDER_SHADERS)

# tools/ objects (currently just player_orientation_stub.cpp — pulled into
# libge.a so DirectRenderHost::send's playerForceOrientation() call resolves
# without consuming desktop apps having to add the stub object themselves).
$(BUILD_DIR)/ge/tools/%.o: $(ge)/tools/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(ge/SERVER_FLAGS) -DGE_BUILDING_ENGINE $(SDL_CFLAGS) -MMD -MP -c $< -o $@

# Tools ObjC++ objects (.mm) — e.g. player_capture_apple.mm
$(BUILD_DIR)/ge/tools/%.o: $(ge)/tools/%.mm
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(ge/SERVER_FLAGS) -DGE_BUILDING_ENGINE $(SDL_CFLAGS) -MMD -MP -c $< -o $@

# Tools C objects (.c) — T107/T128.2.2 sokol dispatch + record table
$(BUILD_DIR)/ge/tools/%.o: $(ge)/tools/%.c
	@mkdir -p $(dir $@)
	$(CC) -std=c11 -O2 -g $(ge/INCLUDES) -MMD -MP -c $< -o $@

# Static library
$(ge/LIB): $(ge/OBJ) $(ge/SQLITE_OBJ) $(ge/LZ4_OBJ) $(ge/LITEPARSER_OBJ) $(ge/VENDOR_CPP_OBJ) $(ge/LUNASVG_OBJ) $(ge/PLUTOVG_OBJ) $(if $(GE_SERVER),$(ge/ASTCENC_OBJ) $(ge/OPUS_OBJ))
	@mkdir -p $(dir $@)
	libtool -static -o $@ $^

# Vendor C++ sources
$(BUILD_DIR)/ge/vendor/%.o: $(ge)/vendor/src/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -MMD -MP -c $< -o $@

# Box2D library
$(BUILD_DIR)/ge/vendor/box2d/%.o: $(ge/BOX2D_DIR)/src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(ge/BOX2D_CFLAGS) -MMD -MP -c $< -o $@

# SQLite3 (C amalgamation)
$(ge/SQLITE_OBJ): $(ge/SQLITE_SRC)
	@mkdir -p $(dir $@)
	$(CC) -O2 -I$(ge)/vendor/include -DSQLITE_ENABLE_SESSION -DSQLITE_ENABLE_PREUPDATE_HOOK -DSQLITE_ENABLE_DESERIALIZE -c $< -o $@

# lz4 compression
$(ge/LZ4_OBJ): $(ge/LZ4_SRC)
	@mkdir -p $(dir $@)
	$(CC) -O2 -I$(ge)/vendor/include -c $< -o $@

# liteparser
$(BUILD_DIR)/ge/vendor/liteparser/%.o: $(ge/LITEPARSER_DIR)/%.c
	@mkdir -p $(dir $@)
	$(CC) -w -O2 -I$(ge/LITEPARSER_DIR) -c $< -o $@

# Triangle library
$(ge/TRIANGLE_OBJ): $(ge/TRIANGLE_SRC)
	@mkdir -p $(dir $@)
	$(CC) $(ge/TRIANGLE_CFLAGS) -c $< -o $@

# lunasvg (C++17) — SVG rasterizer used by ge::rasterizeSvg.
$(BUILD_DIR)/ge/vendor/lunasvg/%.o: $(ge/LUNASVG_DIR)/source/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(ge/LUNASVG_CXXFLAGS) -MMD -MP -c $< -o $@

# plutovg (C11) — 2D vector backend bundled by lunasvg.
$(BUILD_DIR)/ge/vendor/plutovg/%.o: $(ge/PLUTOVG_DIR)/source/%.c
	@mkdir -p $(dir $@)
	$(CC) $(ge/PLUTOVG_CFLAGS) -MMD -MP -c $< -o $@

# sokol-shdc shader compilation. Parent lists desired `.h` outputs (e.g.
# in APP_SHADERS) and makes its app depend on them. Pattern rules below
# emit a single header per .glsl with embedded bytecode for every backend
# in $(ge/SOKOL_SHDC_LANGS).
$(BUILD_DIR)/$(ge/SHADER_DIR)/%.h: $(ge/SHADER_DIR)/%.glsl $(ge/SOKOL_SHDC)
	@mkdir -p $(dir $@)
	$(ge/SOKOL_SHDC) -i $< -o $@ -l $(ge/SOKOL_SHDC_LANGS) -f sokol
	@python3 $(ge)/tools/sokol-dispatch/inject-shader-reg.py $@

$(BUILD_DIR)/ge/shaders/%.h: $(ge/RENDER_SHADER_DIR)/%.glsl $(ge/SOKOL_SHDC)
	@mkdir -p $(dir $@)
	$(ge/SOKOL_SHDC) -i $< -o $@ -l $(ge/SOKOL_SHDC_LANGS) -f sokol
	@python3 $(ge)/tools/sokol-dispatch/inject-shader-reg.py $@

# Player binary is owned by spyder (no path coupling from ge → spyder).
.PHONY: player
player ge/player:
	@echo "error: stream player lives in the spyder repo."
	@echo "  cd <spyder-checkout> && make player"
	@exit 1

# imgdiff helper — used by matrix-test.sh for reference-image checks.
.PHONY: ge/imgdiff
ge/imgdiff: $(ge/IMGDIFF)

$(ge/IMGDIFF): $(ge)/tools/imgdiff.cpp
	@mkdir -p $(@D)
	$(CXX) -std=c++20 -O2 -I$(ge)/include -I$(ge)/vendor/include $< -o $@

# ────────────────────────────────────────────────
# Compressed texture cook (🎯T167 — pipeline / cook half)
#
# ge-texenc encodes RGBA PNG → .astc.getex / .etc2.getex / .png.getex
# (format by output extension; see ge::textureToFile). Pattern rules below
# fire when a consumer lists the getex path as a Make dependency:
#
#   # after -include ge/Module.mk
#   CUBEMAP_PNG  := $(wildcard data/textures/cubemap/face_*.png)
#   CUBEMAP_ASTC := $(CUBEMAP_PNG:.png=.astc.getex)
#   data: $(CUBEMAP_ASTC)
#
# Runtime load / platform pick is a separate ge surface (T167 load half).
# ────────────────────────────────────────────────
ge/TEXENC = bin/ge-texenc
ge/TEXENC_CXXFLAGS = -std=c++20 -O2 \
	-I$(ge)/include -I$(ge)/vendor/include \
	-I$(ge)/vendor/github.com/gabime/spdlog/include \
	-I$(ge/ASTCENC_DIR)/Source -I$(ge/ETCPAK_DIR)

.PHONY: ge/texenc
ge/texenc: $(ge/TEXENC)

$(BUILD_DIR)/ge/vendor/astcenc/%.o: $(ge/ASTCENC_DIR)/Source/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(ge/ASTCENC_CXXFLAGS) -c $< -o $@

$(ge/ASTCENC_LIB): $(ge/ASTCENC_OBJ)
	@mkdir -p $(dir $@)
	libtool -static -o $@ $^

$(BUILD_DIR)/ge/vendor/etcpak/%.o: $(ge/ETCPAK_DIR)/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(ge/ETCPAK_CXXFLAGS) -c $< -o $@

$(ge/ETCPAK_LIB): $(ge/ETCPAK_OBJ)
	@mkdir -p $(dir $@)
	libtool -static -o $@ $^

$(ge/TEXTURE_ENCODER_OBJ): $(ge)/src/TextureEncoder.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(ge/TEXENC_CXXFLAGS) -c $< -o $@

$(ge/TEXENC): $(ge)/tools/texenc.cpp $(ge/TEXTURE_ENCODER_OBJ) $(ge/ASTCENC_LIB) $(ge/ETCPAK_LIB)
	@mkdir -p $(@D)
	$(CXX) $(ge/TEXENC_CXXFLAGS) $< $(ge/TEXTURE_ENCODER_OBJ) $(ge/ASTCENC_LIB) $(ge/ETCPAK_LIB) -o $@

# Stem pattern: path/foo.png → path/foo.astc.getex (etc.). Consumers depend on
# the outputs; they never invoke ge-texenc by hand.
%.astc.getex: %.png | $(ge/TEXENC)
	@mkdir -p $(dir $@)
	$(ge/TEXENC) $< $@

%.etc2.getex: %.png | $(ge/TEXENC)
	@mkdir -p $(dir $@)
	$(ge/TEXENC) $< $@

%.png.getex: %.png | $(ge/TEXENC)
	@mkdir -p $(dir $@)
	$(ge/TEXENC) $< $@

# ────────────────────────────────────────────────
# Tile-pack cook (🎯T168.1 — cube-sphere pyramid / cook half)
#
# ge-texpack cooks a JSON-configured set of equirectangular planes into one
# .getp tile pack (header/plane-descs/index/blobs — see TilePackFormat.h).
# The cook itself lives in tools/TilePackWriter.cpp (not linked into
# libge.a — same opt-in convention as TextureEncoder.cpp above) so the
# round-trip doctest (src/TilePackFormat_test.cpp) can call
# ge::cookTilePack() directly instead of shelling out to the CLI; that's
# also why $(ge/TILEPACKWRITER_OBJ) and $(ge/ASTCENC_LIB) are added to the
# unit-test link line below, alongside ge/TEST_BIN's normal prerequisites.
#
# Runtime load is TilePyramid (T168.2, TilePack.h) — a separate ge surface.
# ────────────────────────────────────────────────
ge/TEXPACK = bin/ge-texpack
ge/TEXPACK_CXXFLAGS = -std=c++20 -O2 \
	-I$(ge)/include -I$(ge)/vendor/include \
	-I$(ge)/vendor/github.com/gabime/spdlog/include \
	-I$(ge/ASTCENC_DIR)/Source

.PHONY: ge/texpack
ge/texpack: $(ge/TEXPACK)

ge/TILEPACKWRITER_OBJ = $(BUILD_DIR)/ge/tools/TilePackWriter.o

$(ge/TILEPACKWRITER_OBJ): $(ge)/tools/TilePackWriter.cpp $(ge)/tools/TilePackWriter.h
	@mkdir -p $(dir $@)
	$(CXX) $(ge/TEXPACK_CXXFLAGS) -c $< -o $@

# CubeSphere.o (face/tile math the cook samples through) is otherwise only
# ever built as part of libge.a; ge-texpack links it standalone via the
# generic $(BUILD_DIR)/ge/src/%.o pattern rule above so it doesn't have to
# pull in the rest of the engine (sokol/SDL/etc.) just to run the cook CLI.
ge/CUBESPHERE_OBJ = $(BUILD_DIR)/ge/src/CubeSphere.o

$(ge/TEXPACK): $(ge)/tools/texpack.cpp $(ge/TILEPACKWRITER_OBJ) $(ge/CUBESPHERE_OBJ) $(ge/ASTCENC_LIB)
	@mkdir -p $(@D)
	$(CXX) $(ge/TEXPACK_CXXFLAGS) $< $(ge/TILEPACKWRITER_OBJ) $(ge/CUBESPHERE_OBJ) $(ge/ASTCENC_LIB) -o $@

# icon-gen — build-time app-icon expander (🎯T50). Takes a single source SVG
# and writes both platforms' icon resource layouts via ge::rasterizeSvgToPixels.
# Same link line as the player ($(ge/PLAYER) above): linking libge.a pulls in
# its sokol / SDL render symbols even though icon-gen only calls the CPU
# rasterization path.
ge/ICON_GEN = bin/ge-icon-gen

.PHONY: ge/icon-gen
ge/icon-gen: $(ge/ICON_GEN)

$(ge/ICON_GEN): $(ge)/tools/icon-gen.cpp $(ge/LIB) $(ge/SDL_LIBS)
	@mkdir -p $(@D)
	$(CXX) -std=c++20 -O2 $(ge/INCLUDES) $< $(ge/LIB) $(ge/SDL_LIBS) $(FRAMEWORKS) -o $@

# app-icons — convention-driven invocation of icon-gen. Reads icons/icon.svg
# from the consuming project's root and writes into the existing ios/ and
# android/ directories (assumes ge/ios-init / ge/android-init have run).
#
# Override knobs: ge/APP_ICON_SVG, ge/APP_ICON_BG_COLOR, ge/APP_ICON_IOS_OUT,
# ge/APP_ICON_ANDROID_RES_OUT.
ge/APP_ICON_SVG            ?= icons/icon.svg
# Hex fill color for the Android adaptive-icon background. NO '#' here —
# Make treats '#' as the start of a comment and would set this to empty.
# icon-gen prepends '#' itself.
ge/APP_ICON_BG_COLOR       ?= FFFFFF
ge/APP_ICON_IOS_OUT        ?= ios/Assets.xcassets/AppIcon.appiconset
ge/APP_ICON_ANDROID_RES_OUT?= android/app/src/main/res
# Project files that the wire-icons step patches idempotently so the
# generated icon resources are actually picked up by the native build.
ge/APP_ICON_IOS_INFOPLIST  ?= ios/Info.plist
ge/APP_ICON_IOS_CMAKELISTS ?= ios/CMakeLists.txt
ge/APP_ICON_ANDROID_MANIFEST ?= android/app/src/main/AndroidManifest.xml

.PHONY: ge/app-icons
ge/app-icons: $(ge/ICON_GEN) $(ge/APP_ICON_SVG)
	$(ge/ICON_GEN) \
	    --svg "$(ge/APP_ICON_SVG)" \
	    --ios-out "$(ge/APP_ICON_IOS_OUT)" \
	    --android-res-out "$(ge/APP_ICON_ANDROID_RES_OUT)" \
	    --bg-color "$(ge/APP_ICON_BG_COLOR)"
	$(ge)/tools/wire-icons.py \
	    --ios-info-plist "$(ge/APP_ICON_IOS_INFOPLIST)" \
	    --ios-cmakelists "$(ge/APP_ICON_IOS_CMAKELISTS)" \
	    --android-manifest "$(ge/APP_ICON_ANDROID_MANIFEST)"

# dev-icons (🎯T252) — the badged icon set for dev installs: the production icon
# plus an orange disc with a white wrench, top-right. Written to
# android/app/build/generated/geDevIcons/res (a res source of the debug and
# releaseDev build types, under build/ so nothing generated sits among the
# game's own src/debug/res) and ios/Assets.xcassets/AppIconDev.appiconset
# (picked up by development signing; generated-only, so it ignores itself in
# git). The store icons the game commits stay clean. A game with no icons/icon.svg has no dev icons; it
# is told apart by its name alone. Stamped, so unchanged inputs cost nothing.
ge/APP_ICON_IOS_DEV_OUT         ?= ios/Assets.xcassets/AppIconDev.appiconset
ge/APP_ICON_ANDROID_DEV_RES_OUT ?= android/app/build/generated/geDevIcons/res
ge/DEV_ICON_STAMP = $(BUILD_DIR)/ge-dev-icons.stamp

$(ge/DEV_ICON_STAMP): $(ge/ICON_GEN) $(ge/APP_ICON_SVG)
	@mkdir -p $(@D)
	$(ge/ICON_GEN) --badge \
	    --svg "$(ge/APP_ICON_SVG)" \
	    --ios-out "$(ge/APP_ICON_IOS_DEV_OUT)" \
	    --android-res-out "$(ge/APP_ICON_ANDROID_DEV_RES_OUT)" \
	    --bg-color "$(ge/APP_ICON_BG_COLOR)"
	@printf '*\n' > "$(ge/APP_ICON_IOS_DEV_OUT)/.gitignore"
	@touch $@

.PHONY: ge/dev-icons
ge/dev-icons: $(if $(wildcard $(ge/APP_ICON_SVG)),$(ge/DEV_ICON_STAMP))
	@if [ -f "$(ge/APP_ICON_SVG)" ] && \
	    [ ! -f "$(ge/APP_ICON_ANDROID_DEV_RES_OUT)/drawable/ic_launcher_foreground.png" -o \
	      ! -f "$(ge/APP_ICON_IOS_DEV_OUT)/icon.png" ]; then \
	    rm -f "$(ge/DEV_ICON_STAMP)"; $(MAKE) "$(ge/DEV_ICON_STAMP)"; \
	fi

# Fail the build when an artifact carries the other lane's identity (🎯T252):
# dev installs are APP_ID.dev, store artifacts are exactly APP_ID. Reads the id
# back from the built artifact (tools/check_app_identity.py).
ge/check-identity = python3 $(ge)/tools/check_app_identity.py --app-id "$(APP_ID)"

# ────────────────────────────────────────────────
# Unit tests (doctest)
#
# `make unit-test` builds bin/ge-test from $(ge/TEST_SRC) and runs it.
# Tests link against libge.a, so they have access to all engine headers
# and engine-defined classes. The runner reaches into sokol / SDL only at
# link time (libge.a's references resolve through them); the tests
# themselves don't initialize the render backend, so they're side-effect free.
# ────────────────────────────────────────────────

ge/TEST_BIN = bin/ge-test

.PHONY: unit-test
unit-test: $(ge/TEST_BIN) ge/astc-pitch-test ge/iap-java-test ge/launch-env-java-test ge/command-ears-java-test
	$(ge/TEST_BIN)

ifeq ($(shell uname -s),Darwin)
unit-test: ge/iap-apple-test
.PHONY: ge/iap-apple-test
ge/iap-apple-test:
	@mkdir -p $(BUILD_DIR)
	xcrun swiftc -Xcc -DGE_IAP_BRIDGE_TEST -import-objc-header $(ge)/src/iap_apple_bridge.h $(ge)/src/iap_apple.swift $(ge)/tools/IapMetadataTest.swift -o $(BUILD_DIR)/ge-iap-apple-test
	$(BUILD_DIR)/ge-iap-apple-test
	xcrun clang++ -std=c++20 -fobjc-arc -I$(ge)/src -I$(ge)/vendor/include -I$(ge)/vendor/github.com/gabime/spdlog/include $(ge)/tools/IapKeychainTest.mm -framework Foundation -framework Security -o $(BUILD_DIR)/ge-iap-keychain-test
	$(BUILD_DIR)/ge-iap-keychain-test
endif

# The Play Billing bridge's logic is plain Java (🎯T243, 🎯T245): the
# connection state machine (PlayConnection), when a purchases query may be
# sent (PlayQueryGate), the billing flow and activity (PlayBillingState), and
# the bridge itself (PlayBillingCore), behind PlayPort. Their tests need only a
# JDK, no Android: unit tests per class, then seeded property tests of the
# whole bridge against a fake Play Billing 8 (tools/PlayBillingSim.java).
ge/IAP_JAVA_SRC := $(addprefix $(ge)/android-shared/src/main/java/ge/,PlayPort.java PlayConnection.java \
	PlayQueryGate.java PlayBillingState.java PlayBillingCore.java)
ge/IAP_JAVA_TESTS := $(addprefix $(ge)/tools/,PlayConnectionTest.java PlayQueryGateTest.java \
	PlayBillingStateTest.java PlayBillingSim.java PlayBillingPropertyTest.java)
.PHONY: ge/iap-java-test
ge/iap-java-test:
	@rm -rf $(BUILD_DIR)/ge-iap-java-test
	@mkdir -p $(BUILD_DIR)/ge-iap-java-test
	javac -Xlint:all -Werror -d $(BUILD_DIR)/ge-iap-java-test $(ge/IAP_JAVA_SRC) $(ge/IAP_JAVA_TESTS)
	java -cp $(BUILD_DIR)/ge-iap-java-test ge.PlayConnectionTest
	java -cp $(BUILD_DIR)/ge-iap-java-test ge.PlayQueryGateTest
	java -cp $(BUILD_DIR)/ge-iap-java-test ge.PlayBillingStateTest
	java -cp $(BUILD_DIR)/ge-iap-java-test ge.PlayBillingPropertyTest

# The launch-extra gate of development builds (GeLaunchEnv), on the host.
.PHONY: ge/launch-env-java-test
ge/launch-env-java-test:
	@rm -rf $(BUILD_DIR)/ge-launch-env-java-test
	@mkdir -p $(BUILD_DIR)/ge-launch-env-java-test
	javac -Xlint:all -Werror -d $(BUILD_DIR)/ge-launch-env-java-test \
		$(ge)/android-shared/src/debug/java/ge/GeLaunchEnv.java $(ge)/tools/GeLaunchEnvTest.java
	java -cp $(BUILD_DIR)/ge-launch-env-java-test ge.GeLaunchEnvTest

# The hand-over between bursts in the recogniser bridge (GeCommandEars), on
# the host, against stand-ins for the few Android classes it touches.
.PHONY: ge/command-ears-java-test
ge/command-ears-java-test:
	@rm -rf $(BUILD_DIR)/ge-command-ears-java-test
	@mkdir -p $(BUILD_DIR)/ge-command-ears-java-test
	javac -d $(BUILD_DIR)/ge-command-ears-java-test \
		$$(find $(ge)/tools/android-stubs -name '*.java') \
		$(ge)/android-shared/src/debug/java/ge/GeCommandEars.java $(ge)/tools/GeCommandEarsTest.java
	java -cp $(BUILD_DIR)/ge-command-ears-java-test ge.GeCommandEarsTest

.PHONY: ge/astc-pitch-test
ge/astc-pitch-test: $(BUILD_DIR)/ge-astc-pitch-test
	$<

$(BUILD_DIR)/ge-astc-pitch-test: $(ge)/tools/astc-pitch-test.cpp $(ge)/vendor/github.com/floooh/sokol/sokol_gfx.h
	@mkdir -p $(@D)
	$(CXX) -std=c++20 -O2 -I$(ge)/vendor/github.com/floooh/sokol $< -o $@

# TilePackFormat_test.cpp calls ge::cookTilePack() (tools/TilePackWriter.cpp,
# 🎯T168.1 — not part of libge.a), so its object and astcenc (the encoder it
# calls into for astc4x4 planes) join the normal test link line.
# Etc2Decode_test.cpp round-trips through etcpak (🎯T204.3).
# TextureEncoder_test.cpp (🎯T182.10) calls ge::textureToFile() (cook-only
# TextureEncoder.cpp, also not in libge.a), so that object and etcpak join too.
# ge/TEST_LINK_DEPS: everything outside libge.a that $(ge/TEST_OBJ) needs.
# A consumer that links ge's tests into its own binary lists this one
# variable (as prerequisite and on the link line) instead of tracking the
# set across ge releases — multimaze2 broke on ge v0.93.0 by not doing so.
ge/TEST_LINK_DEPS = $(ge/TILEPACKWRITER_OBJ) $(ge/TEXTURE_ENCODER_OBJ) $(ge/ASTCENC_LIB) $(ge/ETCPAK_LIB)

$(ge/TEST_BIN): $(ge/TEST_OBJ) $(ge/LIB) $(APP_LIBS) $(ge/TEST_LINK_DEPS) $(ge/SDL_LIBS)
	@mkdir -p $(@D)
	$(CXX) $(ge/TEST_OBJ) $(APP_LIBS) $(ge/LIB) $(ge/TEST_LINK_DEPS) \
	    $(ge/SDL_LIBS) $(FRAMEWORKS) -o $@

# ── Prebuilt freshness gate (🎯T181.3) ─────────────────────────────
#
# Archives are a local cache, not committed (Phase 1 LFS exit). Every
# consumer target that links them cooks first, so a fresh clone with an
# empty prebuilt/ tree still builds. Without this the cook gates
# (cmake/android-arm64.cmake, the iOS "Verify prebuilt cook" phase) just
# fail the build with no archives to check.
#
# GE_SKIP_ENSURE_PREBUILT=1 skips it and will happily link a stale tree.
define ge/ensure-prebuilt
$(ge/JOBSERVER)@if [ "$(GE_SKIP_ENSURE_PREBUILT)" = "1" ]; then \
    echo "ge: GE_SKIP_ENSURE_PREBUILT=1 — skipping prebuilt freshness check"; \
else \
    exec $(ge)/tools/ensure-prebuilt.sh $(1); \
fi
endef

# Release lanes always cook-check the NDEBUG tree: neither skipping the check
# nor GE_PREBUILD_DEBUG (which would cook the debug tree instead) applies.
define ge/ensure-prebuilt-release
$(ge/JOBSERVER)env -u GE_PREBUILD_DEBUG $(ge)/tools/ensure-prebuilt.sh $(1)
endef

# The iOS lanes link vendor/sdl3/lib/<platform> through xcodebuild's
# LIBRARY_SEARCH_PATHS (tools/ios-build/build_project.rb), not through make
# prerequisites, so they ask for the cook explicitly — same shape as
# ge/ensure-prebuilt above. Android needs none: cmake/android-arm64.cmake
# builds SDL from the submodule with add_subdirectory.
define ge/ensure-sdl
$(ge/JOBSERVER)@$(ge)/tools/ensure-sdl.sh $(1)
endef



# ────────────────────────────────────────────────
# Mobile targets
#
#   ge/ios, ge/android — build the *consuming app's* mobile distribution
#     project (the `ios/` or `android/` directory produced by ge/ios-init /
#     ge/android-init). These are the usual entry points for app authors.
#
#   (The legacy ge/player-ios* and ge/player-android* rules were retired
#    in 🎯T73.3; the brokered player is dormant pending 🎯T34.)
#
#   ge/ios-init, ge/android-init — generate the app-side ios/ or android/
#     scaffolding from ge/tools/{ios,android}-template. Parent passes APP_ID
#     and APP_NAME.
# ────────────────────────────────────────────────

# ── Consuming app's iOS build ──────────────────────────────────────

# Generate the Xcode project via build_project.rb (the xcodeproj-gem
# builder — 🎯T73.2; replaces CMake) and build .app into
# ios/build/Build/Products/Debug-iphonesimulator/.
#
# A simulator build is a dev build: GE_IOS_PURPOSE=dev gives it the id APP_ID.dev,
# the same id every other lab lane launches (🎯T252). Identity follows purpose
# only, so the lane states it instead of inheriting the store id by default.
#
# Expects ios/project.rb to exist — run `make ge/ios-init` first.
.PHONY: ge/ios
ge/ios: $(APP_SHADERS) $(ge/RENDER_SHADERS) ge/dev-icons
	@if [ ! -d ios ]; then \
	    echo "ios/ not found — run 'make ge/ios-init APP_ID=... APP_NAME=...' first"; \
	    exit 1; \
	fi
	$(call ge/ensure-prebuilt,--debug ios-arm64-simulator)
	$(call ge/ensure-sdl,ios-arm64-simulator)
	GE_IOS_SIGNING=development GE_IOS_PURPOSE=dev bundle exec ruby ios/project.rb --simulator
	cd ios && xcodebuild \
	    -project $(ge/IOS_XCODEPROJ) -scheme $(APP_BIN_NAME) \
	    -configuration Debug -destination "generic/platform=iOS Simulator" \
	    -derivedDataPath build \
	    build

# ── Consuming app's Android build ──────────────────────────────────

# Dial-in (spyder): a debug build bakes in spyder's standing address so the
# game opens its app channel to this Mac on every start, over the tailnet,
# without spyder launching it. `spyder dial-in-address` reads it from
# Tailscale; GE_SPYDER_DIAL=host:port overrides (lab LAN) and an empty
# GE_SPYDER_DIAL= turns it off. Never a committed literal: the tailnet name
# is a build input only. Release builds get none of it
# (tools/check_android_release_clean.py).
ge/SPYDER_DIAL = $(if $(filter environment command line,$(origin GE_SPYDER_DIAL)),$(GE_SPYDER_DIAL),$(shell spyder dial-in-address 2>/dev/null | grep -E '^[A-Za-z0-9.-]+:[0-9]+$$'))
# A build that cannot find the address fails; it never quietly goes without
# (a game with no address has no app channel, so no microphone, no spoken
# commands and no self-update, and nothing on the phone said why). Only an
# explicit GE_SPYDER_DIAL= builds without one.
ge/SPYDER_DIAL_GIVEN = $(filter environment command line,$(origin GE_SPYDER_DIAL))
# The public key of the spyder at that address (peer_proof.h): the app serves
# only a peer that proves it holds the private half, which never leaves this
# Mac's ~/.spyder. GE_SPYDER_KEY overrides, with GE_SPYDER_DIAL.
ge/SPYDER_KEY = $(if $(filter environment command line,$(origin GE_SPYDER_KEY)),$(GE_SPYDER_KEY),$(shell spyder app-channel-key 2>/dev/null | grep -E '^[0-9a-f]{64}$$'))
ge/GRADLE_INIT = --init-script "$(abspath $(ge))/android-shared/ge-dev.init.gradle"

# Dev builds update themselves (🎯T254). Every debug build's versionCode is
# the seconds since 2024-01-01 UTC, so each build is newer than the last and a
# published one is always an upgrade (good until 2090; Android's cap is 2.1e9).
# `make ge/android-publish` builds and hands the APK to spyder, which offers it
# over the app channel to every running copy of the app; each one checks it
# and installs it when paused or at its next launch (ge.GeDevUpdate).
ge/DEV_EPOCH = 1704067200
ge/DEV_VERSION_CODE = $(shell echo $$(( $$(date +%s) - $(ge/DEV_EPOCH) )))

# Make echoes recipe lines, and cv keeps that echo in its job logs, so what
# spyder hands us reaches gradle through the environment and never sits on an
# echoed line (tools/check_recipe_echo.py holds every recipe to this).
.PHONY: ge/android
ge/android: $(ge/APP_SHADERS_SPIRV) $(ge/RENDER_SHADERS_SPIRV) $(ge/APP_SHADERS_GLES) $(ge/RENDER_SHADERS_GLES) ge/dev-icons
	@if [ ! -d android ]; then \
	    echo "android/ not found — run 'make ge/android-init APP_ID=... APP_NAME=...' first"; \
	    exit 1; \
	fi
	$(call ge/ensure-prebuilt,--debug android-arm64)
	$(eval export ge_dev_spyder_dial := $$(ge/SPYDER_DIAL))
	$(eval export ge_dev_spyder_key := $$(ge/SPYDER_KEY))
	@if [ -z "$$ge_dev_spyder_dial" ] && [ -z "$(ge/SPYDER_DIAL_GIVEN)" ]; then \
	    echo "ge/android: no spyder address for this dev build ('spyder dial-in-address' gave none)." >&2; \
	    echo "  Without one the game has no app channel: no microphone, no spoken commands, no self-update." >&2; \
	    echo "  spyder asks the tailscale command, which cannot run inside an agent's write guard." >&2; \
	    echo "  Pass it: GE_SPYDER_DIAL=<this Mac's tailnet name>:3033 make ...  (never commit the name)." >&2; \
	    echo "  To build without one on purpose: GE_SPYDER_DIAL= make ..." >&2; \
	    exit 1; \
	fi
	cd android && GE_SPYDER_DIAL="$$ge_dev_spyder_dial" GE_SPYDER_KEY="$$ge_dev_spyder_key" GE_DEV_VERSION_CODE="$(ge/DEV_VERSION_CODE)" ./gradlew $(ge/GRADLE_INIT) assembleDebug
	@$(ge/check-identity) --lane dev android-apk android/app/build/outputs/apk/debug/app-debug.apk
	@echo "APK: android/app/build/outputs/apk/debug/app-debug.apk ($(APP_ID).dev, installs beside the store app)"

# Build a dev APK and offer it to the running copies of this app (🎯T254).
# They pull it over their spyder app channel, verify it, and install it.
.PHONY: ge/android-publish
ge/android-publish: ge/android
	spyder publish-build android/app/build/outputs/apk/debug/app-debug.apk

# ── Consuming app's web build (🎯T157) ─────────────────────────────
#
# Emscripten/wasm + WebGL2 via the prebuilt web-wasm lane. No per-consumer
# scaffolding: the CMake project is ge's tools/web-template/, parameterized
# by the same APP_* vars the native build uses. Output lands in
# $(BUILD_DIR)/web/$(APP_BIN_NAME).html (+ .js/.wasm/.data); serve the
# directory over HTTP — file:// cannot fetch wasm.

ge/empty :=
ge/space := $(ge/empty) $(ge/empty)

.PHONY: web
web:
	@command -v emcmake >/dev/null 2>&1 || { \
	    echo "error: emcmake not found — install Emscripten (brew install emscripten)"; \
	    exit 1; \
	}
	$(call ge/ensure-prebuilt-release,web-wasm)
	CMAKE_GENERATOR="Unix Makefiles" emcmake cmake -B $(BUILD_DIR)/web -S $(ge)/tools/web-template \
	    -DCMAKE_BUILD_TYPE=Release \
	    -DGE_ROOT=$(abspath $(ge)) \
	    -DAPP_ROOT=$(CURDIR) \
	    -DAPP_NAME=$(APP_BIN_NAME) \
	    "-DAPP_DISPLAY_NAME=$(APP_DISPLAY_NAME)" \
	    "-DAPP_SOURCES=$(subst $(ge/space),;,$(abspath $(APP_SRC)))"
	$(ge/JOBSERVER)$(ge)/tools/cmake-build.sh $(BUILD_DIR)/web
	@echo "→ $(BUILD_DIR)/web/$(APP_BIN_NAME).html  (serve: python3 -m http.server -d $(BUILD_DIR)/web 8080)"

# ── ge player for iOS / Android ────────────────────────────────────
#
# The brokered ge player (tools/ios + tools/android) is dormant pending
# 🎯T34, which rewrites it as a regular ge app (no bespoke per-platform
# entry points). All build rules were removed in 🎯T73.3 along with
# the iOS CMakeLists.txt that drove them. Android's gradle wrapper +
# tools/android/app/src/main/cpp/CMakeLists.txt remain in tree as
# reference until T34 lands; they currently produce a TODO-Dawn-broken
# build and aren't wired to any make target.

# ── Mobile project scaffolding (consuming app) ─────────────────────

# Parent Makefile sets APP_ID (bundle id / package) and APP_NAME before
# calling. APP_DISPLAY_NAME defaults to APP_NAME; override for a prettier
# on-device name while keeping APP_NAME as the lowercase binary name.
# IAP=1 opts the Android project into ge::iap (ge.IapBridge + Play Billing).
.PHONY: ge/android-init
ge/android-init:
	@if [ -z "$(APP_ID)" ] || [ -z "$(APP_NAME)" ]; then \
		echo "Error: set APP_ID and APP_NAME"; exit 1; fi
	GE_IAP="$(if $(filter 1,$(IAP)),1,0)" $(ge)/tools/init-android.sh "$(APP_ID)" "$(APP_DISPLAY_NAME)"

.PHONY: ge/ios-init
ge/ios-init:
	@if [ -z "$(APP_ID)" ] || [ -z "$(APP_NAME)" ]; then \
		echo "Error: set APP_ID and APP_NAME"; exit 1; fi
	$(ge)/tools/init-ios.sh "$(APP_ID)" "$(APP_DISPLAY_NAME)" "$(IOS_DEVELOPMENT_TEAM)"

# storekit-init — copy the engine's StoreKit.storekit template into the
# consuming app's ios/ directory for use with GE_IAP_MODE=local (🎯T65.4).
#
# Run once after `make ge/ios-init`, then customise the product IDs to match
# your ge::iap::setCatalogue() registration. The file must be added to the
# Xcode target's Build Phases → Copy Bundle Resources so it lands in the app
# bundle where GEStoreKit2LocalBridgeImpl can find it at runtime.
#
# Safe to re-run — will not overwrite an existing ios/StoreKit.storekit.
.PHONY: ge/storekit-init
ge/storekit-init:
	@if [ -f ios/StoreKit.storekit ]; then \
		echo "ios/StoreKit.storekit already exists — not overwriting."; \
	else \
		mkdir -p ios; \
		cp "$(ge)/ios/StoreKit.storekit" ios/StoreKit.storekit; \
		echo "Created ios/StoreKit.storekit from engine template."; \
		echo "Next steps:"; \
		echo "  1. Edit ios/StoreKit.storekit: set product IDs to match your setCatalogue() registration."; \
		echo "  2. In Xcode: add StoreKit.storekit to Build Phases → Copy Bundle Resources."; \
		echo "  3. In Xcode: add StoreKitTest.framework as Optional in Build Phases → Link Binary With Libraries."; \
		echo "  4. Run with GE_IAP_MODE=local to activate."; \
	fi

# ────────────────────────────────────────────────
# Vendor prebuild / header lift (iOS arm64)
# ────────────────────────────────────────────────
#
# Used to refresh ge/prebuilt/ios-arm64/lib*.a + ge/headers/<vendor>/include/
# after bumping a vendor submodule SHA. Consumer apps' iOS builds link the
# prebuilt static libs and read the lifted headers, avoiding recursive
# submodule init on CI. See docs/vendor-prebuilds.md.

# ge-maintenance rules — `prebuild*`, `ge/lift-headers`, `depgraph` — live
# in ge's top-level Makefile, not here. They operate on ge's own tree and
# aren't useful to consuming apps. Run them from the ge repo root.

# ────────────────────────────────────────────────
# Generic targets (use CLEAN, COMPILE_DB_DEPS)
# ────────────────────────────────────────────────

.PHONY: clean
clean:
	rm -rf $(CLEAN)

# Print a variable as this build sees it (`make ge/print-APP_OBJ`), for tools
# that need the derived lists, e.g. tools/server-clean-tree-check.sh (🎯T221).
ge/print-%:
	@echo '$($*)'

# Generate compile_commands.json for IDE support (clangd, VS Code).
# compiledb captures all sub-make commands,
# so we filter to only project entries afterward.
compile_commands.json: $(COMPILE_DB_DEPS)
	@compiledb -n make
	@python3 -c "import json,pathlib; p=pathlib.Path('compile_commands.json'); d=json.loads(p.read_text()); p.write_text(json.dumps([e for e in d if e['directory']=='$(CURDIR)'],indent=1)+'\n')"

# ────────────────────────────────────────────────
# Developer setup (common engine prerequisites)
# ────────────────────────────────────────────────

.PHONY: ge/init
ge/init:
	@echo "── ge engine setup ──"
	@command -v brew >/dev/null 2>&1 || { echo "ERROR: Homebrew not found. Install from https://brew.sh"; exit 1; }
	@echo "  Homebrew installed"
	@command -v xcode-select >/dev/null 2>&1 && xcode-select -p >/dev/null 2>&1 || { echo "ERROR: Xcode Command Line Tools not found. Run: xcode-select --install"; exit 1; }
	@echo "  Xcode Command Line Tools installed"
	@brew install git-lfs
	@git lfs install
	@git lfs pull
	@echo "  Dependencies installed"
	@brew install compiledb
	@$(MAKE) compile_commands.json
	@echo "  compile_commands.json generated"

# ────────────────────────────────────────────────
# Debug build
#
# `make ge/debug` builds bin/$(APP_NAME)-debug with assertions enabled,
# debug symbols, and no optimization.  The debug matrix cells exercise
# this binary rather than the default release binary.
# ────────────────────────────────────────────────

# Override points: apps can extend APP_DEBUG_OBJ or set APP_DEBUG separately.
APP_DEBUG     ?= bin/$(APP_NAME)-debug
APP_DEBUG_OBJ ?= $(patsubst %.cpp,$(BUILD_DIR)/debug/%.o,$(APP_SRC))

ge/CXXFLAGS_DEBUG = -std=c++20 -O0 -g -DDEBUG $(ge/INCLUDES)

.PHONY: ge/debug
ge/debug: $(APP_DEBUG)

$(APP_DEBUG): $(APP_DEBUG_OBJ) $(APP_SHADERS) $(ge/RENDER_SHADERS) $(ge/LIB) $(APP_LIBS) $(ge/SDL_LIBS)
	@mkdir -p $(@D)
	$(CXX) $(APP_DEBUG_OBJ) $(APP_LIBS) $(ge/LIB) $(ge/SDL_LIBS) $(FRAMEWORKS) -o $@

$(BUILD_DIR)/debug/src/%.o: src/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(ge/CXXFLAGS_DEBUG) $(SDL_CFLAGS) -MMD -MP -c $< -o $@

$(APP_DEBUG_OBJ): | $(APP_SHADERS) $(ge/RENDER_SHADERS)

# ── iOS release build ──────────────────────────────────────────────────
# `make ge/ios-release` builds the consuming app's iOS .app with
# -configuration Release.  The regular `make ge/ios` builds Debug.
# Release cells use ge/ios-release; debug cells use ge/ios. Both are dev builds
# (GE_IOS_PURPOSE=dev, id APP_ID.dev); the store app comes only from ge/ios-archive.

.PHONY: ge/ios-release
ge/ios-release: $(APP_SHADERS) $(ge/RENDER_SHADERS) ge/dev-icons
	@if [ ! -d ios ]; then \
	    echo "ios/ not found — run 'make ge/ios-init APP_ID=... APP_NAME=...' first"; \
	    exit 1; \
	fi
	$(call ge/ensure-prebuilt-release,ios-arm64-simulator)
	$(call ge/ensure-sdl,ios-arm64-simulator)
	GE_IOS_SIGNING=development GE_IOS_PURPOSE=dev bundle exec ruby ios/project.rb --simulator
	cd ios && xcodebuild \
	    -project $(ge/IOS_XCODEPROJ) -scheme $(APP_BIN_NAME) \
	    -configuration Release -destination "generic/platform=iOS Simulator" \
	    -derivedDataPath build \
	    build

# ── iOS device project, ready to archive (🎯T202) ─────────────────────
# Cooks the ios-arm64 prebuilt + SDL archives and writes the device
# (App Store–signed) Xcode project, without building it. A fresh checkout —
# the tagged worktree a versioned ship lane builds in — has neither archive
# tree, so a codegen step that only runs project.rb leaves gym to fail the
# "Verify prebuilt cook" phase. Ship lanes can use it as their codegen:
#   SHIP_CODEGEN_TARGET := ge/ios-project
.PHONY: ge/ios-project
ge/ios-project: $(APP_SHADERS) $(ge/RENDER_SHADERS)
	@if [ ! -d ios ]; then \
	    echo "ios/ not found — run 'make ge/ios-init APP_ID=... APP_NAME=...' first"; \
	    exit 1; \
	fi
	$(call ge/ensure-prebuilt-release,ios-arm64)
	$(call ge/ensure-sdl,ios-arm64)
	GE_IOS_PURPOSE=store bundle exec ruby ios/project.rb

# ── iOS physical-device release build ─────────────────────────────────
# `make ge/ios-device-release` builds the consuming app's iOS .app targeting
# iphoneos (physical device) with Release configuration. Uses the same
# build_project.rb-generated xcodeproj as the sim lanes — no separate
# build-tree path (🎯T73.2).

.PHONY: ge/ios-device-release
ge/ios-device-release: $(APP_SHADERS) $(ge/RENDER_SHADERS)
	@if [ ! -d ios ]; then \
	    echo "ios/ not found — run 'make ge/ios-init APP_ID=... APP_NAME=...' first"; \
	    exit 1; \
	fi
	$(call ge/ensure-prebuilt-release,ios-arm64)
	$(call ge/ensure-sdl,ios-arm64)
	GE_IOS_PURPOSE=store bundle exec ruby ios/project.rb
	cd ios && xcodebuild \
	    -project $(ge/IOS_XCODEPROJ) -scheme $(APP_BIN_NAME) \
	    -configuration Release -destination "generic/platform=iOS" \
	    -derivedDataPath build-device \
	    -allowProvisioningUpdates \
	    build
	@$(ge/check-identity) --lane store ios-app ios/build-device/Build/Products/Release-iphoneos

# ── iOS store archive (🎯T252) ────────────────────────────────────────
# `make ge/ios-archive` archives the Release app for export to TestFlight / the
# App Store. The identity follows the PURPOSE: this is a store build, so it is
# APP_ID, the store name and icon and the game's full entitlements, whatever it
# is signed with. On a machine with no `match AppStore` profile, sign for
# development and let the export re-sign it with Xcode's account:
#   GE_IOS_SIGNING=development make ge/ios-archive
# Before anything exports, the archive's Info.plist is read back; a `.dev` id
# fails here, naming the cause, not in Xcode's export ("App record with bundle
# identifier ....dev not found"). Build number: whatever ios/project.rb sets.
ge/IOS_ARCHIVE ?= ios/archive/$(APP_BIN_NAME).xcarchive
.PHONY: ge/ios-archive
ge/ios-archive: $(APP_SHADERS) $(ge/RENDER_SHADERS)
	@if [ ! -d ios ]; then \
	    echo "ios/ not found — run 'make ge/ios-init APP_ID=... APP_NAME=...' first"; \
	    exit 1; \
	fi
	$(call ge/ensure-prebuilt,ios-arm64)
	$(call ge/ensure-sdl,ios-arm64)
	rm -rf "$(ge/IOS_ARCHIVE)"
	GE_IOS_PURPOSE=store bundle exec ruby ios/project.rb
	cd ios && xcodebuild \
	    -project $(ge/IOS_XCODEPROJ) -scheme $(APP_BIN_NAME) \
	    -configuration Release -destination "generic/platform=iOS" \
	    -derivedDataPath build-archive \
	    -allowProvisioningUpdates $(ge/IOS_XCODEBUILD_EXTRA) \
	    -archivePath "$(abspath $(ge/IOS_ARCHIVE))" \
	    archive
	@$(ge/check-identity) --lane store ios-xcarchive "$(ge/IOS_ARCHIVE)"

# ── iOS store export (🎯T252) ─────────────────────────────────────────
# `make ge/ios-export` archives the store app and exports it, through
# tools/ios-export.sh: the archive's id is read back before xcodebuild
# -exportArchive runs and any .ipa it writes is read back after. The options
# plist decides whether that uploads (`destination upload`) or only exports.
# This is the only way a game exports: tools/check_ios_upload_paths.py fails a
# repo that calls -exportArchive anywhere else.
ge/IOS_EXPORT_OPTIONS ?= ios/export-options.plist
ge/IOS_EXPORT_PATH    ?= ios/export
# Extra xcodebuild arguments for the archive and the export (an App Store
# Connect API key's -authenticationKey* flags). Set it on the command line of
# the one invocation that needs it, not in the Makefile: a cv lane that runs
# `make ge/ios-archive` would pick it up too.
ge/IOS_XCODEBUILD_EXTRA ?=
.PHONY: ge/ios-export
ge/ios-export: ge/ios-archive
	$(ge)/tools/ios-export.sh --app-id "$(APP_ID)" --archive "$(abspath $(ge/IOS_ARCHIVE))" \
	    --export-path "$(ge/IOS_EXPORT_PATH)" --options "$(ge/IOS_EXPORT_OPTIONS)" \
	    -- $(ge/IOS_XCODEBUILD_EXTRA)

# ── iOS physical-device DEVELOPMENT build (deploy to your own devices) ─
# `make ge/ios-device` builds a Debug, development-signed .app for installing
# on a developer's own *already-registered* test devices.
# GE_IOS_SIGNING=development → Automatic + Apple Development (no match);
# GE_IOS_PURPOSE=dev → the .dev identity (signing never decides identity);
# `-allowProvisioningUpdates` mints/renews the per-developer cert + Team
# Provisioning Profile for devices the portal already knows. It does NOT
# enroll a brand-new UDID — use `make ge/ios-register-devices` first (🎯T110).
# Optional: REGISTER_DEVICES=1 make ge/ios-device  enrolls then builds.
.PHONY: ge/ios-device
ge/ios-device: $(APP_SHADERS) $(ge/RENDER_SHADERS) ge/dev-icons
	@if [ ! -d ios ]; then \
	    echo "ios/ not found — run 'make ge/ios-init APP_ID=... APP_NAME=...' first"; \
	    exit 1; \
	fi
	$(call ge/ensure-prebuilt,--debug ios-arm64)
	$(call ge/ensure-sdl,ios-arm64)
	@if [ "$(REGISTER_DEVICES)" = "1" ]; then \
	    $(MAKE) ge/ios-register-devices; \
	fi
	GE_IOS_SIGNING=development GE_IOS_PURPOSE=dev bundle exec ruby ios/project.rb
	cd ios && xcodebuild \
	    -project $(ge/IOS_XCODEPROJ) -scheme $(APP_BIN_NAME) \
	    -configuration Debug -destination "generic/platform=iOS" \
	    -derivedDataPath build-device-dev \
	    -allowProvisioningUpdates \
	    build
	@$(ge/check-identity) --lane dev ios-app ios/build-device-dev/Build/Products/Debug-iphoneos

# Release configuration, dev identity (🎯T252): what lab and matrix cells
# install when they want release timing on a device that may carry the App
# Store app. Same signing as `ge/ios-device` (Automatic, Apple Development), so
# the id is APP_ID.dev, the name "<name> Dev" and the icon badged.
.PHONY: ge/ios-device-release-dev
ge/ios-device-release-dev: $(APP_SHADERS) $(ge/RENDER_SHADERS) ge/dev-icons
	@if [ ! -d ios ]; then \
	    echo "ios/ not found — run 'make ge/ios-init APP_ID=... APP_NAME=...' first"; \
	    exit 1; \
	fi
	$(call ge/ensure-prebuilt-release,ios-arm64)
	$(call ge/ensure-sdl,ios-arm64)
	GE_IOS_SIGNING=development GE_IOS_PURPOSE=dev bundle exec ruby ios/project.rb
	cd ios && xcodebuild \
	    -project $(ge/IOS_XCODEPROJ) -scheme $(APP_BIN_NAME) \
	    -configuration Release -destination "generic/platform=iOS" \
	    -derivedDataPath build-device-dev \
	    -allowProvisioningUpdates \
	    build
	@$(ge/check-identity) --lane dev ios-app ios/build-device-dev/Build/Products/Release-iphoneos

# ── iOS device enrollment (Developer Portal) — 🎯T110 ────────────────
# Headless UDID registration via ASC API key + fastlane register_devices.
# Once per device, ever. Idempotent. Does not require Xcode GUI.
#
#   make ge/ios-register-devices
#   make ge/ios-register-devices UDID=00008110-… NAME="iPhone 13"
#   DEVICES_FILE=./devices.txt make ge/ios-register-devices
#   make ge/ios-register-devices LIST_ONLY=1   # discovery smoke, no ASC call
.PHONY: ge/ios-register-devices
ge/ios-register-devices:
	@flags=""; \
	  [ "$(LIST_ONLY)" = "1" ] && flags="$$flags --list-only"; \
	  [ "$(DRY_RUN)" = "1" ] && flags="$$flags --dry-run"; \
	  UDID="$(UDID)" NAME="$(NAME)" DEVICES_FILE="$(DEVICES_FILE)" \
	    $(ge)/tools/ios-register-devices.sh $$flags

# (ge player iOS physical-device build target retired in 🎯T73.3 — see
# the player section above.)

# ── Android release build ──────────────────────────────────────────────
# `make ge/android-release` builds the consuming app's Android APK with
# assembleRelease.  The regular `make ge/android` builds assembleDebug.
# Release cells use ge/android-release; debug cells use ge/android.

.PHONY: ge/android-release
ge/android-release: $(ge/APP_SHADERS_SPIRV) $(ge/RENDER_SHADERS_SPIRV) $(ge/APP_SHADERS_GLES) $(ge/RENDER_SHADERS_GLES)
	@if [ ! -d android ]; then \
	    echo "android/ not found — run 'make ge/android-init APP_ID=... APP_NAME=...' first"; \
	    exit 1; \
	fi
	$(call ge/ensure-prebuilt-release,android-arm64)
	@rm -f android/app/build/outputs/apk/release/app-release.apk android/app/build/outputs/apk/release/app-release-unsigned.apk
	cd android && env -u GE_PREBUILD_DEBUG -u GE_SKIP_ENSURE_PREBUILT ./gradlew $(ge/GRADLE_INIT) assembleRelease
	@apk=android/app/build/outputs/apk/release/app-release.apk; \
	[ -f "$$apk" ] || apk=android/app/build/outputs/apk/release/app-release-unsigned.apk; \
	$(ge/check-identity) --lane store android-apk "$$apk"
	@echo "APK: android/app/build/outputs/apk/release/app-release-unsigned.apk"

# Release flags, dev identity (🎯T252): what lab and matrix cells install when
# they want release timing on a device that may carry the Play app. Same code
# as `ge/android-release`; id APP_ID.dev, signed by the local debug key, with
# the dev name and badged icon. Never the Play bundle.
.PHONY: ge/android-release-dev
ge/android-release-dev: $(ge/APP_SHADERS_SPIRV) $(ge/RENDER_SHADERS_SPIRV) $(ge/APP_SHADERS_GLES) $(ge/RENDER_SHADERS_GLES) ge/dev-icons
	@if [ ! -d android ]; then \
	    echo "android/ not found — run 'make ge/android-init APP_ID=... APP_NAME=...' first"; \
	    exit 1; \
	fi
	$(call ge/ensure-prebuilt-release,android-arm64)
	cd android && env -u GE_PREBUILD_DEBUG -u GE_SKIP_ENSURE_PREBUILT ./gradlew $(ge/GRADLE_INIT) assembleReleaseDev
	@$(ge/check-identity) --lane dev android-apk android/app/build/outputs/apk/releaseDev/app-releaseDev.apk
	@echo "APK: android/app/build/outputs/apk/releaseDev/app-releaseDev.apk ($(APP_ID).dev)"

# Signed Play App Bundle. Laptop: materializes the upload key from the
# macOS keychain (ANDROID_KEYSTORE_KEYCHAIN_ACCOUNT). CI: ANDROID_KEYSTORE_PATH
# at a runner temp file. Never falls back to the debug keystore.
# See docs/android-release.md.
.PHONY: ge/android-bundle
ge/android-bundle: $(ge/APP_SHADERS_SPIRV) $(ge/RENDER_SHADERS_SPIRV) $(ge/APP_SHADERS_GLES) $(ge/RENDER_SHADERS_GLES)
	$(call ge/ensure-prebuilt-release,android-arm64)
	@env -u GE_PREBUILD_DEBUG -u GE_SKIP_ENSURE_PREBUILT $(ge)/tools/android-with-upload-key.sh --require ./gradlew $(ge/GRADLE_INIT) :app:bundleRelease
	@python3 $(ge)/tools/check_android_config.py android/app/build/outputs/bundle/release/app-release.aab
	@$(ge/check-identity) --lane store android-aab android/app/build/outputs/bundle/release/app-release.aab
	@echo "AAB: android/app/build/outputs/bundle/release/app-release.aab"

# ────────────────────────────────────────────────
# End-to-end test matrix
# ────────────────────────────────────────────────
#
# `make check` runs the full mobile/desktop test matrix — each cell is its
# own make rule (cell.<name>) that shells out to ge/tools/matrix-cell.sh.
# Cells fail loudly if they can't run (missing device, missing pipeline,
# etc.). Consumers silence known-impossible cells with CHECK_EXCLUDE:
#
#     make check CHECK_EXCLUDE='android-device-tablet-*'
#
# Glob syntax: `*` matches any run of characters within a cell name.
# Multiple patterns: space-separated.
#
# Soak timing:
#   Standard cells run a 10s soak (SOAK_TIMEOUT=10). This keeps `make -j check`
#   well under 8 minutes on M4 Max with primed caches. To run with the full 60s
#   soak across all cells: `make check SOAK_TIMEOUT=60`.
#
#   For the dedicated long-soak reliability sweep (always 60s, no override
#   needed): `make cell.long-soak`.
#
# Parallelism:
#   `make -j check` runs all cells concurrently. Cells targeting different
#   devices run in parallel. Cells racing for the same device serialize via
#   spyder's reservation queue. Desktop cells are always concurrent.
#   Same-platform cells (e.g. ios-sim-tablet-dist + ios-sim-tablet-player)
#   resolve to distinct sims when two are available in the spyder pool.

# Device pin variables — passed to matrix-cell.sh to target a specific inventory
# alias or UDID for each device class.  When set, the cell skips spyder reserve
# --on selector dispatch and pins the given alias directly.  Leave empty to let
# spyder pick from the available pool via selector predicates.
#
# Simulator / emulator cells (selector-based by default):
GE_IOS_SIM_PHONE_DEVICE   ?=
GE_IOS_SIM_TABLET_DEVICE  ?=
GE_ANDROID_EMU_PHONE_DEVICE  ?=
GE_ANDROID_EMU_TABLET_DEVICE ?=
#
# Physical device cells (common to pin for developer setups):
GE_IOS_PHONE_DEVICE   ?=
GE_IOS_TABLET_DEVICE  ?= Pippa
GE_ANDROID_PHONE_DEVICE  ?=
GE_ANDROID_TABLET_DEVICE ?=

# Soak timeout for standard cells (seconds). Default 10s — fast enough for
# `make -j check` to finish well under 8 min. Override on the command line:
#   make check SOAK_TIMEOUT=60       # run all cells with the full 60s soak
# For a single long-soak sweep at 60s against the representative desktop cell,
# use the dedicated `make cell.long-soak` target.
SOAK_TIMEOUT ?= 10

# Canonical 26-cell list. Cells are grouped for readability.
ge/CELLS := \
    desktop-dist desktop-player \
    ios-sim-phone-dist ios-sim-phone-player \
    ios-sim-tablet-dist ios-sim-tablet-player \
    ios-device-phone-dist ios-device-phone-player \
    ios-device-tablet-dist ios-device-tablet-player \
    android-emu-phone-dist android-emu-phone-player \
    android-emu-tablet-dist android-emu-tablet-player \
    android-device-phone-dist android-device-phone-player \
    android-device-tablet-dist android-device-tablet-player \
    desktop-debug-dist desktop-debug-player \
    ios-debug-dist ios-debug-player \
    android-debug-dist android-debug-player \
    android-emu-fold-dist ios-sim-duo-dist

# Translate shell-style globs in CHECK_EXCLUDE to make's `%` syntax and
# filter them out of the cell list. Accepts space-separated patterns.
ge/CHECK_EXCLUDE_PATTERNS := $(subst *,%,$(CHECK_EXCLUDE))
ge/CHECK_CELLS := $(filter-out $(ge/CHECK_EXCLUDE_PATTERNS),$(ge/CELLS))

# Per-cell rule — every cell name is its own make target prefixed `cell.`.
# Boilerplate enumeration is deliberate: the spec calls for explicit
# enumeration so `make cell.ios-sim-tablet-dist` works and `make -n check`
# prints a readable dep list.
# Cell rules — each cell resolves its own device reservation via spyder.
# Pin variables (GE_IOS_SIM_PHONE_DEVICE, etc.) are exported so matrix-cell.sh
# can pick them up when a specific alias is configured; leave empty to let
# spyder resolve via selector predicates (--on platform=ios-sim,...).
#
# Cells targeting different devices run concurrently under parallel make.
# Cells racing for the same device serialize via spyder's reservation queue.
.PHONY: $(addprefix cell.,$(ge/CELLS))
cell.desktop-dist:               ; $(ge)/tools/matrix-cell.sh desktop-dist --soak-timeout $(SOAK_TIMEOUT)
cell.desktop-player:             ; $(ge)/tools/matrix-cell.sh desktop-player --soak-timeout $(SOAK_TIMEOUT)
cell.ios-sim-phone-dist:         ; GE_IOS_SIM_PHONE_DEVICE=$(GE_IOS_SIM_PHONE_DEVICE) $(ge)/tools/matrix-cell.sh ios-sim-phone-dist --soak-timeout $(SOAK_TIMEOUT)
cell.ios-sim-phone-player:       ; GE_IOS_SIM_PHONE_DEVICE=$(GE_IOS_SIM_PHONE_DEVICE) $(ge)/tools/matrix-cell.sh ios-sim-phone-player --soak-timeout $(SOAK_TIMEOUT)
cell.ios-sim-tablet-dist:        ; GE_IOS_SIM_TABLET_DEVICE=$(GE_IOS_SIM_TABLET_DEVICE) $(ge)/tools/matrix-cell.sh ios-sim-tablet-dist --soak-timeout $(SOAK_TIMEOUT)
cell.ios-sim-tablet-player:      ; GE_IOS_SIM_TABLET_DEVICE=$(GE_IOS_SIM_TABLET_DEVICE) $(ge)/tools/matrix-cell.sh ios-sim-tablet-player --soak-timeout $(SOAK_TIMEOUT)
cell.ios-device-phone-dist:      ; GE_IOS_PHONE_DEVICE=$(GE_IOS_PHONE_DEVICE) $(ge)/tools/matrix-cell.sh ios-device-phone-dist --soak-timeout $(SOAK_TIMEOUT)
cell.ios-device-phone-player:    ; GE_IOS_PHONE_DEVICE=$(GE_IOS_PHONE_DEVICE) $(ge)/tools/matrix-cell.sh ios-device-phone-player --soak-timeout $(SOAK_TIMEOUT)
cell.ios-device-tablet-dist:     ; GE_IOS_TABLET_DEVICE=$(GE_IOS_TABLET_DEVICE) $(ge)/tools/matrix-cell.sh ios-device-tablet-dist --soak-timeout $(SOAK_TIMEOUT)
cell.ios-device-tablet-player:   ; GE_IOS_TABLET_DEVICE=$(GE_IOS_TABLET_DEVICE) $(ge)/tools/matrix-cell.sh ios-device-tablet-player --soak-timeout $(SOAK_TIMEOUT)
cell.android-emu-phone-dist:     ; GE_ANDROID_EMU_PHONE_DEVICE=$(GE_ANDROID_EMU_PHONE_DEVICE) $(ge)/tools/matrix-cell.sh android-emu-phone-dist --soak-timeout $(SOAK_TIMEOUT)
cell.android-emu-phone-player:   ; GE_ANDROID_EMU_PHONE_DEVICE=$(GE_ANDROID_EMU_PHONE_DEVICE) $(ge)/tools/matrix-cell.sh android-emu-phone-player --soak-timeout $(SOAK_TIMEOUT)
cell.android-emu-tablet-dist:    ; GE_ANDROID_EMU_TABLET_DEVICE=$(GE_ANDROID_EMU_TABLET_DEVICE) $(ge)/tools/matrix-cell.sh android-emu-tablet-dist --soak-timeout $(SOAK_TIMEOUT)
cell.android-emu-tablet-player:  ; GE_ANDROID_EMU_TABLET_DEVICE=$(GE_ANDROID_EMU_TABLET_DEVICE) $(ge)/tools/matrix-cell.sh android-emu-tablet-player --soak-timeout $(SOAK_TIMEOUT)
cell.android-device-phone-dist:  ; GE_ANDROID_PHONE_DEVICE=$(GE_ANDROID_PHONE_DEVICE) $(ge)/tools/matrix-cell.sh android-device-phone-dist --soak-timeout $(SOAK_TIMEOUT)
cell.android-device-phone-player: ; GE_ANDROID_PHONE_DEVICE=$(GE_ANDROID_PHONE_DEVICE) $(ge)/tools/matrix-cell.sh android-device-phone-player --soak-timeout $(SOAK_TIMEOUT)
cell.android-device-tablet-dist: ; GE_ANDROID_TABLET_DEVICE=$(GE_ANDROID_TABLET_DEVICE) $(ge)/tools/matrix-cell.sh android-device-tablet-dist --soak-timeout $(SOAK_TIMEOUT)
cell.android-device-tablet-player: ; GE_ANDROID_TABLET_DEVICE=$(GE_ANDROID_TABLET_DEVICE) $(ge)/tools/matrix-cell.sh android-device-tablet-player --soak-timeout $(SOAK_TIMEOUT)
cell.desktop-debug-dist:         ; $(ge)/tools/matrix-cell.sh desktop-debug-dist --soak-timeout $(SOAK_TIMEOUT)
cell.desktop-debug-player:       ; $(ge)/tools/matrix-cell.sh desktop-debug-player --soak-timeout $(SOAK_TIMEOUT)
cell.ios-debug-dist:             ; GE_IOS_SIM_PHONE_DEVICE=$(GE_IOS_SIM_PHONE_DEVICE) $(ge)/tools/matrix-cell.sh ios-debug-dist --soak-timeout $(SOAK_TIMEOUT)
cell.ios-debug-player:           ; GE_IOS_SIM_PHONE_DEVICE=$(GE_IOS_SIM_PHONE_DEVICE) $(ge)/tools/matrix-cell.sh ios-debug-player --soak-timeout $(SOAK_TIMEOUT)
cell.android-debug-dist:         ; GE_ANDROID_EMU_TABLET_DEVICE=$(GE_ANDROID_EMU_TABLET_DEVICE) $(ge)/tools/matrix-cell.sh android-debug-dist --soak-timeout $(SOAK_TIMEOUT)
cell.android-debug-player:       ; GE_ANDROID_EMU_TABLET_DEVICE=$(GE_ANDROID_EMU_TABLET_DEVICE) $(ge)/tools/matrix-cell.sh android-debug-player --soak-timeout $(SOAK_TIMEOUT)

# 🎯T227 Foldable cells (tools/fold-cell.sh → tools/fold-check.star): fold,
# unfold, half-open and rotate the Pixel Fold AVD (spyder_fold) and check the
# app's "layout" slice after each change; check the iPhone Duo simulator in
# the posture it boots in. Pin devices with GE_ANDROID_EMU_FOLD_DEVICE /
# GE_IOS_SIM_DUO_DEVICE.
GE_ANDROID_EMU_FOLD_DEVICE ?=
GE_IOS_SIM_DUO_DEVICE ?=
cell.android-emu-fold-dist:      ; GE_ANDROID_EMU_FOLD_DEVICE=$(GE_ANDROID_EMU_FOLD_DEVICE) $(ge)/tools/fold-cell.sh android
cell.ios-sim-duo-dist:           ; GE_IOS_SIM_DUO_DEVICE=$(GE_IOS_SIM_DUO_DEVICE) $(ge)/tools/fold-cell.sh ios

# Long-soak cell: runs the desktop-dist cell with a 60s soak.
# This is the dedicated reliability sweep preserved so the standard 10s cells
# don't regress into missing crash-over-time failures. Run independently:
#   make cell.long-soak
.PHONY: cell.long-soak
cell.long-soak: ; $(ge)/tools/matrix-cell.sh desktop-dist --soak-timeout 60

.PHONY: check matrix-test
check matrix-test: $(addprefix cell.,$(ge/CHECK_CELLS))
	@echo "── Matrix summary ──"
	@printf '  %-40s %s\n' "Cells run:" "$(words $(ge/CHECK_CELLS))"
	@printf '  %-40s %s\n' "Cells excluded via CHECK_EXCLUDE:" "$(words $(filter-out $(ge/CHECK_CELLS),$(ge/CELLS)))"
	@[ -z "$(filter-out $(ge/CHECK_CELLS),$(ge/CELLS))" ] || \
	    printf '  %-40s %s\n' "  Excluded:" "$(filter-out $(ge/CHECK_CELLS),$(ge/CELLS))"

# Report the resolved cell list without running anything.
.PHONY: check-list
check-list:
	@echo "Cells that would run:"
	@printf '  %s\n' $(ge/CHECK_CELLS)
	@echo "Cells excluded:"
	@printf '  %s\n' $(filter-out $(ge/CHECK_CELLS),$(ge/CELLS))
	@echo "Soak timeout: $(SOAK_TIMEOUT)s  (override with SOAK_TIMEOUT=N)"
	@echo "Long-soak cell: 'make cell.long-soak'  (always 60s, desktop-dist)"

# ────────────────────────────────────────────────
# Spyder pool management
#
# `make pool-init` symlinks tools/spyder-pool.yaml to ~/.spyder/pool.yaml so
# spyder's daemon picks up pre-warm templates for the matrix's sim/emu cells.
# This is a one-time setup step; re-running is safe (idempotent).
#
# `make pool-drain` shuts down all pool instances and removes the symlink.
# Run before the machine goes idle for an extended period to avoid leaving
# background emulators running.
#
# Pool template names mirror the three matrix platforms that benefit from
# pre-warming:
#   ios-phone   — iPhone 16 Pro sim, iOS 18.4
#   ios-tablet  — iPad Air 11-inch (M4) sim, iOS 18.4
#   android-phone — Pixel 9 Pro XL AVD (android-36, google_apis_playstore)
#   android-fold  — Pixel 10 Pro Fold AVD (android-37.1, 16 KB pages), cloned
#                   from the template AVD `ge/fold-avd` creates (🎯T204.6)
# ────────────────────────────────────────────────

ge/POOL_YAML    := $(ge)/tools/spyder-pool.yaml
ge/POOL_DEST    := $(HOME)/.spyder/pool.yaml
ge/POOL_TMPLS   := ios-phone ios-tablet android-phone android-fold

# 🎯T204.6 The foldable pool template's source AVD. spyder clones it per pool
# instance and never changes it. Created once from the SDK's
# pixel_10_pro_fold profile; the only change from avdmanager's defaults is
# the host GPU path (hw.gpu.enabled=yes), which the emulator needs for the
# lavapipe/SwANGLE renderer it picks for API 37 on this host.
ge/FOLD_AVD       := ge_fold_10pro
ge/FOLD_AVD_IMAGE := system-images;android-37.1;google_apis_ps16k;arm64-v8a
ge/AVDMANAGER     := $(or $(wildcard $(ANDROID_HOME)/cmdline-tools/latest/bin/avdmanager),$(wildcard $(HOME)/Library/Android/sdk/cmdline-tools/latest/bin/avdmanager),avdmanager)

.PHONY: ge/fold-avd
ge/fold-avd:
	@if [ -d "$(HOME)/.android/avd/$(ge/FOLD_AVD).avd" ]; then \
	    echo "  $(ge/FOLD_AVD) exists"; \
	else \
	    echo no | "$(ge/AVDMANAGER)" create avd -n $(ge/FOLD_AVD) -d pixel_10_pro_fold \
	        -k "$(ge/FOLD_AVD_IMAGE)" >/dev/null && \
	    sed -i '' 's/^hw.gpu.enabled=no$$/hw.gpu.enabled=yes/' "$(HOME)/.android/avd/$(ge/FOLD_AVD).avd/config.ini" && \
	    echo "  created $(ge/FOLD_AVD) (pixel_10_pro_fold, $(ge/FOLD_AVD_IMAGE))"; \
	fi

.PHONY: pool-init
pool-init: ge/fold-avd
	@echo "── Spyder pool setup ──"
	@command -v spyder >/dev/null 2>&1 || { echo "WARN: spyder not found; skipping pool setup. Install spyder v0.17.0+ to enable pre-warming."; exit 0; }
	@mkdir -p "$(dir $(ge/POOL_DEST))"
	@if [ -e "$(ge/POOL_DEST)" ] && [ ! -L "$(ge/POOL_DEST)" ]; then \
	    echo "WARN: $(ge/POOL_DEST) exists and is not a symlink; leaving it alone."; \
	    echo "  To adopt ge's pool config, remove the existing file and re-run."; \
	else \
	    ln -sf "$(abspath $(ge/POOL_YAML))" "$(ge/POOL_DEST)"; \
	    echo "  Symlinked: $(ge/POOL_DEST) -> $(abspath $(ge/POOL_YAML))"; \
	fi
	@echo "  Restarting spyder daemon to pick up new pool config..."
	@spyder daemon restart 2>/dev/null || spyder daemon start 2>/dev/null || \
	    echo "  WARN: could not restart spyder daemon; restart it manually."
	@echo "  Warming pool instances (this may take 30-60 s)..."
	@for tmpl in $(ge/POOL_TMPLS); do \
	    echo "    spyder pool_warm $$tmpl --count 1"; \
	    spyder pool_warm "$$tmpl" --count 1 2>&1 || \
	        echo "    WARN: pool_warm $$tmpl failed (daemon may still be starting; retry with 'make pool-init')"; \
	done
	@echo "  Pool ready. Run 'make pool-drain' to shut down instances."

.PHONY: pool-drain
pool-drain:
	@echo "── Spyder pool drain ──"
	@command -v spyder >/dev/null 2>&1 || { echo "WARN: spyder not found; nothing to drain."; exit 0; }
	@for tmpl in $(ge/POOL_TMPLS); do \
	    echo "  spyder pool_drain $$tmpl"; \
	    spyder pool_drain "$$tmpl" 2>&1 || \
	        echo "  WARN: pool_drain $$tmpl failed (may already be empty)"; \
	done
	@if [ -L "$(ge/POOL_DEST)" ]; then \
	    rm "$(ge/POOL_DEST)"; \
	    echo "  Removed symlink: $(ge/POOL_DEST)"; \
	fi
	@echo "  Pool drained."

# ────────────────────────────────────────────────
# Claude Code plugin installation
#
# `make ship-init` symlinks the ge repo into ~/.claude/plugins/ge so that
# Claude Code picks up the /ge:ship, /ge:release-notes, /ge:ship-status, and
# /ge:onboard skills. Run once per checkout; re-running is safe (idempotent).
#
# The symlink points at the ge submodule root ($(ge) resolved to its absolute
# path), not at the consuming project. Claude Code loads the plugin from
# .claude-plugin/plugin.json at that root.
# ────────────────────────────────────────────────

.PHONY: ship-init
ship-init:
	@mkdir -p ~/.claude/plugins
	@if [ ! -L ~/.claude/plugins/ge ]; then \
		ln -s "$$(cd $(ge) && pwd)" ~/.claude/plugins/ge && echo "Linked ~/.claude/plugins/ge → $$(cd $(ge) && pwd)"; \
	else \
		echo "~/.claude/plugins/ge already exists"; \
	fi

# Canned recipe for the parent to expand at the end of its init target.
define ge/INIT_DONE
	@echo ""
	@echo "Setup complete. Next steps:"
	@echo "  make              # Build the application"
	@echo "  make run          # Build and run"
	@echo "  make test         # Run all tests"
endef

# ── 🎯T64.* ship substrate ───────────────────────────────────────────────────
#
# Targets for the studio-wide deployment pipeline (ge submodule).
# Consuming games include ge/Module.mk and get these targets automatically.
#
# Usage in a game repo (all require SHIP_SCHEME + env vars from docs/release-setup.md):
#
#   make ship-preflight                     # ← run first; prints READY or BLOCKED
#   make ship-alpha                         # TestFlight internal, no version bump
#   make ship-beta VERSION=0.31.0           # cuts v0.31.0-beta.N, external TF
#   make ship-release VERSION=0.31.0 CONFIRM=1  # store release, tags, submits
#   make ship-worktree TAG=v0.4.0           # create isolated build worktree
#   make ship-clean                         # prune stale worktrees (>14 days)
#   make ge/ci-init                         # copy GHA release workflow into game repo
#
# Override knobs (set in your game Makefile before the -include $(ge)/Module.mk):
#   STUDIO             — Spyder credential studio. Default: squz.
#   SHIP_SCHEME        — Xcode scheme (e.g. MultiMaze2). Default: $(APP_DISPLAY_NAME).
#   SHIP_BUILD_DIR     — Where worktrees and IPAs land. Default: build/ship.
#   SHIP_CLEAN_DAYS    — Prune worktrees older than N days. Default: 14.
#   SHIP_CODEGEN_TARGET — Make target that generates SHIP_PROJECT. Default: ios.
#                        ge/ios-project cooks the archives a fresh tagged
#                        worktree lacks and writes the device project.
#   GHA_WORKFLOW_DEST  — Where ge/ci-init copies the workflow. Default: .github/workflows.

STUDIO          ?= squz
SHIP_SCHEME     ?= $(APP_DISPLAY_NAME)
SHIP_BUILD_DIR  ?= build/ship
SHIP_CLEAN_DAYS ?= 14
SHIP_CODEGEN_TARGET ?= ios
GHA_WORKFLOW_DEST ?= .github/workflows

# PATH for ship rules: keep the user's PATH FIRST so Homebrew Ruby/bundler/
# etc. resolve correctly, and append system paths as a fallback (for tools
# like /usr/bin/rsync that xcodebuild's codesign step needs). The original
# prepend-system pattern broke `bundle exec` on Homebrew-Ruby laptops by
# resolving to macOS system Ruby 2.6 instead.
ge/SHIP_PATH = $(PATH):/usr/bin:/bin:/usr/sbin:/sbin

# ── ship-preflight ─────────────────────────────────────────────────────────
# Standalone pre-build gate: git clean? configuration and secrets ready? readonly match works?

.PHONY: ship-preflight
ship-preflight:
	STUDIO="$(STUDIO)" \
	SHIP_SCHEME="$(SHIP_SCHEME)" \
	APP_ID="$(APP_ID)" \
	APPLE_TEAM_ID="$(APPLE_TEAM_ID)" \
	    $(ge)/tools/ship/preflight.sh \
	    --lane $(if $(LANE),$(LANE),alpha) \
	    $(if $(VERSION),--version $(VERSION),)

# ── ship-worktree ──────────────────────────────────────────────────────────
# Create an isolated worktree at TAG. Used by ship-build and tests.
# TAG is required: `make ship-worktree TAG=v0.4.0`

.PHONY: ship-worktree
ship-worktree:
	@if [ -z "$(TAG)" ]; then \
	    echo "Usage: make ship-worktree TAG=v0.4.0"; exit 1; fi
	$(ge)/tools/ship/worktree.sh --create $(TAG)

# ── ship-alpha ─────────────────────────────────────────────────────────────
# Build at HEAD, upload to TestFlight internal testers, no semver bump.

# Default SHIP_PROJECT to the conventional CMake-generated Xcode project
# path. Consumer can override (e.g. SHIP_PROJECT := ios/MyHandwritten.xcodeproj)
# before including Module.mk.
SHIP_PROJECT ?= ios/build/xcode/$(SHIP_SCHEME).xcodeproj

# `ios` is the consumer's Xcode-project codegen target (defined in their
# Makefile). ge's ship-* lanes run it after checking secrets and
# confirmation, so the .xcodeproj exists at SHIP_PROJECT before gym reads
# it: ship-alpha in the working copy; ship-beta / ship-release in the tagged
# worktree, from the tag's own Makefile (🎯T202). Override the target name
# with SHIP_CODEGEN_TARGET. A consumer with a hand-written .xcodeproj can stub
# `ios:` as a no-op.

.PHONY: ship-alpha
ship-alpha:
	PATH=$(ge/SHIP_PATH) \
	STUDIO="$(STUDIO)" \
	SHIP_SCHEME="$(SHIP_SCHEME)" \
	SHIP_PROJECT="$(SHIP_PROJECT)" \
	SHIP_CODEGEN_TARGET="$(SHIP_CODEGEN_TARGET)" \
	APP_ID="$(APP_ID)" \
	APPLE_TEAM_ID="$(APPLE_TEAM_ID)" \
	    $(ge)/tools/ship/release.sh --check-only --lane alpha
	$(MAKE) $(SHIP_CODEGEN_TARGET)
	PATH=$(ge/SHIP_PATH) \
	STUDIO="$(STUDIO)" \
	SHIP_SCHEME="$(SHIP_SCHEME)" \
	SHIP_PROJECT="$(SHIP_PROJECT)" \
	SHIP_CODEGEN_TARGET="$(SHIP_CODEGEN_TARGET)" \
	APP_ID="$(APP_ID)" \
	APPLE_TEAM_ID="$(APPLE_TEAM_ID)" \
	    $(ge)/tools/ship/release.sh --lane alpha

# ── ship-beta ──────────────────────────────────────────────────────────────
# Cut v{VERSION}-beta.N, upload to TestFlight external, push beta tag.
# VERSION is required: `make ship-beta VERSION=0.31.0`

.PHONY: ship-beta
ship-beta:
	@if [ -z "$(VERSION)" ]; then \
	    echo "Usage: make ship-beta VERSION=0.31.0"; exit 1; fi
	PATH=$(ge/SHIP_PATH) \
	STUDIO="$(STUDIO)" \
	SHIP_SCHEME="$(SHIP_SCHEME)" \
	SHIP_PROJECT="$(SHIP_PROJECT)" \
	SHIP_CODEGEN_TARGET="$(SHIP_CODEGEN_TARGET)" \
	APP_ID="$(APP_ID)" \
	APPLE_TEAM_ID="$(APPLE_TEAM_ID)" \
	    $(ge)/tools/ship/release.sh --check-only --lane beta --version $(VERSION)
	PATH=$(ge/SHIP_PATH) \
	STUDIO="$(STUDIO)" \
	SHIP_SCHEME="$(SHIP_SCHEME)" \
	SHIP_PROJECT="$(SHIP_PROJECT)" \
	SHIP_CODEGEN_TARGET="$(SHIP_CODEGEN_TARGET)" \
	APP_ID="$(APP_ID)" \
	APPLE_TEAM_ID="$(APPLE_TEAM_ID)" \
	    $(ge)/tools/ship/release.sh --lane beta --version $(VERSION)

# ── ship-release ───────────────────────────────────────────────────────────
# Tag v{VERSION}, build, upload, submit for App Store review.
# Requires CONFIRM=1 to prevent accidental store submissions.
# VERSION is required: `make ship-release VERSION=0.31.0 CONFIRM=1`

.PHONY: ship-release
ship-release:
	@if [ -z "$(VERSION)" ]; then \
	    echo "Usage: make ship-release VERSION=0.31.0 CONFIRM=1"; exit 1; fi
	@if [ -z "$(CONFIRM)" ] || [ "$(CONFIRM)" != "1" ]; then \
	    echo "ERROR: make ship-release requires CONFIRM=1."; \
	    echo "  make ship-release VERSION=$(VERSION) CONFIRM=1"; exit 1; fi
	PATH=$(ge/SHIP_PATH) \
	STUDIO="$(STUDIO)" \
	SHIP_SCHEME="$(SHIP_SCHEME)" \
	SHIP_PROJECT="$(SHIP_PROJECT)" \
	SHIP_CODEGEN_TARGET="$(SHIP_CODEGEN_TARGET)" \
	APP_ID="$(APP_ID)" \
	APPLE_TEAM_ID="$(APPLE_TEAM_ID)" \
	    $(ge)/tools/ship/release.sh --check-only --lane release --version $(VERSION) --confirm
	PATH=$(ge/SHIP_PATH) \
	STUDIO="$(STUDIO)" \
	SHIP_SCHEME="$(SHIP_SCHEME)" \
	SHIP_PROJECT="$(SHIP_PROJECT)" \
	SHIP_CODEGEN_TARGET="$(SHIP_CODEGEN_TARGET)" \
	APP_ID="$(APP_ID)" \
	APPLE_TEAM_ID="$(APPLE_TEAM_ID)" \
	    $(ge)/tools/ship/release.sh --lane release --version $(VERSION) --confirm

# ── ship-clean ─────────────────────────────────────────────────────────────
# Prune worktrees in build/ship/worktrees/ older than SHIP_CLEAN_DAYS (default
# 14). Outputs in build/ship/<TAG>/ are kept.

.PHONY: ship-clean
ship-clean:
	$(ge)/tools/ship/worktree.sh --clean --max-age-days $(SHIP_CLEAN_DAYS)

# ── ge/ci-init ─────────────────────────────────────────────────────────────
# Copy the GHA release workflow template from ge into the consuming game repo.
# Idempotent — safe to re-run after ge submodule bumps. Copies only the
# template; the game repo's own .github/workflows/ may have other files.

.PHONY: ge/ci-init
ge/ci-init:
	@mkdir -p $(GHA_WORKFLOW_DEST)
	@src="$(ge)/.github/workflows/release.yml"; \
	dest="$(GHA_WORKFLOW_DEST)/release.yml"; \
	if [ -f "$$dest" ]; then \
	    if cmp -s "$$src" "$$dest"; then \
	        echo "ge/ci-init: $(GHA_WORKFLOW_DEST)/release.yml already up to date"; \
	    else \
	        cp "$$src" "$$dest"; \
	        echo "ge/ci-init: updated $(GHA_WORKFLOW_DEST)/release.yml (ge submodule bumped)"; \
	    fi; \
	else \
	    cp "$$src" "$$dest"; \
	    echo "ge/ci-init: created $(GHA_WORKFLOW_DEST)/release.yml"; \
	    echo "  Edit it to set APP_PACKAGE_NAME, SHIP_SCHEME, and enable the Android job."; \
	fi

# ── End of 🎯T64.* ship substrate ─────────────────────────────────────────

# Dep-file include for every object under $(BUILD_DIR): engine, tests, vendor,
# tools and the app's own. Make reads a -MMD .d file only when it is included,
# so an object whose .d is left out is never rebuilt when a header it uses
# changes. Until 2026-12-03 only $(APP_OBJ) was included (the old comment
# claimed engine objects tracked themselves); a changed ge/CmdStream.h then
# left stale engine and test objects that corrupted the codec at runtime
# ("__next_prime overflow" in the cmdstream tests). Globbing the build tree,
# rather than listing object variables, keeps future objects covered.
-include $(shell find $(BUILD_DIR) -name '*.d' -type f 2>/dev/null)

# Dropship is compiled with each app, outside shared mobile prebuilds.
# Keep the grant flag in the object directory to prevent stale opt-in.
ifeq ($(GE_DROPSHIP),1)
ge/DS_DEBUG := $(if $(filter -DNDEBUG%,$(CXXFLAGS)),,$(filter -DDEBUG -DDEBUG=1,$(CXXFLAGS)))
ge/DS_DIR := $(BUILD_DIR)/dropship/$(if $(ge/DS_DEBUG),debug,$(if $(filter 1,$(GE_DROPSHIP_GRANTS)),grants,default))
ge/DS_FLAGS := $(if $(filter 1,$(GE_DROPSHIP_GRANTS)),-DGE_DROPSHIP_GRANTS=1)
ge/DS_OBJ := $(addprefix $(ge/DS_DIR)/,api.o client.o operations.o protocol.o apple.o)
$(ge/DS_DIR)/%.o: $(ge)/src/dropship/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(ge/DS_FLAGS) -MMD -MP -c $< -o $@
$(ge/DS_DIR)/apple.o: $(ge)/src/dropship/apple.mm
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(ge/DS_FLAGS) -fobjc-arc -MMD -MP -c $< -o $@
$(APP): $(ge/DS_OBJ)
FRAMEWORKS += -framework Security
endif

# A previously built executable may be newer than both sets of objects.
# Force a relink on configuration changes, including removal of the client.
ge/DS_MODE := $(if $(ge/DS_OBJ),$(notdir $(ge/DS_DIR)),off)
ifneq ($(filter 1,$(GE_DROPSHIP))$(wildcard $(BUILD_DIR)/dropship/mode),)
ge/DS_STAMP := $(BUILD_DIR)/dropship/mode
ifneq ($(shell cat $(ge/DS_STAMP) 2>/dev/null),$(ge/DS_MODE))
.PHONY: ge/dropship-mode
$(APP): ge/dropship-mode
endif
endif
