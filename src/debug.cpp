// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// ge::debug (🎯T97) — sokol_gfx implementation of the debug-render overlay.
//
// Two pipelines (line list + triangle list) share one program and one
// SG_USAGE_STREAM vertex buffer, mirroring ge::sprite's lazy-init + append
// model. Lines / filled tris carry per-vertex straight-alpha colour. Text is
// drawn through ge::Sprite (premultiplied) in pixel space, rasterised fresh
// each flush — a debug overlay isn't on the hot path, so we skip a cache and
// avoid the unbounded-growth trap of changing HUD strings.

#include <ge/debug.h>

#include "engine_overlay.h"

#include <ge/FontLoader.h>
#include <ge/ortho.h>
#include <ge/sprite.h>
#include <ge/text.h>
#include <ge/transform.h>

#include "render/GeometryPass.h"
#include "ge_debug.h"  // sokol-shdc generated; -I via Module.mk

#include <SDL3/SDL_timer.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <span>
#include <string>
#include <vector>

namespace ge::debug {
namespace {

struct DebugVertex {
    float    x, y, z;
    uint32_t abgr;
};

struct TextItem {
    la::float2  pos;
    la::float4  color;
    std::string str;
};

struct PointItem {
    la::float3 pos;     // world space; projected through worldToClip at flush
    la::float4 color;
};

struct CircleItem {
    la::float2 center;  // world space
    float      radius;  // world units
    la::float4 wire;
    la::float4 fill;
    float      quality; // max on-screen polygon↔circle gap, pt
    int        minVerts;
};

constexpr float kTextPt            = 13.0f;
constexpr float kFpsMarginPt       = 10.0f;
// Upper bound on circle() tessellation, so a pathological zoom-in on a tight
// quality can't ask for thousands of verts.
constexpr int   kMaxCircleSegments = 256;

// GPU pipelines and the monospace font are process-global
// on purpose — they live on the shared sokol device and carry no
// session-varying content.
struct GpuState {
    sg_pipeline lines  = {};
    sg_pipeline tris   = {};
    bool        ready  = false;

    bool    fontTried = false;
    bool    fontOk    = false;
    FontRef font;

    // Text as last drawn, kept while it still says the same: setting it anew
    // every frame costs milliseconds, in the frame time the HUD reports.
    Sprite              hud;
    const void*         hudOf = nullptr;  // the session it was set for
    float               hudPpt = 0.0f;
    std::uint64_t       hudAt = 0;
    std::vector<Sprite> toast;
    std::string         toastText;
    float               toastPpt = 0.0f;
    Sprite              word;  // beside the microphone's dot
    std::string         wordText;
    float               wordPpt = 0.0f;
    Sprite              rec;  // the countdown of a video being recorded
    int                 recLeft = -1;
    float               recPpt = 0.0f;
};

// Never destroyed: its sprites would be freed at exit, after the sprite
// registry they report to.
GpuState& gpu() {
    static GpuState& g = *new GpuState;
    return g;
}

// 🎯T173 Perf HUD config — per-session (🎯T174).
struct HudState {
    int                          enabled = -1;  // -1 = env not latched yet
    HudAnchor                    anchor  = HudAnchor::TopRight;
    la::float2                   offsetPt{8.0f, 8.0f};
    float                        maxWidthPt = 0.0f;
    Rect                         drawnPt{};  // where it was last drawn
    std::function<std::string()> provider;
};

bool parseBool(const char* v) {
    if (!v) return false;
    std::string s(v);
    for (auto& c : s) c = char(std::tolower((unsigned char)c));
    return s == "1" || s == "true" || s == "yes" || s == "on";
}

} // namespace

// 🎯T174 Everything session-varying: the accumulation queues, the debug-draw
// enable, and the perf HUD config. One per session, carried by the Context
// (Context::debugStateSlot()); the host binds the active session around game
// callbacks and flush(ctx, …) re-binds from its Context. Defined at
// namespace scope to complete the opaque decl in SessionHost.h / debug.h.
struct SessionState {
    bool enabled       = false;
    bool enableLatched = false;

    HudState hud;
    bool hudDrawn    = false;  // by flush, this frame
    bool everFlushed = false;

    std::vector<DebugVertex> lineVerts;
    std::vector<DebugVertex> triVerts;
    std::vector<TextItem>    texts;
    std::vector<PointItem>   points;
    std::vector<CircleItem>  circles;
};

namespace {

// The process-default session: calls made with no session in existence
// (unit tests, pre-run init) land here — which is also exactly the
// single-session direct-mode behaviour before the host binds.
std::shared_ptr<SessionState>& defaultSession() {
    static std::shared_ptr<SessionState> d = std::make_shared<SessionState>();
    return d;
}

// The bound session.
std::shared_ptr<SessionState>& currentSlot() {
    static std::shared_ptr<SessionState> cur = defaultSession();
    return cur;
}

SessionState& st() { return *currentSlot(); }

bool ensureState() {
    auto& s = gpu();
    if (s.ready) return true;
    if (!sg_isvalid()) return false;

    sg_pipeline_desc pd{};
    pd.shader = sg_make_shader(ge_debug_shader_desc(sg_query_backend()));
    pd.layout.attrs[ATTR_ge_debug_a_position].format = SG_VERTEXFORMAT_FLOAT3;
    pd.layout.attrs[ATTR_ge_debug_a_color0].format   = SG_VERTEXFORMAT_UBYTE4N;
    pd.index_type = SG_INDEXTYPE_NONE;
    pd.cull_mode  = SG_CULLMODE_NONE;
    pd.colors[0].blend = (sg_blend_state){
        .enabled          = true,
        .src_factor_rgb   = SG_BLENDFACTOR_SRC_ALPHA,
        .dst_factor_rgb   = SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA,
        .src_factor_alpha = SG_BLENDFACTOR_ONE,
        .dst_factor_alpha = SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA,
    };

    pd.primitive_type = SG_PRIMITIVETYPE_TRIANGLES;
    pd.label = "ge.debug.tris";
    s.tris = sg_make_pipeline(&pd);

    pd.primitive_type = SG_PRIMITIVETYPE_LINES;
    pd.label = "ge.debug.lines";
    s.lines = sg_make_pipeline(&pd);

    s.ready = true;
    return true;
}

void drawRun(sg_pipeline pipe, const DebugVertex* verts, int count,
             const la::float4x4& mvp) {
    const auto slice = ge::detail::stageVertices({verts, size_t(count) * sizeof(DebugVertex)});
    if (!slice.buffer.id) return;

    sg_apply_pipeline(pipe);

    sg_bindings b{};
    b.vertex_buffers[0]        = slice.buffer;
    b.vertex_buffer_offsets[0] = slice.offset;
    sg_apply_bindings(&b);

    vs_params_t vsp;
    std::memcpy(vsp.u_modelViewProj, &mvp[0][0], sizeof(vsp.u_modelViewProj));
    sg_range up{ .ptr = &vsp, .size = sizeof(vsp) };
    sg_apply_uniforms(UB_vs_params, &up);

    sg_draw(0, count, 1);
}

// Pack straight-alpha RGBA [0,1] into 0xAABBGGRR for the DebugVertex stream
// (sokol UBYTE4N reads it back as vec4(r,g,b,a) — see ge_debug.glsl).
inline uint32_t packAbgr(la::float4 c) {
    auto byte = [](float f) -> uint32_t {
        f = f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f);
        return uint32_t(f * 255.0f + 0.5f);
    };
    return byte(c.x) | (byte(c.y) << 8) | (byte(c.z) << 16) | (byte(c.w) << 24);
}

inline la::float3 v3(la::float2 p) { return {p.x, p.y, 0.0f}; }
inline la::float3 v3(la::float3 p) { return p; }

// 🎯T111 The smoothed FPS is now owned by Context (fed every frame by the host's
// per-frame refresh, overlay-independent) — read it rather than keeping a second
// EMA here, so the readout and ctx.fps() are the same value.
std::string fpsLabel(const Context& ctx) {
    const float f = ctx.fps();
    char buf[32];
    if (f > 0.0f) std::snprintf(buf, sizeof(buf), "%.0f FPS", f);
    else          std::snprintf(buf, sizeof(buf), "FPS --");
    return buf;
}

constexpr la::float4 kHudBackColor{0.0f, 0.0f, 0.0f, 0.55f};
constexpr std::uint64_t kHudEveryMs = 200;  // the HUD's figures change this often, to be read
constexpr float      kHudPadPt = 4.0f;  // backing-box padding around the text
[[maybe_unused]] constexpr float      kToastPt       = 17.0f;
constexpr float      kToastPadPt    = 8.0f;
[[maybe_unused]] constexpr float      kToastGapPt    = 4.0f;  // between lines
constexpr float      kToastEdgePt   = 4.0f;   // from the edges and from what is next to it
constexpr float      kToastLeastPt  = 40.0f;  // a line of it and its padding
constexpr float      kToastMarginPt = 62.0f;  // above the safe area's bottom, clear of buttons there

template <class V>
void meshImpl(std::span<const V> verts, std::span<const uint16_t> idx,
              la::float4 wire, la::float4 fill) {
    if (!enabled()) return;
    const bool doWire = wire.w > 0.0f;   // alpha 0 → layer absent
    const bool doFill = fill.w > 0.0f;
    if (!doWire && !doFill) return;
    if (idx.size() % 3 != 0)
        SPDLOG_WARN("ge::debug::mesh: index count {} not a multiple of 3; "
                    "tail ignored", idx.size());
    for (size_t i = 0; i + 3 <= idx.size(); i += 3) {
        const uint16_t a = idx[i], b = idx[i + 1], c = idx[i + 2];
        if (a >= verts.size() || b >= verts.size() || c >= verts.size()) continue;
        if (doFill) tri(v3(verts[a]), v3(verts[b]), v3(verts[c]), fill);
        if (doWire) {
            line(v3(verts[a]), v3(verts[b]), wire);
            line(v3(verts[b]), v3(verts[c]), wire);
            line(v3(verts[c]), v3(verts[a]), wire);
        }
    }
}

} // namespace

// ────────────────────────────────────────────────
// enable flag
// ────────────────────────────────────────────────

bool enabled() {
    auto& s = st();
    if (!s.enableLatched) {
        s.enabled       = parseBool(std::getenv("GE_DEBUG_OVERLAY"));
        s.enableLatched = true;
    }
    return s.enabled;
}

void setEnabled(bool on) {
    auto& s = st();
    s.enabled       = on;
    s.enableLatched = true;
}

// ────────────────────────────────────────────────
// accumulation
// ────────────────────────────────────────────────

void line(la::float3 a, la::float3 b, la::float4 color) {
    if (!enabled()) return;
    const uint32_t abgr = packAbgr(color);
    auto& v = st().lineVerts;
    v.push_back({a.x, a.y, a.z, abgr});
    v.push_back({b.x, b.y, b.z, abgr});
}

void line(la::float2 a, la::float2 b, la::float4 color) {
    line(v3(a), v3(b), color);
}

void tri(la::float3 a, la::float3 b, la::float3 c, la::float4 color) {
    if (!enabled()) return;
    const uint32_t abgr = packAbgr(color);
    auto& v = st().triVerts;
    v.push_back({a.x, a.y, a.z, abgr});
    v.push_back({b.x, b.y, b.z, abgr});
    v.push_back({c.x, c.y, c.z, abgr});
}

void tri(la::float2 a, la::float2 b, la::float2 c, la::float4 color) {
    tri(v3(a), v3(b), v3(c), color);
}

void mesh(std::span<const la::float2> verts, std::span<const uint16_t> idx,
          la::float4 wireColor, la::float4 fillColor) {
    meshImpl(verts, idx, wireColor, fillColor);
}
void mesh(std::span<const la::float3> verts, std::span<const uint16_t> idx,
          la::float4 wireColor, la::float4 fillColor) {
    meshImpl(verts, idx, wireColor, fillColor);
}

void box(Rect r, la::float4 wireColor, la::float4 fillColor) {
    const bool doWire = wireColor.w > 0.0f;
    const bool doFill = fillColor.w > 0.0f;
    if (!enabled() || (!doWire && !doFill)) return;
    const la::float2 c0{r.x, r.y};
    const la::float2 c1{r.x + r.w, r.y};
    const la::float2 c2{r.x + r.w, r.y + r.h};
    const la::float2 c3{r.x, r.y + r.h};
    if (doFill) {
        tri(c0, c1, c2, fillColor);
        tri(c0, c2, c3, fillColor);
    }
    if (doWire) {
        line(c0, c1, wireColor);
        line(c1, c2, wireColor);
        line(c2, c3, wireColor);
        line(c3, c0, wireColor);
    }
}

int segmentsForQuality(float radiusPt, float qualityPt, int minVerts) {
    const int lo = minVerts > 3 ? minVerts : 3;   // a polygon needs ≥ 3 verts
    if (radiusPt <= 0.0f || qualityPt <= 0.0f) return lo;
    // Balanced n-gon: with vertices ~q outside the circle and edge midpoints ~q
    // inside, the small-angle solution of the equal-deviation condition is
    // n ≈ (π/2)·√(r/q). Simple, and the clamps own the tails — sub-pixel
    // exactness there is invisible on a debug overlay.
    int n = int(std::ceil(1.57079633f * std::sqrt(radiusPt / qualityPt)));
    if (n < lo) n = lo;
    if (n > kMaxCircleSegments) n = kMaxCircleSegments;
    return n;
}

void circle(la::float2 center, float radius, la::float4 wireColor,
            la::float4 fillColor, float quality, int minVerts) {
    const bool doWire = wireColor.w > 0.0f;
    const bool doFill = fillColor.w > 0.0f;
    if (!enabled() || (!doWire && !doFill)) return;
    // Deferred, like point(): the vertex count needs the on-screen radius,
    // known only once flush() has worldToClip.
    st().circles.push_back(
        {center, radius, wireColor, fillColor, quality, minVerts});
}

void point(la::float3 pos, la::float4 color) {
    if (!enabled() || color.w <= 0.0f) return;   // alpha 0 → absent
    // Stored, not expanded here: a point is a fixed on-screen size, so the
    // disc can't be sized until flush() knows worldToClip + the surface.
    st().points.push_back({pos, color});
}

void point(la::float2 pos, la::float4 color) {
    point(v3(pos), color);
}

void text(la::float2 posPx, std::string_view str, la::float4 color) {
    if (!enabled()) return;
    st().texts.push_back({posPx, color, std::string(str)});
}

// ────────────────────────────────────────────────
// flush
// ────────────────────────────────────────────────

void clear() {
    auto& s = st();
    s.lineVerts.clear();
    s.triVerts.clear();
    s.texts.clear();
    s.points.clear();
    s.circles.clear();
}

namespace {

// Tessellate a world-space circle into the shared tri/line streams: a balanced
// n-gon whose vertex count comes from its on-screen radius (projected against
// worldToClip), so the pt quality holds at any zoom. Shared by circle() and
// point() — a point is just a tiny, fixed-on-screen-size circle. `full` is the
// surface size in pt.
void expandCircle(la::float3 center, float radius, la::float4 wire,
                  la::float4 fill, float quality, int minVerts,
                  const la::float4x4& worldToClip, Rect full) {
    const bool doWire = wire.w > 0.0f;
    const bool doFill = fill.w > 0.0f;
    if (!doWire && !doFill) return;
    // On-screen radius in pt: project the centre and a +x edge point.
    const la::float4 pc = la::mul(
        worldToClip, la::float4{center.x, center.y, center.z, 1.0f});
    const la::float4 pe = la::mul(
        worldToClip, la::float4{center.x + radius, center.y, center.z, 1.0f});
    float radiusPt = 0.0f;
    if (pc.w > 0.0f && pe.w > 0.0f) {
        const float dx = (pe.x / pe.w - pc.x / pc.w) * full.w * 0.5f;
        const float dy = (pe.y / pe.w - pc.y / pc.w) * full.h * 0.5f;
        radiusPt = std::sqrt(dx * dx + dy * dy);
    }
    const int   n     = segmentsForQuality(radiusPt, quality, minVerts);
    const float step  = 6.28318530718f / float(n);
    const float half  = step * 0.5f;                 // π/n
    const float denom = 1.0f + std::cos(half);
    // Balanced radius Rv = 2r/(1+cos(π/n)): vertices ~quality outside the
    // circle, edge midpoints ~quality inside — equal worst-case error.
    const float rv = denom > 0.0f ? radius * 2.0f / denom : radius;
    la::float3 prev{center.x + rv, center.y, center.z};   // angle 0
    for (int i = 1; i <= n; ++i) {
        const float t = float(i) * step;
        const la::float3 cur{center.x + rv * std::cos(t),
                             center.y + rv * std::sin(t), center.z};
        if (doFill) tri(center, prev, cur, fill);
        if (doWire) line(prev, cur, wire);
        prev = cur;
    }
}

} // namespace

bool hudEnabled() {
    auto& h = st().hud;
    if (h.enabled < 0) h.enabled = parseBool(std::getenv("GE_PERF_HUD")) ? 1 : 0;
    return h.enabled == 1;
}

void setHudEnabled(bool on) { st().hud.enabled = on ? 1 : 0; }

void setHudPlacement(HudAnchor anchor, la::float2 offsetPt, float maxWidthPt) {
    st().hud.anchor     = anchor;
    st().hud.offsetPt   = offsetPt;
    st().hud.maxWidthPt = maxWidthPt;
}

internal::Placed internal::placeHud(HudAnchor anchor, la::float2 offsetPt, float maxWidthPt, la::float2 textPt,
                                    const Rect& safe) {
    const bool custom = anchor == HudAnchor::Custom;
    // As much margin on the far side as on the near one.
    float room = custom ? safe.x + safe.w - offsetPt.x : safe.w - 2.0f * std::max(0.0f, offsetPt.x);
    if (maxWidthPt > 0.0f) room = std::min(room, maxWidthPt);
    room -= 2.0f * kHudPadPt;
    Placed out;
    if (room > 0.0f && textPt.x > room) out.scale = room / textPt.x;
    const la::float2 box = textPt * out.scale + la::float2{2.0f * kHudPadPt, 2.0f * kHudPadPt};
    const float right = safe.x + safe.w - box.x - offsetPt.x, bottom = safe.y + safe.h - box.y - offsetPt.y;
    const float left = safe.x + offsetPt.x, top = safe.y + offsetPt.y;
    switch (anchor) {
        case HudAnchor::TopLeft:     out.box = {left, top, box.x, box.y}; break;
        case HudAnchor::TopRight:    out.box = {right, top, box.x, box.y}; break;
        case HudAnchor::BottomLeft:  out.box = {left, bottom, box.x, box.y}; break;
        case HudAnchor::BottomRight: out.box = {right, bottom, box.x, box.y}; break;
        case HudAnchor::Custom:      out.box = {offsetPt.x, offsetPt.y, box.x, box.y}; break;
    }
    return out;
}

internal::Placed internal::placeToast(la::float2 textPt, const Rect& safe, const Rect& hud, float below) {
    float top = safe.y + kToastEdgePt, bottom = safe.y + safe.h - kToastMarginPt;
    if (below > 0.0f) bottom = std::min(bottom, below - kToastEdgePt);
    if (hud.h > 0.0f) {
        if (hud.y + hud.h * 0.5f > safe.y + safe.h * 0.5f) bottom = std::min(bottom, hud.y - kToastEdgePt);
        else top = std::max(top, hud.y + hud.h + kToastEdgePt);
    }
    // No room worth the name between them (a very low window): over the rest,
    // where it can at least be read.
    if (bottom - top < kToastLeastPt) {
        top = safe.y;
        bottom = std::max(safe.y + safe.h, top + 1.0f);
    }
    const float pad = 2.0f * kToastPadPt;
    const float roomW = std::max(1.0f, safe.w - 2.0f * kToastEdgePt - pad), roomH = std::max(1.0f, bottom - top - pad);
    Placed out;
    if (textPt.x > 0.0f && textPt.y > 0.0f) out.scale = std::min({1.0f, roomW / textPt.x, roomH / textPt.y});
    const la::float2 box = textPt * out.scale + la::float2{pad, pad};
    out.box = {safe.x + (safe.w - box.x) * 0.5f, bottom - box.y, box.x, box.y};
    return out;
}

void setHudProvider(std::function<std::string()> provider) {
    st().hud.provider = std::move(provider);
}

// 🎯T174 Bind `ctx`'s session as the target of the free-function API.
void internal::bindContext(const Context& ctx) {
    auto& slot = ctx.debugStateSlot();
    if (!slot) slot = std::make_shared<SessionState>();
    currentSlot() = slot;
}

std::string hudLabel(float dtSeconds, float fps, std::string_view extra) {
    char buf[64];
    if (dtSeconds > 0.0f)
        std::snprintf(buf, sizeof(buf), "dt %.1f ms  ", dtSeconds * 1000.0f);
    else
        std::snprintf(buf, sizeof(buf), "dt --  ");
    std::string out = buf;
    if (fps > 0.0f)
        std::snprintf(buf, sizeof(buf), "%.1f fps", fps);
    else
        std::snprintf(buf, sizeof(buf), "fps --");
    out += buf;
    if (!extra.empty()) {
        out += "  ";
        out += extra;
    }
    return out;
}

namespace {

bool ensureFont() {
    auto& g = gpu();
    if (!g.fontTried) {
        g.fontTried = true;
        try {
            g.font   = resolveFont("system:monospace");
            g.fontOk = true;
        } catch (const std::exception& e) {
            SPDLOG_WARN("ge::debug: no monospace font for text overlay: {}",
                        e.what());
        }
    }
    return g.fontOk;
}

// A translucent backing box from (x0, y0), px.
void drawBack(const la::float4x4& px, float x0, float y0, float w, float h) {
    const uint32_t bg = packAbgr(kHudBackColor);
    const float x1 = x0 + w, y1 = y0 + h;
    const DebugVertex box[6] = {
        {x0, y0, 0, bg}, {x1, y0, 0, bg}, {x1, y1, 0, bg},
        {x0, y0, 0, bg}, {x1, y1, 0, bg}, {x0, y1, 0, bg},
    };
    drawRun(gpu().tris, box, 6, px);
}

// The perf HUD strip. The font and the pipelines are ready.
void drawHud(const Context& ctx) {
    auto& h = st().hud;
    const float ppt  = ctx.pixelsPerPt();
    const Rect  full = ctx.fullRectInPts();
    const la::float4x4 px = ortho::pixelOrtho(full.w * ppt, full.h * ppt);
    auto& g = gpu();
    const std::uint64_t now = SDL_GetTicks();
    if (g.hud.isNull() || g.hudOf != &st() || g.hudPpt != ppt || now - g.hudAt >= kHudEveryMs) {
        const std::string label =
            hudLabel(ctx.frameTime(), ctx.fps(),
                     h.provider ? h.provider() : std::string{});
        g.hud = rasterizeText(label, g.font, kTextPt * ppt, kTextColor);
        g.hudOf = &st();
        g.hudPpt = ppt;
        g.hudAt = now;
    }
    const Sprite& sp = g.hud;
    if (sp.isNull()) return;
    // Wider than its room, as on a phone held upright: drawn smaller, not cut.
    const auto at = internal::placeHud(h.anchor, h.offsetPt, h.maxWidthPt,
                                       {float(sp.width) / ppt, float(sp.height) / ppt}, ctx.uiSafeRectInPts());
    h.drawnPt = at.box;
    drawBack(px, at.box.x * ppt, at.box.y * ppt, at.box.w * ppt, at.box.h * ppt);
    sp.draw(la::mul(px, frame(Rect{(at.box.x + kHudPadPt) * ppt, (at.box.y + kHudPadPt) * ppt,
                                   float(sp.width) * at.scale, float(sp.height) * at.scale})));
}

#ifndef NDEBUG
// Lines of text over a backing box, centred near the bottom of the safe area.
void drawToast(const Context& ctx, std::string_view text, float below) {
    const float ppt  = ctx.pixelsPerPt();
    const Rect  full = ctx.fullRectInPts();
    const la::float4x4 px = ortho::pixelOrtho(full.w * ppt, full.h * ppt);
    auto& g = gpu();
    if (g.toastText != text || g.toastPpt != ppt) {
        g.toast.clear();
        g.toastText = text;
        g.toastPpt = ppt;
        while (!text.empty()) {
            const auto nl = text.find('\n');
            const std::string line(text.substr(0, nl));
            text = nl == std::string_view::npos ? std::string_view{} : text.substr(nl + 1);
            Sprite sp = line.empty() ? Sprite{} : rasterizeText(line, g.font, kToastPt * ppt, kTextColor);
            if (!sp.isNull()) g.toast.push_back(std::move(sp));
        }
    }
    if (g.toast.empty()) return;
    const float gap = kToastGapPt * ppt;
    float w = 0.0f, h = float(g.toast.size() - 1) * gap;
    for (const Sprite& sp : g.toast) {
        w = std::max(w, float(sp.width));
        h += float(sp.height);
    }
    const auto at = internal::placeToast({w / ppt, h / ppt}, ctx.uiSafeRectInPts(),
                                         hudEnabled() ? st().hud.drawnPt : Rect{}, below);
    drawBack(px, at.box.x * ppt, at.box.y * ppt, at.box.w * ppt, at.box.h * ppt);
    float y = (at.box.y + kToastPadPt) * ppt;
    for (const Sprite& sp : g.toast) {
        const float lw = float(sp.width) * at.scale, lh = float(sp.height) * at.scale;
        sp.draw(la::mul(px, frame(Rect{(at.box.x + at.box.w * 0.5f) * ppt - lw * 0.5f, y, lw, lh})));
        y += lh + gap * at.scale;
    }
}

// A filled disc with a one-pixel soft edge: the pass may have no MSAA.
void drawDisc(const la::float4x4& px, la::float2 c, float r, Color color) {
    constexpr int kSides = 32;
    Color clear = color;
    clear.w = 0.0f;
    const uint32_t in = packAbgr(color), out = packAbgr(clear);
    DebugVertex v[kSides * 9];
    int n = 0;
    la::float2 d0{1.0f, 0.0f};
    for (int i = 1; i <= kSides; ++i) {
        const float t = 6.28318530718f * float(i) / float(kSides);
        const la::float2 d1{std::cos(t), std::sin(t)};
        const la::float2 a = c + d0 * (r - 0.5f), b = c + d1 * (r - 0.5f);
        const la::float2 e = c + d0 * (r + 0.5f), f = c + d1 * (r + 0.5f);
        for (const DebugVertex& x : {DebugVertex{c.x, c.y, 0, in}, {a.x, a.y, 0, in}, {b.x, b.y, 0, in},
                                     {a.x, a.y, 0, in}, {e.x, e.y, 0, out}, {f.x, f.y, 0, out},
                                     {a.x, a.y, 0, in}, {f.x, f.y, 0, out}, {b.x, b.y, 0, in}})
            v[n++] = x;
        d0 = d1;
    }
    drawRun(gpu().tris, v, n, px);
}

// The microphone's dot, and for a moment after a change the word for it.
void drawMicDot(const Context& ctx, const commentary::Status& mic, const commentary::DotLook& look,
                const SessionHostConfig::MicDot& at) {
    const float ppt  = ctx.pixelsPerPt();
    const Rect  full = ctx.fullRectInPts();
    const la::float4x4 px = ortho::pixelOrtho(full.w * ppt, full.h * ppt);
    Rect safe = ctx.uiSafeRectInPts();
    if (safe.empty()) safe = full;
    auto& g = gpu();
    la::float2 wordPt{0.0f, 0.0f};
    if (look.word && ensureFont()) {
        std::string word = commentary::dotWord(mic);
        if (g.wordText != word || g.wordPpt != ppt) {
            g.word = word.empty() ? Sprite{} : rasterizeText(word, g.font, kTextPt * ppt, kTextColor);
            g.wordText = std::move(word);
            g.wordPpt = ppt;
        }
        if (!g.word.isNull()) wordPt = la::float2{float(g.word.width), float(g.word.height)} / ppt;
    }
    const auto p = commentary::placeDot(at, safe, look.diameterPt, wordPt, kHudPadPt);
    const la::float2 c = p.center * ppt;
    const float r = look.diameterPt * 0.5f * ppt;
    const Color dark{0.05f, 0.08f, 0.1f, 1.0f};
    // A thin dark rim, so it reads on a red or a white game too.
    drawDisc(px, c, r + commentary::kDotRimPt * ppt, {dark.x, dark.y, dark.z, 0.45f});
    drawDisc(px, c, r, look.color);
    if (look.ring) drawDisc(px, c, r - 2.0f * ppt, look.middle);
    if (p.word.w <= 0.0f) return;
    drawBack(px, p.word.x * ppt, p.word.y * ppt, p.word.w * ppt, p.word.h * ppt);
    g.word.draw(la::mul(px, frame(Rect{(p.word.x + kHudPadPt) * ppt, (p.word.y + kHudPadPt) * ppt,
                                       float(g.word.width) * p.wordScale, float(g.word.height) * p.wordScale})));
}

// The mark of a video being recorded: a red disc and the seconds left, at the
// top of the safe area, where it is seen without covering the play.
void drawRec(const Context& ctx, int left) {
    constexpr float kDiscPt = 10.0f, kGapPt = 6.0f, kTopPt = 6.0f;
    const float ppt  = ctx.pixelsPerPt();
    const Rect  full = ctx.fullRectInPts();
    const la::float4x4 px = ortho::pixelOrtho(full.w * ppt, full.h * ppt);
    Rect safe = ctx.uiSafeRectInPts();
    if (safe.empty()) safe = full;
    auto& g = gpu();
    la::float2 textPt{0.0f, 0.0f};
    if (ensureFont()) {
        if (g.recLeft != left || g.recPpt != ppt) {
            char label[16];
            std::snprintf(label, sizeof label, "REC %d:%02d", left / 60, left % 60);
            g.rec = rasterizeText(label, g.font, kTextPt * ppt, kTextColor);
            g.recLeft = left;
            g.recPpt = ppt;
        }
        if (!g.rec.isNull()) textPt = la::float2{float(g.rec.width), float(g.rec.height)} / ppt;
    }
    const float innerH = std::max(kDiscPt, textPt.y);
    const float w = kDiscPt + (textPt.x > 0.0f ? kGapPt + textPt.x : 0.0f) + 2.0f * kHudPadPt;
    const float h = innerH + 2.0f * kHudPadPt;
    const float x = safe.x + (safe.w - w) * 0.5f, y = safe.y + kTopPt;
    drawBack(px, x * ppt, y * ppt, w * ppt, h * ppt);
    drawDisc(px, la::float2{x + kHudPadPt + kDiscPt * 0.5f, y + h * 0.5f} * ppt, kDiscPt * 0.5f * ppt,
             {0.92f, 0.12f, 0.12f, 1.0f});
    if (g.rec.isNull()) return;
    g.rec.draw(la::mul(px, frame(Rect{(x + kHudPadPt + kDiscPt + kGapPt) * ppt, (y + (h - textPt.y) * 0.5f) * ppt,
                                      float(g.rec.width), float(g.rec.height)})));
}

void drawEngineLayer(const Context& ctx, const detail::EngineOverlay& o) {
    auto& s = st();
    const bool hud = hudEnabled() && !s.hudDrawn;
    s.hudDrawn = false;
    const commentary::DotLook dot = commentary::dotLook(o.mic);
    const bool text = hud || !o.toast.empty();
    if ((!text && dot.diameterPt <= 0.0f && o.flash <= 0.0f && o.recLeft < 0) || !ensureState()) return;
    const Rect full = ctx.fullRectInPts();
    const float ppt = ctx.pixelsPerPt();
    // The game may have left either set for a part of the screen.
    const int w = int(full.w * ppt + 0.5f), h = int(full.h * ppt + 0.5f);
    sg_apply_viewport(0, 0, w, h, true);
    sg_apply_scissor_rect(0, 0, w, h, true);
    if (text && ensureFont()) {
        if (hud) drawHud(ctx);
        if (!o.toast.empty()) drawToast(ctx, o.toast, o.toastBelow);
    }
    if (dot.diameterPt > 0.0f) drawMicDot(ctx, o.mic, dot, o.micDot);
    if (o.recLeft >= 0) drawRec(ctx, o.recLeft);
    if (o.flash > 0.0f) {
        const uint32_t white = packAbgr({1.0f, 1.0f, 1.0f, o.flash});
        // One triangle over the whole surface, in clip space.
        const DebugVertex v[3] = {{-1, -1, 0, white}, {3, -1, 0, white}, {-1, 3, 0, white}};
        drawRun(gpu().tris, v, 3, la::float4x4(linalg::identity));
    }
}
#endif

} // namespace

bool internal::everFlushed() { return st().everFlushed; }

void flush(const Context& ctx, const la::float4x4& worldToClip) {
    // 🎯T174 flush targets its Context's session — re-bind so the free
    // functions and this draw agree even if the host missed a bind.
    internal::bindContext(ctx);
    auto& s = st();
    auto& g = gpu();
    s.everFlushed = true;
    const bool showHud = hudEnabled();
    // Legacy bare FPS readout: overlay on, HUD not claiming the corner.
    const bool showFps = enabled() && !showHud;
    const std::string fps = showFps ? fpsLabel(ctx) : std::string{};
    if (s.lineVerts.empty() && s.triVerts.empty() && s.texts.empty() &&
        s.points.empty() && s.circles.empty() && !showFps && !showHud)
        return;
    if (!ensureState()) { clear(); return; }

    // Circles and points both tessellate into the world-space tri/line streams
    // (a point is just a tiny fixed-on-screen-size circle), so they must run
    // before the streams are drawn below.
    if (!s.circles.empty() || !s.points.empty()) {
        const Rect full = ctx.fullRectInPts();
        for (const auto& c : s.circles)
            expandCircle({c.center.x, c.center.y, 0.0f}, c.radius, c.wire,
                         c.fill, c.quality, c.minVerts, worldToClip, full);
        // A point projects to a fixed kPointSizePt pt on screen: find the world
        // radius that does so (pt-per-world ≈ a projected unit-x offset), then
        // run it through the same tessellator — fill only, ≥8-gon so it reads
        // round even tiny.
        for (const auto& p : s.points) {
            const la::float4 pc = la::mul(
                worldToClip, la::float4{p.pos.x, p.pos.y, p.pos.z, 1.0f});
            const la::float4 pe = la::mul(
                worldToClip, la::float4{p.pos.x + 1.0f, p.pos.y, p.pos.z, 1.0f});
            if (pc.w <= 0.0f || pe.w <= 0.0f) continue;
            const float sx = (pe.x / pe.w - pc.x / pc.w) * full.w * 0.5f;
            const float sy = (pe.y / pe.w - pc.y / pc.w) * full.h * 0.5f;
            const float scale = std::sqrt(sx * sx + sy * sy);  // pt per world unit
            if (scale <= 0.0f) continue;
            expandCircle(p.pos, (kPointSizePt * 0.5f) / scale, /*wire=*/{},
                         p.color, kCircleQualityPt, /*minVerts=*/8,
                         worldToClip, full);
        }
    }

    if (!s.triVerts.empty())
        drawRun(g.tris, s.triVerts.data(), int(s.triVerts.size()), worldToClip);
    if (!s.lineVerts.empty())
        drawRun(g.lines, s.lineVerts.data(), int(s.lineVerts.size()), worldToClip);

    if (!s.texts.empty() || showFps || showHud) {
        ensureFont();
        if (g.fontOk) {
            const float ppt  = ctx.pixelsPerPt();
            const Rect  full = ctx.fullRectInPts();
            const la::float4x4 px = ortho::pixelOrtho(full.w * ppt, full.h * ppt);
            const float sizePx = kTextPt * ppt;
            auto drawText = [&](la::float2 pos, const std::string& str, la::float4 color) {
                Sprite sp = rasterizeText(str, g.font, sizePx, color);
                if (sp.isNull()) return;
                const Rect rect{pos.x, pos.y, float(sp.width), float(sp.height)};
                sp.draw(la::mul(px, frame(rect)));
                // 🎯T135 sp frees its sg_image + sg_view here at scope end.
            };
            for (const auto& t : s.texts) {
                drawText(t.pos, t.str, t.color);
            }
            if (showFps) {
                Sprite sp = rasterizeText(fps, g.font, sizePx, kTextColor);
                if (!sp.isNull()) {
                    const float margin = kFpsMarginPt * ppt;
                    const float surfaceW = full.w * ppt;
                    float x = surfaceW - float(sp.width) - margin;
                    if (x < margin) x = margin;
                    const Rect rect{x, margin, float(sp.width), float(sp.height)};
                    sp.draw(la::mul(px, frame(rect)));
                    // 🎯T135 sp frees its sg_image + sg_view here at scope end.
                }
            }

            // 🎯T173 perf HUD strip: dt/fps + game-supplied segments over a
            // translucent backing box, at the imperative placement (which
            // the game may have re-set this very frame).
            if (showHud) {
                drawHud(ctx);
                s.hudDrawn = true;
            }
        }
    }

    clear();
}

// ────────────────────────────────────────────────
// test introspection
// ────────────────────────────────────────────────

namespace testing {
int lineVertexCount() { return int(st().lineVerts.size()); }
int triVertexCount()  { return int(st().triVerts.size()); }
int textItemCount()   { return int(st().texts.size()); }
int pointItemCount()  { return int(st().points.size()); }
int circleItemCount() { return int(st().circles.size()); }
// 🎯T174 Bound session's HUD provider output ("" if none).
std::string hudProviderText() {
    auto& p = st().hud.provider;
    return p ? p() : std::string{};
}
// 🎯T174 Re-bind the process-default session (test hygiene).
void bindProcessDefault() { currentSlot() = defaultSession(); }
} // namespace testing

} // namespace ge::debug

#ifndef NDEBUG
void ge::detail::drawEngineOverlay(const Context& ctx, const EngineOverlay& o) {
    debug::internal::bindContext(ctx);
    debug::drawEngineLayer(ctx, o);
}
#endif
