// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T204.3: the server's ETC2 → RGBA8 fallback decoder, checked against an
// independent encoder (vendored etcpak, the one ge-texenc cooks with).

#include "render/Etc2Decode.h"

#include <doctest.h>

#include <SDL3/SDL_surface.h>
#include <SDL3_image/SDL_image.h>

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <cstdint>
#include <set>
#include <vector>

// etcpak (vendor/github.com/wolfpld/etcpak/ProcessRGB.hpp), linked via
// $(ge/ETCPAK_LIB). Source pixels are 0xAARRGGBB (BGRA in memory).
void CompressEtc2Rgb(const uint32_t* src, uint64_t* dst, uint32_t blocks, size_t width,
                     bool useHeuristics);
void CompressEtc2Rgba(const uint32_t* src, uint64_t* dst, uint32_t blocks, size_t width,
                      bool useHeuristics);

namespace {

struct Image {
    int w = 0, h = 0;
    std::vector<uint8_t> rgba;
};

// A committed sample texture, decoded independently of the code under test.
// Natural content: ETC2 is lossy and cannot represent hard one-pixel stripes,
// so a synthetic worst case would test etcpak's limits, not the decoder.
Image loadSample(const char* name) {
    const std::string path =
        (std::filesystem::path(__FILE__).parent_path() / "../sample/tiltbuggy/data" / name).string();
    SDL_Surface* s = IMG_Load(path.c_str());
    REQUIRE_MESSAGE(s != nullptr, "cannot load " << path);
    SDL_Surface* rgba = SDL_ConvertSurface(s, SDL_PIXELFORMAT_RGBA32);
    SDL_DestroySurface(s);
    REQUIRE(rgba != nullptr);
    Image img{rgba->w & ~3, rgba->h & ~3, {}};
    img.rgba.resize(size_t(img.w) * img.h * 4);
    for (int y = 0; y < img.h; ++y)
        std::memcpy(img.rgba.data() + size_t(y) * img.w * 4,
                    static_cast<const uint8_t*>(rgba->pixels) + size_t(y) * rgba->pitch,
                    size_t(img.w) * 4);
    SDL_DestroySurface(rgba);
    return img;
}

// etcpak takes BGRA (uint32_t 0xAARRGGBB), as src/TextureEncoder.cpp feeds it.
std::vector<uint32_t> toBgra(const Image& img) {
    std::vector<uint32_t> out(size_t(img.w) * img.h);
    for (size_t i = 0; i < out.size(); ++i) {
        const uint8_t* p = img.rgba.data() + i * 4;
        out[i] = uint32_t(p[2]) | (uint32_t(p[1]) << 8) | (uint32_t(p[0]) << 16) |
                 (uint32_t(p[3]) << 24);
    }
    return out;
}

double psnr(const Image& ref, const std::vector<uint8_t>& got, int channel) {
    double se = 0;
    const size_t n = size_t(ref.w) * ref.h;
    for (size_t i = 0; i < n; ++i) {
        const double d = double(ref.rgba[i * 4 + channel]) - double(got[i * 4 + channel]);
        se += d * d;
    }
    const double mse = se / double(n);
    return mse == 0 ? 99.0 : 10.0 * std::log10(255.0 * 255.0 / mse);
}

} // namespace

TEST_CASE("ETC2 RGBA8 decode matches the source on natural textures, every mode exercised") {
    // ge's encoder settings (useHeuristics = true, as TextureEncoder.cpp).
    // Measured 2026-12-11: 34-36 dB per channel on these three; a wrong bit
    // layout in any mode drops a channel far below 30 dB.
    std::set<ge::texdecode::Etc2Mode> modes;
    for (const char* name : {"asphalt.png", "buggy.png", "dirt.png"}) {
        const Image img = loadSample(name);
        const auto bgra = toBgra(img);
        const uint32_t blocks = uint32_t((img.w / 4) * (img.h / 4));
        std::vector<uint8_t> comp(size_t(blocks) * 16);
        CompressEtc2Rgba(bgra.data(), reinterpret_cast<uint64_t*>(comp.data()), blocks,
                         size_t(img.w), true);
        for (uint32_t b = 0; b < blocks; ++b)
            modes.insert(ge::texdecode::etc2BlockMode(comp.data() + b * 16 + 8));
        std::vector<uint8_t> out;
        REQUIRE(ge::texdecode::decodeEtc2Mip(comp.data(), comp.size(), img.w, img.h, true, out));
        REQUIRE(out.size() == img.rgba.size());
        for (int c = 0; c < 4; ++c) {
            INFO(name << " channel " << c);
            CHECK(psnr(img, out, c) > 30.0);
        }
    }
    // The textures must reach every RGB mode, or the PSNR says nothing about
    // the modes they skipped.
    for (auto m : {ge::texdecode::Etc2Mode::Individual, ge::texdecode::Etc2Mode::Differential,
                   ge::texdecode::Etc2Mode::T, ge::texdecode::Etc2Mode::H,
                   ge::texdecode::Etc2Mode::Planar}) {
        INFO("mode " << int(m));
        CHECK(modes.count(m) == 1);
    }
}

TEST_CASE("ETC2 planar mode reproduces a linear gradient") {
    // A planar block represents a linear gradient exactly up to its 6/7-bit
    // endpoints; etcpak without heuristics chooses planar for it.
    Image img{4, 4, std::vector<uint8_t>(64)};
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) {
            uint8_t* p = img.rgba.data() + (y * 4 + x) * 4;
            p[0] = uint8_t(40 + x * 12); p[1] = uint8_t(60 + y * 12);
            p[2] = uint8_t(100 + x * 4 + y * 4); p[3] = 255;
        }
    const auto bgra = toBgra(img);
    std::vector<uint8_t> comp(16);
    CompressEtc2Rgba(bgra.data(), reinterpret_cast<uint64_t*>(comp.data()), 1, 4, false);
    REQUIRE(ge::texdecode::etc2BlockMode(comp.data() + 8) == ge::texdecode::Etc2Mode::Planar);
    std::vector<uint8_t> out;
    REQUIRE(ge::texdecode::decodeEtc2Mip(comp.data(), comp.size(), 4, 4, true, out));
    for (int i = 0; i < 64; ++i) {
        if (i % 4 == 3) continue;
        INFO("byte " << i);
        CHECK(std::abs(int(img.rgba[i]) - int(out[i])) <= 2);
    }
}

TEST_CASE("ETC2 decode rejects a short buffer and handles non-multiple-of-4 sizes") {
    std::vector<uint8_t> out;
    std::vector<uint8_t> tiny(8);
    CHECK_FALSE(ge::texdecode::decodeEtc2Mip(tiny.data(), tiny.size(), 8, 8, false, out));
    std::vector<uint8_t> one(16, 0);
    REQUIRE(ge::texdecode::decodeEtc2Mip(one.data(), one.size(), 3, 2, true, out));
    CHECK(out.size() == size_t(3 * 2 * 4));
}
