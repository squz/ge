// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T128.2.2 / 🎯T128.6: Serialising null (dummy) sokol_gfx backend bound
// through the T107 dispatch table. Allocates real sokol handle IDs and tracks
// buffer append offsets without touching Metal/Vulkan/GLES GPU hardware.
//
// A headless stream server binds this instead of Metal, so it must answer
// every query the way the Mac's Metal backend would; the game code above it
// (and the recorder) cannot tell the difference:
//   - sg_query_backend() reports SG_BACKEND_METAL_MACOS, so sokol-shdc's
//     `<prog>_shader_desc(sg_query_backend())` returns the Metal variant
//     (it returns NULL for SG_BACKEND_DUMMY, which aborts sg_make_shader) and
//     the recorder matches each shader to its multi-backend provider exactly
//     as it does on Metal.
//   - sg_setup() then raises sokol's stock dummy caps (1024-px textures, no
//     compressed formats, no features) to Apple-silicon Metal's: 16k
//     textures, sampleable BC / ETC2 / EAC / ASTC, and Metal's feature set.
//     Without that, ASTC tile pyramids and cubemaps are refused as
//     "not sampleable" and large textures fail validation.
//   - Except where the command stream cannot follow. A headless server only
//     serves command-stream glasses, and a format past
//     GE_CMDSTREAM_LAST_PIXEL_FORMAT has no value on the v12 wire: spyder's
//     player vendors a sokol whose enum ends at ASTC 4x4, and its
//     sg_make_image asserts on anything later (an ASTC 8x8 yourworld2
//     cubemap aborted the Pixel Tablet's player, ge 🎯T204.9). Those formats
//     stay unsampleable here, so a game that asks picks a pack the glass can
//     decode.

#define SOKOL_GFX_API_DECL static
#define SOKOL_API_IMPL static
#define SOKOL_DUMMY_BACKEND
#include "ge_sokol_dispatch.h"  // declares static sg_* + ge_sg_api

#define SOKOL_IMPL
#include "sokol_gfx.h"          // IMPL only (public section already guarded)

// The last sokol pixel format a command-stream glass can be sent (see above).
// Raise it only with a wire capability for the formats after it.
#define GE_CMDSTREAM_LAST_PIXEL_FORMAT SG_PIXELFORMAT_ASTC_4x4_SRGBA

// The backend a headless server stands in for.
#define GE_DUMMY_IMPERSONATED_BACKEND SG_BACKEND_METAL_MACOS

static sg_backend ge_dummy_query_backend(void) {
    return GE_DUMMY_IMPERSONATED_BACKEND;
}

// Mirrors _sg_mtl_init_caps for macOS on Apple silicon (MTLGPUFamilyApple7+).
static void ge_dummy_impersonate_metal_caps(void) {
    _sg.features.origin_top_left = true;
    _sg.features.image_clamp_to_border = true;
    _sg.features.mrt_independent_blend_state = true;
    _sg.features.mrt_independent_write_mask = true;
    _sg.features.compute = true;
    _sg.features.msaa_texture_bindings = true;
    _sg.features.draw_base_vertex = true;
    _sg.features.draw_base_instance = true;
    _sg.features.dual_source_blending = true;
    _sg.features.vertexformat_int10_n2 = true;

    _sg.limits.max_image_size_2d = 16 * 1024;
    _sg.limits.max_image_size_cube = 16 * 1024;
    _sg.limits.max_image_size_3d = 2 * 1024;
    _sg.limits.max_image_size_array = 16 * 1024;
    _sg.limits.max_image_array_layers = 2 * 1024;
    _sg.limits.max_texture_bindings_per_stage = _sg_min(128, SG_MAX_VIEW_BINDSLOTS);
    _sg.limits.max_storage_image_bindings_per_stage = _sg.limits.max_texture_bindings_per_stage;
    _sg.limits.max_color_attachments = _sg_min(8, SG_MAX_COLOR_ATTACHMENTS);
    _sg.limits.max_vertex_attrs = SG_MAX_VERTEX_ATTRIBUTES;

    // Every block-compressed format (BC1 .. ASTC 12x12) is the tail of the
    // pixel-format enum; Apple-silicon Metal samples and filters all of them,
    // but only those up to GE_CMDSTREAM_LAST_PIXEL_FORMAT can reach a glass.
    for (int i = SG_PIXELFORMAT_BC1_RGBA; i <= GE_CMDSTREAM_LAST_PIXEL_FORMAT; i++) {
        _sg_pixelformat_sf(&_sg.formats[i]);
    }
}

static void ge_dummy_setup(const sg_desc* desc) {
    sg_setup(desc);
    if (sg_isvalid()) ge_dummy_impersonate_metal_caps();
}

const ge_sg_api* ge_sokol_bind_dummy(void) {
    static ge_sg_api a;
    ge_sg_api* _a = &a;
#include "ge_sokol_fill.inc"
    a.sg_setup = ge_dummy_setup;
    a.sg_query_backend = ge_dummy_query_backend;
    return &a;
}
