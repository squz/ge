// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Unit tests for wire::PlayerCapabilities parsing & negotiation (🎯T128.9.1).

#include "doctest.h"

#include <ge/PlayerCaps.h>
#include <ge/Protocol.h>

#include <cstring>
#include <type_traits>
#include <vector>

TEST_CASE("PlayerCapabilities layout and capability bit parity") {
    static_assert(std::is_trivially_copyable_v<wire::PlayerCapabilities>);
    CHECK(sizeof(wire::PlayerCapabilities) == 24);  // v2 (🎯T204.9)
    CHECK(wire::kCapCommandStream == 1u);
    CHECK(wire::kCapDualSafe == 2u);
    CHECK(wire::kCapHasAccelerometer == 4u);
    CHECK(wire::kCapH264 == 8u);
    CHECK(wire::kPlayerCapsMagic == 0x5350324Bu);
}

TEST_CASE("PlayerCapabilities parses full v1 record and selects cmdstream") {
    wire::PlayerCapabilities in{};
    in.sokolBackend = wire::kSokolBackendVulkan;
    in.transports = wire::kTransportBitH264 | wire::kTransportBitCommandStream;
    in.shaderFormats = wire::kShaderFmtSpirvVk;
    in.textureFormats = wire::kTexFmtAstc | wire::kTexFmtEtc2;

    wire::PlayerCapabilities out{};
    REQUIRE(ge::parsePlayerCapabilities(
        reinterpret_cast<const uint8_t*>(&in), sizeof(in), out));
    CHECK(out.version == wire::kPlayerCapsVersion);
    CHECK(out.sokolBackend == wire::kSokolBackendVulkan);
    CHECK(out.transports == in.transports);
    CHECK(out.shaderFormats == wire::kShaderFmtSpirvVk);
    CHECK(out.textureFormats == (wire::kTexFmtAstc | wire::kTexFmtEtc2));

    CHECK(ge::selectTransportFromCaps(true, out, /*forceH264=*/false) ==
          wire::kTransportCommandStream);
    CHECK(ge::selectTransportFromCaps(true, out, /*forceH264=*/true) ==
          wire::kTransportH264);

    const auto tc = ge::textureCapsFromPlayer(out);
    CHECK(tc.astc);
    CHECK(tc.etc2);
    CHECK_FALSE(tc.eacR11);
}

TEST_CASE("PlayerCapabilities v1 record (20 bytes) parses streamFeatures as 0") {
    wire::PlayerCapabilities in{};
    in.version = 1;
    in.sokolBackend = wire::kSokolBackendMetalMacOS;
    in.transports = wire::kTransportBitCommandStream;
    in.streamFeatures = 0xFFFFFFFFu;  // must NOT be read from a 20-byte record
    wire::PlayerCapabilities out{};
    REQUIRE(ge::parsePlayerCapabilities(
        reinterpret_cast<const uint8_t*>(&in), 20, out));
    CHECK(out.version == 1);
    CHECK(out.streamFeatures == 0u);

    in.version = wire::kPlayerCapsVersion;
    in.streamFeatures = wire::kStreamFeatCompressedBlobs |
                        wire::kStreamFeatBlobInventory |
                        wire::kStreamFeatBlobResend;
    REQUIRE(ge::parsePlayerCapabilities(
        reinterpret_cast<const uint8_t*>(&in), sizeof(in), out));
    CHECK(out.streamFeatures == 7u);
}

TEST_CASE("PlayerCapabilities missing record defaults to H.264-only") {
    wire::PlayerCapabilities dummy{};
    dummy.sokolBackend = wire::kSokolBackendMetalMacOS;
    dummy.transports = wire::kTransportBitCommandStream | wire::kTransportBitH264;
    dummy.shaderFormats = wire::kShaderFmtMetalMacOS;
    CHECK(ge::selectTransportFromCaps(/*hasCapsRecord=*/false, dummy, false) ==
          wire::kTransportH264);
}

TEST_CASE("PlayerCapabilities rejects truncated/invalid records and tolerates short old records") {
    wire::PlayerCapabilities full{};
    full.sokolBackend = wire::kSokolBackendMetalIOS;
    full.transports = wire::kTransportBitH264 | wire::kTransportBitCommandStream;
    full.shaderFormats = wire::kShaderFmtMetalIOS;
    full.textureFormats = wire::kTexFmtAstc;

    const auto* raw = reinterpret_cast<const uint8_t*>(&full);
    wire::PlayerCapabilities out{};

    // Too short (<8 bytes) rejected.
    CHECK_FALSE(ge::parsePlayerCapabilities(raw, 0, out));
    CHECK_FALSE(ge::parsePlayerCapabilities(raw, 7, out));
    CHECK_FALSE(ge::parsePlayerCapabilities(nullptr, sizeof(full), out));

    // Wrong magic rejected.
    wire::PlayerCapabilities badMagic = full;
    badMagic.magic = 0xDEADBEEFu;
    CHECK_FALSE(ge::parsePlayerCapabilities(
        reinterpret_cast<const uint8_t*>(&badMagic), sizeof(badMagic), out));

    // Version 0 rejected.
    wire::PlayerCapabilities badVer = full;
    badVer.version = 0;
    CHECK_FALSE(ge::parsePlayerCapabilities(
        reinterpret_cast<const uint8_t*>(&badVer), sizeof(badVer), out));

    // 8-byte short record (header only): parses, trailing fields zero → H.264.
    REQUIRE(ge::parsePlayerCapabilities(raw, 8, out));
    CHECK(out.sokolBackend == wire::kSokolBackendMetalIOS);
    CHECK(out.transports == 0u);
    CHECK(out.shaderFormats == 0u);
    CHECK(out.textureFormats == 0u);
    CHECK(ge::selectTransportFromCaps(true, out, false) == wire::kTransportH264);

    // 12-byte short record (transports present, shaderFormats/textureFormats omitted) → H.264.
    REQUIRE(ge::parsePlayerCapabilities(raw, 12, out));
    CHECK(out.transports == full.transports);
    CHECK(out.shaderFormats == 0u);
    CHECK(out.textureFormats == 0u);
    CHECK(ge::selectTransportFromCaps(true, out, false) == wire::kTransportH264);

    // 16-byte short record (textureFormats omitted): parses, textureFormats=0 (RGBA8), cmdstream OK.
    REQUIRE(ge::parsePlayerCapabilities(raw, 16, out));
    CHECK(out.shaderFormats == wire::kShaderFmtMetalIOS);
    CHECK(out.textureFormats == 0u);
    CHECK(ge::selectTransportFromCaps(true, out, false) ==
          wire::kTransportCommandStream);
    CHECK_FALSE(ge::textureCapsFromPlayer(out).astc);
    CHECK_FALSE(ge::textureCapsFromPlayer(out).etc2);

    // Future v2 record with trailing extension bytes: parses prefix cleanly.
    std::vector<uint8_t> future(sizeof(full) + 16, 0xAA);
    wire::PlayerCapabilities v2 = full;
    v2.version = 2;
    std::memcpy(future.data(), &v2, sizeof(v2));
    REQUIRE(ge::parsePlayerCapabilities(future.data(), future.size(), out));
    CHECK(out.version == 2);
    CHECK(out.sokolBackend == wire::kSokolBackendMetalIOS);
    CHECK(ge::selectTransportFromCaps(true, out, false) ==
          wire::kTransportCommandStream);
}

TEST_CASE("PlayerCapabilities unknown backend or unsupported shader format falls back to H.264") {
    wire::PlayerCapabilities caps{};
    caps.transports = wire::kTransportBitH264 | wire::kTransportBitCommandStream;
    caps.sokolBackend = 99; // unknown backend
    caps.shaderFormats = wire::kShaderFmtSpirvVk | wire::kShaderFmtMetalMacOS;
    CHECK_FALSE(ge::isKnownSokolBackend(caps.sokolBackend));
    CHECK(ge::selectTransportFromCaps(true, caps, false) == wire::kTransportH264);

    // Known backend (Vulkan) but player only advertised Metal shaders → mismatch → H.264.
    caps.sokolBackend = wire::kSokolBackendVulkan;
    caps.shaderFormats = wire::kShaderFmtMetalMacOS;
    CHECK(ge::selectTransportFromCaps(true, caps, false) == wire::kTransportH264);

    // Known backend (WebGPU / WGSL) which server does not embed → H.264.
    caps.sokolBackend = wire::kSokolBackendWebGPU;
    caps.shaderFormats = wire::kShaderFmtWgsl;
    CHECK(ge::selectTransportFromCaps(true, caps, false) == wire::kTransportH264);

    // Known backend (Metal simulator) with matching shader format → cmdstream.
    caps.sokolBackend = wire::kSokolBackendMetalSimulator;
    caps.shaderFormats = wire::kShaderFmtMetalSimulator;
    CHECK(ge::selectTransportFromCaps(true, caps, false) ==
          wire::kTransportCommandStream);
}

TEST_CASE("baselineStreamFeatures clears only the blob-saving bits (🎯T204.9 A/B knob)") {
    const uint32_t all = wire::kStreamFeatCompressedBlobs | wire::kStreamFeatBlobInventory |
                         wire::kStreamFeatBlobResend | wire::kStreamFeatAudio |
                         wire::kStreamFeatPerfReport;
    const uint32_t base = ge::baselineStreamFeatures(all);
    CHECK((base & wire::kStreamFeatCompressedBlobs) == 0);
    CHECK((base & wire::kStreamFeatBlobInventory) == 0);
    // Miss recovery and unrelated features survive.
    CHECK((base & wire::kStreamFeatBlobResend) != 0);
    CHECK((base & wire::kStreamFeatAudio) != 0);
    CHECK((base & wire::kStreamFeatPerfReport) != 0);
    CHECK(ge::baselineStreamFeatures(0) == 0);
}
