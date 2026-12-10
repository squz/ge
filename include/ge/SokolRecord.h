// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Full sokol_gfx dispatch-table recorder (🎯T128.2.2 / 🎯T128.2.4 / 🎯T204.2 / 🎯T204.3).
//
// Intercepts every sg_* call via the generated T107 recording dispatch table:
// - Tracks all live resources (buffers, images, samplers, views, shaders,
//   pipelines) from sg_setup() onward, so cold-connect and reconnect frames
//   can emit the complete resource state even for assets created during init.
// - Resolves every sg_make_shader against registered sokol-shdc multi-backend
//   providers to emit the exact shader variant matching PlayerCapabilities.
// - Resolves every ge::loadTexture / loadCube image against PlayerCapabilities
//   (ASTC → ETC2 → PNG/RGBA8, with decoded fallback logged once).
// - Fails loudly on any unsupported mutating/draw sg_* call (zero silent drops).
#pragma once

#include <ge/CmdStream.h>
#include <ge/PlayerCaps.h>
#include <ge/Protocol.h>
#include "sokol_gfx.h"

#include <cstdint>
#include <string>
#include <vector>

struct ge_sg_api;

extern "C" {
// Implemented by SokolBackendMetal_apple.mm / SokolBackendDummy.c.
const ge_sg_api* ge_sokol_bind_metal(void);
const ge_sg_api* ge_sokol_bind_dummy(void);

// Called automatically from sokol-shdc generated headers under GE_SERVER_BUILD.
void ge_cmdstream_register_shader_provider(const sg_shader_desc* (*fn)(sg_backend));
}

namespace ge::cmdstream::sokol {

struct FrameResult {
    // Chunked resource/blob pre-packets emitted ahead of the final draw packet
    // so no single WebSocket frame exceeds the relay's 16 MB frame cap.
    std::vector<std::vector<uint8_t>> prePackets;
    std::vector<uint8_t> payload;
    Writer::Stats stats{};
    size_t totalWireBytes = 0;
    uint64_t unsupportedCalls = 0;
    std::string firstUnsupportedCall;
    std::string missingShaderReason;
    // 🎯T204.3 Non-empty when an image's format is one the player cannot
    // sample and the server cannot decode; the session falls back to H.264.
    std::string missingTextureReason;
    size_t drawCalls = 0;
    size_t passCount = 0;
    bool coldFrame = false;
};

// Install the recording dispatch table wrapping `backend` (Metal or Dummy).
void bindBackend(const ge_sg_api* backend);

// If true (or GE_CMDSTREAM_STRICT=1), any unsupported sg_* call aborts.
void setStrictUnsupported(bool strict);

// Begin recording a frame into SP2S for a connected player.
// Reconciles live resources (cold-start or between-frame creates/destroys/updates).
void beginFrame(uint32_t seq, uint16_t contentW, uint16_t contentH,
                Cache* serverCache, const wire::PlayerCapabilities& playerCaps);

// Finish the frame and return the serialized SP2S payload + diagnostics.
FrameResult endFrame();

// True while a frame is actively being recorded.
bool active();

// Clear per-session emitted-resource tracking (next frame is a cold frame).
void resetSession();

// 🎯T204.3 While a command-stream session is being served (active), make
// sg_query_pixelformat answer for the glass as well as the host: a format the
// player cannot sample (per caps.textureFormats) reports as unsupported, so
// game code that picks an encoding by querying sokol — ge::loadTexture /
// loadCube, yourworld2's cubemap pack choice — picks one the player can use.
// Call before the game's factory runs (textures load there). Inactive: the
// host's answer passes through unchanged.
void setSessionPlayerCaps(bool active, const wire::PlayerCapabilities& caps);

// The filter behind the recording table's sg_query_pixelformat (exposed for
// tests): hostInfo when no session is active or the player can sample fmt,
// otherwise an all-false sg_pixelformat_info.
sg_pixelformat_info filterPixelFormatForSession(sg_pixelformat_info hostInfo, sg_pixel_format fmt);

// Record the asset stem/prefix for a texture loaded via ge::loadTexture or
// ge::loadCube so cold/warm emit selects the player-compatible encoding.
void registerTextureSource(uint32_t imageId, std::string pathOrStem, bool isCube);

// Diagnostics / unit-test introspection.
size_t registeredShaderProviderCount();

// 🎯T128.6 How many registered shader providers have no variant for `target`.
// Non-zero means a command-stream session would hit the missing-shader
// fallback to H.264, which a headless (GPU-less) server cannot serve.
size_t shaderProvidersLacking(sg_backend target);
uint64_t totalUnsupportedCalls();
void resetRecorderForTest();

// Map wire::kSokolBackend* to sokol_gfx sg_backend enum (returns
// SG_BACKEND_DUMMY if unknown/unmapped).
sg_backend sgBackendFromWire(uint8_t wireBackend);

} // namespace ge::cmdstream::sokol
