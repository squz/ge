// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#define SOKOL_GFX_API_DECL static
#define SOKOL_API_IMPL static
#define SOKOL_GLES3
#include "ge_sokol_dispatch.h"

#define SOKOL_IMPL
#include "sokol_gfx.h"

const ge_sg_api* ge_sokol_bind_web(void) {
    static ge_sg_api api;
    ge_sg_api* _a = &api;
#include "ge_sokol_fill.inc"
    return &api;
}
