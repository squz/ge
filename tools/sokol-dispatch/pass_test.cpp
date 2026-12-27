// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Exercise the release dispatch path, including the real Sokol pool and cursor.
#include "ge_sokol_dispatch.h"
#include "render/GeometryPass.h"

#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <sstream>
#include <string_view>

extern "C" const ge_sg_api* ge_sokol_bind_dummy();

#ifndef NDEBUG
#error These contracts must hold with assertions disabled
#endif

int main(int argc, char** argv) {
    if (argc != 2) return 1;
    const std::string_view mode(argv[1]);
    static std::ostringstream errors;
    auto sink = std::make_shared<spdlog::sinks::ostream_sink_mt>(errors);
    spdlog::set_default_logger(std::make_shared<spdlog::logger>("pass", sink));
    ge::detail::bindGeometryPass(ge_sokol_bind_dummy());
    sg_setup(sg_desc{});
    sg_pass pass{};
    pass.swapchain.width = pass.swapchain.height = 32;
    const float triangle[6]{0, 0, 1, 0, 0, 1};
    const sg_range bytes{triangle, sizeof triangle};
    if (mode == "outside") {
        for (int i = 0; i < 1000; ++i)
            if (ge::detail::stageVertices(bytes).buffer.id) return 1;
        const auto log = errors.str();
        const auto count = std::count(log.begin(), log.end(), '\n');
        if (count != 1 || log.find("outside a pass") == std::string::npos) return 1;
    } else if (mode == "order") {
        // Pass.h: creation, append and queries are immediate, destruction
        // is ordered after the backend begins the deferred pass.
        sg_begin_pass(pass);
        sg_buffer_desc desc{};
        desc.size = 2 * bytes.size;
        desc.usage.stream_update = true;
        const auto buffer = sg_make_buffer(desc);
        if (sg_query_buffer_state(buffer) != SG_RESOURCESTATE_VALID ||
            sg_append_buffer(buffer, bytes) != 0 ||
            sg_append_buffer(buffer, bytes) != int(bytes.size)) return 1;
        sg_destroy_buffer(buffer);
        if (sg_query_buffer_state(buffer) != SG_RESOURCESTATE_VALID) return 1;
        sg_end_pass();
        if (sg_query_buffer_state(buffer) == SG_RESOURCESTATE_VALID) return 1;
        sg_commit();
    } else if (mode == "many") {
        const auto pool = sg_query_desc().buffer_pool_size;
        if (pool != 128) return 1;
        for (int frame = 0; frame < 2; ++frame) {
            sg_buffer first{};
            int missing = 0;
            bool contiguous = true;
            for (int i = 0; i < 2 * pool; ++i) {
                sg_begin_pass(pass);
                const auto slice = ge::detail::stageVertices(bytes);
                sg_end_pass();
                if (!i) first = slice.buffer;
                if (!slice.buffer.id) ++missing;
                contiguous &= slice.buffer.id == first.id &&
                              slice.offset == int(i * sizeof triangle) &&
                              sg_query_buffer_info(first).append_pos == int((i + 1) * sizeof triangle);
            }
            sg_commit();
            if (missing || !contiguous) {
                spdlog::error("Missing {} of {} passes", missing, 2 * pool);
                std::cerr << errors.str();
                return 1;
            }
        }
    } else {
        sg_buffer_desc desc{};
        desc.size = bytes.size;
        desc.usage.stream_update = true;
        desc.usage.storage_buffer = mode == "storage";
        desc.usage.index_buffer = mode == "index";
        sg_bindings b{};
        auto buffer = sg_make_buffer(desc);
        if (!buffer.id) return 1;
        sg_begin_pass(pass);
        if (mode == "storage") {
            sg_view_desc view{};
            view.storage_buffer.buffer = buffer;
            b.views[0] = sg_make_view(view);
            if (!b.views[0].id) return 1;
        } else if (mode == "index") {
            b.index_buffer = buffer;
        } else {
            b.vertex_buffers[0] = buffer;
        }
        sg_apply_bindings(b);
        // A normal return would allow the caller to continue with stale state.
        std::set_terminate([] {
            std::_Exit(errors.str().find("Invalid geometry pass") == std::string::npos ? 1 : 0);
        });
        if (mode == "nested") sg_begin_pass(pass);
        if (mode == "commit") sg_commit();
        if (mode == "update" || mode == "storage" || mode == "index") sg_update_buffer(buffer, bytes);
        return 1;
    }
    sg_shutdown();
}
