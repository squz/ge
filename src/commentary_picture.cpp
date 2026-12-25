// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// See src/commentary_picture.h. Compiled out under NDEBUG.

#ifndef NDEBUG

#include "commentary_picture.h"

#include <ge/FontLoader.h>
#include <ge/text.h>

#include <spdlog/spdlog.h>
#include <stb_image_write.h>

#include <algorithm>
#include <exception>
#include <utility>

namespace ge::commentary::picture {

namespace {

// Draws `text` in white on the dark bar at (x, y), w wide and h high.
void caption(Image& on, int x, int y, int w, int h, const std::string& text) {
    TextPixels t;
    try {
        t = rasterizeTextToPixels(text, resolveFont("system:monospace"), float(h) * 0.62f, {1.f, 1.f, 1.f, 1.f});
    } catch (const std::exception& e) {
        SPDLOG_WARN("commentary: no font for a caption: {}", e.what());
        return;
    }
    const int pad = h / 4, dy = std::max(0, (h - t.height) / 2);
    for (int yy = 0; yy < std::min(t.height, h - dy); ++yy)
        for (int xx = 0; xx < std::min(t.width, w - pad); ++xx) {
            const std::uint8_t* s = &t.rgba[(std::size_t(yy) * std::size_t(t.width) + std::size_t(xx)) * 4];
            std::uint8_t* d = &on.rgba[(std::size_t(y + dy + yy) * std::size_t(on.w) + std::size_t(x + pad + xx)) * 4];
            for (int c = 0; c < 3; ++c) d[c] = std::uint8_t(std::min(255, s[c] + d[c] * (255 - s[3]) / 255));  // premultiplied
        }
}

} // namespace

Image shrink(Image in, int maxSide) {
    if (maxSide <= 0 || std::max(in.w, in.h) <= maxSide) return in;
    const int f = (std::max(in.w, in.h) + maxSide - 1) / maxSide;
    Image out;
    out.w = std::max(1, in.w / f);
    out.h = std::max(1, in.h / f);
    const int fx = std::min(f, in.w), fy = std::min(f, in.h);
    out.rgba.resize(std::size_t(out.w) * std::size_t(out.h) * 4);
    for (int y = 0; y < out.h; ++y)
        for (int x = 0; x < out.w; ++x)
            for (int c = 0; c < 4; ++c) {
                unsigned sum = 0;
                for (int yy = 0; yy < fy; ++yy)
                    for (int xx = 0; xx < fx; ++xx)
                        sum += in.rgba[(std::size_t(y * f + yy) * std::size_t(in.w) + std::size_t(x * f + xx)) * 4 + std::size_t(c)];
                out.rgba[(std::size_t(y) * std::size_t(out.w) + std::size_t(x)) * 4 + std::size_t(c)] =
                    std::uint8_t(sum / unsigned(fx * fy));
            }
    return out;
}

std::vector<std::uint8_t> jpeg(const Image& in, int quality) {
    std::vector<std::uint8_t> out;
    const auto put = [](void* ctx, void* data, int n) {
        auto* to = static_cast<std::vector<std::uint8_t>*>(ctx);
        to->insert(to->end(), static_cast<std::uint8_t*>(data), static_cast<std::uint8_t*>(data) + n);
    };
    if (in.w <= 0 || in.h <= 0 ||
        !stbi_write_jpg_to_func(put, &out, in.w, in.h, 4, in.rgba.data(), std::clamp(quality, 10, 95)))
        out.clear();
    return out;
}

Image sheet(const std::vector<Captioned>& pictures) {
    Image out;
    if (pictures.empty()) return out;
    const bool tall = pictures.front().image.h > pictures.front().image.w;
    int longest = 0;
    for (const Captioned& p : pictures) longest = std::max({longest, p.image.w, p.image.h});
    const int bar = std::max(16, longest / 32);
    for (const Captioned& p : pictures) {
        if (tall) {
            out.w += p.image.w;
            out.h = std::max(out.h, p.image.h + bar);
        } else {
            out.w = std::max(out.w, p.image.w);
            out.h += p.image.h + bar;
        }
    }
    out.rgba.assign(std::size_t(out.w) * std::size_t(out.h) * 4, 24);
    for (std::size_t i = 3; i < out.rgba.size(); i += 4) out.rgba[i] = 255;
    int x = 0, y = 0;
    for (const Captioned& p : pictures) {
        caption(out, x, y, p.image.w, bar, p.caption);
        for (int row = 0; row < p.image.h; ++row)
            std::copy_n(&p.image.rgba[std::size_t(row) * std::size_t(p.image.w) * 4], std::size_t(p.image.w) * 4,
                        &out.rgba[(std::size_t(y + bar + row) * std::size_t(out.w) + std::size_t(x)) * 4]);
        if (tall) x += p.image.w;
        else y += p.image.h + bar;
    }
    return out;
}

std::vector<std::uint8_t> sheetJpeg(const std::vector<Captioned>& pictures, std::size_t maxBytes, int& w, int& h) {
    Image s = sheet(pictures);
    for (int smaller = 0; smaller < 4 && s.w > 0; ++smaller) {
        for (const int quality : {80, 65, 50}) {
            std::vector<std::uint8_t> out = jpeg(s, quality);
            if (out.empty() || out.size() > maxBytes) continue;
            w = s.w;
            h = s.h;
            return out;
        }
        const int side = std::max(s.w, s.h) / 2;
        s = shrink(std::move(s), side);
    }
    return {};
}

} // namespace ge::commentary::picture

#endif  // NDEBUG
