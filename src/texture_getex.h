// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Internal: .getex decoding helpers from texture_load.cpp, exposed so desktop
// unit tests exercise the production code path (🎯T209). Not public API.

#pragma once

#include <ge/GeTexFormat.h>

#include "sokol_gfx.h"

#include <cstdint>
#include <string>
#include <vector>

namespace ge::detail {

struct GetexDecoded {
    ge::GeTexHeader        hdr{};
    std::vector<uint32_t>  levelSizes;
    std::vector<uint8_t>   file;   // full file; levels point into this
    std::vector<sg_range>  levels; // ptr into file
    bool                   ok = false;
};

GetexDecoded decodeGetexBytes(std::vector<uint8_t> file, const char* label);
GetexDecoded loadGetexFile(const std::string& path);
sg_pixel_format formatForEncoding(uint16_t enc);
bool expandPngGetex(const GetexDecoded& g, std::vector<uint8_t>& rgbaOut,
                    std::vector<sg_range>& levelRanges, int& w0, int& h0);

} // namespace ge::detail
