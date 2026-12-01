// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T128.10: the SPS no-reorder rewrite. Vectors come from the 2026-12-01
// Pixel Tablet test: the input is VideoToolbox's own SPS (H.264 High,
// 2560×1600); the expected output is the rewrite that, with no other byte of
// the stream changed, cut the tablet's hardware decode delay from ~120 ms to
// ~16 ms and decoded to identical pixels. Expected bytes were independently
// checked with FFmpeg's `trace_headers` (bitstream_restriction_flag = 1,
// max_num_reorder_frames = 0, max_dec_frame_buffering = 1).

#include <doctest.h>

#include "bridge/H264Sps.h"

#include <cstdint>
#include <vector>

using ge::h264::withNoReorder;

namespace {

// VideoToolbox SPS: VUI present (video signal type, colour), no bitstream_restriction.
const std::vector<uint8_t> kVtSps = {
    0x27, 0x64, 0x00, 0x32, 0xac, 0x56, 0x80, 0x28, 0x00, 0xc9, 0xa6, 0xa0,
    0x40, 0x40, 0x20, 0x40};
const std::vector<uint8_t> kVtSpsNoReorder = {
    0x27, 0x64, 0x00, 0x32, 0xac, 0x56, 0x80, 0x28, 0x00, 0xc9, 0xa6, 0xa0,
    0x40, 0x40, 0x20, 0xda, 0x08, 0x84, 0x6a};

// The same SPS with its VUI removed.
const std::vector<uint8_t> kNoVuiSps = {
    0x27, 0x64, 0x00, 0x32, 0xac, 0x56, 0x80, 0x28, 0x00, 0xc9, 0x90};
const std::vector<uint8_t> kNoVuiSpsNoReorder = {
    0x27, 0x64, 0x00, 0x32, 0xac, 0x56, 0x80, 0x28, 0x00, 0xc9, 0xa0, 0x1b,
    0x41, 0x10, 0x8d, 0x40};

} // namespace

TEST_CASE("H.264 SPS rewrite adds bitstream_restriction to VideoToolbox's SPS") {
    const auto out = withNoReorder(kVtSps);
    REQUIRE(out.has_value());
    CHECK(*out == kVtSpsNoReorder);
}

TEST_CASE("H.264 SPS rewrite is idempotent") {
    const auto out = withNoReorder(kVtSpsNoReorder);
    REQUIRE(out.has_value());
    CHECK(*out == kVtSpsNoReorder);
}

TEST_CASE("H.264 SPS rewrite adds a VUI when the SPS has none") {
    const auto out = withNoReorder(kNoVuiSps);
    REQUIRE(out.has_value());
    CHECK(*out == kNoVuiSpsNoReorder);
}

TEST_CASE("H.264 SPS rewrite refuses non-SPS and truncated input") {
    const std::vector<uint8_t> pps = {0x28, 0xee, 0x3c, 0xb0};
    CHECK_FALSE(withNoReorder(pps).has_value());
    CHECK_FALSE(withNoReorder(std::vector<uint8_t>{}).has_value());
    const std::vector<uint8_t> truncated(kVtSps.begin(), kVtSps.begin() + 6);
    CHECK_FALSE(withNoReorder(truncated).has_value());
    // A run of zero bits longer than any valid Exp-Golomb code.
    const std::vector<uint8_t> zeros = {0x27, 0x64, 0x00, 0x32, 0x00, 0x00, 0x00,
                                        0x00, 0x00, 0x00, 0x00, 0x00};
    CHECK_FALSE(withNoReorder(zeros).has_value());
}
