// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#include "TestTempDir.h"
#include <doctest.h>
#include <ge/png.h>

#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_pixels.h>
#include <SDL3/SDL_surface.h>
#include <SDL3_image/SDL_image.h>

#include <array>
#include <cstdint>
#include <vector>

// ─────────────────────────────────────────────────────────────────────
// Premultiplied-alpha tests.
//
// These call ge::premultiplyRgba8InPlace, the step imageFromSurface runs on
// the converted surface before the sokol upload (src/png.cpp). Expected
// values are written out literally, so a change to the production formula
// fails them. No render backend is required.
// ─────────────────────────────────────────────────────────────────────

namespace {

// 1×1 RGBA32 surface holding one pixel, premultiplied through production code;
// returns the resulting {r, g, b, a}.
std::array<uint8_t, 4> premulPixel(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    SDL_Surface* s = SDL_CreateSurface(1, 1, SDL_PIXELFORMAT_RGBA32);
    REQUIRE(s != nullptr);
    auto* p = static_cast<uint8_t*>(s->pixels);
    p[0] = r; p[1] = g; p[2] = b; p[3] = a;
    ge::premultiplyRgba8InPlace(s);
    std::array<uint8_t, 4> out{p[0], p[1], p[2], p[3]};
    SDL_DestroySurface(s);
    return out;
}

} // namespace

TEST_CASE("premultiplyRgba8InPlace: fully opaque pixel is unchanged") {
    for (int c = 0; c <= 255; ++c) {
        const auto v = static_cast<uint8_t>(c);
        const auto o = premulPixel(v, v, v, 255);
        CHECK(o[0] == v);
        CHECK(o[1] == v);
        CHECK(o[2] == v);
        CHECK(o[3] == 255u);
    }
}

TEST_CASE("premultiplyRgba8InPlace: fully transparent pixel zeroes RGB") {
    for (int c = 0; c <= 255; ++c) {
        const auto v = static_cast<uint8_t>(c);
        const auto o = premulPixel(v, v, v, 0);
        CHECK(o[0] == 0u);
        CHECK(o[1] == 0u);
        CHECK(o[2] == 0u);
        CHECK(o[3] == 0u);
    }
}

TEST_CASE("premultiplyRgba8InPlace: literal values at 50% alpha, alpha untouched") {
    // (255*128 + 127) / 255 = 128; (128*128 + 127) / 255 = 64;
    // (1*128 + 127) / 255 = 1 (the +127 rounds a half up).
    auto o = premulPixel(255, 128, 0, 128);
    CHECK(o[0] == 128u);
    CHECK(o[1] == 64u);
    CHECK(o[2] == 0u);
    CHECK(o[3] == 128u);

    o = premulPixel(1, 200, 255, 128);
    CHECK(o[0] == 1u);
    o = premulPixel(200, 200, 200, 100);
    CHECK(o[0] == 78u); // (200*100 + 127) / 255 = 20127 / 255 = 78.9 -> 78
}

TEST_CASE("premultiplyRgba8InPlace: premultiplied invariant C <= A holds") {
    for (int a = 0; a <= 255; ++a) {
        for (int c = 0; c <= 255; c += 17) {
            const auto o = premulPixel(static_cast<uint8_t>(c), static_cast<uint8_t>(c),
                                       static_cast<uint8_t>(c), static_cast<uint8_t>(a));
            CHECK(o[0] <= a);
        }
    }
}

TEST_CASE("premultiplyRgba8InPlace: walks every pixel and respects row pitch") {
    // 3×2 surface; SDL may pad rows, so write via pitch.
    SDL_Surface* s = SDL_CreateSurface(3, 2, SDL_PIXELFORMAT_RGBA32);
    REQUIRE(s != nullptr);
    auto* base = static_cast<uint8_t*>(s->pixels);
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 3; ++x) {
            uint8_t* p = base + static_cast<size_t>(y) * s->pitch + x * 4;
            p[0] = 255; p[1] = 255; p[2] = 255;
            p[3] = static_cast<uint8_t>(y * 3 + x == 0 ? 0 : 51 * (y * 3 + x));
        }
    }
    ge::premultiplyRgba8InPlace(s);
    // Pixel index i has alpha 51*i, so white premultiplies to alpha itself.
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 3; ++x) {
            const uint8_t* p = base + static_cast<size_t>(y) * s->pitch + x * 4;
            CAPTURE(x); CAPTURE(y);
            CHECK(p[0] == p[3]);
            CHECK(p[1] == p[3]);
            CHECK(p[2] == p[3]);
        }
    }
    SDL_DestroySurface(s);
}

// ─────────────────────────────────────────────────────────────────────
// SDL pixel round-trip: load a minimal in-memory PNG, convert as
// imageFromSurface does, and premultiply with the production function.
// The render backend is NOT initialized in this test binary, so this
// covers decode + convert + premultiply only — NOT the sokol texture
// upload that follows in imageFromSurface.
// ─────────────────────────────────────────────────────────────────────

TEST_CASE("loadImage pixel layer: 2x2 half-alpha red PNG premultiplies correctly") {
    // Minimal 2×2 RGBA PNG where all pixels are red at 50% alpha
    // (R=255, G=0, B=0, A=128). Generated with Python (zlib + struct).
    // Each row: filter=0x00, then 2 RGBA pixels 0xff 0x00 0x00 0x80.
    static const uint8_t kPng[] = {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d,
        0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02,
        0x08, 0x06, 0x00, 0x00, 0x00, 0x72, 0xb6, 0x0d, 0x24, 0x00, 0x00, 0x00,
        0x11, 0x49, 0x44, 0x41, 0x54, 0x78, 0xda, 0x63, 0xf8, 0xcf, 0xc0, 0xd0,
        0x00, 0xc2, 0x0c, 0x30, 0x06, 0x00, 0x38, 0xe8, 0x05, 0xfd, 0x6c, 0xdc,
        0xaf, 0xd7, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42,
        0x60, 0x82,
    };

    SDL_IOStream* io = SDL_IOFromConstMem(kPng, sizeof(kPng));
    REQUIRE(io != nullptr);

    SDL_Surface* raw = IMG_Load_IO(io, true); // closes io
    REQUIRE(raw != nullptr);

    SDL_Surface* rgba = SDL_ConvertSurface(raw, SDL_PIXELFORMAT_RGBA32);
    SDL_DestroySurface(raw);
    REQUIRE(rgba != nullptr);

    // Check dimensions.
    CHECK(rgba->w == 2);
    CHECK(rgba->h == 2);

    // Read first pixel — before premultiplication.
    const uint8_t* p = static_cast<const uint8_t*>(rgba->pixels);
    const uint8_t r_raw = p[0], g_raw = p[1], b_raw = p[2], a_raw = p[3];

    // PNG encodes R=255, G=0, B=0, A=128.
    CHECK(r_raw == 255u);
    CHECK(g_raw == 0u);
    CHECK(b_raw == 0u);
    CHECK(a_raw == 128u);

    // Premultiply through the production function, then read the pixel back.
    ge::premultiplyRgba8InPlace(rgba);
    const uint8_t pr = p[0], pg = p[1], pb = p[2], pa = p[3];

    // premul(255, 128) = (255*128+127)/255 = 32767/255 = 128
    CHECK(pr == 128u);
    CHECK(pg == 0u);
    CHECK(pb == 0u);
    CHECK(pa == 128u);

    SDL_DestroySurface(rgba);
}

// ─────────────────────────────────────────────────────────────────────
// Error path: non-existent file returns a null Sprite without crashing.
// No render-backend init required — the error exits before any GPU call.
// ─────────────────────────────────────────────────────────────────────

TEST_CASE("loadImage: non-existent file returns null Sprite") {
    const auto missing = ge::test::makeTempDir() / "missing.png";
    auto s = ge::loadImage(missing.string().c_str());
    CHECK(s.isNull());
}

// ─────────────────────────────────────────────────────────────────────
// imageFromSurface: takes ownership of an in-memory surface
// ─────────────────────────────────────────────────────────────────────

TEST_CASE("imageFromSurface: nullptr input returns null Sprite without crashing") {
    auto s = ge::imageFromSurface(nullptr);
    CHECK(s.isNull());
}

// What is NOT covered: the sokol texture upload at the end of `imageFromSurface`
// and `loadImage` on a real file. They need a live render backend, which this
// binary does not have. The premultiply step they run is covered above through
// ge::premultiplyRgba8InPlace.
