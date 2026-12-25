// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Small pictures of the screen for play-test notes: what screenshot_app
// sends when asked for a JPEG, and the pictures a spoken "take a screenshot"
// keeps for the next note (src/commentary.cpp). Plain pixels, any thread.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ge::commentary::picture {

// RGBA8, top-down, tightly packed.
struct Image {
    std::vector<std::uint8_t> rgba;
    int w = 0, h = 0;
};

// `in` box-filtered by a whole factor so its longer side is at most maxSide.
Image shrink(Image in, int maxSide);

// Empty when it cannot be encoded.
std::vector<std::uint8_t> jpeg(const Image& in, int quality);

struct Captioned {
    Image image;
    std::string caption;
};

// The pictures as one, each under its caption: wide ones stacked, tall ones
// side by side. With one picture, that picture and its caption.
Image sheet(const std::vector<Captioned>& pictures);

// sheet() as a JPEG of at most maxBytes, giving up quality first and size
// after. Empty when it cannot be done. w, h: what it came to.
std::vector<std::uint8_t> sheetJpeg(const std::vector<Captioned>& pictures, std::size_t maxBytes, int& w, int& h);

} // namespace ge::commentary::picture
