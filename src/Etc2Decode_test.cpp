// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T204.3: the server's ETC2 → RGBA8 fallback decoder, checked against an
// independent encoder (vendored etcpak, the one ge-texenc cooks with).

#include "render/Etc2Decode.h"

#include <doctest.h>

#include <cmath>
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

// Mixed content so etcpak picks every ETC2 mode: smooth gradients (planar),
// two-colour edges (T/H), flat noise (individual/differential), plus an
// alpha ramp for the EAC half.
Image makeTestImage(int w, int h) {
    Image img{w, h, std::vector<uint8_t>(size_t(w) * h * 4)};
    uint32_t seed = 12345;
    auto rnd = [&] { seed = seed * 1664525u + 1013904223u; return seed >> 24; };
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            uint8_t* p = img.rgba.data() + (size_t(y) * w + x) * 4;
            const int region = (x / 16 + (y / 16) * 4) % 4;
            if (region == 0) {          // gradient
                p[0] = uint8_t(x * 4); p[1] = uint8_t(y * 4); p[2] = uint8_t((x + y) * 2);
            } else if (region == 1) {   // hard two-colour edges
                const bool a = ((x + y) / 2) % 2 == 0;
                p[0] = a ? 230 : 20; p[1] = a ? 40 : 200; p[2] = a ? 60 : 180;
            } else if (region == 2) {   // three-colour stripes
                const int s = x % 3;
                p[0] = s == 0 ? 250 : 10; p[1] = s == 1 ? 250 : 10; p[2] = s == 2 ? 250 : 10;
            } else {                    // noisy flat
                const int n = int(rnd() % 24);
                p[0] = uint8_t(120 + n); p[1] = uint8_t(90 + n); p[2] = uint8_t(60 + n);
            }
            p[3] = uint8_t(std::min(255, (x + y) * 2));
        }
    }
    return img;
}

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

TEST_CASE("ETC2 RGBA8 decode matches the source after an etcpak round trip") {
    const Image img = makeTestImage(64, 64);
    const auto bgra = toBgra(img);
    const uint32_t blocks = uint32_t((img.w / 4) * (img.h / 4));
    std::vector<uint8_t> comp(size_t(blocks) * 16);
    CompressEtc2Rgba(bgra.data(), reinterpret_cast<uint64_t*>(comp.data()), blocks,
                     size_t(img.w), true);

    std::set<ge::texdecode::Etc2Mode> modes;
    for (uint32_t b = 0; b < blocks; ++b) modes.insert(ge::texdecode::etc2BlockMode(comp.data() + b * 16 + 8));
    // The fixture must exercise every RGB mode, or the PSNR check below
    // proves nothing about the modes it skipped.
    CHECK(modes.count(ge::texdecode::Etc2Mode::Individual) + modes.count(ge::texdecode::Etc2Mode::Differential) >= 1);
    CHECK(modes.count(ge::texdecode::Etc2Mode::Planar) == 1);
    CHECK(modes.count(ge::texdecode::Etc2Mode::T) + modes.count(ge::texdecode::Etc2Mode::H) >= 1);

    std::vector<uint8_t> out;
    REQUIRE(ge::texdecode::decodeEtc2Mip(comp.data(), comp.size(), img.w, img.h, true, out));
    REQUIRE(out.size() == img.rgba.size());
    for (int c = 0; c < 4; ++c) {
        INFO("channel " << c);
        CHECK(psnr(img, out, c) > 30.0);
    }
}

TEST_CASE("ETC2 decode of each mode stays close to the source block") {
    // Per-mode check: a wrong bit layout in one mode can hide inside a whole-
    // image PSNR, so measure each mode's blocks on their own.
    const Image img = makeTestImage(64, 64);
    const auto bgra = toBgra(img);
    const uint32_t blocks = uint32_t((img.w / 4) * (img.h / 4));
    std::vector<uint8_t> comp(size_t(blocks) * 8);
    CompressEtc2Rgb(bgra.data(), reinterpret_cast<uint64_t*>(comp.data()), blocks,
                    size_t(img.w), true);
    const int bw = img.w / 4;
    double maxErr[5] = {0, 0, 0, 0, 0};
    int seen[5] = {0, 0, 0, 0, 0};
    for (uint32_t b = 0; b < blocks; ++b) {
        const uint8_t* blk = comp.data() + b * 8;
        const auto mode = ge::texdecode::etc2BlockMode(blk);
        uint8_t px[64];
        ge::texdecode::decodeEtc2RgbBlock(blk, px);
        const int bx = int(b) % bw, by = int(b) / bw;
        double se = 0;
        for (int i = 0; i < 16; ++i) {
            const int x = bx * 4 + i / 4, y = by * 4 + i % 4;
            const uint8_t* src = img.rgba.data() + (size_t(y) * img.w + x) * 4;
            for (int c = 0; c < 3; ++c) {
                const double d = double(src[c]) - double(px[i * 4 + c]);
                se += d * d;
            }
            CHECK(px[i * 4 + 3] == 255);
        }
        const double rms = std::sqrt(se / 48.0);
        const int m = int(mode);
        maxErr[m] = std::max(maxErr[m], rms);
        ++seen[m];
    }
    const char* names[5] = {"individual", "differential", "T", "H", "planar"};
    for (int m = 0; m < 5; ++m) {
        INFO("mode " << names[m] << " blocks=" << seen[m] << " max rms=" << maxErr[m]);
        if (seen[m] > 0) CHECK(maxErr[m] < 40.0);
    }
    CHECK(seen[int(ge::texdecode::Etc2Mode::Planar)] > 0);
    CHECK(seen[int(ge::texdecode::Etc2Mode::T)] + seen[int(ge::texdecode::Etc2Mode::H)] > 0);
}

TEST_CASE("ETC2 decode rejects a short buffer and handles non-multiple-of-4 sizes") {
    std::vector<uint8_t> out;
    std::vector<uint8_t> tiny(8);
    CHECK_FALSE(ge::texdecode::decodeEtc2Mip(tiny.data(), tiny.size(), 8, 8, false, out));
    std::vector<uint8_t> one(16, 0);
    REQUIRE(ge::texdecode::decodeEtc2Mip(one.data(), one.size(), 3, 2, true, out));
    CHECK(out.size() == size_t(3 * 2 * 4));
}
