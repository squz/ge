// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Software decoders for ETC2 RGB8 / ETC2 RGBA8 (EAC alpha) blocks (🎯T204.3).
//
// A command-stream server sends textures in a format the player can sample.
// When a texture exists only in ETC2 and the player cannot sample ETC2 (a
// desktop WebGL2 glass, an Intel Mac), the server decodes it to RGBA8 and
// sends that instead. Header-only so the server recorder and the unit tests
// share one implementation without touching libge's source manifest.
//
// Bit layouts follow the Khronos Data Format Specification, ETC2 section
// (individual, differential, T, H and planar modes; EAC alpha). A block is
// 4×4 pixels; pixel index i inside a block is column-major (i = x*4 + y).
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace ge::texdecode {

namespace etc2detail {

// ETC1/ETC2 intensity modifier table (codeword → {small, large}).
inline constexpr int kIntensity[8][2] = {
    {2, 8}, {5, 17}, {9, 29}, {13, 42}, {18, 60}, {24, 80}, {33, 106}, {47, 183},
};

// T/H-mode distance table.
inline constexpr int kDistance[8] = {3, 6, 11, 16, 23, 32, 41, 64};

// EAC modifier table (shared by EAC R11 and the RGBA8 alpha block).
inline constexpr int kEacModifiers[16][8] = {
    {-3, -6, -9, -15, 2, 5, 8, 14},   {-3, -7, -10, -13, 2, 6, 9, 12},
    {-2, -5, -8, -13, 1, 4, 7, 12},   {-2, -4, -6, -13, 1, 3, 5, 12},
    {-3, -6, -8, -12, 2, 5, 7, 11},   {-3, -7, -9, -11, 2, 6, 8, 10},
    {-4, -7, -8, -11, 3, 6, 7, 10},   {-3, -5, -8, -11, 2, 4, 7, 10},
    {-2, -6, -8, -10, 1, 5, 7, 9},    {-2, -5, -8, -10, 1, 4, 7, 9},
    {-2, -4, -8, -10, 1, 3, 7, 9},    {-2, -5, -7, -10, 1, 4, 6, 9},
    {-3, -4, -7, -10, 2, 3, 6, 9},    {-1, -2, -3, -10, 0, 1, 2, 9},
    {-4, -6, -8, -9, 3, 5, 7, 8},     {-3, -5, -7, -9, 2, 4, 6, 8},
};

inline uint64_t readBigEndian64(const uint8_t* p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v = (v << 8) | p[i];
    return v;
}

inline uint32_t bits(uint64_t v, int hi, int lo) {
    return static_cast<uint32_t>((v >> lo) & ((uint64_t{1} << (hi - lo + 1)) - 1));
}

inline uint8_t clamp255(int v) { return static_cast<uint8_t>(std::clamp(v, 0, 255)); }
inline int extend4(uint32_t v) { return static_cast<int>((v << 4) | v); }
inline int extend5(uint32_t v) { return static_cast<int>((v << 3) | (v >> 2)); }
inline int extend6(uint32_t v) { return static_cast<int>((v << 2) | (v >> 4)); }
inline int extend7(uint32_t v) { return static_cast<int>((v << 1) | (v >> 6)); }
inline int signExtend3(uint32_t v) { return (v & 4u) ? static_cast<int>(v) - 8 : static_cast<int>(v); }

// 2-bit per-pixel index for pixel i (MSB plane in bits 31..16, LSB in 15..0).
inline int pixelIndex(uint64_t block, int i) {
    const int msb = static_cast<int>((block >> (16 + i)) & 1u);
    const int lsb = static_cast<int>((block >> i) & 1u);
    return (msb << 1) | lsb;
}

} // namespace etc2detail

// Which ETC2 RGB mode a block uses (exposed for test coverage counting).
enum class Etc2Mode : uint8_t { Individual, Differential, T, H, Planar };

inline Etc2Mode etc2BlockMode(const uint8_t* block8) {
    using namespace etc2detail;
    const uint64_t b = readBigEndian64(block8);
    if (bits(b, 33, 33) == 0) return Etc2Mode::Individual;
    const int r = static_cast<int>(bits(b, 63, 59)) + signExtend3(bits(b, 58, 56));
    if (r < 0 || r > 31) return Etc2Mode::T;
    const int g = static_cast<int>(bits(b, 55, 51)) + signExtend3(bits(b, 50, 48));
    if (g < 0 || g > 31) return Etc2Mode::H;
    const int bl = static_cast<int>(bits(b, 47, 43)) + signExtend3(bits(b, 42, 40));
    if (bl < 0 || bl > 31) return Etc2Mode::Planar;
    return Etc2Mode::Differential;
}

// Decode one 8-byte ETC2 RGB block into 16 RGBA pixels (alpha 255).
// out[i*4 .. i*4+3] is pixel i (column-major: i = x*4 + y).
inline void decodeEtc2RgbBlock(const uint8_t* block8, uint8_t out[16 * 4]) {
    using namespace etc2detail;
    const uint64_t b = readBigEndian64(block8);
    const Etc2Mode mode = etc2BlockMode(block8);

    auto put = [&](int i, int r, int g, int bl) {
        out[i * 4 + 0] = clamp255(r);
        out[i * 4 + 1] = clamp255(g);
        out[i * 4 + 2] = clamp255(bl);
        out[i * 4 + 3] = 255;
    };

    if (mode == Etc2Mode::Individual || mode == Etc2Mode::Differential) {
        int base[2][3];
        if (mode == Etc2Mode::Individual) {
            base[0][0] = extend4(bits(b, 63, 60)); base[1][0] = extend4(bits(b, 59, 56));
            base[0][1] = extend4(bits(b, 55, 52)); base[1][1] = extend4(bits(b, 51, 48));
            base[0][2] = extend4(bits(b, 47, 44)); base[1][2] = extend4(bits(b, 43, 40));
        } else {
            const uint32_t r1 = bits(b, 63, 59), g1 = bits(b, 55, 51), b1 = bits(b, 47, 43);
            const uint32_t r2 = static_cast<uint32_t>(static_cast<int>(r1) + signExtend3(bits(b, 58, 56)));
            const uint32_t g2 = static_cast<uint32_t>(static_cast<int>(g1) + signExtend3(bits(b, 50, 48)));
            const uint32_t b2 = static_cast<uint32_t>(static_cast<int>(b1) + signExtend3(bits(b, 42, 40)));
            base[0][0] = extend5(r1); base[1][0] = extend5(r2);
            base[0][1] = extend5(g1); base[1][1] = extend5(g2);
            base[0][2] = extend5(b1); base[1][2] = extend5(b2);
        }
        const int table[2] = {static_cast<int>(bits(b, 39, 37)), static_cast<int>(bits(b, 36, 34))};
        const bool flip = bits(b, 32, 32) != 0;
        for (int i = 0; i < 16; ++i) {
            const int x = i / 4, y = i % 4;
            const int sub = flip ? (y >= 2 ? 1 : 0) : (x >= 2 ? 1 : 0);
            const int idx = pixelIndex(b, i);
            const int mag = kIntensity[table[sub]][idx & 1];
            const int mod = (idx & 2) ? -mag : mag;
            put(i, base[sub][0] + mod, base[sub][1] + mod, base[sub][2] + mod);
        }
        return;
    }

    if (mode == Etc2Mode::Planar) {
        const int ro = extend6(bits(b, 62, 57));
        const int go = extend7((bits(b, 56, 56) << 6) | bits(b, 54, 49));
        const int bo = extend6((bits(b, 48, 48) << 5) | (bits(b, 44, 43) << 3) | bits(b, 41, 39));
        const int rh = extend6((bits(b, 38, 34) << 1) | bits(b, 32, 32));
        const int gh = extend7(bits(b, 31, 25));
        const int bh = extend6(bits(b, 24, 19));
        const int rv = extend6(bits(b, 18, 13));
        const int gv = extend7(bits(b, 12, 6));
        const int bv = extend6(bits(b, 5, 0));
        for (int i = 0; i < 16; ++i) {
            const int x = i / 4, y = i % 4;
            put(i, (x * (rh - ro) + y * (rv - ro) + 4 * ro + 2) >> 2,
                   (x * (gh - go) + y * (gv - go) + 4 * go + 2) >> 2,
                   (x * (bh - bo) + y * (bv - bo) + 4 * bo + 2) >> 2);
        }
        return;
    }

    // T and H modes: four paint colours, selected directly by the index.
    int c1[3], c2[3];
    int dist = 0;
    if (mode == Etc2Mode::T) {
        c1[0] = extend4((bits(b, 60, 59) << 2) | bits(b, 57, 56));
        c1[1] = extend4(bits(b, 55, 52));
        c1[2] = extend4(bits(b, 51, 48));
        c2[0] = extend4(bits(b, 47, 44));
        c2[1] = extend4(bits(b, 43, 40));
        c2[2] = extend4(bits(b, 39, 36));
        dist = kDistance[(bits(b, 35, 34) << 1) | bits(b, 32, 32)];
    } else {
        const uint32_t r1 = bits(b, 62, 59);
        const uint32_t g1 = (bits(b, 58, 56) << 1) | bits(b, 52, 52);
        const uint32_t b1 = (bits(b, 51, 51) << 3) | bits(b, 49, 47);
        const uint32_t r2 = bits(b, 46, 43), g2 = bits(b, 42, 39), b2 = bits(b, 38, 35);
        const uint32_t v1 = (r1 << 8) | (g1 << 4) | b1;
        const uint32_t v2 = (r2 << 8) | (g2 << 4) | b2;
        const uint32_t di = (bits(b, 34, 34) << 2) | (bits(b, 32, 32) << 1) | (v1 >= v2 ? 1u : 0u);
        dist = kDistance[di];
        c1[0] = extend4(r1); c1[1] = extend4(g1); c1[2] = extend4(b1);
        c2[0] = extend4(r2); c2[1] = extend4(g2); c2[2] = extend4(b2);
    }
    int paint[4][3];
    for (int c = 0; c < 3; ++c) {
        if (mode == Etc2Mode::T) {
            paint[0][c] = c1[c];
            paint[1][c] = c2[c] + dist;
            paint[2][c] = c2[c];
            paint[3][c] = c2[c] - dist;
        } else {
            paint[0][c] = c1[c] + dist;
            paint[1][c] = c1[c] - dist;
            paint[2][c] = c2[c] + dist;
            paint[3][c] = c2[c] - dist;
        }
    }
    for (int i = 0; i < 16; ++i) {
        const int idx = pixelIndex(b, i);
        put(i, paint[idx][0], paint[idx][1], paint[idx][2]);
    }
}

// Decode one 8-byte EAC alpha block (the first half of an ETC2 RGBA8 block)
// into the alpha byte of 16 RGBA pixels.
inline void decodeEacAlphaBlock(const uint8_t* block8, uint8_t out[16 * 4]) {
    using namespace etc2detail;
    const uint64_t b = readBigEndian64(block8);
    const int base = static_cast<int>(bits(b, 63, 56));
    const int mult = static_cast<int>(bits(b, 55, 52));
    const int table = static_cast<int>(bits(b, 51, 48));
    for (int i = 0; i < 16; ++i) {
        const int idx = static_cast<int>((b >> (45 - 3 * i)) & 7u);
        out[i * 4 + 3] = clamp255(base + kEacModifiers[table][idx] * mult);
    }
}

// Decode a whole mip level of ETC2 blocks to tightly packed RGBA8 (w*h*4).
// `rgba` selects ETC2 RGBA8 (16-byte blocks: EAC alpha then ETC2 RGB) over
// ETC2 RGB8 (8-byte blocks, opaque). Returns false if `n` is too short.
inline bool decodeEtc2Mip(const uint8_t* data, size_t n, int w, int h, bool rgba,
                          std::vector<uint8_t>& out) {
    const int bw = (w + 3) / 4, bh = (h + 3) / 4;
    const size_t blockBytes = rgba ? 16u : 8u;
    if (n < size_t(bw) * size_t(bh) * blockBytes) return false;
    out.assign(size_t(w) * size_t(h) * 4u, 0);
    uint8_t px[16 * 4];
    for (int by = 0; by < bh; ++by) {
        for (int bx = 0; bx < bw; ++bx) {
            const uint8_t* blk = data + (size_t(by) * bw + bx) * blockBytes;
            if (rgba) {
                decodeEtc2RgbBlock(blk + 8, px);
                decodeEacAlphaBlock(blk, px);
            } else {
                decodeEtc2RgbBlock(blk, px);
            }
            for (int i = 0; i < 16; ++i) {
                const int x = bx * 4 + i / 4, y = by * 4 + i % 4;
                if (x >= w || y >= h) continue;
                uint8_t* dst = out.data() + (size_t(y) * w + x) * 4u;
                dst[0] = px[i * 4 + 0];
                dst[1] = px[i * 4 + 1];
                dst[2] = px[i * 4 + 2];
                dst[3] = px[i * 4 + 3];
            }
        }
    }
    return true;
}

} // namespace ge::texdecode
