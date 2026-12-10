// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T167 Pure selection tests for the public texture path resolver.
// GPU upload is not exercised here (needs live sokol); cook is covered by
// ge-texenc smoke + Module.mk patterns.

#include <ge/texture.h>

#include <doctest.h>

#include <algorithm>
#include <string>
#include <unordered_set>

using ge::resolveTexturePath;
using ge::textureCandidatePaths;

TEST_CASE("textureCandidatePaths prefers ASTC then ETC2 then PNG (🎯T167)") {
    auto c = textureCandidatePaths("data/tex/globe", /*hasAstc=*/true,
                                   /*hasEtc2=*/true);
    REQUIRE(c.size() >= 3);
    CHECK(c[0] == "data/tex/globe.astc.getex");
    CHECK(c[1] == "data/tex/globe.etc2.getex");
    CHECK(c[2] == "data/tex/globe.png.getex");
    // Raw PNG still a fallback
    CHECK(std::find(c.begin(), c.end(), "data/tex/globe.png") != c.end());
}

TEST_CASE("textureCandidatePaths without ASTC prefers ETC2 (sim/web-ish)") {
    auto c = textureCandidatePaths("assets/icon", false, true);
    REQUIRE_FALSE(c.empty());
    CHECK(c[0] == "assets/icon.etc2.getex");
    CHECK(c[1] == "assets/icon.png.getex");
}

TEST_CASE("textureCandidatePaths concrete .png still lists compressed siblings") {
    auto c = textureCandidatePaths("data/face_0.png", true, false);
    REQUIRE_FALSE(c.empty());
    CHECK(c[0] == "data/face_0.png");
    CHECK(std::find(c.begin(), c.end(), "data/face_0.astc.getex") != c.end());
}

TEST_CASE("resolveTexturePath picks first existing candidate") {
    std::unordered_set<std::string> have = {
        "data/tex/globe.etc2.getex",
        "data/tex/globe.png",
    };
    auto exists = [&](const std::string& p) { return have.count(p) > 0; };
    // Has ASTC capability but file missing → ETC2
    auto p = resolveTexturePath("data/tex/globe", true, true, exists);
    CHECK(p == "data/tex/globe.etc2.getex");
    // No compressed → PNG
    have = {"data/tex/globe.png"};
    p = resolveTexturePath("data/tex/globe", true, true, exists);
    CHECK(p == "data/tex/globe.png");
    // Nothing
    have.clear();
    p = resolveTexturePath("data/tex/globe", true, true, exists);
    CHECK(p.empty());
}

TEST_CASE("resolveTexturePath concrete astc path when present") {
    std::unordered_set<std::string> have = {"data/cubemap/face_0.astc.getex"};
    auto exists = [&](const std::string& p) { return have.count(p) > 0; };
    auto p = resolveTexturePath("data/cubemap/face_0.astc.getex", true, true,
                                exists);
    CHECK(p == "data/cubemap/face_0.astc.getex");
}

// ---------------------------------------------------------------------------
// 🎯T209 PNG getex mip ranges stay inside the buffer through upload.
// ---------------------------------------------------------------------------

#include "texture_getex.h"

#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_surface.h>
#include <SDL3_image/SDL_image.h>

#include <cstdint>
#include <cstring>

namespace {

// RGBA32 pixels with a pattern that differs per pixel and per level.
std::vector<uint8_t> patternRgba(int w, int h, uint8_t seed) {
    std::vector<uint8_t> px(size_t(w) * size_t(h) * 4u);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            uint8_t* p = px.data() + (size_t(y) * w + x) * 4;
            p[0] = uint8_t(x * 7 + seed);
            p[1] = uint8_t(y * 13 + seed);
            p[2] = uint8_t((x ^ y) + seed);
            p[3] = 255;
        }
    return px;
}

std::vector<uint8_t> encodePng(std::vector<uint8_t> px, int w, int h) {
    SDL_Surface* s = SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_RGBA32,
                                           px.data(), w * 4);
    REQUIRE(s != nullptr);
    std::vector<uint8_t> png;
    SDL_IOStream* io = SDL_IOFromDynamicMem();
    REQUIRE(io != nullptr);
    REQUIRE(IMG_SavePNG_IO(s, io, /*closeio=*/false));
    const Sint64 n = SDL_TellIO(io);
    auto* ptr = static_cast<uint8_t*>(SDL_GetPointerProperty(
        SDL_GetIOProperties(io), SDL_PROP_IOSTREAM_DYNAMIC_MEMORY_POINTER, nullptr));
    REQUIRE(ptr != nullptr);
    png.assign(ptr, ptr + n);
    SDL_CloseIO(io);
    SDL_DestroySurface(s);
    return png;
}

// Decode a PNG blob to tightly packed RGBA32, independently of the loader.
std::vector<uint8_t> decodePng(const std::vector<uint8_t>& png, int& w, int& h) {
    SDL_Surface* s = IMG_Load_IO(SDL_IOFromConstMem(png.data(), png.size()), true);
    REQUIRE(s != nullptr);
    SDL_Surface* rgba = SDL_ConvertSurface(s, SDL_PIXELFORMAT_RGBA32);
    SDL_DestroySurface(s);
    REQUIRE(rgba != nullptr);
    w = rgba->w;
    h = rgba->h;
    std::vector<uint8_t> out(size_t(w) * size_t(h) * 4u);
    for (int y = 0; y < h; ++y)
        std::memcpy(out.data() + size_t(y) * w * 4,
                    static_cast<const uint8_t*>(rgba->pixels) + size_t(y) * rgba->pitch,
                    size_t(w) * 4);
    SDL_DestroySurface(rgba);
    return out;
}

} // namespace

TEST_CASE("expandPngGetex level ranges point into the final buffer (🎯T209)") {
    constexpr int kW = 32, kH = 32;
    const std::vector<uint8_t> png0 = encodePng(patternRgba(kW, kH, 1), kW, kH);
    const std::vector<uint8_t> png1 = encodePng(patternRgba(kW / 2, kH / 2, 99), kW / 2, kH / 2);

    // Assemble a two-level .png.getex: header, level sizes, level blobs.
    ge::GeTexHeader hdr{};
    std::memcpy(hdr.magic, ge::kGeTexMagic, 4);
    hdr.encoding = uint16_t(ge::GeTexEncoding::Png);
    hdr.mipCount = 2;
    hdr.width = kW;
    hdr.height = kH;
    const uint32_t sizes[2] = {uint32_t(png0.size()), uint32_t(png1.size())};
    std::vector<uint8_t> file(sizeof(hdr) + sizeof(sizes));
    std::memcpy(file.data(), &hdr, sizeof(hdr));
    std::memcpy(file.data() + sizeof(hdr), sizes, sizeof(sizes));
    file.insert(file.end(), png0.begin(), png0.end());
    file.insert(file.end(), png1.begin(), png1.end());

    const ge::detail::GetexDecoded g = ge::detail::decodeGetexBytes(file, "t209");
    REQUIRE(g.ok);

    std::vector<uint8_t> rgba;
    rgba.shrink_to_fit(); // start with no capacity, so level 1 must grow it
    std::vector<sg_range> ranges;
    int w = 0, h = 0;
    REQUIRE(ge::detail::expandPngGetex(g, rgba, ranges, w, h));
    CHECK(w == kW);
    CHECK(h == kH);
    REQUIRE(ranges.size() == 2);

    // Level 1 grew the buffer past level 0's bytes: a reallocation happened.
    const size_t level0Bytes = size_t(kW) * kH * 4;
    CHECK(rgba.size() == level0Bytes + level0Bytes / 4);
    CHECK(rgba.capacity() > level0Bytes);

    const auto* begin = rgba.data();
    const auto* end = rgba.data() + rgba.size();
    for (const sg_range& r : ranges) {
        const auto* p = static_cast<const uint8_t*>(r.ptr);
        CHECK(p >= begin);
        CHECK(p + r.size <= end);
    }

    // Level 0's bytes are what the PNG decodes to.
    int dw = 0, dh = 0;
    const std::vector<uint8_t> want0 = decodePng(png0, dw, dh);
    REQUIRE(dw == kW);
    REQUIRE(dh == kH);
    REQUIRE(ranges[0].size == want0.size());
    const auto* p0 = static_cast<const uint8_t*>(ranges[0].ptr);
    if (p0 >= begin && p0 + ranges[0].size <= end)
        CHECK(std::memcmp(p0, want0.data(), want0.size()) == 0);
    int dw1 = 0, dh1 = 0;
    const std::vector<uint8_t> want1 = decodePng(png1, dw1, dh1);
    const auto* p1 = static_cast<const uint8_t*>(ranges[1].ptr);
    REQUIRE(ranges[1].size == want1.size());
    if (p1 >= begin && p1 + ranges[1].size <= end)
        CHECK(std::memcmp(p1, want1.data(), want1.size()) == 0);
}
