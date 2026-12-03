// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
// Exercise sokol's actual pitch calculation without requiring a GPU context.
#define SOKOL_IMPL
#define SOKOL_DUMMY_BACKEND
#include "sokol_gfx.h"
#include <cstdio>
#include <utility>

int main() {
    sg_desc desc{};
    sg_setup(&desc);
    const std::pair<sg_pixel_format, int> formats[] = {
        {SG_PIXELFORMAT_ASTC_4x4_RGBA, 4}, {SG_PIXELFORMAT_ASTC_5x5_RGBA, 5},
        {SG_PIXELFORMAT_ASTC_6x6_RGBA, 6}, {SG_PIXELFORMAT_ASTC_8x8_RGBA, 8},
        {SG_PIXELFORMAT_ASTC_10x10_RGBA, 10}, {SG_PIXELFORMAT_ASTC_12x12_RGBA, 12},
    };
    for (auto [format, block] : formats) {
        for (int edge : {1, 2, 3, 4, 5, 6, 7, 8, 11, 12, 13, 2048, 4096, 6144, 8192}) {
            const int blocks = (edge+block-1)/block;
            if (sg_query_row_pitch(format, edge, 1) != blocks*16 ||
                sg_query_surface_pitch(format, edge, edge, 1) != blocks*blocks*16) {
                std::fprintf(stderr, "ASTC pitch mismatch: footprint %d, edge %d\n", block, edge);
                return 1;
            }
        }
    }
    sg_shutdown();
    std::puts("ASTC square footprint pitch: 90 dimension/format combinations passed");
}
