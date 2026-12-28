// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// End-to-end unit test for the generated sokol recording dispatch table
// (🎯T128.2.2, 🎯T128.2.4, 🎯T204.2, 🎯T204.3):
// - Links ge_sokol_dispatch.c + ge_sokol_record_table.c + SokolBackendDummy.c
//   + SokolRecord.cpp + CmdStreamSg.cpp + CmdStream.cpp.
// - Exercises real sg_* calls through g_ge_sg_api and decodes the emitted SP2S.

#include <ge/CmdStream.h>
#include <ge/CmdStreamSg.h>
#include <ge/Protocol.h>
#include <ge/SokolRecord.h>
#include <ge/debug.h>
#include <ge/hint_hand.h>
#include <ge/sprite.h>
#include "ge_sokol_dispatch.h"
#include "ge_sokol_record_hooks.h"
#include "sokol_gfx.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::fprintf(stderr, "record_test FAIL: %s (%s:%d)\n", #cond,      \
                         __FILE__, __LINE__);                                  \
            std::exit(1);                                                      \
        }                                                                      \
    } while (0)

namespace {

const uint8_t kSpirvVs[16] = {0x03, 0x02, 0x23, 0x07, 1, 0, 0, 0, 2, 0, 0, 0, 3, 0, 0, 0};
const uint8_t kSpirvFs[16] = {0x03, 0x02, 0x23, 0x07, 4, 0, 0, 0, 5, 0, 0, 0, 6, 0, 0, 0};

void testLog(const char* tag, uint32_t level, uint32_t item, const char* msg,
             uint32_t line, const char* file, void*) {
    std::fprintf(stderr, "sokol[%s] L%u #%u %s:%u: %s\n",
                 tag ? tag : "", level, item, file ? file : "", line, msg ? msg : "");
}

const sg_shader_desc* mockMultiBackendShaderDesc(sg_backend b) {
    auto fillCommon = [](sg_shader_desc& d) {
        d.attrs[0].base_type = SG_SHADERATTRBASETYPE_FLOAT;
        d.uniform_blocks[0].stage = SG_SHADERSTAGE_VERTEX;
        d.uniform_blocks[0].size = 64;
        d.uniform_blocks[0].layout = SG_UNIFORMLAYOUT_STD140;
        d.views[0].texture.stage = SG_SHADERSTAGE_FRAGMENT;
        d.views[0].texture.image_type = SG_IMAGETYPE_2D;
        d.views[0].texture.sample_type = SG_IMAGESAMPLETYPE_FLOAT;
        d.views[1].storage_buffer.stage = SG_SHADERSTAGE_FRAGMENT;
        d.views[1].storage_buffer.readonly = true;
        d.views[1].storage_buffer.spirv_set1_binding_n = 2;
        d.samplers[0].stage = SG_SHADERSTAGE_FRAGMENT;
        d.samplers[0].sampler_type = SG_SAMPLERTYPE_FILTERING;
        d.texture_sampler_pairs[0].stage = SG_SHADERSTAGE_FRAGMENT;
        d.texture_sampler_pairs[0].view_slot = 0;
        d.texture_sampler_pairs[0].sampler_slot = 0;
        d.label = "mock_globe";
    };
    if (b == SG_BACKEND_DUMMY || b == SG_BACKEND_METAL_MACOS) {
        static sg_shader_desc d{};
        fillCommon(d);
        d.vertex_func.source = "// metal_macos vs";
        d.vertex_func.entry = "main0";
        d.fragment_func.source = "// metal_macos fs";
        d.fragment_func.entry = "main0";
        return &d;
    }
    if (b == SG_BACKEND_VULKAN) {
        static sg_shader_desc d{};
        fillCommon(d);
        d.vertex_func.bytecode = {kSpirvVs, sizeof(kSpirvVs)};
        d.vertex_func.entry = "main";
        d.fragment_func.bytecode = {kSpirvFs, sizeof(kSpirvFs)};
        d.fragment_func.entry = "main";
        return &d;
    }
    if (b == SG_BACKEND_GLES3) {
        static sg_shader_desc d{};
        fillCommon(d);
        d.vertex_func.source = "#version 300 es\nvoid main(){}";
        d.fragment_func.source = "#version 300 es\nvoid main(){}";
        return &d;
    }
    return nullptr; // e.g. WGPU unsupported
}

} // namespace

int main() {
    using namespace ge::cmdstream;

    ge_cmdstream_register_shader_provider(mockMultiBackendShaderDesc);
    CHECK(sokol::registeredShaderProviderCount() >= 1);

    // Observe actual backend calls, below both GE and the wire recorder.
    static const auto* raw = ge_sokol_bind_dummy();
    static bool drew = false;
    static std::vector<uint32_t> uploads;
    static std::vector<int> offsets;
    static std::vector<int> drawSizes;
    ge_sg_api guarded = *raw;
    guarded.sg_draw = [](int base, int count, int instances) {
        drew = true;
        drawSizes.push_back(count);
        raw->sg_draw(base, count, instances);
    };
    guarded.sg_draw_ex = [](int base, int count, int instances, int vertex, int instance) {
        drew = true;
        raw->sg_draw_ex(base, count, instances, vertex, instance);
    };
    guarded.sg_apply_bindings = [](const sg_bindings* b) {
        offsets.push_back(b->vertex_buffer_offsets[0]);
        raw->sg_apply_bindings(b);
    };
    guarded.sg_end_pass = [] { raw->sg_end_pass(); drew = false; };
    guarded.sg_append_buffer = [](sg_buffer buf, const sg_range* data) {
        CHECK(!drew);
        uploads.push_back(buf.id);
        return raw->sg_append_buffer(buf, data);
    };
    guarded.sg_update_buffer = [](sg_buffer buf, const sg_range* data) {
        CHECK(!drew);
        uploads.push_back(buf.id);
        raw->sg_update_buffer(buf, data);
    };
    sokol::bindBackend(&guarded);
    sg_desc sgd{};
    sgd.logger.func = testLog;
    sgd.environment.defaults.color_format = SG_PIXELFORMAT_RGBA8;
    sgd.environment.defaults.depth_format = SG_PIXELFORMAT_NONE;
    sgd.environment.defaults.sample_count = 1;
    sg_setup(&sgd);
    CHECK(sg_isvalid());

    // ge 🎯T240: the impersonated Metal caps cover every ASTC size, ETC2 and
    // EAC, as Apple-silicon Metal does. Which of them a glass is sent is the
    // per-session filter's call (section 5): ASTC past 4x4 needs the
    // player's kTexFmtAstcLarge bit.
    CHECK(sg_query_pixelformat(SG_PIXELFORMAT_ASTC_4x4_RGBA).sample);
    CHECK(sg_query_pixelformat(SG_PIXELFORMAT_ASTC_4x4_SRGBA).sample);
    CHECK(sg_query_pixelformat(SG_PIXELFORMAT_ETC2_RGBA8).sample);
    CHECK(sg_query_pixelformat(SG_PIXELFORMAT_EAC_R11).sample);
    CHECK(sg_query_pixelformat(SG_PIXELFORMAT_ASTC_5x5_RGBA).sample);
    CHECK(sg_query_pixelformat(SG_PIXELFORMAT_ASTC_8x8_RGBA).sample);
    CHECK(sg_query_pixelformat(SG_PIXELFORMAT_ASTC_12x12_SRGBA).sample);

    // Create resources BEFORE beginFrame (like game init / factory(ctx)).
    const float verts[9] = {0.f, 0.5f, 0.f, -0.5f, -0.5f, 0.f, 0.5f, -0.5f, 0.f};
    sg_buffer_desc bd{};
    bd.usage.vertex_buffer = true;
    bd.usage.immutable = true;
    bd.data = {verts, sizeof(verts)};
    sg_buffer vbuf = sg_make_buffer(&bd);
    CHECK(vbuf.id != SG_INVALID_ID);

    sg_buffer_desc dynBd{};
    dynBd.usage.vertex_buffer = true;
    dynBd.usage.stream_update = true;
    dynBd.size = 1024;
    auto storageDesc = dynBd;
    storageDesc.usage.storage_buffer = true;
    sg_buffer dynBuf = sg_make_buffer(&storageDesc);
    sg_view_desc storage{};
    storage.storage_buffer.buffer = dynBuf;
    sg_view storageView = sg_make_view(&storage);
    sg_update_buffer(dynBuf, sg_range{verts, sizeof(verts)});
    CHECK(dynBuf.id != SG_INVALID_ID);

    // Saved stream data from before the player joined. One buffer is reused,
    // the other overwritten after the first draw, before its first use.
    sg_buffer saved = sg_make_buffer(&dynBd);
    sg_buffer fresh = sg_make_buffer(&dynBd);
    sg_update_buffer(saved, sg_range{verts, sizeof(verts)});
    sg_update_buffer(fresh, sg_range{verts, sizeof(verts)});
    sg_commit();

    // Offscreen color attachment image + view
    sg_image_desc offImgD{};
    offImgD.usage.color_attachment = true;
    offImgD.width = 256;
    offImgD.height = 256;
    sg_image offImg = sg_make_image(&offImgD);
    CHECK(offImg.id != SG_INVALID_ID);

    sg_view_desc offColViewD{};
    offColViewD.color_attachment.image = offImg;
    sg_view offColView = sg_make_view(&offColViewD);
    CHECK(offColView.id != SG_INVALID_ID);

    // EAC_R11 image (tests decoded fallback for player without EAC_R11)
    uint8_t eacBlock[8] = {128, 0x10, 0, 0, 0, 0, 0, 0};
    sg_image_desc eacImgD{};
    eacImgD.usage.immutable = true;
    eacImgD.width = 4;
    eacImgD.height = 4;
    eacImgD.num_mipmaps = 1;
    eacImgD.pixel_format = SG_PIXELFORMAT_EAC_R11;
    eacImgD.data.mip_levels[0] = {eacBlock, sizeof(eacBlock)};
    sg_image eacImg = sg_make_image(&eacImgD);
    CHECK(eacImg.id != SG_INVALID_ID);

    sg_view_desc eacTexViewD{};
    eacTexViewD.texture.image = eacImg;
    sg_view eacTexView = sg_make_view(&eacTexViewD);
    CHECK(eacTexView.id != SG_INVALID_ID);

    sg_sampler_desc smpd{};
    smpd.min_filter = SG_FILTER_LINEAR;
    smpd.mag_filter = SG_FILTER_LINEAR;
    sg_sampler smp = sg_make_sampler(&smpd);
    CHECK(smp.id != SG_INVALID_ID);

    sg_shader shd = sg_make_shader(mockMultiBackendShaderDesc(sg_query_backend()));
    CHECK(shd.id != SG_INVALID_ID);

    sg_pipeline_desc pipd{};
    pipd.shader = shd;
    pipd.layout.attrs[0].format = SG_VERTEXFORMAT_FLOAT3;
    sg_pipeline pip = sg_make_pipeline(&pipd);
    CHECK(pip.id != SG_INVALID_ID);

    // 1. Cold frame for a Vulkan player (expects SPIR-V bytecode + EAC→R8 fallback!)
    wire::PlayerCapabilities vkCaps{};
    vkCaps.sokolBackend = wire::kSokolBackendVulkan;
    vkCaps.transports = wire::kTransportBitCommandStream | wire::kTransportBitH264;
    vkCaps.shaderFormats = wire::kShaderFmtSpirvVk;
    vkCaps.textureFormats = wire::kTexFmtAstc; // no EAC_R11

    Cache serverCache;
    sokol::beginFrame(1, 2560, 1600, &serverCache, vkCaps);
    // Exercise stale handles at the recorder boundary without passing them to sokol.
    const sg_range stale{verts, sizeof(verts)};
    ge_sokol_rec_sg_update_buffer({UINT32_MAX}, &stale);
    ge_sokol_rec_sg_append_buffer(0, {UINT32_MAX}, &stale);
    sg_image_data staleImage{};
    staleImage.mip_levels[0] = stale;
    ge_sokol_rec_sg_update_image({UINT32_MAX}, &staleImage);

    sg_pass offPass{};
    offPass.attachments.colors[0] = offColView;
    sg_begin_pass(&offPass);
    sg_apply_viewport(0, 0, 256, 256, true);
    sg_apply_scissor_rect(0, 0, 256, 256, true);
    sg_apply_pipeline(pip);
    sg_bindings binds{};
    binds.vertex_buffers[0] = saved;
    binds.views[0] = eacTexView;
    binds.views[1] = storageView;
    binds.samplers[0] = smp;
    sg_apply_bindings(&binds);
    float mvp[16] = {1.f};
    sg_apply_uniforms(0, sg_range{mvp, sizeof(mvp)});
    sg_draw(0, 3, 1);
    sg_end_pass();

    sg_pass swapPass{};
    swapPass.swapchain.width = 2560;
    swapPass.swapchain.height = 1600;
    swapPass.swapchain.sample_count = 1;
    swapPass.swapchain.color_format = SG_PIXELFORMAT_RGBA8;
    swapPass.swapchain.depth_format = SG_PIXELFORMAT_NONE;
    // The offscreen pass already read the restored bytes. This replacement
    // must be visible to the swapchain pass on this very wire frame.
    float later[9] = {2.f};
    sg_update_buffer(saved, sg_range{later, sizeof(later)});
    // 🎯T285: the first pass read dynBuf through its storage view only.
    // Appends start afresh. Both the view and vertex offsets must follow.
    CHECK(sg_append_buffer(dynBuf, sg_range{later, sizeof(later)}) == 0);
    const int second = sg_append_buffer(dynBuf, sg_range{verts, sizeof(verts)});
    CHECK(second == sizeof(later));
    sg_begin_pass(&swapPass);
    sg_apply_pipeline(pip);
    sg_apply_bindings(&binds);
    sg_apply_uniforms(0, sg_range{mvp, sizeof(mvp)});
    sg_draw(0, 3, 1);
    float replacement[9] = {1.f};
    sg_update_buffer(fresh, sg_range{replacement, sizeof(replacement)});
    binds.vertex_buffers[0] = fresh;
    sg_apply_bindings(&binds);
    sg_draw(0, 3, 1);
    binds.vertex_buffers[0] = dynBuf;
    binds.vertex_buffer_offsets[0] = second;
    sg_apply_bindings(&binds);
    sg_draw(0, 3, 1);
    sg_end_pass();
    binds.vertex_buffer_offsets[0] = 0;
    sg_commit();

    auto res1 = sokol::endFrame();
    CHECK(res1.coldFrame);
    CHECK(res1.missingShaderReason.empty());
    CHECK(res1.unsupportedCalls == 0);
    CHECK(res1.passCount == 2);
    CHECK(res1.drawCalls == 4);
    CHECK(!res1.payload.empty());

    // Decode and verify SPIR-V shader, resource IDs, EAC→R8 fallback, and offscreen+swap passes!
    Cache playerCache;
    Reader reader(&playerCache);
    struct Audit {
        Cache* cache;
        uint32_t vbufId, shdId, pipId, eacId;
        bool sawVbuf = false, sawShdSpirv = false, sawPip = false;
        bool sawEacAsR8 = false, sawOffPass = false, sawSwapPass = false;
        int draws = 0;
        bool inPass = false;
        std::vector<uint32_t> updates;
        std::vector<float> firstValues;
        uint32_t savedId = 0;
        bool recreated = false;
        float savedValue = -1;
        std::vector<float> boundValues;
        uint32_t storageId = 0, storageView = 0;
        bool hasStorage = false, hasView = false;
        std::vector<uint8_t> bytes;
        std::vector<float> storageReads;
        int vertexOffset = -1;
        uint32_t image = 0, texture = 0;
        bool hasImage = false, hasTexture = false, updated = false;
        uint32_t pixel = 0;
        std::vector<uint32_t> samples;
    } audit{&playerCache, vbuf.id, shd.id, pip.id, eacImg.id};

    audit.savedId = saved.id;
    audit.storageId = dynBuf.id;
    audit.storageView = storageView.id;
    auto decode = [](Op op, Reader::Cursor& c, void* u) -> bool {
        auto* a = static_cast<Audit*>(u);
        switch (op) {
        case Op::Blob:
        case Op::BlobRef:
            return true;
        case Op::FrameBegin:
            (void)c.u32(); (void)c.u8(); (void)c.u16(); (void)c.u16();
            return c.ok;
        case Op::FrameEnd:
        case Op::SgEndPass:
            a->inPass = false;
            return true;
        case Op::SgCommit:
        case Op::SgResetStateCache:
            return true;
        case Op::SgMakeBuffer: {
            uint32_t id = 0; sg_buffer_desc d{}; std::vector<uint8_t> data;
            if (!readSgMakeBuffer(c, *a->cache, id, d, data)) return false;
            if (d.usage.stream_update) CHECK(data.empty());
            if (id == a->savedId && a->sawOffPass) {
                CHECK(!a->inPass);
                a->recreated = true;
                a->savedValue = -1;
            }
            if (id == a->storageId) {
                CHECK(!a->hasStorage && d.usage.storage_buffer);
                a->hasStorage = true;
                a->bytes.clear();
            }
            if (id == a->vbufId) a->sawVbuf = true;
            return true;
        }
        case Op::SgDestroyBuffer: {
            const auto id = c.u32();
            CHECK(!a->inPass);
            if (id == a->storageId) {
                CHECK(a->hasStorage && !a->hasView);
                a->hasStorage = false;
            } else CHECK(id == a->savedId);
            return c.ok;
        }
        case Op::SgDestroyView: {
            const auto id = c.u32();
            if (id == a->texture) {
                CHECK(a->hasTexture);
                a->hasTexture = false;
            } else {
                CHECK(id == a->storageView && a->hasView);
                a->hasView = false;
            }
            return c.ok;
        }
        case Op::SgDestroyImage:
            CHECK(c.u32() == a->image && a->hasImage && !a->hasTexture);
            a->hasImage = false;
            return c.ok;
        case Op::SgUpdateImage: {
            uint32_t id;
            sg_image_data data{};
            if (!readSgUpdateImage(c, id, data)) return false;
            CHECK(id == a->image && a->hasImage && !a->updated);
            a->updated = true;
            CHECK(data.mip_levels[0].size == sizeof(a->pixel));
            std::memcpy(&a->pixel, data.mip_levels[0].ptr, sizeof(a->pixel));
            return true;
        }
        case Op::SgMakeImage: {
            uint32_t id = 0; sg_image_desc d{}; std::vector<std::vector<uint8_t>> mips;
            if (!readSgMakeImage(c, *a->cache, id, d, mips)) return false;
            if (id == a->image) {
                CHECK(!a->hasImage && d.usage.stream_update && mips.empty());
                a->hasImage = true;
                a->updated = false;
            }
            if (id == a->eacId && d.pixel_format == SG_PIXELFORMAT_R8 &&
                mips.size() == 1 && mips[0].size() == 16) {
                a->sawEacAsR8 = true;
            }
            return true;
        }
        case Op::SgMakeSampler: {
            uint32_t id = 0; sg_sampler_desc d{};
            return readSgMakeSampler(c, id, d);
        }
        case Op::SgMakeView: {
            uint32_t id = 0; sg_view_desc d{};
            if (!readSgMakeView(c, id, d)) return false;
            if (id == a->texture) {
                CHECK(a->hasImage && !a->hasTexture && d.texture.image.id == a->image);
                a->hasTexture = true;
            }
            if (id == a->storageView) {
                CHECK(a->hasStorage && !a->hasView && d.storage_buffer.buffer.id == a->storageId);
                a->hasView = true;
            }
            return true;
        }
        case Op::SgMakeShader: {
            uint32_t id = 0; uint8_t wb = 0; OwnedShaderDesc owned;
            if (!readSgMakeShader(c, *a->cache, id, wb, owned)) return false;
            if (id == a->shdId && wb == wire::kSokolBackendVulkan &&
                owned.desc.vertex_func.bytecode.size == sizeof(kSpirvVs)) {
                a->sawShdSpirv = true;
            }
            return true;
        }
        case Op::SgMakePipeline: {
            uint32_t id = 0; sg_pipeline_desc d{};
            if (!readSgMakePipeline(c, id, d)) return false;
            if (id == a->pipId && d.shader.id == a->shdId) a->sawPip = true;
            return true;
        }
        case Op::SgUpdateBuffer: {
            CHECK(!a->inPass);
            uint32_t id = 0;
            std::span<const uint8_t> data;
            if (!readSgUpdateBuffer(c, id, data)) return false;
            CHECK(data.size() == sizeof(verts));
            if (id == a->storageId) a->bytes.assign(data.begin(), data.end());
            a->updates.push_back(id);
            float value;
            std::memcpy(&value, data.data(), sizeof(value));
            a->firstValues.push_back(value);
            if (id == a->savedId) a->savedValue = value;
            return true;
        }
        case Op::SgAppendBuffer: {
            CHECK(!a->inPass);
            uint32_t id = 0; int32_t off = 0; std::span<const uint8_t> data;
            if (!readSgAppendBuffer(c, id, off, data)) return false;
            CHECK(id != UINT32_MAX);
            if (id == a->storageId) {
                CHECK(a->hasStorage && off == int(a->bytes.size()));
                a->bytes.insert(a->bytes.end(), data.begin(), data.end());
            }
            if (id == a->savedId) {
                CHECK(a->recreated && off == 0 && data.size() == sizeof(verts));
                std::memcpy(&a->savedValue, data.data(), sizeof(float));
            }
            return true;
        }
        case Op::SgBeginPass: {
            a->inPass = true;
            DecodedPass p;
            if (!readSgBeginPass(c, p)) return false;
            if (p.isSwapchain) a->sawSwapPass = true;
            else a->sawOffPass = true;
            return true;
        }
        case Op::SgApplyViewport: {
            float x, y, w, h; bool otl;
            return readSgApplyViewport(c, x, y, w, h, otl);
        }
        case Op::SgApplyScissor: {
            float x, y, w, h; bool otl;
            return readSgApplyScissor(c, x, y, w, h, otl);
        }
        case Op::SgApplyPipeline:
            (void)c.u32();
            return c.ok;
        case Op::SgApplyBindings: {
            sg_bindings b{};
            if (!readSgApplyBindings(c, b)) return false;
            if (a->image) {
                CHECK(b.views[0].id == a->texture && a->hasTexture && a->updated);
                a->samples.push_back(a->pixel);
            }
            if (a->storageId) {
                CHECK(b.views[1].id == a->storageView && a->hasView);
                CHECK(a->bytes.size() >= sizeof(float));
                float value;
                std::memcpy(&value, a->bytes.data(), sizeof(value));
                a->storageReads.push_back(value);
                if (b.vertex_buffers[0].id == a->storageId)
                    a->vertexOffset = b.vertex_buffer_offsets[0];
            }
            if (b.vertex_buffers[0].id == a->savedId) a->boundValues.push_back(a->savedValue);
            return true;
        }
        case Op::SgApplyUniforms: {
            uint8_t slot; std::span<const uint8_t> data;
            return readSgApplyUniforms(c, slot, data);
        }
        case Op::SgDraw: {
            int32_t be, ne, ni;
            if (!readSgDraw(c, be, ne, ni)) return false;
            ++a->draws;
            return true;
        }
        default:
            return false;
        }
    };

    CHECK(reader.decode(res1.payload, decode, &audit));
    CHECK(audit.sawVbuf);
    CHECK(audit.sawShdSpirv);
    CHECK(audit.sawPip);
    CHECK(audit.sawEacAsR8);
    CHECK(audit.sawOffPass);
    CHECK(audit.sawSwapPass);
    CHECK(audit.draws == 4);
    CHECK((audit.storageReads == std::vector<float>{verts[0], later[0], later[0], later[0]}));
    CHECK(audit.vertexOffset == second && audit.bytes.size() == second + sizeof(verts));
    CHECK(std::memcmp(audit.bytes.data(), later, sizeof(later)) == 0);
    CHECK(std::memcmp(audit.bytes.data() + second, verts, sizeof(verts)) == 0);
    CHECK((audit.updates == std::vector<uint32_t>{saved.id, dynBuf.id, fresh.id}));
    CHECK((audit.boundValues == std::vector<float>{verts[0], later[0]}));
    CHECK((audit.firstValues == std::vector<float>{verts[0], verts[0], replacement[0]}));

    // 2. Warm frame: zero full blobs re-sent!
    sokol::beginFrame(2, 2560, 1600, &serverCache, vkCaps);
    binds.vertex_buffers[0] = saved;
    sg_begin_pass(&swapPass);
    sg_apply_pipeline(pip);
    sg_apply_bindings(&binds);
    sg_apply_uniforms(0, sg_range{mvp, sizeof(mvp)});
    sg_draw(0, 3, 1);
    sg_end_pass();
    sg_commit();
    auto res2 = sokol::endFrame();
    CHECK(!res2.coldFrame);
    CHECK(res2.stats.fullBlobCount == 0);
    CHECK(res2.drawCalls == 1);
    // A player dropping the previous frame skips its appends. It still
    // needs the latest value before the next draw, without another make.
    Audit warm{&playerCache, vbuf.id, shd.id, pip.id, eacImg.id};
    warm.savedId = saved.id;
    CHECK(reader.decode(res2.payload, decode, &warm));
    CHECK((warm.updates == std::vector<uint32_t>{saved.id}));
    CHECK((warm.boundValues == std::vector<float>{later[0]}));

    // 🎯T284: both initial emission and a warm, out-of-frame update
    // restore a pixel before the first pass. The next pass sees a new one.
    sg_image_desc stream{};
    stream.width = stream.height = 1;
    stream.pixel_format = SG_PIXELFORMAT_RGBA8;
    stream.usage.stream_update = true;
    auto image = sg_make_image(stream);
    sg_view_desc texture{};
    texture.texture.image = image;
    binds.views[0] = sg_make_view(texture);
    auto upload = [&](uint32_t pixel) {
        sg_image_data data{};
        data.mip_levels[0] = {&pixel, sizeof(pixel)};
        sg_update_image(image, data);
    };
    auto draw = [&](const sg_pass& pass) {
        sg_begin_pass(pass);
        sg_apply_pipeline(pip);
        sg_apply_bindings(binds);
        sg_apply_uniforms(0, sg_range{mvp, sizeof(mvp)});
        sg_draw(0, 3, 1);
        sg_end_pass();
    };
    for (uint32_t i : {0u, 1u}) {
        upload(10 + i);
        sg_commit();
        sokol::beginFrame(3 + i, 2560, 1600, &serverCache, vkCaps);
        const sg_image_data empty{};
        ge_sokol_rec_sg_update_image(image, &empty);
        draw(offPass);
        upload(20 + i);
        draw(swapPass);
        sg_commit();
        auto frame = sokol::endFrame();
        Audit pixels{&playerCache};
        pixels.image = image.id;
        pixels.texture = binds.views[0].id;
        pixels.hasImage = pixels.hasTexture = i != 0;
        CHECK(reader.decode(frame.payload, decode, &pixels));
        CHECK((pixels.samples == std::vector<uint32_t>{10 + i, 20 + i}));
    }
    sg_destroy_view(binds.views[0]);
    sg_destroy_image(image);

    // 3. Missing shader backend (WebGPU) → missingShaderReason populated (triggers H.264 fallback)!
    sokol::resetSession();
    wire::PlayerCapabilities wgpuCaps{};
    wgpuCaps.sokolBackend = wire::kSokolBackendWebGPU;
    wgpuCaps.transports = wire::kTransportBitCommandStream | wire::kTransportBitH264;
    wgpuCaps.shaderFormats = wire::kShaderFmtWgsl;
    sokol::beginFrame(3, 1280, 720, &serverCache, wgpuCaps);
    auto res3 = sokol::endFrame();
    CHECK(!res3.missingShaderReason.empty());

    // 4. Unsupported call (sg_dispatch) is loudly counted (never silently dropped)!
    sokol::resetSession();
    sokol::beginFrame(4, 1280, 720, &serverCache, vkCaps);
    sg_dispatch(1, 1, 1);
    auto res4 = sokol::endFrame();
    CHECK(res4.unsupportedCalls == 1);
    CHECK(res4.firstUnsupportedCall == "sg_dispatch");
    CHECK(sokol::totalUnsupportedCalls() >= 1);

    // 5. 🎯T204.3 sg_query_pixelformat answers for the glass during a session.
    {
        wire::PlayerCapabilities noCompress{};
        noCompress.sokolBackend = wire::kSokolBackendVulkan;
        noCompress.textureFormats = wire::kTexFmtNone;
        // With no session the headless dummy backend reports every ASTC
        // size, as Metal does; the per-glass filter narrows it (🎯T240).
        CHECK(sg_query_pixelformat(SG_PIXELFORMAT_ASTC_4x4_RGBA).sample);
        CHECK(sg_query_pixelformat(SG_PIXELFORMAT_ASTC_8x8_RGBA).sample);
        sokol::setSessionPlayerCaps(true, noCompress);
        CHECK(!sg_query_pixelformat(SG_PIXELFORMAT_ASTC_8x8_RGBA).sample);
        CHECK(!sg_query_pixelformat(SG_PIXELFORMAT_ASTC_4x4_RGBA).sample);
        CHECK(!sg_query_pixelformat(SG_PIXELFORMAT_ETC2_RGBA8).sample);
        CHECK(!sg_query_pixelformat(SG_PIXELFORMAT_EAC_R11).sample);
        CHECK(!sg_query_pixelformat(SG_PIXELFORMAT_BC1_RGBA).sample);
        CHECK(sg_query_pixelformat(SG_PIXELFORMAT_RGBA8).sample);
        wire::PlayerCapabilities astcOnly = noCompress;
        astcOnly.textureFormats = wire::kTexFmtAstc;
        sokol::setSessionPlayerCaps(true, astcOnly);
        CHECK(sg_query_pixelformat(SG_PIXELFORMAT_ASTC_4x4_RGBA).sample);
        CHECK(!sg_query_pixelformat(SG_PIXELFORMAT_ASTC_8x8_RGBA).sample);   // no kTexFmtAstcLarge
        CHECK(!sg_query_pixelformat(SG_PIXELFORMAT_ASTC_12x12_SRGBA).sample); // no kTexFmtAstcLarge
        CHECK(!sg_query_pixelformat(SG_PIXELFORMAT_ETC2_RGBA8).sample);
        // 🎯T240 A player whose sokol knows ASTC past 4x4 gets it.
        wire::PlayerCapabilities astcLarge = astcOnly;
        astcLarge.textureFormats = wire::kTexFmtAstc | wire::kTexFmtAstcLarge;
        sokol::setSessionPlayerCaps(true, astcLarge);
        CHECK(sg_query_pixelformat(SG_PIXELFORMAT_ASTC_8x8_RGBA).sample);
        CHECK(sg_query_pixelformat(SG_PIXELFORMAT_ASTC_12x12_SRGBA).sample);
        // The bit alone is not ASTC support.
        astcLarge.textureFormats = wire::kTexFmtAstcLarge;
        sokol::setSessionPlayerCaps(true, astcLarge);
        CHECK(!sg_query_pixelformat(SG_PIXELFORMAT_ASTC_8x8_RGBA).sample);
        sokol::setSessionPlayerCaps(false, {});
        CHECK(sg_query_pixelformat(SG_PIXELFORMAT_ETC2_RGBA8).sample);
    }

    // 6. 🎯T204.3 Decoded fallbacks for a glass that samples no compressed
    // format: ASTC 8x8 → RGBA8, ETC2 RGBA8 → RGBA8; BC1 (no decoder) →
    // missingTextureReason, which ServerSession turns into H.264 fallback.
    {
        // ASTC void-extent (constant colour) block: opaque red.
        const uint8_t astcRed[16] = {0xFC, 0xFD, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                                     0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF};
        std::vector<uint8_t> astcBytes;
        for (int i = 0; i < 4; ++i) astcBytes.insert(astcBytes.end(), astcRed, astcRed + 16);
        sg_image_desc astcD{};
        astcD.usage.immutable = true;
        astcD.width = 16;
        astcD.height = 16;
        astcD.pixel_format = SG_PIXELFORMAT_ASTC_8x8_RGBA;
        astcD.data.mip_levels[0] = {astcBytes.data(), astcBytes.size()};
        sg_image astcImg = sg_make_image(&astcD);
        CHECK(astcImg.id != SG_INVALID_ID);

        // ETC2 RGBA8 block: EAC alpha base 200 (multiplier 0), then an
        // individual-mode RGB block with every base 0x8 (→136), table 0,
        // indices 0 (+2) → (138, 138, 138, 200).
        const uint8_t etc2Block[16] = {200, 0x00, 0, 0, 0, 0, 0, 0,
                                       0x88, 0x88, 0x88, 0x00, 0, 0, 0, 0};
        sg_image_desc etcD{};
        etcD.usage.immutable = true;
        etcD.width = 4;
        etcD.height = 4;
        etcD.pixel_format = SG_PIXELFORMAT_ETC2_RGBA8;
        etcD.data.mip_levels[0] = {etc2Block, sizeof(etc2Block)};
        sg_image etcImg = sg_make_image(&etcD);
        CHECK(etcImg.id != SG_INVALID_ID);

        const uint8_t bc1Block[8] = {0};
        sg_image_desc bcD{};
        bcD.usage.immutable = true;
        bcD.width = 4;
        bcD.height = 4;
        bcD.pixel_format = SG_PIXELFORMAT_BC1_RGBA;
        bcD.data.mip_levels[0] = {bc1Block, sizeof(bc1Block)};
        sg_image bcImg = sg_make_image(&bcD);
        CHECK(bcImg.id != SG_INVALID_ID);

        wire::PlayerCapabilities plain{};
        plain.sokolBackend = wire::kSokolBackendVulkan;
        plain.transports = wire::kTransportBitCommandStream | wire::kTransportBitH264;
        plain.shaderFormats = wire::kShaderFmtSpirvVk;
        plain.textureFormats = wire::kTexFmtNone;

        struct ImgAudit {
            Cache* cache;
            uint32_t astcId, etcId, bcId;
            bool astcRgba = false, etcRgba = false, sawBc = false;
        };
        auto decodeImages = [](const std::vector<uint8_t>& payload, ImgAudit& a) {
            Reader rd(a.cache);
            return rd.decode(payload, [](Op op, Reader::Cursor& c, void* u) -> bool {
                auto* au = static_cast<ImgAudit*>(u);
                switch (op) {
                case Op::Blob: case Op::BlobRef: case Op::BlobChunk: case Op::FrameEnd: case Op::SgEndPass:
                case Op::SgCommit: case Op::SgResetStateCache:
                    return true;
                case Op::FrameBegin:
                    (void)c.u32(); (void)c.u8(); (void)c.u16(); (void)c.u16();
                    return c.ok;
                case Op::SgMakeBuffer: {
                    uint32_t id = 0; sg_buffer_desc d{}; std::vector<uint8_t> data;
                    return readSgMakeBuffer(c, *au->cache, id, d, data);
                }
                case Op::SgMakeImage: {
                    uint32_t id = 0; sg_image_desc d{}; std::vector<std::vector<uint8_t>> mips;
                    if (!readSgMakeImage(c, *au->cache, id, d, mips)) return false;
                    if (id == au->astcId && d.pixel_format == SG_PIXELFORMAT_RGBA8 &&
                        mips.size() == 1 && mips[0].size() == 16u * 16u * 4u &&
                        mips[0][0] == 255 && mips[0][1] == 0 && mips[0][2] == 0 &&
                        mips[0][3] == 255 && mips[0][16 * 16 * 4 - 4] == 255) {
                        au->astcRgba = true;
                    }
                    if (id == au->etcId && d.pixel_format == SG_PIXELFORMAT_RGBA8 &&
                        mips.size() == 1 && mips[0].size() == 64 && mips[0][0] == 138 &&
                        mips[0][1] == 138 && mips[0][2] == 138 && mips[0][3] == 200) {
                        au->etcRgba = true;
                    }
                    if (id == au->bcId) au->sawBc = true;
                    return true;
                }
                case Op::SgUpdateBuffer: {
                    uint32_t id = 0; std::span<const uint8_t> data;
                    return readSgUpdateBuffer(c, id, data);
                }
                case Op::SgAppendBuffer: {
                    uint32_t id = 0; int32_t off = 0; std::span<const uint8_t> data;
                    return readSgAppendBuffer(c, id, off, data);
                }
                case Op::SgUpdateImage: { uint32_t id = 0; sg_image_data d{}; return readSgUpdateImage(c, id, d); }
                case Op::SgMakeSampler: { uint32_t id = 0; sg_sampler_desc d{}; return readSgMakeSampler(c, id, d); }
                case Op::SgMakeView: { uint32_t id = 0; sg_view_desc d{}; return readSgMakeView(c, id, d); }
                case Op::SgMakeShader: {
                    uint32_t id = 0; uint8_t wb = 0; OwnedShaderDesc owned;
                    return readSgMakeShader(c, *au->cache, id, wb, owned);
                }
                case Op::SgMakePipeline: { uint32_t id = 0; sg_pipeline_desc d{}; return readSgMakePipeline(c, id, d); }
                default:
                    return false;
                }
            }, &a);
        };

        // A fresh server cache: this section decodes with a fresh player
        // cache, and a BlobRef to a blob an earlier section sent would be a
        // miss, which parks the reader until a cold resync (🎯T204.9).
        Cache serverCache6;
        sokol::resetSession();
        sokol::beginFrame(6, 640, 480, &serverCache6, plain);
        auto res6 = sokol::endFrame();
        CHECK(!res6.missingTextureReason.empty());  // BC1: no decoder
        Cache cache6;
        ImgAudit a6{&cache6, astcImg.id, etcImg.id, bcImg.id};
        for (const auto& pre : res6.prePackets) CHECK(decodeImages(pre, a6));
        CHECK(decodeImages(res6.payload, a6));
        CHECK(a6.astcRgba);
        CHECK(a6.etcRgba);
        CHECK(!a6.sawBc);  // never sent raw to a glass that cannot sample it

        sg_destroy_image(bcImg);
        sokol::resetSession();
        sokol::beginFrame(7, 640, 480, &serverCache6, plain);
        auto res7 = sokol::endFrame();
        CHECK(res7.missingTextureReason.empty());
        sg_destroy_image(astcImg);
        sg_destroy_image(etcImg);
    }

    // A second sprite after a draw used to write into the live stream.
    // Two passes must use disjoint ranges. A real commit rewinds the page.
    {
        uploads.clear();
        offsets.clear();
        ge::Sprite sprite;
        sprite.tex = eacImg;
        sprite.view = eacTexView;
        for (int i = 0; i < 3; ++i) {
            sg_begin_pass(&swapPass);
            sprite.draw({});
            sprite.draw({});
            sg_end_pass();
            if (i != 0) sg_commit();
        }
        CHECK(uploads.size() == 3);
        CHECK(uploads[0] == uploads[1]);
        CHECK(uploads[0] == uploads[2]);
        CHECK(offsets.size() == 6);
        for (int i = 0; i < 6; ++i)
            CHECK(offsets[i] == (i % 4) * 6 * sizeof(ge::SpriteVertex));

        // The real pinch shader, debug fill and outline, and surrounding
        // sprites share one upload. Preserve the order across pipelines.
        ge::Context ctx(640, 480, ge::DeviceClass::Desktop, ":memory:");
        ge::debug::internal::bindContext(ctx);
        ge::hint::Player pinch(ge::hint::Kind::PinchZoom);
        pinch.update(pinch.duration() / 2);
        uploads.clear();
        drawSizes.clear();
        sg_begin_pass(&swapPass);
        sprite.draw({});
        ge::debug::setEnabled(true);
        ge::debug::box(ctx.fullRectInPts(), ge::debug::kWireColor, ge::debug::kFillColor);
        ge::debug::setEnabled(false); // omit the font-dependent FPS label
        ge::debug::flush(ctx, {});
        ge::hint::drawHand(ctx, pinch, ctx.fullRectInPts());
        sprite.draw({});
        sg_end_pass();
        sg_commit();
        CHECK(uploads.size() == 1);
        CHECK((drawSizes == std::vector<int>{6, 6, 8, 6, 6}));
    }
    sg_shutdown();
    std::printf("PASS: sokol-record-test (dispatch capture, SPIR-V shader pick, EAC->R8 / ASTC8x8 / ETC2 "
                "fallbacks, player-cap pixelformat queries, missing-shader/texture detect, unsupported guard)\n");
    return 0;
}
