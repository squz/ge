// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Player capability parsing and rung/format selection (🎯T128.9.1).
//
// Pure logic header (no sockets/SDL/GPU required) so ServerSession and unit
// tests share identical validation and negotiation semantics.
#pragma once

#include <ge/Protocol.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace ge {

struct PlayerTextureCaps {
    bool astc = false;
    bool etc2 = false;
    bool eacR11 = false;
    // 🎯T240 The player's sokol knows ASTC 5x5–12x12 (wire::kTexFmtAstcLarge);
    // without it those enums abort the player, whatever its GPU samples.
    bool astcLarge = false;
};

// Parse a SP2K PlayerCapabilities payload (payload AFTER wire::MessageHeader).
// Tolerates shorter payloads (older/minimal records) by zero-filling omitted
// trailing fields, and tolerates longer payloads (future versions) by reading
// the known prefix. Rejects records shorter than the 8-byte header
// (magic + version + sokolBackend + pad), wrong magic, or version == 0.
inline bool parsePlayerCapabilities(const uint8_t* payload, size_t len,
                                    wire::PlayerCapabilities& out) {
    constexpr size_t kMinHeaderBytes = 8; // magic(4) + version(2) + backend(1) + pad(1)
    if (!payload || len < kMinHeaderBytes) return false;
    wire::PlayerCapabilities parsed{};
    std::memset(&parsed, 0, sizeof(parsed));
    std::memcpy(&parsed, payload, std::min(len, sizeof(parsed)));
    if (parsed.magic != wire::kPlayerCapsMagic) return false;
    if (parsed.version == 0) return false;
    out = parsed;
    return true;
}

inline bool isKnownSokolBackend(uint8_t backend) {
    switch (backend) {
    case wire::kSokolBackendMetalMacOS:
    case wire::kSokolBackendMetalIOS:
    case wire::kSokolBackendMetalSimulator:
    case wire::kSokolBackendVulkan:
    case wire::kSokolBackendGles3:
    case wire::kSokolBackendWebGL2:
    case wire::kSokolBackendWebGPU:
        return true;
    default:
        return false;
    }
}

// Shader format bit required for a given sokol backend (0 if unknown/none).
inline uint32_t requiredShaderFormatForBackend(uint8_t backend) {
    switch (backend) {
    case wire::kSokolBackendMetalMacOS:     return wire::kShaderFmtMetalMacOS;
    case wire::kSokolBackendMetalIOS:       return wire::kShaderFmtMetalIOS;
    case wire::kSokolBackendMetalSimulator: return wire::kShaderFmtMetalSimulator;
    case wire::kSokolBackendVulkan:         return wire::kShaderFmtSpirvVk;
    case wire::kSokolBackendGles3:          return wire::kShaderFmtGlsl300Es;
    case wire::kSokolBackendWebGL2:         return wire::kShaderFmtGlsl300Es;
    case wire::kSokolBackendWebGPU:         return wire::kShaderFmtWgsl;
    default:                                return 0;
    }
}

// Shader formats this ge server build embeds via GE_SHDC_LANGS.
inline constexpr uint32_t kServerSupportedShaderFormats =
    wire::kShaderFmtMetalMacOS |
    wire::kShaderFmtMetalIOS |
    wire::kShaderFmtMetalSimulator |
    wire::kShaderFmtSpirvVk |
    wire::kShaderFmtGlsl300Es;

// 🎯T204.9 A/B knob. The stream features that make blob bodies smaller on
// the wire (LZ4) and let a glass's durable cache replace them with BlobRefs
// (the SP2H inventory). A server run with GE_CMDSTREAM_BASELINE=1 clears them
// from the player's record, so it serves raw bodies and ignores SP2H: the
// "before" row in docs/command-stream-transport.md, against the same glass.
// SP2R (kStreamFeatBlobResend) stays: it is the miss-recovery path, not a
// byte saving.
inline constexpr uint32_t kBlobSavingStreamFeatures =
    wire::kStreamFeatCompressedBlobs | wire::kStreamFeatBlobInventory;

inline uint32_t baselineStreamFeatures(uint32_t streamFeatures) {
    return streamFeatures & ~kBlobSavingStreamFeatures;
}

// Select transport rung from PlayerCapabilities (🎯T128.9.1):
// - Missing capability record → H.264-only (conservative baseline).
// - forceH264 or server without cmdstream → H.264.
// - Unknown sokol backend, missing cmdstream transport bit, or no mutually
//   supported shader format for the reported backend → H.264.
inline uint8_t selectTransportFromCaps(
    bool hasCapsRecord,
    const wire::PlayerCapabilities& caps,
    bool forceH264,
    bool serverSupportsCmdstream = true,
    uint32_t serverShaderFormats = kServerSupportedShaderFormats) {
    if (!hasCapsRecord || forceH264 || !serverSupportsCmdstream) {
        return wire::kTransportH264;
    }
    if ((caps.transports & wire::kTransportBitCommandStream) == 0) {
        return wire::kTransportH264;
    }
    if (!isKnownSokolBackend(caps.sokolBackend)) {
        return wire::kTransportH264;
    }
    const uint32_t needShader = requiredShaderFormatForBackend(caps.sokolBackend);
    if (needShader == 0) {
        return wire::kTransportH264;
    }
    if ((caps.shaderFormats & needShader) == 0 ||
        (serverShaderFormats & needShader) == 0) {
        return wire::kTransportH264;
    }
    return wire::kTransportCommandStream;
}

inline PlayerTextureCaps textureCapsFromPlayer(const wire::PlayerCapabilities& caps) {
    return PlayerTextureCaps{
        .astc   = (caps.textureFormats & wire::kTexFmtAstc) != 0,
        .etc2   = (caps.textureFormats & wire::kTexFmtEtc2) != 0,
        .eacR11 = (caps.textureFormats & wire::kTexFmtEacR11) != 0,
        .astcLarge = (caps.textureFormats & wire::kTexFmtAstcLarge) != 0,
    };
}

inline const char* sokolBackendName(uint8_t backend) {
    switch (backend) {
    case wire::kSokolBackendNone:           return "none";
    case wire::kSokolBackendMetalMacOS:     return "metal_macos";
    case wire::kSokolBackendMetalIOS:       return "metal_ios";
    case wire::kSokolBackendMetalSimulator: return "metal_sim";
    case wire::kSokolBackendVulkan:         return "vulkan";
    case wire::kSokolBackendGles3:          return "gles3";
    case wire::kSokolBackendWebGL2:         return "webgl2";
    case wire::kSokolBackendWebGPU:         return "webgpu";
    default:                                return "unknown";
    }
}

} // namespace ge
