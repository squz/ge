// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Round-trip unit tests for SP2S full sokol_gfx ops (🎯T128.2.2 / 🎯T128.2.4).

#include "doctest.h"

#include <ge/CmdStream.h>
#include <ge/CmdStreamSg.h>
#include <ge/Protocol.h>

#include <cstring>
#include <vector>

using namespace ge::cmdstream;

TEST_CASE("CmdStreamSg: buffer, image, sampler, view, shader, pipeline, pass & draw round-trip") {
    Cache serverCache;
    Writer w(&serverCache);

    w.frameBegin(42, /*fullState=*/true, 2560, 1600);

    // 1. Buffer (immutable with data)
    const float verts[6] = {0.f, 0.5f, 0.f, -0.5f, -0.5f, 0.5f};
    sg_buffer_desc bd{};
    bd.usage.vertex_buffer = true;
    bd.usage.immutable = true;
    bd.data = {verts, sizeof(verts)};
    writeSgMakeBuffer(w, 101, bd);

    // 2. Dynamic update + append
    writeSgUpdateBuffer(w, 102, verts, sizeof(verts));
    writeSgAppendBuffer(w, 103, 96, verts, sizeof(verts));

    // 3. Image (cubemap with 2 mip levels)
    const uint8_t mip0[64] = {1, 2, 3, 4};
    const uint8_t mip1[16] = {5, 6, 7, 8};
    sg_image_desc id{};
    id.type = SG_IMAGETYPE_CUBE;
    id.usage.immutable = true;
    id.width = 4;
    id.height = 4;
    id.num_slices = 6;
    id.num_mipmaps = 2;
    id.pixel_format = SG_PIXELFORMAT_ASTC_4x4_RGBA;
    id.sample_count = 1;
    id.data.mip_levels[0] = {mip0, sizeof(mip0)};
    id.data.mip_levels[1] = {mip1, sizeof(mip1)};
    writeSgMakeImage(w, 201, id);

    // 4. Sampler
    sg_sampler_desc sd{};
    sd.min_filter = SG_FILTER_LINEAR;
    sd.mag_filter = SG_FILTER_NEAREST;
    sd.mipmap_filter = SG_FILTER_LINEAR;
    sd.wrap_u = SG_WRAP_CLAMP_TO_EDGE;
    sd.wrap_v = SG_WRAP_REPEAT;
    sd.max_anisotropy = 4;
    writeSgMakeSampler(w, 301, sd);

    // 5. Views (texture view + color attachment view)
    sg_view_desc tv{};
    tv.texture.image.id = 201;
    tv.texture.mip_levels.base = 0;
    tv.texture.mip_levels.count = 2;
    writeSgMakeView(w, 401, tv);

    sg_view_desc cv{};
    cv.color_attachment.image.id = 202;
    cv.color_attachment.mip_level = 0;
    cv.color_attachment.slice = 0;
    writeSgMakeView(w, 402, cv);

    // 6. Shader (SPIR-V bytecode + GLSL uniform/pair names)
    const uint8_t spirvVs[16] = {0x03, 0x02, 0x23, 0x07, 1, 2, 3, 4};
    const uint8_t spirvFs[12] = {0x03, 0x02, 0x23, 0x07, 9, 8, 7, 6};
    sg_shader_desc shd{};
    shd.vertex_func.bytecode = {spirvVs, sizeof(spirvVs)};
    shd.vertex_func.entry = "main";
    shd.fragment_func.bytecode = {spirvFs, sizeof(spirvFs)};
    shd.fragment_func.entry = "main";
    shd.attrs[0].base_type = SG_SHADERATTRBASETYPE_FLOAT;
    shd.attrs[0].glsl_name = "a_pos";
    shd.uniform_blocks[0].stage = SG_SHADERSTAGE_VERTEX;
    shd.uniform_blocks[0].size = 64;
    shd.uniform_blocks[0].spirv_set0_binding_n = 0;
    shd.uniform_blocks[0].layout = SG_UNIFORMLAYOUT_STD140;
    shd.uniform_blocks[0].glsl_uniforms[0].type = SG_UNIFORMTYPE_FLOAT4;
    shd.uniform_blocks[0].glsl_uniforms[0].array_count = 4;
    shd.uniform_blocks[0].glsl_uniforms[0].glsl_name = "vs_params";
    shd.views[0].texture.stage = SG_SHADERSTAGE_FRAGMENT;
    shd.views[0].texture.image_type = SG_IMAGETYPE_CUBE;
    shd.views[0].texture.sample_type = SG_IMAGESAMPLETYPE_FLOAT;
    shd.views[0].texture.spirv_set1_binding_n = 0;
    shd.samplers[0].stage = SG_SHADERSTAGE_FRAGMENT;
    shd.samplers[0].sampler_type = SG_SAMPLERTYPE_FILTERING;
    shd.samplers[0].spirv_set1_binding_n = 32;
    shd.texture_sampler_pairs[0].stage = SG_SHADERSTAGE_FRAGMENT;
    shd.texture_sampler_pairs[0].view_slot = 0;
    shd.texture_sampler_pairs[0].sampler_slot = 0;
    shd.texture_sampler_pairs[0].glsl_name = "u_cube";
    shd.label = "globe_shader";
    writeSgMakeShader(w, 501, wire::kSokolBackendVulkan, shd);

    // 7. Pipeline
    sg_pipeline_desc pd{};
    pd.shader.id = 501;
    pd.layout.buffers[0].stride = 24;
    pd.layout.attrs[0].format = SG_VERTEXFORMAT_FLOAT3;
    pd.index_type = SG_INDEXTYPE_UINT16;
    pd.cull_mode = SG_CULLMODE_BACK;
    pd.colors[0].blend.enabled = true;
    pd.colors[0].blend.src_factor_rgb = SG_BLENDFACTOR_SRC_ALPHA;
    pd.colors[0].blend.dst_factor_rgb = SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    writeSgMakePipeline(w, 601, pd);

    // 8. Offscreen pass + Swapchain pass + draw state
    sg_pass off{};
    off.action.colors[0].load_action = SG_LOADACTION_CLEAR;
    off.action.colors[0].clear_value = {0.1f, 0.2f, 0.3f, 1.0f};
    off.attachments.colors[0].id = 402;
    writeSgBeginPass(w, off);
    writeSgApplyViewport(w, 10.f, 20.f, 100.f, 200.f, true);
    writeSgApplyScissor(w, 1.f, 2.f, 50.f, 60.f, false);
    writeSgApplyPipeline(w, 601);
    sg_bindings b{};
    b.vertex_buffers[0].id = 101;
    b.vertex_buffer_offsets[0] = 96;
    b.index_buffer.id = 102;
    b.views[0].id = 401;
    b.samplers[0].id = 301;
    writeSgApplyBindings(w, b);
    const float ubData[4] = {1.f, 2.f, 3.f, 4.f};
    writeSgApplyUniforms(w, 0, ubData, sizeof(ubData));
    writeSgDraw(w, 0, 36, 1);
    writeSgEndPass(w);

    sg_pass sw{};
    sw.action.colors[0].load_action = SG_LOADACTION_CLEAR;
    sw.action.colors[0].clear_value = {0.f, 0.f, 0.f, 1.f};
    sw.swapchain.width = 2560;
    sw.swapchain.height = 1600;
    writeSgBeginPass(w, sw);
    writeSgEndPass(w);
    writeSgCommit(w);
    writeSgDestroyPipeline(w, 601);
    w.frameEnd();

    auto payload = w.take();
    REQUIRE(!payload.empty());

    // Decode into a fresh player cache and assert every field matches.
    Cache playerCache;
    Reader r(&playerCache);
    struct Seen {
        Cache* cache = nullptr;
        bool gotBuf = false, gotAppend = false, gotImg = false, gotSmp = false;
        bool gotTexView = false, gotColView = false, gotShd = false, gotPip = false;
        bool gotOffPass = false, gotSwapPass = false, gotBindings = false;
        bool gotUniforms = false, gotDraw = false, gotCommit = false, gotDestroyPip = false;
    } seen{&playerCache};

    bool ok = r.decode(payload, [](Op op, Reader::Cursor& c, void* u) -> bool {
        auto* s = static_cast<Seen*>(u);
        switch (op) {
        case Op::Blob:
        case Op::BlobRef:
            return true;
        case Op::FrameBegin:
            CHECK(c.u32() == 42u);
            CHECK(c.u8() == 1u);
            CHECK(c.u16() == 2560u);
            CHECK(c.u16() == 1600u);
            return c.ok;
        case Op::FrameEnd:
            return true;
        case Op::SgMakeBuffer: {
            uint32_t id = 0;
            sg_buffer_desc d{};
            std::vector<uint8_t> data;
            REQUIRE(readSgMakeBuffer(c, *s->cache, id, d, data));
            CHECK(id == 101u);
            CHECK(d.usage.vertex_buffer);
            CHECK(d.usage.immutable);
            CHECK(data.size() == 24u);
            s->gotBuf = true;
            return true;
        }
        case Op::SgUpdateBuffer: {
            uint32_t id = 0;
            std::span<const uint8_t> data;
            REQUIRE(readSgUpdateBuffer(c, id, data));
            CHECK(id == 102u);
            CHECK(data.size() == 24u);
            return true;
        }
        case Op::SgAppendBuffer: {
            uint32_t id = 0;
            int32_t off = 0;
            std::span<const uint8_t> data;
            REQUIRE(readSgAppendBuffer(c, id, off, data));
            CHECK(id == 103u);
            CHECK(off == 96);
            CHECK(data.size() == 24u);
            s->gotAppend = true;
            return true;
        }
        case Op::SgMakeImage: {
            uint32_t id = 0;
            sg_image_desc d{};
            std::vector<std::vector<uint8_t>> mips;
            REQUIRE(readSgMakeImage(c, *s->cache, id, d, mips));
            CHECK(id == 201u);
            CHECK(d.type == SG_IMAGETYPE_CUBE);
            CHECK(d.num_slices == 6);
            CHECK(d.num_mipmaps == 2);
            CHECK(d.pixel_format == SG_PIXELFORMAT_ASTC_4x4_RGBA);
            CHECK(mips.size() == 2u);
            CHECK(mips[0].size() == 64u);
            CHECK(mips[1].size() == 16u);
            s->gotImg = true;
            return true;
        }
        case Op::SgMakeSampler: {
            uint32_t id = 0;
            sg_sampler_desc d{};
            REQUIRE(readSgMakeSampler(c, id, d));
            CHECK(id == 301u);
            CHECK(d.min_filter == SG_FILTER_LINEAR);
            CHECK(d.mag_filter == SG_FILTER_NEAREST);
            CHECK(d.max_anisotropy == 4u);
            s->gotSmp = true;
            return true;
        }
        case Op::SgMakeView: {
            uint32_t id = 0;
            sg_view_desc d{};
            REQUIRE(readSgMakeView(c, id, d));
            if (id == 401u) {
                CHECK(d.texture.image.id == 201u);
                CHECK(d.texture.mip_levels.count == 2);
                s->gotTexView = true;
            } else if (id == 402u) {
                CHECK(d.color_attachment.image.id == 202u);
                s->gotColView = true;
            }
            return true;
        }
        case Op::SgMakeShader: {
            uint32_t id = 0;
            uint8_t wb = 0;
            OwnedShaderDesc owned;
            REQUIRE(readSgMakeShader(c, *s->cache, id, wb, owned));
            CHECK(id == 501u);
            CHECK(wb == wire::kSokolBackendVulkan);
            CHECK(owned.desc.vertex_func.bytecode.size == 16u);
            CHECK(owned.desc.fragment_func.bytecode.size == 12u);
            CHECK(std::string(owned.desc.vertex_func.entry) == "main");
            CHECK(std::string(owned.desc.attrs[0].glsl_name) == "a_pos");
            CHECK(std::string(owned.desc.uniform_blocks[0].glsl_uniforms[0].glsl_name) == "vs_params");
            CHECK(std::string(owned.desc.texture_sampler_pairs[0].glsl_name) == "u_cube");
            CHECK(std::string(owned.desc.label) == "globe_shader");
            s->gotShd = true;
            return true;
        }
        case Op::SgMakePipeline: {
            uint32_t id = 0;
            sg_pipeline_desc d{};
            REQUIRE(readSgMakePipeline(c, id, d));
            CHECK(id == 601u);
            CHECK(d.shader.id == 501u);
            CHECK(d.layout.buffers[0].stride == 24);
            CHECK(d.index_type == SG_INDEXTYPE_UINT16);
            CHECK(d.cull_mode == SG_CULLMODE_BACK);
            CHECK(d.colors[0].blend.enabled);
            s->gotPip = true;
            return true;
        }
        case Op::SgBeginPass: {
            DecodedPass p;
            REQUIRE(readSgBeginPass(c, p));
            if (p.isSwapchain) {
                s->gotSwapPass = true;
            } else {
                CHECK(p.attachments.colors[0].id == 402u);
                CHECK(p.action.colors[0].clear_value.b == doctest::Approx(0.3f));
                s->gotOffPass = true;
            }
            return true;
        }
        case Op::SgApplyViewport: {
            float x, y, w, h; bool otl;
            REQUIRE(readSgApplyViewport(c, x, y, w, h, otl));
            CHECK(x == 10.f); CHECK(w == 100.f); CHECK(otl);
            return true;
        }
        case Op::SgApplyScissor: {
            float x, y, w, h; bool otl;
            REQUIRE(readSgApplyScissor(c, x, y, w, h, otl));
            CHECK(y == 2.f); CHECK(h == 60.f); CHECK_FALSE(otl);
            return true;
        }
        case Op::SgApplyPipeline:
            CHECK(c.u32() == 601u);
            return c.ok;
        case Op::SgApplyBindings: {
            sg_bindings b{};
            REQUIRE(readSgApplyBindings(c, b));
            CHECK(b.vertex_buffers[0].id == 101u);
            CHECK(b.vertex_buffer_offsets[0] == 96);
            CHECK(b.index_buffer.id == 102u);
            CHECK(b.views[0].id == 401u);
            CHECK(b.samplers[0].id == 301u);
            s->gotBindings = true;
            return true;
        }
        case Op::SgApplyUniforms: {
            uint8_t slot = 99;
            std::span<const uint8_t> data;
            REQUIRE(readSgApplyUniforms(c, slot, data));
            CHECK(slot == 0u);
            CHECK(data.size() == 16u);
            s->gotUniforms = true;
            return true;
        }
        case Op::SgDraw: {
            int32_t base, ne, ni;
            REQUIRE(readSgDraw(c, base, ne, ni));
            CHECK(base == 0); CHECK(ne == 36); CHECK(ni == 1);
            s->gotDraw = true;
            return true;
        }
        case Op::SgEndPass:
            return true;
        case Op::SgCommit:
            s->gotCommit = true;
            return true;
        case Op::SgDestroyPipeline:
            CHECK(c.u32() == 601u);
            s->gotDestroyPip = true;
            return c.ok;
        default:
            return false;
        }
    }, &seen);

    REQUIRE(ok);
    CHECK(seen.gotBuf);
    CHECK(seen.gotAppend);
    CHECK(seen.gotImg);
    CHECK(seen.gotSmp);
    CHECK(seen.gotTexView);
    CHECK(seen.gotColView);
    CHECK(seen.gotShd);
    CHECK(seen.gotPip);
    CHECK(seen.gotOffPass);
    CHECK(seen.gotSwapPass);
    CHECK(seen.gotBindings);
    CHECK(seen.gotUniforms);
    CHECK(seen.gotDraw);
    CHECK(seen.gotCommit);
    CHECK(seen.gotDestroyPip);
    CHECK(r.stats().cacheMisses == 0u);
    CHECK(r.stats().fullBlobCount == 5u); // buf + 2 mips + vs + fs

    // Re-emitting the exact same image/shader into a second frame with warm cache
    // produces 100% BlobRef hits (0 full blob bytes).
    Writer w2(&serverCache);
    w2.frameBegin(43, false, 2560, 1600);
    writeSgMakeImage(w2, 201, id);
    writeSgMakeShader(w2, 501, wire::kSokolBackendVulkan, shd);
    w2.frameEnd();
    CHECK(w2.stats().fullBlobCount == 0u);
    CHECK(w2.stats().fullBlobBytes == 0u);
    CHECK(w2.stats().refBlobCount == 4u);
}
