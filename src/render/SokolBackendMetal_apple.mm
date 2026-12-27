// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T128.2.2: macOS Metal sokol_gfx backend bound through the T107 dispatch
// table in both direct and server builds. All sg_* implementations are static-linkage inside
// this TU so they never collide with ge_sokol_dispatch.c's exported sg_*
// forwarders.

#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>

#define SOKOL_GFX_API_DECL static
#define SOKOL_API_IMPL static
#define SOKOL_METAL
#include "ge_sokol_dispatch.h"  // declares static sg_* + ge_sg_api

#define SOKOL_IMPL
#include "sokol_gfx.h"          // IMPL only (public section already guarded)

extern "C" const ge_sg_api* ge_sokol_bind_metal(void) {
    static ge_sg_api a;
    ge_sg_api* _a = &a;
#include "ge_sokol_fill.inc"
    return &a;
}
