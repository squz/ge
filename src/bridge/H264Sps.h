// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// H.264 sequence parameter set rewrite: declare no frame reordering (🎯T128.10).
//
// VideoToolbox encodes with reordering disabled but writes no VUI
// bitstream_restriction, so a conforming decoder must assume up to
// max_dec_frame_buffering frames of reorder and holds output back. Android's
// hardware decoders do exactly that: about 7 frames (~120 ms) on the Pixel
// Tablet. Declaring max_num_reorder_frames = 0 lets the decoder emit each
// frame as soon as it is decoded. Same technique as WebRTC's SpsVuiRewriter.

#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace ge::h264 {

// `sps` is one SPS NAL unit including its 1-byte NAL header, without a start
// code or length prefix, with emulation-prevention bytes as on the wire.
// Returns the same NAL with VUI bitstream_restriction_flag = 1,
// max_num_reorder_frames = 0 and max_dec_frame_buffering = max_num_ref_frames
// (at least 1); every other field is preserved bit for bit. A VUI is added if
// the SPS has none. Returns nullopt if the NAL is not an SPS or cannot be
// parsed — the caller should then send the original unchanged.
std::optional<std::vector<uint8_t>> withNoReorder(std::span<const uint8_t> sps);

} // namespace ge::h264
