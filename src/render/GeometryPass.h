// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "sokol_gfx.h"

#include <span>

struct ge_sg_api;

namespace ge::detail {

// Install above the recorder so the local GPU and the player see the same
// upload-before-pass order, including draws made directly by the game.
void bindGeometryPass(const ge_sg_api* backend);

// The recorder restores only the saved buffers this pass will read.
std::span<const sg_bindings> passBindings();

inline constexpr int kGeometryPageBytes = 256 * 1024;
int freeVertexBytes();

// Copy a run into this pass's CPU staging area. Bindings are byte offsets,
// so pipelines with different vertex strides can share a page.
struct VertexSlice {
    sg_buffer buffer;
    int offset;
};
VertexSlice stageVertices(sg_range vertices);

} // namespace ge::detail
