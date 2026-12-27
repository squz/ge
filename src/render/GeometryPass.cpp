// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#include "GeometryPass.h"
#include "ge_sokol_dispatch.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <climits>
#include <exception>
#include <functional>
#include <string>
#include <vector>

namespace ge::detail {
namespace {

// Sokol has one active pass, on the game thread. Keep its commands in order
// (including raw game draws, scissor changes and resource destruction).
// Resource creation and game buffer writes still run immediately, while
// there is no open GPU pass. All pointer arguments to queued calls are owned.
// sg_append_buffer rounds each append up to a multiple of four bytes.
constexpr size_t kAppendAlignment = 4;
size_t appendSize(size_t bytes) {
    return (bytes + kAppendAlignment - 1) & ~(kAppendAlignment - 1);
}

struct Page {
    sg_buffer buffer{};
    size_t capacity = 0;
    size_t submitted = 0; // Sokol's four-byte-aligned append cursor
    std::vector<uint8_t> bytes;
};

struct PassQueue {
    bool active = false;
    sg_pass desc{};
    std::string label;
    std::vector<std::function<void()>> commands;
    std::vector<sg_bindings> bindings;
    std::vector<uint8_t> uniforms;
    std::vector<Page> pages;
    size_t first = 0; // first page this pass can append to
    size_t end = 0;
    bool listening = false;
    bool reportedOutsidePass = false;
};

PassQueue q;
const ge_sg_api* next;

void rewindPages(void*) {
    // An offscreen pass can be followed by another render without a commit.
    // Only sokol knows when we may reuse the buffers.
    for (size_t i = 0; i < q.end; ++i) q.pages[i].submitted = 0;
    q.first = q.end = 0;
}

template<auto fn, typename... Args>
void ordered(Args... args) {
    if (!q.active) return (next->*fn)(args...);
    q.commands.emplace_back([=] { (next->*fn)(args...); });
}

// These void calls have no error return. Continuing after a contract
// violation would submit a different frame even with validation disabled.
[[noreturn]] void invalidPass(const char* reason) {
    SPDLOG_CRITICAL("Invalid geometry pass: {}", reason);
    std::terminate();
}

void begin(const sg_pass* pass) {
    if (q.active) invalidPass("cannot begin a nested pass");
    q.active = true;
    q.desc = *pass;
    q.label = pass->label ? pass->label : "";
    q.desc.label = pass->label ? q.label.c_str() : nullptr;
}

void end() {
    if (!q.active) invalidPass("end without begin");
    q.active = false;
    for (size_t i = q.first; i < q.end; ++i) {
        auto& page = q.pages[i];
        if (page.bytes.empty()) continue;
        // One contiguous upload per touched page, always before the first
        // draw. Further passes can use the tail without consuming a handle.
        const sg_range data{page.bytes.data(), page.bytes.size()};
        const int offset = next->sg_append_buffer(page.buffer, &data);
        if (offset != int(page.submitted) || next->sg_query_buffer_overflow(page.buffer))
            invalidPass("geometry append did not match reserved range");
        page.submitted += appendSize(data.size);
        page.bytes.clear();
    }
    if (q.end) q.first = q.end - 1;
    next->sg_begin_pass(&q.desc);
    for (auto& command : q.commands) command();
    next->sg_end_pass();
    q.commands.clear();
    q.bindings.clear();
    q.uniforms.clear();
}

void bindings(const sg_bindings* b) {
    if (!q.active) return next->sg_apply_bindings(b);
    q.bindings.push_back(*b);
    q.commands.emplace_back([i = q.bindings.size() - 1] {
        next->sg_apply_bindings(&q.bindings[i]);
    });
}

void uniforms(int slot, const sg_range* data) {
    if (!q.active) return next->sg_apply_uniforms(slot, data);
    const auto offset = q.uniforms.size();
    const auto* bytes = static_cast<const uint8_t*>(data->ptr);
    q.uniforms.insert(q.uniforms.end(), bytes, bytes + data->size);
    q.commands.emplace_back([slot, offset, size = data->size] {
        const sg_range copy{q.uniforms.data() + offset, size};
        next->sg_apply_uniforms(slot, &copy);
    });
}

} // namespace

std::span<const sg_bindings> passBindings() { return q.bindings; }

int freeVertexBytes() {
    if (q.first == q.end) return kGeometryPageBytes;
    const auto& page = q.pages[q.end - 1];
    return int(page.capacity - page.submitted - page.bytes.size());
}

VertexSlice stageVertices(sg_range vertices) {
    if (!q.active) {
        if (!q.reportedOutsidePass) {
            SPDLOG_ERROR("Geometry submitted outside a pass. Further occurrences suppressed until shutdown.");
            q.reportedOutsidePass = true;
        }
        return {};
    }
    if (!vertices.size || vertices.size > INT_MAX - (kAppendAlignment - 1)) {
        SPDLOG_ERROR("Invalid geometry submission ({} bytes)", vertices.size);
        return {};
    }
    if (!q.listening) {
        q.listening = next->sg_add_commit_listener({rewindPages, nullptr});
        if (!q.listening) {
            SPDLOG_ERROR("Cannot register geometry commit listener");
            return {};
        }
    }
    if (q.end == q.first || vertices.size > size_t(freeVertexBytes())) {
        if (q.end == q.pages.size()) q.pages.emplace_back();
        auto& page = q.pages[q.end];
        if (page.capacity < vertices.size) {
            if (page.buffer.id) next->sg_destroy_buffer(page.buffer);
            sg_buffer_desc desc{};
            desc.size = std::max(size_t(kGeometryPageBytes), appendSize(vertices.size));
            desc.usage.vertex_buffer = true;
            desc.usage.stream_update = true;
            desc.label = "ge.geometry";
            page.buffer = next->sg_make_buffer(&desc);
            if (next->sg_query_buffer_state(page.buffer) != SG_RESOURCESTATE_VALID) {
                SPDLOG_ERROR("Cannot allocate {} byte geometry buffer", desc.size);
                page.capacity = 0;
                return {};
            }
            page.capacity = desc.size;
            page.bytes.reserve(page.capacity);
        }
        ++q.end;
    }
    auto& page = q.pages[q.end - 1];
    const int offset = int(page.submitted + page.bytes.size());
    const auto* bytes = static_cast<const uint8_t*>(vertices.ptr);
    page.bytes.insert(page.bytes.end(), bytes, bytes + vertices.size);
    return {page.buffer, offset};
}

void bindGeometryPass(const ge_sg_api* backend) {
    static ge_sg_api api;
    next = backend;
    api = *backend;
    api.sg_shutdown = [] { q = {}; next->sg_shutdown(); };
    api.sg_begin_pass = begin;
    api.sg_end_pass = end;
    api.sg_commit = [] {
        if (q.active) invalidPass("commit before end");
        next->sg_commit();
    };
    // A whole-buffer replacement cannot move ahead of an earlier reader.
    // Fail visibly instead of changing the geometry of that draw. Appends
    // are disjoint by construction and retain sokol's own offset handling.
    api.sg_update_buffer = [](sg_buffer buffer, const sg_range* data) {
        for (const auto& b : q.bindings) {
            auto same = [buffer](sg_buffer id) { return id.id == buffer.id; };
            auto reads = [same](sg_view v) {
                return v.id && next->sg_query_view_type(v) == SG_VIEWTYPE_STORAGEBUFFER &&
                       same(next->sg_query_view_buffer(v));
            };
            if (same(b.index_buffer) ||
                std::any_of(std::begin(b.vertex_buffers), std::end(b.vertex_buffers), same) ||
                std::any_of(std::begin(b.views), std::end(b.views), reads))
                invalidPass("update the buffer before binding it in this pass");
        }
        next->sg_update_buffer(buffer, data);
    };
    api.sg_apply_bindings = bindings;
    api.sg_apply_uniforms = uniforms;
    api.sg_push_debug_group = [](const char* name) {
        if (!q.active) return next->sg_push_debug_group(name);
        q.commands.emplace_back([label = std::string(name)] { next->sg_push_debug_group(label.c_str()); });
    };
    api.sg_pop_debug_group = ordered<&ge_sg_api::sg_pop_debug_group>;
    api.sg_reset_state_cache = ordered<&ge_sg_api::sg_reset_state_cache>;
    api.sg_apply_pipeline = ordered<&ge_sg_api::sg_apply_pipeline>;
    api.sg_apply_viewport = ordered<&ge_sg_api::sg_apply_viewport>;
    api.sg_apply_viewportf = ordered<&ge_sg_api::sg_apply_viewportf>;
    api.sg_apply_scissor_rect = ordered<&ge_sg_api::sg_apply_scissor_rect>;
    api.sg_apply_scissor_rectf = ordered<&ge_sg_api::sg_apply_scissor_rectf>;
    api.sg_draw = ordered<&ge_sg_api::sg_draw>;
    api.sg_draw_ex = ordered<&ge_sg_api::sg_draw_ex>;
    api.sg_dispatch = ordered<&ge_sg_api::sg_dispatch>;
    // A texture update can change pixels used earlier in this pass. Keep it
    // in sequence and own the caller's mip bytes until the draw list runs.
    api.sg_update_image = [](sg_image image, const sg_image_data* data) {
        if (!q.active) return next->sg_update_image(image, data);
        std::vector<uint8_t> bytes;
        for (auto mip : data->mip_levels) {
            if (!mip.size) continue;
            auto p = static_cast<const uint8_t*>(mip.ptr);
            bytes.insert(bytes.end(), p, p + mip.size);
        }
        q.commands.emplace_back([image, copy = *data, bytes = std::move(bytes)]() mutable {
            auto p = bytes.data();
            for (auto& mip : copy.mip_levels) {
                if (!mip.size) continue;
                mip.ptr = p;
                p += mip.size;
            }
            next->sg_update_image(image, &copy);
        });
    };
    api.sg_destroy_view = ordered<&ge_sg_api::sg_destroy_view>;
    api.sg_destroy_image = ordered<&ge_sg_api::sg_destroy_image>;
    api.sg_destroy_buffer = ordered<&ge_sg_api::sg_destroy_buffer>;
    api.sg_destroy_pipeline = ordered<&ge_sg_api::sg_destroy_pipeline>;
    api.sg_destroy_shader = ordered<&ge_sg_api::sg_destroy_shader>;
    api.sg_destroy_sampler = ordered<&ge_sg_api::sg_destroy_sampler>;
    ge_sokol_set_api(&api);
}

} // namespace ge::detail
