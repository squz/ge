// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T128.2.2 / 🎯T128.6: Serialising null (dummy) sokol_gfx backend bound
// through the T107 dispatch table. Allocates real sokol handle IDs and tracks
// buffer append offsets without touching Metal/Vulkan/GLES GPU hardware.

#define SOKOL_GFX_API_DECL static
#define SOKOL_API_IMPL static
#define SOKOL_DUMMY_BACKEND
#include "ge_sokol_dispatch.h"  // declares static sg_* + ge_sg_api

#define SOKOL_IMPL
#include "sokol_gfx.h"          // IMPL only (public section already guarded)

const ge_sg_api* ge_sokol_bind_dummy(void) {
    static ge_sg_api a;
    ge_sg_api* _a = &a;
#include "ge_sokol_fill.inc"
    return &a;
}
