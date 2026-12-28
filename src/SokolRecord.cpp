// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#include <ge/SokolRecord.h>

#include <ge/CmdStreamSg.h>
#include <ge/FileIO.h>
#include <ge/GeTexFormat.h>
#include <ge/Resource.h>
#include <ge/texture.h>

#include "ge_sokol_dispatch.h"
#include "render/GeometryPass.h"
#include "ge_sokol_record_hooks.h"
#include "render/Etc2Decode.h"

#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_surface.h>
#include <SDL3_image/SDL_image.h>
#include <spdlog/spdlog.h>

#ifdef GE_HAS_ASTCENC
#include <astcenc.h>
#endif

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ge::cmdstream::sokol {

sg_backend sgBackendFromWire(uint8_t wireBackend) {
    switch (wireBackend) {
    case wire::kSokolBackendMetalMacOS:     return SG_BACKEND_METAL_MACOS;
    case wire::kSokolBackendMetalIOS:       return SG_BACKEND_METAL_IOS;
    case wire::kSokolBackendMetalSimulator: return SG_BACKEND_METAL_SIMULATOR;
    case wire::kSokolBackendVulkan:         return SG_BACKEND_VULKAN;
    case wire::kSokolBackendGles3:          return SG_BACKEND_GLES3;
    case wire::kSokolBackendWebGL2:         return SG_BACKEND_GLES3;
    case wire::kSokolBackendWebGPU:         return SG_BACKEND_WGPU;
    default:                                return SG_BACKEND_DUMMY;
    }
}

namespace {

using ShaderProviderFn = const sg_shader_desc* (*)(sg_backend);

std::mutex& providerMu() {
    static auto* m = new std::mutex();
    return *m;
}

std::vector<ShaderProviderFn>& shaderProviders() {
    static auto* v = new std::vector<ShaderProviderFn>();
    return *v;
}

// ── Saved live resources (tracks everything created since sg_setup) ──────────

struct SavedBuffer {
    uint64_t order = 0;
    uint32_t id = 0;
    sg_buffer_desc desc{}; // desc.data.ptr points into `data` when non-empty
    std::vector<uint8_t> data;
    bool dirtyUpdate = false;
    enum class Upload { None, Update, Append };
    Upload upload = Upload::None;
};

struct SavedImage {
    uint64_t order = 0;
    uint32_t id = 0;
    sg_image_desc desc{};
    std::vector<std::vector<uint8_t>> mips;
    bool dirtyUpdate = false;
    bool uploaded = false;
};

struct SavedSampler {
    uint64_t order = 0;
    uint32_t id = 0;
    sg_sampler_desc desc{};
};

struct SavedView {
    uint64_t order = 0;
    uint32_t id = 0;
    sg_view_desc desc{};
};

struct SavedShader {
    uint64_t order = 0;
    uint32_t id = 0;
    ShaderProviderFn provider = nullptr;
    std::string label;
    // Fallback copy of the host desc (used when targetBackend == hostBackend
    // and no multi-backend provider was registered, e.g. hand-crafted test shaders).
    OwnedShaderDesc hostCopy;
};

struct SavedPipeline {
    uint64_t order = 0;
    uint32_t id = 0;
    sg_pipeline_desc desc{};
};

struct TextureSource {
    std::string pathOrStem;
    bool isCube = false;
};

// Cached player-format transcoded image (keyed by "id|astc|etc2")
struct TranscodedImage {
    sg_image_desc desc{};
    std::vector<std::vector<uint8_t>> mips;
};

struct RecorderState {
    std::mutex mu;
    uint64_t nextOrder = 1;

    std::unordered_map<uint32_t, SavedBuffer> buffers;
    std::unordered_map<uint32_t, SavedImage> images;
    std::unordered_map<uint32_t, SavedSampler> samplers;
    std::unordered_map<uint32_t, SavedView> views;
    std::unordered_map<uint32_t, SavedShader> shaders;
    std::unordered_map<uint32_t, SavedPipeline> pipelines;
    std::unordered_map<uint32_t, TextureSource> textureSources;
    std::unordered_map<std::string, TranscodedImage> transcodeCache;
    std::unordered_set<std::string> fallbackLoggedOnce;

    // Session emission tracking (IDs known to exist on the current player).
    std::unordered_set<uint32_t> emittedBuffers;
    std::unordered_set<uint32_t> emittedImages;
    std::unordered_set<uint32_t> emittedSamplers;
    std::unordered_set<uint32_t> emittedViews;
    std::unordered_set<uint32_t> emittedShaders;
    std::unordered_set<uint32_t> emittedPipelines;
    bool needColdStart = true;

    // Active frame capture state.
    std::unique_ptr<Writer> writer;
    std::vector<std::vector<uint8_t>> prePackets;
    wire::PlayerCapabilities playerCaps{};
    sg_backend targetBackend = SG_BACKEND_DUMMY;
    bool frameActive = false;
    bool frameWasCold = false;
    size_t frameDrawCalls = 0;
    size_t framePassCount = 0;
    uint64_t frameUnsupported = 0;
    std::string frameFirstUnsupported;
    std::string frameMissingShaderReason;
    std::string frameMissingTextureReason;

    std::atomic<uint64_t> totalUnsupported{0};
    std::atomic<bool> strictUnsupported{false};

    void clearLive() {
        buffers.clear();
        images.clear();
        samplers.clear();
        views.clear();
        shaders.clear();
        pipelines.clear();
        textureSources.clear();
        transcodeCache.clear();
        clearSessionLocked();
    }

    void clearSessionLocked() {
        emittedBuffers.clear();
        emittedImages.clear();
        emittedSamplers.clear();
        emittedViews.clear();
        emittedShaders.clear();
        emittedPipelines.clear();
        needColdStart = true;
    }
};

RecorderState& state() {
    static auto* s = new RecorderState();
    return *s;
}

bool strictModeEnabled() {
    if (state().strictUnsupported.load(std::memory_order_relaxed)) return true;
    static const bool envStrict = [] {
        const char* v = std::getenv("GE_CMDSTREAM_STRICT");
        return v && (v[0] == '1' || v[0] == 'y' || v[0] == 'Y');
    }();
    return envStrict;
}

// Diagnostic (GE_CMDSTREAM_BLOB_LOG=1): log every image, and every buffer or
// update of at least kBlobLogMinBytes, so a large cold frame can be
// attributed to the resources that fill it.
constexpr size_t kBlobLogMinBytes = 256 * 1024;

bool blobLogEnabled() {
    static const bool on = [] {
        const char* v = std::getenv("GE_CMDSTREAM_BLOB_LOG");
        return v && (v[0] == '1' || v[0] == 'y' || v[0] == 'Y');
    }();
    return on;
}

// 🎯T204.7 Parity oracle fault-injection knob (GE_CMDSTREAM_FAULT).
// Off unless explicitly set; mutates only the recorded SP2S wire stream while
// leaving the server's local render untouched so parity-oracle-test proves the
// oracle rejects dropped draws, swapped textures, and wrong viewports.
enum class FaultMode { None, DropDraw, SwapTexture, WrongViewport };

FaultMode faultMode() {
    static const FaultMode mode = [] {
        const char* v = std::getenv("GE_CMDSTREAM_FAULT");
        if (!v || !*v) return FaultMode::None;
        if (std::strcmp(v, "drop_draw") == 0)      return FaultMode::DropDraw;
        if (std::strcmp(v, "swap_texture") == 0)   return FaultMode::SwapTexture;
        if (std::strcmp(v, "wrong_viewport") == 0) return FaultMode::WrongViewport;
        return FaultMode::None;
    }();
    return mode;
}

// ── Shader provider matching (🎯T128.2.4) ────────────────────────────────────

bool shaderFuncMatches(const sg_shader_function& a, const sg_shader_function& b) {
    if (a.bytecode.ptr && b.bytecode.ptr) {
        return a.bytecode.size == b.bytecode.size &&
               std::memcmp(a.bytecode.ptr, b.bytecode.ptr, a.bytecode.size) == 0;
    }
    if (a.source && b.source) {
        return std::strcmp(a.source, b.source) == 0;
    }
    return (!a.bytecode.ptr && !b.bytecode.ptr && !a.source && !b.source);
}

ShaderProviderFn findShaderProvider(const sg_shader_desc* desc, sg_backend hostBackend) {
    if (!desc) return nullptr;
    std::lock_guard<std::mutex> lk(providerMu());
    // Pass 1: exact pointer match against hostBackend (fast path).
    for (ShaderProviderFn fn : shaderProviders()) {
        if (!fn) continue;
        const sg_shader_desc* cand = fn(hostBackend);
        if (cand == desc) return fn;
    }
    // Pass 2: content match (handles callers that copy *foo_shader_desc(...)
    // into a local sg_shader_desc to customize label/fields).
    for (ShaderProviderFn fn : shaderProviders()) {
        if (!fn) continue;
        const sg_shader_desc* cand = fn(hostBackend);
        if (!cand) continue;
        if (shaderFuncMatches(cand->vertex_func, desc->vertex_func) &&
            shaderFuncMatches(cand->fragment_func, desc->fragment_func)) {
            return fn;
        }
    }
    return nullptr;
}

OwnedShaderDesc copyShaderDesc(const sg_shader_desc& d) {
    OwnedShaderDesc out;
    out.desc = d;
    auto copyFn = [&](sg_shader_function& dst, const sg_shader_function& src,
                      std::vector<uint8_t>& buf) {
        if (src.bytecode.ptr && src.bytecode.size > 0) {
            const auto* p = static_cast<const uint8_t*>(src.bytecode.ptr);
            buf.assign(p, p + src.bytecode.size);
            dst.bytecode.ptr = buf.data();
            dst.bytecode.size = buf.size();
            dst.source = nullptr;
        } else if (src.source && *src.source) {
            const size_t n = std::strlen(src.source);
            buf.resize(n + 1);
            std::memcpy(buf.data(), src.source, n + 1);
            dst.source = reinterpret_cast<const char*>(buf.data());
            dst.bytecode = {};
        } else {
            dst.source = nullptr;
            dst.bytecode = {};
        }
        dst.entry = out.intern(src.entry ? src.entry : "");
        dst.d3d11_target = out.intern(src.d3d11_target ? src.d3d11_target : "");
        dst.d3d11_filepath = nullptr;
    };
    copyFn(out.desc.vertex_func, d.vertex_func, out.vsBytes);
    copyFn(out.desc.fragment_func, d.fragment_func, out.fsBytes);
    copyFn(out.desc.compute_func, d.compute_func, out.csBytes);
    for (int i = 0; i < SG_MAX_VERTEX_ATTRIBUTES; ++i) {
        out.desc.attrs[i].glsl_name = out.intern(d.attrs[i].glsl_name ? d.attrs[i].glsl_name : "");
        out.desc.attrs[i].hlsl_sem_name = out.intern(d.attrs[i].hlsl_sem_name ? d.attrs[i].hlsl_sem_name : "");
    }
    for (int i = 0; i < SG_MAX_UNIFORMBLOCK_BINDSLOTS; ++i) {
        for (int j = 0; j < SG_MAX_UNIFORMBLOCK_MEMBERS; ++j) {
            const char* n = d.uniform_blocks[i].glsl_uniforms[j].glsl_name;
            out.desc.uniform_blocks[i].glsl_uniforms[j].glsl_name = out.intern(n ? n : "");
        }
    }
    for (int i = 0; i < SG_MAX_TEXTURE_SAMPLER_PAIRS; ++i) {
        const char* n = d.texture_sampler_pairs[i].glsl_name;
        out.desc.texture_sampler_pairs[i].glsl_name = out.intern(n ? n : "");
    }
    out.desc.label = out.intern(d.label ? d.label : "");
    return out;
}

// ── Texture transcoding / player-capability selection (🎯T204.3) ──────────────

bool fileExists(const std::string& path) {
    auto f = ge::openFile(path, true);
    if (f && *f) return true;
    std::ifstream in(ge::resource(path), std::ios::binary);
    return in.good();
}

bool isGetex(const std::string& p) {
    return p.size() >= 6 && p.compare(p.size() - 6, 6, ".getex") == 0;
}

// ASTC block edge for an ASTC pixel format, 0 for anything else.
int astcBlockEdge(sg_pixel_format fmt) {
    switch (fmt) {
    case SG_PIXELFORMAT_ASTC_4x4_RGBA:   case SG_PIXELFORMAT_ASTC_4x4_SRGBA:   return 4;
    case SG_PIXELFORMAT_ASTC_5x5_RGBA:   case SG_PIXELFORMAT_ASTC_5x5_SRGBA:   return 5;
    case SG_PIXELFORMAT_ASTC_6x6_RGBA:   case SG_PIXELFORMAT_ASTC_6x6_SRGBA:   return 6;
    case SG_PIXELFORMAT_ASTC_8x8_RGBA:   case SG_PIXELFORMAT_ASTC_8x8_SRGBA:   return 8;
    case SG_PIXELFORMAT_ASTC_10x10_RGBA: case SG_PIXELFORMAT_ASTC_10x10_SRGBA: return 10;
    case SG_PIXELFORMAT_ASTC_12x12_RGBA: case SG_PIXELFORMAT_ASTC_12x12_SRGBA: return 12;
    default: return 0;
    }
}

bool isSrgbCompressed(sg_pixel_format fmt) {
    switch (fmt) {
    case SG_PIXELFORMAT_ASTC_4x4_SRGBA:   case SG_PIXELFORMAT_ASTC_5x5_SRGBA:
    case SG_PIXELFORMAT_ASTC_6x6_SRGBA:   case SG_PIXELFORMAT_ASTC_8x8_SRGBA:
    case SG_PIXELFORMAT_ASTC_10x10_SRGBA: case SG_PIXELFORMAT_ASTC_12x12_SRGBA:
    case SG_PIXELFORMAT_ETC2_SRGB8:       case SG_PIXELFORMAT_ETC2_SRGB8A8:
        return true;
    default:
        return false;
    }
}

// Can the player sample `fmt`? The capability record has one bit per
// family, and every API ge's players run on grants a family whole: Vulkan's
// textureCompressionASTC_LDR / textureCompressionETC2, GLES 3's mandatory
// ETC2/EAC plus KHR_texture_compression_astc_ldr, and Metal's Apple GPU
// families cover every ASTC block size and every ETC2/EAC variant together.
// So kTexFmtAstc (reported from ASTC 4x4) stands for all ASTC LDR sizes.
// Compressed formats the record cannot express (BC*) count as unsampleable.
bool playerSupportsPixelFormat(sg_pixel_format fmt, const PlayerTextureCaps& tc) {
    // ASTC past 4x4 reaches only a player that says its sokol knows those
    // enums (wire::kTexFmtAstcLarge, 🎯T240): an older player's sokol ends at
    // ASTC 4x4 and aborts on anything later. Without the bit they are
    // unsampleable for this glass, so a game picks another pack, and an image
    // made in one anyway takes the decoded fallback. Found by make
    // stream-matrix: yourworld2's ASTC 8x8 cubemap from a GPU-host server
    // aborted the Pixel Tablet's player (🎯T204.8).
    if (fmt > SG_PIXELFORMAT_ASTC_4x4_SRGBA && fmt < _SG_PIXELFORMAT_NUM &&
        astcBlockEdge(fmt) != 0)
        return tc.astc && tc.astcLarge;
    if (astcBlockEdge(fmt) != 0) return tc.astc;
    switch (fmt) {
    case SG_PIXELFORMAT_ETC2_RGB8:
    case SG_PIXELFORMAT_ETC2_SRGB8:
    case SG_PIXELFORMAT_ETC2_RGB8A1:
    case SG_PIXELFORMAT_ETC2_RGBA8:
    case SG_PIXELFORMAT_ETC2_SRGB8A8:
        return tc.etc2;
    case SG_PIXELFORMAT_EAC_R11:
    case SG_PIXELFORMAT_EAC_R11SN:
    case SG_PIXELFORMAT_EAC_RG11:
    case SG_PIXELFORMAT_EAC_RG11SN:
        return tc.eacR11;
    case SG_PIXELFORMAT_BC1_RGBA:  case SG_PIXELFORMAT_BC2_RGBA:
    case SG_PIXELFORMAT_BC3_RGBA:  case SG_PIXELFORMAT_BC3_SRGBA:
    case SG_PIXELFORMAT_BC4_R:     case SG_PIXELFORMAT_BC4_RSN:
    case SG_PIXELFORMAT_BC5_RG:    case SG_PIXELFORMAT_BC5_RGSN:
    case SG_PIXELFORMAT_BC6H_RGBF: case SG_PIXELFORMAT_BC6H_RGBUF:
    case SG_PIXELFORMAT_BC7_RGBA:  case SG_PIXELFORMAT_BC7_SRGBA:
        return false;
    default:
        return true;
    }
}

// sokol pixel format for a .getex block encoding (NONE for PNG / unknown).
sg_pixel_format pixelFormatForGetex(uint16_t enc) {
    switch (static_cast<ge::GeTexEncoding>(enc)) {
    case ge::GeTexEncoding::Astc4x4:   return SG_PIXELFORMAT_ASTC_4x4_RGBA;
    case ge::GeTexEncoding::Astc5x5:   return SG_PIXELFORMAT_ASTC_5x5_RGBA;
    case ge::GeTexEncoding::Astc6x6:   return SG_PIXELFORMAT_ASTC_6x6_RGBA;
    case ge::GeTexEncoding::Astc8x8:   return SG_PIXELFORMAT_ASTC_8x8_RGBA;
    case ge::GeTexEncoding::Astc10x10: return SG_PIXELFORMAT_ASTC_10x10_RGBA;
    case ge::GeTexEncoding::Astc12x12: return SG_PIXELFORMAT_ASTC_12x12_RGBA;
    case ge::GeTexEncoding::Etc2Rgba8: return SG_PIXELFORMAT_ETC2_RGBA8;
    case ge::GeTexEncoding::Png:       return SG_PIXELFORMAT_NONE;
    }
    return SG_PIXELFORMAT_NONE;
}

// 🎯T204.3 The glass's texture formats for the session being served, so
// sg_query_pixelformat answers for the player as well as the host (see
// ge_sokol_rec_filter_sg_query_pixelformat). -1 = no command-stream session;
// otherwise the wire::kTexFmt* mask. Atomic: set by the session's network
// thread, read on the game thread.
std::atomic<int64_t>& sessionTextureFormats() {
    static std::atomic<int64_t> v{-1};
    return v;
}

#ifdef GE_HAS_ASTCENC
bool decodeAstcMip(const uint8_t* comp, size_t compBytes, int w, int h,
                   int blockEdge, bool srgb, std::vector<uint8_t>& outRgba) {
    astcenc_config cfg{};
    const unsigned be = static_cast<unsigned>(blockEdge);
    if (astcenc_config_init(srgb ? ASTCENC_PRF_LDR_SRGB : ASTCENC_PRF_LDR, be, be, 1,
                            ASTCENC_PRE_MEDIUM, ASTCENC_FLG_DECOMPRESS_ONLY,
                            &cfg) != ASTCENC_SUCCESS) {
        return false;
    }
    astcenc_context* ctx = nullptr;
    if (astcenc_context_alloc(&cfg, 1, &ctx) != ASTCENC_SUCCESS) return false;

    outRgba.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
    uint8_t* slice = outRgba.data();
    astcenc_image img{};
    img.dim_x = static_cast<unsigned int>(w);
    img.dim_y = static_cast<unsigned int>(h);
    img.dim_z = 1;
    img.data_type = ASTCENC_TYPE_U8;
    img.data = reinterpret_cast<void**>(&slice);
    astcenc_swizzle swz{ASTCENC_SWZ_R, ASTCENC_SWZ_G, ASTCENC_SWZ_B, ASTCENC_SWZ_A};

    const astcenc_error err = astcenc_decompress_image(ctx, comp, compBytes, &img, &swz, 0);
    astcenc_context_free(ctx);
    return err == ASTCENC_SUCCESS;
}
#endif

// Decode EAC_R11 (unsigned 11-bit single channel, 8 bytes per 4x4 block) → R8.
void decodeEacR11Mip(const uint8_t* comp, size_t compBytes, int w, int h,
                     std::vector<uint8_t>& outR8) {
    static constexpr int8_t kModTable[16][8] = {
        {-3, -6, -9, -15, 2, 5, 8, 14},   {-3, -7, -10, -13, 2, 6, 9, 12},
        {-2, -5, -8, -13, 1, 4, 7, 12},   {-2, -4, -6, -13, 1, 3, 5, 12},
        {-3, -6, -8, -12, 2, 5, 7, 11},   {-3, -7, -9, -11, 2, 6, 8, 10},
        {-4, -7, -8, -11, 3, 6, 7, 10},   {-3, -5, -8, -11, 2, 4, 7, 10},
        {-2, -6, -8, -10, 1, 5, 7, 9},    {-2, -5, -8, -10, 1, 4, 7, 9},
        {-2, -4, -8, -10, 1, 3, 7, 9},    {-2, -5, -7, -10, 1, 4, 6, 9},
        {-3, -4, -7, -10, 2, 3, 6, 9},    {-1, -2, -3, -10, 0, 1, 2, 9},
        {-4, -6, -8, -9, 3, 5, 7, 8},     {-3, -5, -7, -9, 2, 4, 6, 8},
    };
    outR8.assign(static_cast<size_t>(w) * static_cast<size_t>(h), 0);
    const int bxCount = (w + 3) / 4;
    const int byCount = (h + 3) / 4;
    for (int by = 0; by < byCount; ++by) {
        for (int bx = 0; bx < bxCount; ++bx) {
            const size_t off = static_cast<size_t>(by * bxCount + bx) * 8u;
            if (off + 8 > compBytes) continue;
            const uint8_t* b = comp + off;
            const int base = b[0];
            const int mult = (b[1] >> 4) & 0xF;
            const int tbl = b[1] & 0xF;
            uint64_t bits = 0;
            for (int k = 2; k < 8; ++k) bits = (bits << 8) | b[k];
            for (int px = 0; px < 4; ++px) {
                for (int py = 0; py < 4; ++py) {
                    const int idx = px * 4 + py; // column-major
                    const int shift = 45 - idx * 3;
                    const int modIdx = static_cast<int>((bits >> shift) & 7u);
                    const int mod = kModTable[tbl][modIdx];
                    int val11 = (mult == 0)
                        ? (base * 8 + 4 + mod)
                        : (base * 8 + 4 + mod * mult * 8);
                    val11 = std::clamp(val11, 0, 2047);
                    const int x = bx * 4 + px;
                    const int y = by * 4 + py;
                    if (x < w && y < h) {
                        outR8[static_cast<size_t>(y) * w + x] =
                            static_cast<uint8_t>((val11 * 255 + 1023) / 2047);
                    }
                }
            }
        }
    }
}

bool loadPngSurfaceRgba(const std::string& path, std::vector<uint8_t>& rgba,
                        int& w, int& h) {
    const std::string resolved = ge::resource(path);
    SDL_Surface* s = IMG_Load(resolved.c_str());
    if (!s) return false;
    if (s->format != SDL_PIXELFORMAT_RGBA32) {
        SDL_Surface* c = SDL_ConvertSurface(s, SDL_PIXELFORMAT_RGBA32);
        SDL_DestroySurface(s);
        s = c;
        if (!s) return false;
    }
    w = s->w;
    h = s->h;
    rgba.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
    const auto* src = static_cast<const uint8_t*>(s->pixels);
    for (int y = 0; y < h; ++y) {
        std::memcpy(rgba.data() + static_cast<size_t>(y) * w * 4u,
                    src + static_cast<size_t>(y) * s->pitch,
                    static_cast<size_t>(w) * 4u);
    }
    SDL_DestroySurface(s);
    return true;
}

bool loadGetexMips(const std::string& path, ge::GeTexHeader& hdr,
                   std::vector<std::vector<uint8_t>>& mips) {
    auto stream = ge::openFile(path, true);
    if (!stream || !*stream) return false;
    std::vector<uint8_t> file((std::istreambuf_iterator<char>(*stream)),
                              std::istreambuf_iterator<char>());
    if (file.size() < sizeof(ge::GeTexHeader)) return false;
    std::memcpy(&hdr, file.data(), sizeof(hdr));
    if (std::memcmp(hdr.magic, ge::kGeTexMagic, 4) != 0) return false;
    if (hdr.mipCount == 0 || hdr.mipCount > SG_MAX_MIPMAPS) return false;
    const size_t sizesOff = sizeof(ge::GeTexHeader);
    const size_t sizesBytes = size_t(hdr.mipCount) * sizeof(uint32_t);
    if (file.size() < sizesOff + sizesBytes) return false;
    std::vector<uint32_t> sizes(hdr.mipCount);
    std::memcpy(sizes.data(), file.data() + sizesOff, sizesBytes);
    size_t off = sizesOff + sizesBytes;
    mips.resize(hdr.mipCount);
    for (uint16_t i = 0; i < hdr.mipCount; ++i) {
        if (off + sizes[i] > file.size()) return false;
        mips[i].assign(file.data() + off, file.data() + off + sizes[i]);
        off += sizes[i];
    }
    return true;
}

bool buildPlayerCompatibleImage(RecorderState& st, const SavedImage& img,
                                const PlayerTextureCaps& tc,
                                sg_image_desc& outDesc,
                                std::vector<std::vector<uint8_t>>& outMips) {
    // Fast path: check if image has a registered source stem AND whether a
    // better/compatible encoding exists on disk for this player's caps.
    auto srcIt = st.textureSources.find(img.id);
    if (srcIt != st.textureSources.end() && !img.desc.usage.color_attachment &&
        !img.desc.usage.depth_stencil_attachment) {
        const TextureSource& ts = srcIt->second;
        const std::string cacheKey = std::to_string(img.id) + "|" +
            (tc.astc ? "1" : "0") + "|" + (tc.etc2 ? "1" : "0");
        auto cit = st.transcodeCache.find(cacheKey);
        if (cit != st.transcodeCache.end()) {
            outDesc = cit->second.desc;
            outMips = cit->second.mips;
            for (size_t i = 0; i < outMips.size() && i < SG_MAX_MIPMAPS; ++i) {
                outDesc.data.mip_levels[i] = {outMips[i].data(), outMips[i].size()};
            }
            return true;
        }

        // Resolve using player's capabilities (ASTC -> ETC2 -> PNG).
        const std::string probeStem = ts.isCube ? (ts.pathOrStem + "0") : ts.pathOrStem;
        const std::string chosen0 = ge::resolveTexturePath(
            probeStem, tc.astc, tc.etc2, fileExists);
        const bool chosenIsAstc = chosen0.size() >= 11 &&
            chosen0.compare(chosen0.size() - 11, 11, ".astc.getex") == 0;
        const bool chosenIsEtc2 = chosen0.size() >= 11 &&
            chosen0.compare(chosen0.size() - 11, 11, ".etc2.getex") == 0;
        const bool wantFmt =
            (chosenIsAstc && tc.astc) ? (astcBlockEdge(img.desc.pixel_format) != 0) :
            (chosenIsEtc2 && tc.etc2) ? (img.desc.pixel_format == SG_PIXELFORMAT_ETC2_RGBA8) :
            (!chosenIsAstc && !chosenIsEtc2 && img.desc.pixel_format == SG_PIXELFORMAT_RGBA8);

        if (!wantFmt && !chosen0.empty() &&
            (!chosenIsAstc || tc.astc) && (!chosenIsEtc2 || tc.etc2)) {
            TranscodedImage ti;
            ti.desc = img.desc;
            ti.desc.data = {};
            bool ok = false;
            if (!ts.isCube) {
                if (isGetex(chosen0)) {
                    ge::GeTexHeader hdr{};
                    if (loadGetexMips(chosen0, hdr, ti.mips)) {
                        const sg_pixel_format pf = pixelFormatForGetex(hdr.encoding);
                        if (pf != SG_PIXELFORMAT_NONE && playerSupportsPixelFormat(pf, tc)) {
                            ti.desc.pixel_format = pf;
                            ti.desc.width = hdr.width;
                            ti.desc.height = hdr.height;
                            ti.desc.num_mipmaps = hdr.mipCount;
                            ok = true;
                        }
                    }
                } else {
                    int w = 0, h = 0;
                    std::vector<uint8_t> rgba;
                    if (loadPngSurfaceRgba(chosen0, rgba, w, h)) {
                        ti.desc.pixel_format = SG_PIXELFORMAT_RGBA8;
                        ti.desc.width = w;
                        ti.desc.height = h;
                        ti.desc.num_mipmaps = 1;
                        ti.mips.clear();
                        ti.mips.push_back(std::move(rgba));
                        ok = true;
                    }
                }
            } else {
                // Cube: load all 6 faces with player caps.
                std::string facePaths[6];
                bool allFound = true;
                for (int f = 0; f < 6; ++f) {
                    facePaths[f] = ge::resolveTexturePath(
                        ts.pathOrStem + std::to_string(f), tc.astc, tc.etc2, fileExists);
                    if (facePaths[f].empty()) { allFound = false; break; }
                }
                if (allFound && !isGetex(facePaths[0])) {
                    int faceW = 0, faceH = 0;
                    std::vector<uint8_t> packed;
                    ok = true;
                    for (int f = 0; f < 6; ++f) {
                        std::vector<uint8_t> rgba;
                        int fw = 0, fh = 0;
                        if (!loadPngSurfaceRgba(facePaths[f], rgba, fw, fh)) { ok = false; break; }
                        if (f == 0) {
                            faceW = fw; faceH = fh;
                            packed.resize(6u * size_t(faceW) * size_t(faceH) * 4u);
                        } else if (fw != faceW || fh != faceH) { ok = false; break; }
                        std::memcpy(packed.data() + size_t(f) * rgba.size(), rgba.data(), rgba.size());
                    }
                    if (ok) {
                        ti.desc.type = SG_IMAGETYPE_CUBE;
                        ti.desc.pixel_format = SG_PIXELFORMAT_RGBA8;
                        ti.desc.width = faceW;
                        ti.desc.height = faceH;
                        ti.desc.num_slices = 6;
                        ti.desc.num_mipmaps = 1;
                        ti.mips.clear();
                        ti.mips.push_back(std::move(packed));
                    }
                } else if (allFound && isGetex(facePaths[0])) {
                    ge::GeTexHeader hdrs[6]{};
                    std::vector<std::vector<uint8_t>> fmips[6];
                    ok = true;
                    for (int f = 0; f < 6; ++f) {
                        if (!loadGetexMips(facePaths[f], hdrs[f], fmips[f])) { ok = false; break; }
                    }
                    if (ok) {
                        const sg_pixel_format pf = pixelFormatForGetex(hdrs[0].encoding);
                        if (pf != SG_PIXELFORMAT_NONE && playerSupportsPixelFormat(pf, tc)) {
                            ti.desc.type = SG_IMAGETYPE_CUBE;
                            ti.desc.pixel_format = pf;
                            ti.desc.width = hdrs[0].width;
                            ti.desc.height = hdrs[0].height;
                            ti.desc.num_slices = 6;
                            ti.desc.num_mipmaps = hdrs[0].mipCount;
                            ti.mips.resize(hdrs[0].mipCount);
                            for (uint16_t m = 0; m < hdrs[0].mipCount; ++m) {
                                size_t total = 0;
                                for (int f = 0; f < 6; ++f) total += fmips[f][m].size();
                                ti.mips[m].resize(total);
                                size_t off = 0;
                                for (int f = 0; f < 6; ++f) {
                                    std::memcpy(ti.mips[m].data() + off, fmips[f][m].data(), fmips[f][m].size());
                                    off += fmips[f][m].size();
                                }
                            }
                        } else {
                            ok = false;
                        }
                    }
                }
            }
            if (ok) {
                SPDLOG_INFO("cmdstream texture pick (🎯T204.3): id={} stem='{}' → {} (astc={} etc2={})",
                            img.id, ts.pathOrStem, chosen0, tc.astc, tc.etc2);
                auto& stored = st.transcodeCache[cacheKey];
                stored = std::move(ti);
                outDesc = stored.desc;
                outMips = stored.mips;
                for (size_t i = 0; i < outMips.size() && i < SG_MAX_MIPMAPS; ++i) {
                    outDesc.data.mip_levels[i] = {outMips[i].data(), outMips[i].size()};
                }
                return true;
            }
        }
    }

    // If the image's own format is sampleable by the player, emit it directly!
    if (playerSupportsPixelFormat(img.desc.pixel_format, tc)) {
        return false; // caller uses img.desc / img.mips directly
    }

    // Otherwise (e.g. ASTC-only asset or TilePyramid ASTC/EAC tile on a player
    // that cannot sample it): decode to RGBA8 / R8 fallback, logged once!
    const std::string logKey = "fmt|" + std::to_string(int(img.desc.pixel_format));
    if (st.fallbackLoggedOnce.insert(logKey).second) {
        SPDLOG_WARN("cmdstream texture fallback (🎯T204.3): player cannot sample pixel_format={} "
                    "(astc={} etc2={} eacR11={}); decoding to uncompressed fallback",
                    int(img.desc.pixel_format), tc.astc, tc.etc2, tc.eacR11);
    }

    // A decoded image is reused by later cold re-emissions (reconnect, 🎯T204.9
    // resync) instead of decoding again.
    const std::string decodeKey = "dec|" + std::to_string(img.id) + "|" +
        std::to_string(int(img.desc.pixel_format)) + "|" + std::to_string(img.order);
    if (auto cit = st.transcodeCache.find(decodeKey); cit != st.transcodeCache.end()) {
        outDesc = cit->second.desc;
        outMips = cit->second.mips;
        for (size_t i = 0; i < outMips.size() && i < SG_MAX_MIPMAPS; ++i) {
            outDesc.data.mip_levels[i] = {outMips[i].data(), outMips[i].size()};
        }
        return true;
    }

    TranscodedImage dec;
    dec.desc = img.desc;
    dec.desc.data = {};
    const int slices = std::max(1, img.desc.num_slices);
    const sg_pixel_format fmt = img.desc.pixel_format;
    const int astcEdge = astcBlockEdge(fmt);
    const bool etc2Rgba = fmt == SG_PIXELFORMAT_ETC2_RGBA8 || fmt == SG_PIXELFORMAT_ETC2_SRGB8A8;
    const bool etc2Rgb = fmt == SG_PIXELFORMAT_ETC2_RGB8 || fmt == SG_PIXELFORMAT_ETC2_SRGB8;

    // Per-slice decoder: compressed slice bytes → tightly packed texels.
    std::function<bool(const uint8_t*, size_t, int, int, std::vector<uint8_t>&)> decodeSlice;
    size_t bytesPerTexel = 4;
#ifdef GE_HAS_ASTCENC
    if (astcEdge != 0) {
        const bool srgb = isSrgbCompressed(fmt);
        decodeSlice = [astcEdge, srgb](const uint8_t* c, size_t n, int w, int h,
                                       std::vector<uint8_t>& out) {
            return decodeAstcMip(c, n, w, h, astcEdge, srgb, out);
        };
    }
#endif
    if (etc2Rgba || etc2Rgb) {
        decodeSlice = [etc2Rgba](const uint8_t* c, size_t n, int w, int h,
                                 std::vector<uint8_t>& out) {
            return ge::texdecode::decodeEtc2Mip(c, n, w, h, etc2Rgba, out);
        };
    } else if (fmt == SG_PIXELFORMAT_EAC_R11) {
        bytesPerTexel = 1;
        decodeSlice = [](const uint8_t* c, size_t n, int w, int h, std::vector<uint8_t>& out) {
            decodeEacR11Mip(c, n, w, h, out);
            return out.size() >= size_t(w) * size_t(h);
        };
    }
    if (!decodeSlice) {
        // No decoder: the caller reports the session's missing format and
        // falls back to H.264 rather than send bytes the glass cannot use.
        return false;
    }
    dec.desc.pixel_format = bytesPerTexel == 1 ? SG_PIXELFORMAT_R8
        : isSrgbCompressed(fmt) ? SG_PIXELFORMAT_SRGB8A8 : SG_PIXELFORMAT_RGBA8;

    dec.mips.resize(img.mips.size());
    int mw = img.desc.width, mh = img.desc.height;
    for (size_t m = 0; m < img.mips.size(); ++m) {
        const size_t sliceComp = img.mips[m].size() / size_t(slices);
        const size_t sliceOut = size_t(mw) * size_t(mh) * bytesPerTexel;
        dec.mips[m].assign(sliceOut * size_t(slices), 0);
        for (int s = 0; s < slices; ++s) {
            std::vector<uint8_t> texels;
            if (!img.mips[m].empty() &&
                decodeSlice(img.mips[m].data() + size_t(s) * sliceComp, sliceComp, mw, mh, texels) &&
                texels.size() >= sliceOut) {
                std::memcpy(dec.mips[m].data() + size_t(s) * sliceOut, texels.data(), sliceOut);
            } else if (!img.mips[m].empty()) {
                SPDLOG_WARN("cmdstream texture fallback (🎯T204.3): decode failed for image {} "
                            "mip {} slice {} (pixel_format={}); sending zeros",
                            img.id, m, s, int(fmt));
            }
        }
        mw = std::max(1, mw / 2);
        mh = std::max(1, mh / 2);
    }
    auto& stored = st.transcodeCache[decodeKey];
    stored = std::move(dec);
    outDesc = stored.desc;
    outMips = stored.mips;
    for (size_t i = 0; i < outMips.size() && i < SG_MAX_MIPMAPS; ++i) {
        outDesc.data.mip_levels[i] = {outMips[i].data(), outMips[i].size()};
    }
    return true;
}

void emitImageLocked(RecorderState& st, const SavedImage& img) {
    // Dynamic / stream images cannot be created with data (sokol validation:
    // VALIDATE_IMAGEDESC_DYNAMIC_NO_DATA). As for buffers, restore the
    // saved bytes only if a pass needs them before the next write.
    if (img.desc.usage.dynamic_update || img.desc.usage.stream_update) {
        sg_image_desc d = img.desc;
        d.data = {};
        writeSgMakeImage(*st.writer, img.id, d);
        st.emittedImages.insert(img.id);
        return;
    }
    const PlayerTextureCaps tc = textureCapsFromPlayer(st.playerCaps);
    sg_image_desc transDesc{};
    std::vector<std::vector<uint8_t>> transMips;
    if (buildPlayerCompatibleImage(st, img, tc, transDesc, transMips)) {
        writeSgMakeImage(*st.writer, img.id, transDesc);
    } else {
        if (!playerSupportsPixelFormat(img.desc.pixel_format, tc)) {
            // 🎯T204.3 Neither a sampleable encoding on disk nor a decoder:
            // the session cannot be served as a command stream.
            if (st.frameMissingTextureReason.empty()) {
                st.frameMissingTextureReason =
                    "image " + std::to_string(img.id) + " has pixel_format " +
                    std::to_string(int(img.desc.pixel_format)) +
                    ", which the player cannot sample and the server cannot decode";
            }
            SPDLOG_WARN("cmdstream (🎯T204.3): {}", st.frameMissingTextureReason);
            return;
        }
        sg_image_desc d = img.desc;
        for (size_t i = 0; i < img.mips.size() && i < SG_MAX_MIPMAPS; ++i) {
            d.data.mip_levels[i] = img.mips[i].empty()
                ? sg_range{nullptr, 0}
                : sg_range{img.mips[i].data(), img.mips[i].size()};
        }
        writeSgMakeImage(*st.writer, img.id, d);
    }
    st.emittedImages.insert(img.id);
}

void emitShaderLocked(RecorderState& st, const SavedShader& shd) {
    const sg_shader_desc* targetDesc = nullptr;
    if (shd.provider && st.targetBackend != SG_BACKEND_DUMMY) {
        targetDesc = shd.provider(st.targetBackend);
    }
    if (!targetDesc) {
        // Fallback: if player wants the exact same backend as the server host
        // (e.g. macOS desktop Metal) and we have the host copy, use it.
        const sg_backend hostBackend = ge_sokol_record_next()
            ? ge_sokol_record_next()->sg_query_backend()
            : SG_BACKEND_METAL_MACOS;
        if (st.targetBackend == hostBackend &&
            (shd.hostCopy.desc.vertex_func.source || shd.hostCopy.desc.vertex_func.bytecode.ptr)) {
            targetDesc = &shd.hostCopy.desc;
        }
    }
    if (!targetDesc) {
        if (st.frameMissingShaderReason.empty()) {
            st.frameMissingShaderReason =
                "shader '" + (shd.label.empty() ? std::to_string(shd.id) : shd.label) +
                "' has no variant for player backend " +
                sokolBackendName(st.playerCaps.sokolBackend);
        }
        SPDLOG_WARN("cmdstream (🎯T128.2.4): {}", st.frameMissingShaderReason);
        return;
    }
    writeSgMakeShader(*st.writer, shd.id, st.playerCaps.sokolBackend, *targetDesc);
    st.emittedShaders.insert(shd.id);
}

template <typename MapT>
std::vector<typename MapT::mapped_type*> sortedByOrder(MapT& m) {
    std::vector<typename MapT::mapped_type*> out;
    out.reserve(m.size());
    for (auto& kv : m) out.push_back(&kv.second);
    std::sort(out.begin(), out.end(),
              [](const auto* a, const auto* b) { return a->order < b->order; });
    return out;
}

// One upload mode per GPU object per frame. Once a pass has consumed a
// restore, replace the object and all its views together under the same
// wire ids. Only texture views can refer to a CPU-updatable image.
void replaceWithViewsLocked(RecorderState& st, auto references, auto replace) {
    for (const auto& [id, v] : st.views) {
        if (references(v.desc)) writeSgDestroyView(*st.writer, id);
    }
    replace();
    for (const auto& [id, v] : st.views) {
        if (references(v.desc)) writeSgMakeView(*st.writer, id, v.desc);
    }
}

void replaceBufferLocked(RecorderState& st, const SavedBuffer& b) {
    replaceWithViewsLocked(st, [&](const sg_view_desc& v) {
        return v.storage_buffer.buffer.id == b.id;
    }, [&] {
        writeSgDestroyBuffer(*st.writer, b.id);
        writeSgMakeBuffer(*st.writer, b.id, b.desc);
    });
}

void uploadImageLocked(RecorderState& st, SavedImage& img) {
    if (img.uploaded) {
        replaceWithViewsLocked(st, [&](const sg_view_desc& v) {
            return v.texture.image.id == img.id;
        }, [&] {
            writeSgDestroyImage(*st.writer, img.id);
            writeSgMakeImage(*st.writer, img.id, img.desc);
        });
    }
    sg_image_data data{};
    for (size_t i = 0; i < img.mips.size() && i < SG_MAX_MIPMAPS; ++i) {
        if (!img.mips[i].empty())
            data.mip_levels[i] = {img.mips[i].data(), img.mips[i].size()};
    }
    writeSgUpdateImage(*st.writer, img.id, data);
    img.uploaded = true;
    img.dirtyUpdate = false;
}

void reconcileLiveResourcesLocked(RecorderState& st) {
    // 1. Destroy any resources emitted earlier that no longer exist.
    auto flushDestroys = [&](auto& emittedSet, const auto& liveMap, auto writeDestroy) {
        for (auto it = emittedSet.begin(); it != emittedSet.end();) {
            if (liveMap.find(*it) == liveMap.end()) {
                writeDestroy(*st.writer, *it);
                it = emittedSet.erase(it);
            } else {
                ++it;
            }
        }
    };
    flushDestroys(st.emittedPipelines, st.pipelines, writeSgDestroyPipeline);
    flushDestroys(st.emittedShaders, st.shaders, writeSgDestroyShader);
    flushDestroys(st.emittedViews, st.views, writeSgDestroyView);
    flushDestroys(st.emittedSamplers, st.samplers, writeSgDestroySampler);
    flushDestroys(st.emittedImages, st.images, writeSgDestroyImage);
    flushDestroys(st.emittedBuffers, st.buffers, writeSgDestroyBuffer);

    // 2. Emit missing live resources in topological dependency order:
    //    buffers → images → samplers → views → shaders → pipelines.
    for (auto* b : sortedByOrder(st.buffers)) {
        b->upload = SavedBuffer::Upload::None;
        if (st.emittedBuffers.count(b->id) == 0) {
            sg_buffer_desc d = b->desc;
            // Stream/dynamic buffers must be created empty. The queued pass
            // tells us whether to restore this snapshot or a new update wins.
            if (d.usage.dynamic_update || d.usage.stream_update) {
                d.data = {};
                b->dirtyUpdate = !b->data.empty();
            } else if (!b->data.empty()) {
                d.data = {b->data.data(), b->data.size()};
            }
            writeSgMakeBuffer(*st.writer, b->id, d);
            st.emittedBuffers.insert(b->id);
        }
    }
    for (auto* img : sortedByOrder(st.images)) {
        img->uploaded = false;
        if (st.emittedImages.count(img->id) == 0) {
            emitImageLocked(st, *img);
            img->dirtyUpdate = !img->mips.empty() &&
                (img->desc.usage.dynamic_update || img->desc.usage.stream_update);
        }
    }
    for (const auto* s : sortedByOrder(st.samplers)) {
        if (st.emittedSamplers.count(s->id) == 0) {
            writeSgMakeSampler(*st.writer, s->id, s->desc);
            st.emittedSamplers.insert(s->id);
        }
    }
    for (const auto* v : sortedByOrder(st.views)) {
        if (st.emittedViews.count(v->id) == 0) {
            writeSgMakeView(*st.writer, v->id, v->desc);
            st.emittedViews.insert(v->id);
        }
    }
    for (const auto* shd : sortedByOrder(st.shaders)) {
        if (st.emittedShaders.count(shd->id) == 0) {
            emitShaderLocked(st, *shd);
        }
    }
    for (const auto* p : sortedByOrder(st.pipelines)) {
        if (st.emittedPipelines.count(p->id) == 0) {
            writeSgMakePipeline(*st.writer, p->id, p->desc);
            st.emittedPipelines.insert(p->id);
        }
    }
}

} // namespace

// ── Public C++ API ───────────────────────────────────────────────────────────

void bindBackend(const ge_sg_api* backend) {
    ge::detail::bindGeometryPass(ge_sokol_record_bind(backend));
}

void setStrictUnsupported(bool strict) {
    state().strictUnsupported.store(strict, std::memory_order_relaxed);
}

void beginFrame(uint32_t seq, uint16_t contentW, uint16_t contentH,
                Cache* serverCache, const wire::PlayerCapabilities& playerCaps) {
    auto& st = state();
    std::lock_guard<std::mutex> lk(st.mu);
    st.writer = std::make_unique<Writer>(serverCache);
    st.writer->setStreamFeatures(playerCaps.streamFeatures);  // 🎯T204.9
    st.prePackets.clear();
    // Bound each SP2S WebSocket packet to ~4 MB (well below spyder's 16 MB
    // relay frame cap) so large cold-start assets (yourworld2 meshes/cubemap)
    // stream in chunks without ever dropping the wire.
    st.writer->setPacketSink(4u * 1024u * 1024u, [&st](std::vector<uint8_t> pkt) {
        st.prePackets.push_back(std::move(pkt));
    });
    st.playerCaps = playerCaps;
    st.targetBackend = sgBackendFromWire(playerCaps.sokolBackend);
    st.frameActive = true;
    st.frameWasCold = st.needColdStart;
    st.frameDrawCalls = 0;
    st.framePassCount = 0;
    st.frameUnsupported = 0;
    st.frameFirstUnsupported.clear();
    st.frameMissingShaderReason.clear();
    st.frameMissingTextureReason.clear();

    st.writer->frameBegin(seq, st.needColdStart, contentW, contentH);
    st.needColdStart = false;
    reconcileLiveResourcesLocked(st);
}

FrameResult endFrame() {
    auto& st = state();
    std::lock_guard<std::mutex> lk(st.mu);
    FrameResult res;
    if (!st.frameActive || !st.writer) return res;
    st.frameActive = false;
    st.writer->frameEnd();
    res.stats = st.writer->stats();
    res.prePackets = std::move(st.prePackets);
    st.prePackets.clear();
    res.payload = st.writer->take();
    size_t totalBytes = res.payload.size();
    for (const auto& p : res.prePackets) totalBytes += p.size();
    res.totalWireBytes = totalBytes;
    res.unsupportedCalls = st.frameUnsupported;
    res.firstUnsupportedCall = st.frameFirstUnsupported;
    res.missingShaderReason = st.frameMissingShaderReason;
    res.missingTextureReason = st.frameMissingTextureReason;
    res.drawCalls = st.frameDrawCalls;
    res.passCount = st.framePassCount;
    res.coldFrame = st.frameWasCold;
    st.writer.reset();
    return res;
}

bool active() {
    auto& st = state();
    std::lock_guard<std::mutex> lk(st.mu);
    return st.frameActive;
}

void resetSession() {
    auto& st = state();
    std::lock_guard<std::mutex> lk(st.mu);
    st.frameActive = false;
    st.writer.reset();
    st.clearSessionLocked();
}

void setSessionPlayerCaps(bool active, const wire::PlayerCapabilities& caps) {
    sessionTextureFormats().store(active ? int64_t(caps.textureFormats) : int64_t(-1),
                                  std::memory_order_relaxed);
    if (active) {
        SPDLOG_INFO("cmdstream (🎯T204.3): sg_query_pixelformat now answers for the glass "
                    "(astc={} etc2={} eacR11={})",
                    (caps.textureFormats & wire::kTexFmtAstc) != 0,
                    (caps.textureFormats & wire::kTexFmtEtc2) != 0,
                    (caps.textureFormats & wire::kTexFmtEacR11) != 0);
    }
}

sg_pixelformat_info filterPixelFormatForSession(sg_pixelformat_info hostInfo, sg_pixel_format fmt) {
    const int64_t mask = sessionTextureFormats().load(std::memory_order_relaxed);
    if (mask < 0) return hostInfo;
    wire::PlayerCapabilities caps{};
    caps.textureFormats = static_cast<uint32_t>(mask);
    if (playerSupportsPixelFormat(fmt, textureCapsFromPlayer(caps))) return hostInfo;
    return sg_pixelformat_info{};
}

void registerTextureSource(uint32_t imageId, std::string pathOrStem, bool isCube) {
    if (imageId == SG_INVALID_ID) return;
    auto& st = state();
    std::lock_guard<std::mutex> lk(st.mu);
    st.textureSources[imageId] = TextureSource{std::move(pathOrStem), isCube};
}

size_t registeredShaderProviderCount() {
    std::lock_guard<std::mutex> lk(providerMu());
    return shaderProviders().size();
}

size_t shaderProvidersLacking(sg_backend target) {
    std::lock_guard<std::mutex> lk(providerMu());
    size_t n = 0;
    for (ShaderProviderFn fn : shaderProviders()) {
        if (fn && !fn(target)) ++n;
    }
    return n;
}

uint64_t totalUnsupportedCalls() {
    return state().totalUnsupported.load(std::memory_order_relaxed);
}

void resetRecorderForTest() {
    auto& st = state();
    std::lock_guard<std::mutex> lk(st.mu);
    st.frameActive = false;
    st.writer.reset();
    st.clearLive();
    st.totalUnsupported.store(0, std::memory_order_relaxed);
}

} // namespace ge::cmdstream::sokol

// ── C hooks called by generated ge_sokol_record_table.c ──────────────────────

extern "C" {

void ge_cmdstream_register_shader_provider(const sg_shader_desc* (*fn)(sg_backend)) {
    if (!fn) return;
    std::lock_guard<std::mutex> lk(ge::cmdstream::sokol::providerMu());
    auto& vec = ge::cmdstream::sokol::shaderProviders();
    if (std::find(vec.begin(), vec.end(), fn) == vec.end()) {
        vec.push_back(fn);
    }
}

void ge_sokol_record_unsupported(const char* fn_name) {
    auto& st = ge::cmdstream::sokol::state();
    st.totalUnsupported.fetch_add(1, std::memory_order_relaxed);
    SPDLOG_ERROR("cmdstream: UNSUPPORTED sokol_gfx call '{}' (🎯T204.2 — no silent drop!)",
                 fn_name ? fn_name : "?");
    {
        std::lock_guard<std::mutex> lk(st.mu);
        if (st.frameActive) {
            ++st.frameUnsupported;
            if (st.frameFirstUnsupported.empty() && fn_name) {
                st.frameFirstUnsupported = fn_name;
            }
        }
    }
    if (ge::cmdstream::sokol::strictModeEnabled()) {
        std::abort();
    }
}

sg_pixelformat_info ge_sokol_rec_filter_sg_query_pixelformat(sg_pixelformat_info res,
                                                             sg_pixel_format fmt) {
    return ge::cmdstream::sokol::filterPixelFormatForSession(res, fmt);
}

void ge_sokol_rec_sg_setup(const sg_desc* /*desc*/) {
    auto& st = ge::cmdstream::sokol::state();
    std::lock_guard<std::mutex> lk(st.mu);
    st.clearLive();
}

void ge_sokol_rec_sg_shutdown(void) {
    auto& st = ge::cmdstream::sokol::state();
    std::lock_guard<std::mutex> lk(st.mu);
    st.clearLive();
}

void ge_sokol_rec_sg_reset_state_cache(void) {
    auto& st = ge::cmdstream::sokol::state();
    std::lock_guard<std::mutex> lk(st.mu);
    if (st.frameActive && st.writer) {
        ge::cmdstream::writeSgResetStateCache(*st.writer);
    }
}

void ge_sokol_rec_sg_make_buffer(sg_buffer res, const sg_buffer_desc* desc) {
    if (res.id == SG_INVALID_ID || !desc) return;
    auto& st = ge::cmdstream::sokol::state();
    std::lock_guard<std::mutex> lk(st.mu);
    ge::cmdstream::sokol::SavedBuffer sb;
    sb.order = st.nextOrder++;
    sb.id = res.id;
    sb.desc = *desc;
    if (ge::cmdstream::sokol::blobLogEnabled() && desc->data.size >= ge::cmdstream::sokol::kBlobLogMinBytes) {
        SPDLOG_INFO("cmdstream blob: make_buffer id={} bytes={} label={}", res.id,
                    desc->data.size, desc->label ? desc->label : "");
    }
    sb.desc.label = nullptr;
    if (desc->data.ptr && desc->data.size > 0) {
        const auto* p = static_cast<const uint8_t*>(desc->data.ptr);
        sb.data.assign(p, p + desc->data.size);
        sb.desc.data = {sb.data.data(), sb.data.size()};
    } else {
        sb.desc.data = {};
    }
    auto& stored = st.buffers[res.id] = std::move(sb);
    if (st.frameActive && st.writer) {
        sg_buffer_desc d = stored.desc;
        if (!stored.data.empty()) d.data = {stored.data.data(), stored.data.size()};
        ge::cmdstream::writeSgMakeBuffer(*st.writer, res.id, d);
        st.emittedBuffers.insert(res.id);
    }
}

void ge_sokol_rec_sg_make_image(sg_image res, const sg_image_desc* desc) {
    if (res.id == SG_INVALID_ID || !desc) return;
    auto& st = ge::cmdstream::sokol::state();
    std::lock_guard<std::mutex> lk(st.mu);
    ge::cmdstream::sokol::SavedImage si;
    si.order = st.nextOrder++;
    si.id = res.id;
    si.desc = *desc;
    if (ge::cmdstream::sokol::blobLogEnabled()) {
        size_t bytes = 0;
        int mips = 0;
        for (int i = 0; i < SG_MAX_MIPMAPS; ++i) {
            bytes += desc->data.mip_levels[i].size;
            if (desc->data.mip_levels[i].size > 0) mips = i + 1;
        }
        SPDLOG_INFO("cmdstream blob: make_image id={} {}x{}x{} fmt={} type={} mips={} bytes={} label={}",
                    res.id, desc->width, desc->height, desc->num_slices,
                    static_cast<int>(desc->pixel_format), static_cast<int>(desc->type), mips,
                    bytes, desc->label ? desc->label : "");
    }
    si.desc.label = nullptr;
    si.desc.data = {};
    int maxMip = 0;
    for (int i = 0; i < SG_MAX_MIPMAPS; ++i) {
        if (desc->data.mip_levels[i].ptr && desc->data.mip_levels[i].size > 0) {
            maxMip = i + 1;
        }
    }
    si.mips.resize(static_cast<size_t>(maxMip));
    for (int i = 0; i < maxMip; ++i) {
        if (desc->data.mip_levels[i].ptr && desc->data.mip_levels[i].size > 0) {
            const auto* p = static_cast<const uint8_t*>(desc->data.mip_levels[i].ptr);
            si.mips[i].assign(p, p + desc->data.mip_levels[i].size);
        }
    }
    auto& stored = st.images[res.id] = std::move(si);
    if (st.frameActive && st.writer) {
        ge::cmdstream::sokol::emitImageLocked(st, stored);
    }
}

void ge_sokol_rec_sg_make_sampler(sg_sampler res, const sg_sampler_desc* desc) {
    if (res.id == SG_INVALID_ID || !desc) return;
    auto& st = ge::cmdstream::sokol::state();
    std::lock_guard<std::mutex> lk(st.mu);
    ge::cmdstream::sokol::SavedSampler ss;
    ss.order = st.nextOrder++;
    ss.id = res.id;
    ss.desc = *desc;
    ss.desc.label = nullptr;
    st.samplers[res.id] = ss;
    if (st.frameActive && st.writer) {
        ge::cmdstream::writeSgMakeSampler(*st.writer, res.id, ss.desc);
        st.emittedSamplers.insert(res.id);
    }
}

void ge_sokol_rec_sg_make_shader(sg_shader res, const sg_shader_desc* desc) {
    if (res.id == SG_INVALID_ID || !desc) return;
    const sg_backend hostBackend = ge_sokol_record_next()
        ? ge_sokol_record_next()->sg_query_backend()
        : SG_BACKEND_METAL_MACOS;
    auto provider = ge::cmdstream::sokol::findShaderProvider(desc, hostBackend);

    auto& st = ge::cmdstream::sokol::state();
    std::lock_guard<std::mutex> lk(st.mu);
    ge::cmdstream::sokol::SavedShader ss;
    ss.order = st.nextOrder++;
    ss.id = res.id;
    ss.provider = provider;
    ss.label = desc->label ? desc->label : "";
    ss.hostCopy = ge::cmdstream::sokol::copyShaderDesc(*desc);
    auto& stored = st.shaders[res.id] = std::move(ss);
    if (st.frameActive && st.writer) {
        ge::cmdstream::sokol::emitShaderLocked(st, stored);
    }
}

void ge_sokol_rec_sg_make_pipeline(sg_pipeline res, const sg_pipeline_desc* desc) {
    if (res.id == SG_INVALID_ID || !desc) return;
    auto& st = ge::cmdstream::sokol::state();
    std::lock_guard<std::mutex> lk(st.mu);
    ge::cmdstream::sokol::SavedPipeline sp;
    sp.order = st.nextOrder++;
    sp.id = res.id;
    sp.desc = *desc;
    sp.desc.label = nullptr;
    st.pipelines[res.id] = sp;
    if (st.frameActive && st.writer) {
        ge::cmdstream::writeSgMakePipeline(*st.writer, res.id, sp.desc);
        st.emittedPipelines.insert(res.id);
    }
}

void ge_sokol_rec_sg_make_view(sg_view res, const sg_view_desc* desc) {
    if (res.id == SG_INVALID_ID || !desc) return;
    auto& st = ge::cmdstream::sokol::state();
    std::lock_guard<std::mutex> lk(st.mu);
    ge::cmdstream::sokol::SavedView sv;
    sv.order = st.nextOrder++;
    sv.id = res.id;
    sv.desc = *desc;
    sv.desc.label = nullptr;
    st.views[res.id] = sv;
    if (st.frameActive && st.writer) {
        ge::cmdstream::writeSgMakeView(*st.writer, res.id, sv.desc);
        st.emittedViews.insert(res.id);
    }
}

void ge_sokol_rec_sg_destroy_buffer(sg_buffer buf) {
    if (buf.id == SG_INVALID_ID) return;
    auto& st = ge::cmdstream::sokol::state();
    std::lock_guard<std::mutex> lk(st.mu);
    st.buffers.erase(buf.id);
    if (st.frameActive && st.writer && st.emittedBuffers.erase(buf.id) > 0) {
        ge::cmdstream::writeSgDestroyBuffer(*st.writer, buf.id);
    }
}

void ge_sokol_rec_sg_destroy_image(sg_image img) {
    if (img.id == SG_INVALID_ID) return;
    auto& st = ge::cmdstream::sokol::state();
    std::lock_guard<std::mutex> lk(st.mu);
    st.images.erase(img.id);
    st.textureSources.erase(img.id);
    // Drop this image's player-format copies (keys "<id>|…" and "dec|<id>|…").
    const std::string idKey = std::to_string(img.id) + "|";
    const std::string decKey = "dec|" + idKey;
    for (auto it = st.transcodeCache.begin(); it != st.transcodeCache.end();) {
        if (it->first.rfind(idKey, 0) == 0 || it->first.rfind(decKey, 0) == 0) {
            it = st.transcodeCache.erase(it);
        } else {
            ++it;
        }
    }
    if (st.frameActive && st.writer && st.emittedImages.erase(img.id) > 0) {
        ge::cmdstream::writeSgDestroyImage(*st.writer, img.id);
    }
}

void ge_sokol_rec_sg_destroy_sampler(sg_sampler smp) {
    if (smp.id == SG_INVALID_ID) return;
    auto& st = ge::cmdstream::sokol::state();
    std::lock_guard<std::mutex> lk(st.mu);
    st.samplers.erase(smp.id);
    if (st.frameActive && st.writer && st.emittedSamplers.erase(smp.id) > 0) {
        ge::cmdstream::writeSgDestroySampler(*st.writer, smp.id);
    }
}

void ge_sokol_rec_sg_destroy_shader(sg_shader shd) {
    if (shd.id == SG_INVALID_ID) return;
    auto& st = ge::cmdstream::sokol::state();
    std::lock_guard<std::mutex> lk(st.mu);
    st.shaders.erase(shd.id);
    if (st.frameActive && st.writer && st.emittedShaders.erase(shd.id) > 0) {
        ge::cmdstream::writeSgDestroyShader(*st.writer, shd.id);
    }
}

void ge_sokol_rec_sg_destroy_pipeline(sg_pipeline pip) {
    if (pip.id == SG_INVALID_ID) return;
    auto& st = ge::cmdstream::sokol::state();
    std::lock_guard<std::mutex> lk(st.mu);
    st.pipelines.erase(pip.id);
    if (st.frameActive && st.writer && st.emittedPipelines.erase(pip.id) > 0) {
        ge::cmdstream::writeSgDestroyPipeline(*st.writer, pip.id);
    }
}

void ge_sokol_rec_sg_destroy_view(sg_view view) {
    if (view.id == SG_INVALID_ID) return;
    auto& st = ge::cmdstream::sokol::state();
    std::lock_guard<std::mutex> lk(st.mu);
    st.views.erase(view.id);
    if (st.frameActive && st.writer && st.emittedViews.erase(view.id) > 0) {
        ge::cmdstream::writeSgDestroyView(*st.writer, view.id);
    }
}

void ge_sokol_rec_sg_update_buffer(sg_buffer buf, const sg_range* data) {
    if (buf.id == SG_INVALID_ID || !data || !data->ptr || data->size == 0) return;
    auto& st = ge::cmdstream::sokol::state();
    std::lock_guard<std::mutex> lk(st.mu);
    if (auto it = st.buffers.find(buf.id); it != st.buffers.end()) {
        const auto* p = static_cast<const uint8_t*>(data->ptr);
        auto& saved = it->second;
        saved.data.assign(p, p + data->size);
        saved.dirtyUpdate = !st.frameActive;
        if (st.frameActive && st.writer) {
            using Upload = ge::cmdstream::sokol::SavedBuffer::Upload;
            if (saved.upload != Upload::None) {
                ge::cmdstream::sokol::replaceBufferLocked(st, saved);
                ge::cmdstream::writeSgAppendBuffer(*st.writer, buf.id, 0, data->ptr, data->size);
                saved.upload = Upload::Append;
                // Replay skips appends on dropped frames. Refresh on the
                // next frame's first read unless another write supersedes it.
                saved.dirtyUpdate = true;
                return;
            }
            saved.upload = Upload::Update;
        }
    } else {
        return;
    }
    if (ge::cmdstream::sokol::blobLogEnabled() && data->size >= ge::cmdstream::sokol::kBlobLogMinBytes) {
        SPDLOG_INFO("cmdstream blob: update_buffer id={} bytes={}", buf.id, data->size);
    }
    if (st.frameActive && st.writer) {
        ge::cmdstream::writeSgUpdateBuffer(*st.writer, buf.id, data->ptr, data->size);
    }
}

void ge_sokol_rec_sg_update_image(sg_image img, const sg_image_data* data) {
    if (img.id == SG_INVALID_ID || !data) return;
    auto& st = ge::cmdstream::sokol::state();
    std::lock_guard<std::mutex> lk(st.mu);
    if (auto it = st.images.find(img.id); it != st.images.end()) {
        int maxMip = 0;
        for (int i = 0; i < SG_MAX_MIPMAPS; ++i) {
            if (data->mip_levels[i].ptr && data->mip_levels[i].size > 0) maxMip = i + 1;
        }
        if (!maxMip) return;  // Preserve the last usable snapshot.
        it->second.mips.resize(static_cast<size_t>(maxMip));
        for (int i = 0; i < maxMip; ++i) {
            if (data->mip_levels[i].ptr && data->mip_levels[i].size > 0) {
                const auto* p = static_cast<const uint8_t*>(data->mip_levels[i].ptr);
                it->second.mips[i].assign(p, p + data->mip_levels[i].size);
            } else {
                it->second.mips[i].clear();
            }
        }
        it->second.dirtyUpdate = true;
        if (st.frameActive && st.writer)
            ge::cmdstream::sokol::uploadImageLocked(st, it->second);
    }
    if (ge::cmdstream::sokol::blobLogEnabled()) {
        size_t bytes = 0;
        for (int i = 0; i < SG_MAX_MIPMAPS; ++i) bytes += data->mip_levels[i].size;
        if (bytes >= ge::cmdstream::sokol::kBlobLogMinBytes) {
            SPDLOG_INFO("cmdstream blob: update_image id={} bytes={}", img.id, bytes);
        }
    }
}

void ge_sokol_rec_sg_append_buffer(int offset, sg_buffer buf, const sg_range* data) {
    if (buf.id == SG_INVALID_ID || !data || !data->ptr || data->size == 0) return;
    auto& st = ge::cmdstream::sokol::state();
    std::lock_guard<std::mutex> lk(st.mu);
    if (auto it = st.buffers.find(buf.id); it != st.buffers.end()) {
        using Upload = ge::cmdstream::sokol::SavedBuffer::Upload;
        if (st.frameActive && st.writer) {
            if (it->second.upload == Upload::Update)
                ge::cmdstream::sokol::replaceBufferLocked(st, it->second);
            it->second.upload = Upload::Append;
        }
        // An append starts a new stream, superseding any previous update.
        it->second.data.clear();
        it->second.dirtyUpdate = false;
    } else {
        return;
    }
    if (st.frameActive && st.writer) {
        ge::cmdstream::writeSgAppendBuffer(*st.writer, buf.id, offset,
                                           data->ptr, data->size);
    }
}

void ge_sokol_rec_sg_begin_pass(const sg_pass* pass) {
    if (!pass) return;
    auto& st = ge::cmdstream::sokol::state();
    std::lock_guard<std::mutex> lk(st.mu);
    if (st.frameActive && st.writer) {
        // A cold join or an out-of-frame update can leave saved bytes.
        // Resolve them just before first use, after the pass's own uploads
        // have cleared dirtyUpdate. Never replay stale pages ahead of a
        // later pass that will update them itself.
        auto restore = [&](sg_buffer buffer) {
            if (!buffer.id) return;
            auto it = st.buffers.find(buffer.id);
            if (it == st.buffers.end() || !it->second.dirtyUpdate) return;
            auto& saved = it->second;
            using Upload = ge::cmdstream::sokol::SavedBuffer::Upload;
            if (saved.upload != Upload::None) return;
            saved.upload = Upload::Update;
            ge::cmdstream::writeSgUpdateBuffer(*st.writer, buffer.id, saved.data.data(), saved.data.size());
            saved.dirtyUpdate = false;
        };
        for (const auto& b : ge::detail::passBindings()) {
            for (auto v : b.vertex_buffers) restore(v);
            restore(b.index_buffer);
            for (auto view : b.views) {
                if (!view.id) continue;
                auto it = st.views.find(view.id);
                if (it == st.views.end()) continue;
                const auto& desc = it->second.desc;
                restore(desc.storage_buffer.buffer);
                if (desc.texture.image.id) {
                    auto img = st.images.find(desc.texture.image.id);
                    if (img != st.images.end() && img->second.dirtyUpdate)
                        ge::cmdstream::sokol::uploadImageLocked(st, img->second);
                }
            }
        }
        st.writer->setInPass(true);
        ++st.framePassCount;
        ge::cmdstream::writeSgBeginPass(*st.writer, *pass);
        if (ge::cmdstream::sokol::faultMode() == ge::cmdstream::sokol::FaultMode::WrongViewport &&
            pass->swapchain.width > 0 && pass->swapchain.height > 0) {
            ge::cmdstream::writeSgApplyViewport(
                *st.writer, 0.f, 0.f,
                float(pass->swapchain.width) * 0.5f,
                float(pass->swapchain.height) * 0.5f, true);
        }
    }
}

void ge_sokol_rec_sg_apply_viewport(int x, int y, int width, int height,
                                    bool origin_top_left) {
    auto& st = ge::cmdstream::sokol::state();
    std::lock_guard<std::mutex> lk(st.mu);
    if (st.frameActive && st.writer) {
        float w = float(width), h = float(height);
        if (ge::cmdstream::sokol::faultMode() == ge::cmdstream::sokol::FaultMode::WrongViewport) {
            w *= 0.5f;
            h *= 0.5f;
        }
        ge::cmdstream::writeSgApplyViewport(*st.writer, float(x), float(y),
                                            w, h, origin_top_left);
    }
}

void ge_sokol_rec_sg_apply_viewportf(float x, float y, float width, float height,
                                     bool origin_top_left) {
    auto& st = ge::cmdstream::sokol::state();
    std::lock_guard<std::mutex> lk(st.mu);
    if (st.frameActive && st.writer) {
        if (ge::cmdstream::sokol::faultMode() == ge::cmdstream::sokol::FaultMode::WrongViewport) {
            width *= 0.5f;
            height *= 0.5f;
        }
        ge::cmdstream::writeSgApplyViewport(*st.writer, x, y, width, height,
                                            origin_top_left);
    }
}

void ge_sokol_rec_sg_apply_scissor_rect(int x, int y, int width, int height,
                                        bool origin_top_left) {
    auto& st = ge::cmdstream::sokol::state();
    std::lock_guard<std::mutex> lk(st.mu);
    if (st.frameActive && st.writer) {
        ge::cmdstream::writeSgApplyScissor(*st.writer, float(x), float(y),
                                           float(width), float(height),
                                           origin_top_left);
    }
}

void ge_sokol_rec_sg_apply_scissor_rectf(float x, float y, float width, float height,
                                         bool origin_top_left) {
    auto& st = ge::cmdstream::sokol::state();
    std::lock_guard<std::mutex> lk(st.mu);
    if (st.frameActive && st.writer) {
        ge::cmdstream::writeSgApplyScissor(*st.writer, x, y, width, height,
                                           origin_top_left);
    }
}

void ge_sokol_rec_sg_apply_pipeline(sg_pipeline pip) {
    auto& st = ge::cmdstream::sokol::state();
    std::lock_guard<std::mutex> lk(st.mu);
    if (st.frameActive && st.writer) {
        ge::cmdstream::writeSgApplyPipeline(*st.writer, pip.id);
    }
}

void ge_sokol_rec_sg_apply_bindings(const sg_bindings* bindings) {
    if (!bindings) return;
    auto& st = ge::cmdstream::sokol::state();
    std::lock_guard<std::mutex> lk(st.mu);
    if (st.frameActive && st.writer) {
        sg_bindings b = *bindings;
        if (ge::cmdstream::sokol::faultMode() == ge::cmdstream::sokol::FaultMode::SwapTexture) {
            for (int vi = 0; vi < SG_MAX_VIEW_BINDSLOTS; ++vi) {
                if (b.views[vi].id == SG_INVALID_ID) continue;
                for (const auto& kv : st.views) {
                    if (kv.first != b.views[vi].id &&
                        kv.second.desc.texture.image.id != SG_INVALID_ID) {
                        b.views[vi].id = kv.first;
                        break;
                    }
                }
            }
        }
        ge::cmdstream::writeSgApplyBindings(*st.writer, b);
    }
}

void ge_sokol_rec_sg_apply_uniforms(int ub_slot, const sg_range* data) {
    if (!data || !data->ptr || data->size == 0) return;
    auto& st = ge::cmdstream::sokol::state();
    std::lock_guard<std::mutex> lk(st.mu);
    if (st.frameActive && st.writer) {
        ge::cmdstream::writeSgApplyUniforms(*st.writer,
                                            static_cast<uint8_t>(ub_slot),
                                            data->ptr, data->size);
    }
}

void ge_sokol_rec_sg_draw(int base_element, int num_elements, int num_instances) {
    auto& st = ge::cmdstream::sokol::state();
    std::lock_guard<std::mutex> lk(st.mu);
    if (st.frameActive && st.writer) {
        const size_t idx = st.frameDrawCalls++;
        if (ge::cmdstream::sokol::faultMode() == ge::cmdstream::sokol::FaultMode::DropDraw &&
            idx == 0) {
            return;
        }
        ge::cmdstream::writeSgDraw(*st.writer, base_element, num_elements,
                                   num_instances);
    }
}

void ge_sokol_rec_sg_end_pass(void) {
    auto& st = ge::cmdstream::sokol::state();
    std::lock_guard<std::mutex> lk(st.mu);
    if (st.frameActive && st.writer) {
        ge::cmdstream::writeSgEndPass(*st.writer);
        st.writer->setInPass(false);
    }
}

void ge_sokol_rec_sg_commit(void) {
    auto& st = ge::cmdstream::sokol::state();
    std::lock_guard<std::mutex> lk(st.mu);
    if (st.frameActive && st.writer) {
        ge::cmdstream::writeSgCommit(*st.writer);
    }
}

} // extern "C"
