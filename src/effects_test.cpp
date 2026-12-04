// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Glass effects (🎯T219.2 / 🎯T219.5): SP2U / SP2u codec and the
// clipboard-read callback contract.

#include "doctest.h"

#include "effects_internal.h"

#include <ge/Protocol.h>
#include <ge/system_ui.h>

#include <cstring>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

using namespace ge::detail;

TEST_CASE("glass effect wire layout") {
    static_assert(std::is_trivially_copyable_v<wire::GlassEffect>);
    static_assert(std::is_trivially_copyable_v<wire::GlassEffectReply>);
    CHECK(sizeof(wire::GlassEffect) == 24);
    CHECK(sizeof(wire::GlassEffectReply) == 20);
    CHECK(wire::kGlassEffectMagic == 0x53503255u);       // "SP2U"
    CHECK(wire::kGlassEffectReplyMagic == 0x53503275u);  // "SP2u"
    CHECK(wire::kStreamFeatGlassEffects == (1u << 5));
}

TEST_CASE("SP2U round-trips kind, style, request id and both strings") {
    GlassEffectRequest in;
    in.kind = wire::kGlassEffectShare;
    in.style = 0;
    in.requestId = 77;
    in.text = "Beat my time in TiltBuggy ✓";
    in.url = "https://example.com/tiltbuggy?x=1";
    const auto bytes = encodeGlassEffect(in);
    CHECK(bytes.size() == sizeof(wire::GlassEffect) + in.text.size() + in.url.size());

    GlassEffectRequest out;
    REQUIRE(decodeGlassEffect(bytes.data(), bytes.size(), out));
    CHECK(out.kind == in.kind);
    CHECK(out.requestId == 77);
    CHECK(out.text == in.text);
    CHECK(out.url == in.url);
}

TEST_CASE("SP2U haptic carries its style and no strings") {
    GlassEffectRequest in;
    in.kind = wire::kGlassEffectHaptic;
    in.style = wire::kGlassHapticImpactHeavy;
    const auto bytes = encodeGlassEffect(in);
    CHECK(bytes.size() == sizeof(wire::GlassEffect));
    GlassEffectRequest out;
    REQUIRE(decodeGlassEffect(bytes.data(), bytes.size(), out));
    CHECK(out.style == wire::kGlassHapticImpactHeavy);
    CHECK(std::string(glassHapticStyleName(out.style)) == "impact-heavy");
}

TEST_CASE("SP2U reader tolerates a grown header and rejects short records") {
    GlassEffectRequest in;
    in.kind = wire::kGlassEffectOpenUrl;
    in.url = "https://example.com";
    auto bytes = encodeGlassEffect(in);

    // A newer peer appends 8 header bytes: strings move, reader follows.
    wire::GlassEffect h{};
    std::memcpy(&h, bytes.data(), sizeof(h));
    h.headerBytes = static_cast<std::uint16_t>(sizeof(h) + 8);
    std::vector<std::uint8_t> grown(sizeof(h));
    std::memcpy(grown.data(), &h, sizeof(h));
    grown.insert(grown.end(), 8, 0xEE);
    grown.insert(grown.end(), in.url.begin(), in.url.end());
    GlassEffectRequest out;
    REQUIRE(decodeGlassEffect(grown.data(), grown.size(), out));
    CHECK(out.url == in.url);

    // Truncated header, truncated strings, wrong magic: all rejected.
    CHECK_FALSE(decodeGlassEffect(bytes.data(), sizeof(wire::GlassEffect) - 1, out));
    CHECK_FALSE(decodeGlassEffect(bytes.data(), bytes.size() - 1, out));
    bytes[0] ^= 0xFF;
    CHECK_FALSE(decodeGlassEffect(bytes.data(), bytes.size(), out));
}

TEST_CASE("SP2u round-trips clipboard text and status") {
    GlassEffectReplyView in;
    in.kind = wire::kGlassEffectClipboardGet;
    in.status = wire::kGlassReplyOk;
    in.requestId = 9;
    in.text = "from the glass";
    const auto bytes = encodeGlassEffectReply(in);
    GlassEffectReplyView out;
    REQUIRE(decodeGlassEffectReply(bytes.data(), bytes.size(), out));
    CHECK(out.kind == wire::kGlassEffectClipboardGet);
    CHECK(out.status == wire::kGlassReplyOk);
    CHECK(out.requestId == 9);
    CHECK(out.text == "from the glass");
    CHECK_FALSE(decodeGlassEffectReply(bytes.data(), bytes.size() - 1, out));
}

TEST_CASE("clipboard::getText never calls back inline; the frame drain does") {
    int calls = 0;
    ge::clipboard::getText([&](std::optional<std::string>) { ++calls; });
    CHECK(calls == 0);
    drainEffectCallbacks(0);
    CHECK(calls == 1);
    drainEffectCallbacks(0);
    CHECK(calls == 1);  // exactly once
    // A stray reply for an unknown request is harmless.
    GlassEffectReplyView r;
    r.kind = wire::kGlassEffectClipboardGet;
    r.requestId = 0xFFFFFFF0u;
    const auto bytes = encodeGlassEffectReply(r);
    onGlassEffectReply(bytes.data(), bytes.size());
    drainEffectCallbacks(0);
    CHECK(calls == 1);
}
