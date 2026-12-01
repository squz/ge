// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#include "H264Sps.h"

#include <cstddef>

namespace ge::h264 {

namespace {

constexpr uint8_t kNalTypeMask = 0x1f;
constexpr uint8_t kNalTypeSps = 7;
constexpr unsigned kExtendedSar = 255;
constexpr int kMaxExpGolombZeros = 31;

// Profiles whose SPS carries chroma format, bit depth and scaling lists
// (ITU-T H.264 §7.3.2.1.1).
bool hasChromaInfo(unsigned profile) {
    switch (profile) {
    case 100: case 110: case 122: case 244: case 44: case 83:
    case 86: case 118: case 128: case 138: case 139: case 134: case 135:
        return true;
    default:
        return false;
    }
}

std::vector<uint8_t> unescape(std::span<const uint8_t> in) {
    std::vector<uint8_t> out;
    out.reserve(in.size());
    int zeros = 0;
    for (uint8_t b : in) {
        if (zeros >= 2 && b == 3) {
            zeros = 0;
            continue;
        }
        out.push_back(b);
        zeros = b == 0 ? zeros + 1 : 0;
    }
    return out;
}

void appendEscaped(std::vector<uint8_t>& out, std::span<const uint8_t> rbsp) {
    int zeros = 0;
    for (uint8_t b : rbsp) {
        if (zeros >= 2 && b <= 3) {
            out.push_back(3);
            zeros = 0;
        }
        out.push_back(b);
        zeros = b == 0 ? zeros + 1 : 0;
    }
}

// Bit reader over an RBSP. Any read past the end sets `ok = false` and
// returns 0, so a parse can run to completion and be checked once.
struct Reader {
    const std::vector<uint8_t>& d;
    size_t pos = 0;  // bit position
    bool ok = true;

    unsigned bit() {
        if (pos >= d.size() * 8) {
            ok = false;
            return 0;
        }
        const unsigned v = (d[pos / 8] >> (7 - pos % 8)) & 1u;
        ++pos;
        return v;
    }
    uint32_t u(int n) {
        uint32_t v = 0;
        for (int i = 0; i < n; ++i) v = (v << 1) | bit();
        return v;
    }
    uint32_t ue() {
        int zeros = 0;
        while (ok && bit() == 0) {
            if (++zeros > kMaxExpGolombZeros) {
                ok = false;
                return 0;
            }
        }
        return static_cast<uint32_t>((uint64_t{1} << zeros) - 1 + u(zeros));
    }
    int32_t se() {
        const uint32_t k = ue();
        return (k & 1) ? static_cast<int32_t>((k + 1) / 2) : -static_cast<int32_t>(k / 2);
    }
};

struct Writer {
    std::vector<uint8_t> d;
    size_t pos = 0;

    void bit(unsigned b) {
        if (pos % 8 == 0) d.push_back(0);
        if (b) d.back() |= static_cast<uint8_t>(0x80u >> (pos % 8));
        ++pos;
    }
    void u(uint32_t v, int n) {
        for (int i = n - 1; i >= 0; --i) bit((v >> i) & 1u);
    }
    void ue(uint32_t v) {
        const uint64_t x = uint64_t{v} + 1;
        int len = 0;
        while ((x >> len) > 1) ++len;
        u(0, len);
        for (int i = len; i >= 0; --i) bit(static_cast<unsigned>((x >> i) & 1u));
    }
    // Copy bits [from, to) of `src` verbatim.
    void copy(const std::vector<uint8_t>& src, size_t from, size_t to) {
        for (size_t p = from; p < to; ++p) bit((src[p / 8] >> (7 - p % 8)) & 1u);
    }
};

void skipScalingList(Reader& r, int size) {
    int last = 8, next = 8;
    for (int j = 0; j < size; ++j) {
        if (next != 0) next = (last + r.se() + 256) % 256;
        if (next != 0) last = next;
    }
}

void skipHrd(Reader& r) {
    const uint32_t cpbCount = r.ue() + 1;
    r.u(4);  // bit_rate_scale
    r.u(4);  // cpb_size_scale
    for (uint32_t i = 0; i < cpbCount && r.ok; ++i) {
        r.ue();  // bit_rate_value_minus1
        r.ue();  // cpb_size_value_minus1
        r.u(1);  // cbr_flag
    }
    r.u(20);  // four 5-bit delay/length fields
}

} // namespace

std::optional<std::vector<uint8_t>> withNoReorder(std::span<const uint8_t> sps) {
    if (sps.size() < 2 || (sps[0] & kNalTypeMask) != kNalTypeSps) return std::nullopt;
    const std::vector<uint8_t> rbsp = unescape(sps.subspan(1));
    Reader r{rbsp};

    const uint32_t profile = r.u(8);
    r.u(16);  // constraint flags, level_idc
    r.ue();   // seq_parameter_set_id
    if (hasChromaInfo(profile)) {
        const uint32_t chroma = r.ue();
        if (chroma == 3) r.u(1);  // separate_colour_plane_flag
        r.ue();  // bit_depth_luma_minus8
        r.ue();  // bit_depth_chroma_minus8
        r.u(1);  // qpprime_y_zero_transform_bypass_flag
        if (r.u(1)) {  // seq_scaling_matrix_present_flag
            const int lists = chroma == 3 ? 12 : 8;
            for (int i = 0; i < lists && r.ok; ++i)
                if (r.u(1)) skipScalingList(r, i < 6 ? 16 : 64);
        }
    }
    r.ue();  // log2_max_frame_num_minus4
    const uint32_t pocType = r.ue();
    if (pocType == 0) {
        r.ue();
    } else if (pocType == 1) {
        r.u(1);
        r.se();
        r.se();
        const uint32_t n = r.ue();
        for (uint32_t i = 0; i < n && r.ok; ++i) r.se();
    }
    const uint32_t maxRefFrames = r.ue();
    r.u(1);  // gaps_in_frame_num_value_allowed_flag
    r.ue();  // pic_width_in_mbs_minus1
    r.ue();  // pic_height_in_map_units_minus1
    if (!r.u(1)) r.u(1);  // frame_mbs_only_flag, mb_adaptive_frame_field_flag
    r.u(1);  // direct_8x8_inference_flag
    if (r.u(1))  // frame_cropping_flag
        for (int i = 0; i < 4; ++i) r.ue();
    if (!r.ok) return std::nullopt;

    Writer w;
    const size_t vuiFlagPos = r.pos;
    if (!r.u(1)) {
        // No VUI: add one with every optional section absent.
        w.copy(rbsp, 0, vuiFlagPos);
        w.bit(1);   // vui_parameters_present_flag
        w.u(0, 5);  // aspect, overscan, video signal, chroma loc, timing
        w.u(0, 2);  // nal_hrd, vcl_hrd
        w.bit(0);   // pic_struct_present_flag
    } else {
        if (r.u(1) && r.u(8) == kExtendedSar) r.u(32);
        if (r.u(1)) r.u(1);
        if (r.u(1)) {
            r.u(4);
            if (r.u(1)) r.u(24);
        }
        if (r.u(1)) {
            r.ue();
            r.ue();
        }
        if (r.u(1)) {  // timing_info_present_flag
            r.u(32);
            r.u(32);
            r.u(1);
        }
        const bool nalHrd = r.u(1);
        if (nalHrd) skipHrd(r);
        const bool vclHrd = r.u(1);
        if (vclHrd) skipHrd(r);
        if (nalHrd || vclHrd) r.u(1);  // low_delay_hrd_flag
        r.u(1);  // pic_struct_present_flag
        if (!r.ok) return std::nullopt;
        // Everything up to bitstream_restriction_flag is kept; the old
        // restriction block (if any) is replaced.
        w.copy(rbsp, 0, r.pos);
    }
    w.bit(1);   // bitstream_restriction_flag
    w.bit(1);   // motion_vectors_over_pic_boundaries_flag
    w.ue(2);    // max_bytes_per_pic_denom (H.264 default)
    w.ue(1);    // max_bits_per_mb_denom (default)
    w.ue(16);   // log2_max_mv_length_horizontal (default)
    w.ue(16);   // log2_max_mv_length_vertical (default)
    w.ue(0);    // max_num_reorder_frames
    w.ue(maxRefFrames > 0 ? maxRefFrames : 1);  // max_dec_frame_buffering
    w.bit(1);   // rbsp_stop_one_bit; Writer pads the byte with zeros

    std::vector<uint8_t> out{sps[0]};
    appendEscaped(out, w.d);
    return out;
}

} // namespace ge::h264
