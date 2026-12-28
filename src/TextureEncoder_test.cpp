// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T182.10 (ENT-010): degenerate sizes are rejected before any encoder
// divides by a pixel count. Offline cook tool path only; not part of libge.a.

#include <ge/TextureEncoder.h>

#include <doctest.h>

#include "TestTempDir.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace {

std::string tempPath(const char* name) {
    static const std::filesystem::path dir = ge::test::makeTempDir();
    return (dir / name).string();
}

} // namespace

TEST_CASE("textureToFile rejects a zero-width image (🎯T182.10)") {
    // No pixel storage is needed: the size check must run first.
    const std::string path = tempPath("ge_texenc_zero_w.png.getex");
    CHECK_THROWS_AS(ge::textureToFile(path.c_str(), nullptr, 0, 4), std::runtime_error);
    CHECK_FALSE(std::filesystem::exists(path));
}

TEST_CASE("textureToFile rejects a zero-height or negative image") {
    const std::string path = tempPath("ge_texenc_zero_h.png.getex");
    CHECK_THROWS_AS(ge::textureToFile(path.c_str(), nullptr, 4, 0), std::runtime_error);
    CHECK_THROWS_AS(ge::textureToFile(path.c_str(), nullptr, -1, 4), std::runtime_error);
    CHECK_THROWS_AS(ge::textureToFile(path.c_str(), nullptr, 4, -1), std::runtime_error);
    CHECK_FALSE(std::filesystem::exists(path));
}

TEST_CASE("textureToFile still writes an odd-sized mip chain") {
    const std::string path = tempPath("ge_texenc_odd.png.getex");
    std::vector<uint8_t> px(3 * 1 * 4, 0x80);
    CHECK_NOTHROW(ge::textureToFile(path.c_str(), px.data(), 3, 1));
    CHECK(std::filesystem::exists(path));
    std::filesystem::remove(path);
}
