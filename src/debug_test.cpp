// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// CPU-side tests for the ge::debug overlay (🎯T97). These exercise the
// enable flag and primitive accumulation only — flush() needs a live sokol
// context, so it's covered by the tiltbuggy demo + device smoke, not here.

#include <doctest.h>
#include <ge/debug.h>

#include <cstdint>

using ge::la::float2;
using ge::la::float3;

namespace {

// Put the layer in a known state: enabled/disabled with empty queues. The
// debug state is a process-global singleton, so each case must reset it.
void reset(bool on) {
    ge::debug::setEnabled(on);
    ge::debug::clear();
}

} // namespace

TEST_CASE("ge::debug accumulation is a no-op while disabled") {
    reset(false);
    ge::debug::line(float2{0, 0}, float2{1, 1});
    ge::debug::tri(float2{0, 0}, float2{1, 0}, float2{0, 1});
    ge::debug::text({4, 4}, "hidden");
    CHECK(ge::debug::testing::lineVertexCount() == 0);
    CHECK(ge::debug::testing::triVertexCount() == 0);
    CHECK(ge::debug::testing::textItemCount() == 0);
}

TEST_CASE("ge::debug line + tri accumulate vertices when enabled") {
    reset(true);
    ge::debug::line(float2{0, 0}, float2{1, 1});
    CHECK(ge::debug::testing::lineVertexCount() == 2);
    ge::debug::tri(float3{0, 0, 0}, float3{1, 0, 0}, float3{0, 1, 0});
    CHECK(ge::debug::testing::triVertexCount() == 3);
    ge::debug::text({4, 4}, "fps: 60");
    CHECK(ge::debug::testing::textItemCount() == 1);
    ge::debug::clear();
    CHECK(ge::debug::testing::lineVertexCount() == 0);
    CHECK(ge::debug::testing::triVertexCount() == 0);
    CHECK(ge::debug::testing::textItemCount() == 0);
}

TEST_CASE("ge::debug::mesh wireframe (default) derives 3 edges (6 verts) per triangle") {
    reset(true);
    const float2   verts[] = {{0, 0}, {1, 0}, {0, 1}, {1, 1}};
    const uint16_t idx[]   = {0, 1, 2, 1, 3, 2};  // two triangles
    ge::debug::mesh(verts, idx);                  // default: magenta wire, fill absent
    CHECK(ge::debug::testing::lineVertexCount() == 12);  // 2 tris * 3 edges * 2
    CHECK(ge::debug::testing::triVertexCount()  == 0);   // no fill by default
}

TEST_CASE("ge::debug::mesh fill-only (wire absent) emits 3 verts per triangle") {
    reset(true);
    const float3   verts[] = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
    const uint16_t idx[]   = {0, 1, 2};
    // wireColor alpha 0 → wire layer skipped; fillColor present → fill only.
    ge::debug::mesh(verts, idx, /*wireColor=*/{}, /*fillColor=*/{1.0f, 0.0f, 1.0f, 0.25f});
    CHECK(ge::debug::testing::triVertexCount()  == 3);
    CHECK(ge::debug::testing::lineVertexCount() == 0);
}

TEST_CASE("ge::debug::mesh draws both fill and wireframe when both colours present") {
    reset(true);
    const float2   verts[] = {{0, 0}, {1, 0}, {0, 1}};
    const uint16_t idx[]   = {0, 1, 2};
    ge::debug::mesh(verts, idx, ge::debug::kWireColor, ge::debug::kFillColor);
    CHECK(ge::debug::testing::triVertexCount()  == 3);  // one filled triangle
    CHECK(ge::debug::testing::lineVertexCount() == 6);  // three edges
}

TEST_CASE("ge::debug::box outlines four edges, fills two triangles") {
    reset(true);
    ge::debug::box(ge::Rect{0, 0, 2, 1});  // wire only (default)
    CHECK(ge::debug::testing::lineVertexCount() == 8);  // 4 edges * 2
    CHECK(ge::debug::testing::triVertexCount()  == 0);

    reset(true);
    ge::debug::box(ge::Rect{0, 0, 2, 1}, /*wireColor=*/{}, ge::debug::kFillColor);
    CHECK(ge::debug::testing::triVertexCount()  == 6);  // 2 tris * 3
    CHECK(ge::debug::testing::lineVertexCount() == 0);
}

TEST_CASE("ge::debug::circle defers tessellation to flush (queues a CircleItem)") {
    reset(true);
    ge::debug::circle({0.0f, 0.0f}, 1.0f);
    CHECK(ge::debug::testing::circleItemCount() == 1);
    // No verts yet — the polygon is built at flush from the on-screen radius,
    // so its vertex count honours the pt quality at the current zoom.
    CHECK(ge::debug::testing::lineVertexCount() == 0);
    CHECK(ge::debug::testing::triVertexCount()  == 0);

    ge::debug::circle({1.0f, 1.0f}, 2.0f, /*wire=*/{}, ge::debug::kFillColor);
    CHECK(ge::debug::testing::circleItemCount() == 2);

    // Both layers absent (alpha 0) → not queued, like the other shapes.
    ge::debug::circle({0, 0}, 1.0f, /*wire=*/{}, /*fill=*/{});
    CHECK(ge::debug::testing::circleItemCount() == 2);
}

TEST_CASE("ge::debug::circle is a no-op while disabled") {
    reset(false);
    ge::debug::circle({0, 0}, 1.0f);
    CHECK(ge::debug::testing::circleItemCount() == 0);
}

TEST_CASE("ge::debug::segmentsForQuality ~ (pi/2)*sqrt(radius/quality), with floors + cap") {
    using ge::debug::segmentsForQuality;
    // Monotonic: bigger on-screen radius, or finer quality, → more vertices.
    CHECK(segmentsForQuality(100.0f, 2.0f, 0) > segmentsForQuality(25.0f, 2.0f, 0));
    CHECK(segmentsForQuality(100.0f, 1.0f, 0) > segmentsForQuality(100.0f, 4.0f, 0));
    // (pi/2)*sqrt(100/2) ~ 11.1 -> 12.
    CHECK(segmentsForQuality(100.0f, 2.0f, 0) == 12);
    // Hard floor of 3 when the circle is at/under tolerance (radius <= quality).
    CHECK(segmentsForQuality(1.0f, 2.0f, 0) == 3);
    CHECK(segmentsForQuality(0.0f, 2.0f, 0) == 3);
    // minVerts raises the floor; degenerate quality floors rather than NaNs.
    CHECK(segmentsForQuality(1.0f, 2.0f, 16) == 16);
    CHECK(segmentsForQuality(100.0f, 0.0f, 8) == 8);
    // Capped, so a pathological zoom-in can't explode the vertex count.
    CHECK(segmentsForQuality(1.0e9f, 0.001f, 0) == 256);
}

TEST_CASE("ge::debug::point queues a marker; the quad is built at flush") {
    reset(true);
    ge::debug::point(float2{1.0f, 2.0f});
    CHECK(ge::debug::testing::pointItemCount() == 1);
    // Nothing in the tri/line streams yet — a point is a fixed on-screen size,
    // so its quad can't be built until flush() knows worldToClip + the surface.
    CHECK(ge::debug::testing::triVertexCount()  == 0);
    CHECK(ge::debug::testing::lineVertexCount() == 0);

    ge::debug::point(float3{0.0f, 0.0f, 5.0f});  // 3D overload also queues one
    CHECK(ge::debug::testing::pointItemCount() == 2);

    // alpha 0 is absent, like the other shapes' skipped layers.
    ge::debug::point(float2{9.0f, 9.0f}, /*color=*/{1, 0, 1, 0});
    CHECK(ge::debug::testing::pointItemCount() == 2);
}

TEST_CASE("ge::debug::point is a no-op while disabled") {
    reset(false);
    ge::debug::point(float2{1.0f, 2.0f});
    CHECK(ge::debug::testing::pointItemCount() == 0);
}

TEST_CASE("ge::debug::mesh ignores a degenerate tail and out-of-range indices") {
    reset(true);
    const float2 verts[] = {{0, 0}, {1, 0}, {0, 1}};

    const uint16_t withTail[] = {0, 1, 2, 9};  // one triangle + a 1-index tail
    ge::debug::mesh(verts, withTail);
    CHECK(ge::debug::testing::lineVertexCount() == 6);  // only the valid triangle

    reset(true);
    const uint16_t oob[] = {0, 1, 99};  // index past verts.size() → whole tri skipped
    ge::debug::mesh(verts, oob);
    CHECK(ge::debug::testing::lineVertexCount() == 0);
}

TEST_CASE("ge::debug::setEnabled toggles accumulation at runtime") {
    reset(true);
    ge::debug::line(float2{0, 0}, float2{1, 1});
    CHECK(ge::debug::testing::lineVertexCount() == 2);
    ge::debug::setEnabled(false);
    ge::debug::line(float2{0, 0}, float2{1, 1});
    CHECK(ge::debug::testing::lineVertexCount() == 2);  // unchanged while off
}

// ── 🎯T173 perf HUD strip ────────────────────────────────────────────

TEST_CASE("ge::debug::hudLabel composes dt/fps and optional extra") {
    // Normal readings: dt in ms (1 decimal), fps (1 decimal).
    CHECK(ge::debug::hudLabel(1.0f / 60.0f, 60.0f, "") == "dt 16.7 ms  60.0 fps");
    CHECK(ge::debug::hudLabel(0.008f, 125.0f, "") == "dt 8.0 ms  125.0 fps");

    // Extra segments append after two spaces; empty extra appends nothing.
    CHECK(ge::debug::hudLabel(0.010f, 100.0f, "zoom 1.25  mag on") ==
          "dt 10.0 ms  100.0 fps  zoom 1.25  mag on");

    // Invalid readings render as "--" (first frames, headless).
    CHECK(ge::debug::hudLabel(0.0f, 0.0f, "") == "dt --  fps --");
    CHECK(ge::debug::hudLabel(-1.0f, -5.0f, "x") == "dt --  fps --  x");
}

TEST_CASE("ge::debug HUD enable is independent and imperative") {
    // setHudEnabled overrides whatever the env latch said, both ways.
    ge::debug::setHudEnabled(true);
    CHECK(ge::debug::hudEnabled());
    ge::debug::setHudEnabled(false);
    CHECK(!ge::debug::hudEnabled());

    // Placement + provider setters are cheap stores — callable any time,
    // any number of times (per-frame repositioning is the contract).
    ge::debug::setHudPlacement(ge::debug::HudAnchor::TopLeft, {8, 8});
    ge::debug::setHudPlacement(ge::debug::HudAnchor::Custom, {123, 456});
    ge::debug::setHudProvider([] { return std::string("seg"); });
    ge::debug::setHudProvider({});  // clear
}

// Phones held both ways, a small one, a tablet, a cutout at the left and a
// gesture bar below, and a window too low for anything.
TEST_CASE("ge::debug overlay: the strip and the message fit, and keep clear of each other") {
    namespace in = ge::debug::internal;
    using ge::Rect;
    using ge::debug::HudAnchor;
    const auto inside = [](const Rect& a, const Rect& b) {
        return a.x >= b.x - 0.01f && a.y >= b.y - 0.01f && a.x + a.w <= b.x + b.w + 0.01f &&
               a.y + a.h <= b.y + b.h + 0.01f;
    };
    const auto apart = [](const Rect& a, const Rect& b) {
        return a.x + a.w <= b.x || b.x + b.w <= a.x || a.y + a.h <= b.y || b.y + b.h <= a.y;
    };
    for (const Rect safe : {Rect{0, 0, 800, 360}, Rect{0, 0, 360, 800}, Rect{0, 0, 667, 320}, Rect{0, 0, 1280, 800},
                            Rect{44, 0, 756, 336}, Rect{0, 40, 360, 720}}) {
        for (const HudAnchor a : {HudAnchor::TopLeft, HudAnchor::TopRight, HudAnchor::BottomLeft, HudAnchor::BottomRight}) {
            for (const float most : {0.0f, 300.0f}) {
                const auto hud = in::placeHud(a, {8, 12}, most, {500, 16}, safe);
                CHECK(inside(hud.box, safe));
                if (most > 0.0f) CHECK(hud.box.w <= most + 0.01f);
                // A line, five of them, and a list nobody should write.
                for (const float2 text : {float2{200, 21}, float2{600, 121}, float2{449, 900}}) {
                    for (const float caption : {0.0f, safe.y + safe.h - 90.0f}) {
                        const auto toast = in::placeToast(text, safe, hud.box, caption);
                        CHECK(inside(toast.box, safe));
                        CHECK(apart(toast.box, hud.box));
                        if (caption > 0.0f) CHECK(toast.box.y + toast.box.h <= caption);
                        CHECK(toast.scale > 0.0f);
                        CHECK(toast.scale <= 1.0f);
                    }
                }
            }
        }
    }
    // With room for it a line is its own size, above a phone's bottom buttons.
    const auto line = in::placeToast({200, 21}, {0, 0, 800, 360}, {}, 0);
    CHECK(line.scale == 1.0f);
    CHECK(line.box.y + line.box.h <= 360 - 56);
    CHECK(inside(in::placeToast({200, 21}, {0, 0, 300, 50}, {}, 0).box, {0, 0, 300, 50}));
}

// ── 🎯T174 per-session scoping ───────────────────────────────────────

TEST_CASE("🎯T174: debug queues and HUD config are per-session") {
    using ge::Context;
    using ge::DeviceClass;
    namespace dbg = ge::debug;

    Context a(640, 480, DeviceClass::Desktop, ":memory:", "");
    Context b(640, 480, DeviceClass::Desktop, ":memory:", "");

    // Session A: overlay on, one line queued, provider "session-A".
    dbg::internal::bindContext(a);
    dbg::setEnabled(true);
    dbg::clear();
    dbg::line(float2{0, 0}, float2{1, 1});
    dbg::setHudProvider([] { return std::string("session-A"); });
    dbg::setHudPlacement(dbg::HudAnchor::TopLeft, {1, 1});
    CHECK(dbg::testing::lineVertexCount() == 2);
    CHECK(dbg::testing::hudProviderText() == "session-A");

    // Session B: its own overlay flag, its own queues, its own provider.
    dbg::internal::bindContext(b);
    CHECK(dbg::testing::lineVertexCount() == 0);   // B's queues are empty
    CHECK(dbg::testing::hudProviderText() == "");  // B has no provider yet
    dbg::setEnabled(true);
    dbg::line(float2{0, 0}, float2{1, 0});
    dbg::line(float2{0, 0}, float2{0, 1});
    dbg::setHudProvider([] { return std::string("session-B"); });
    CHECK(dbg::testing::lineVertexCount() == 4);
    CHECK(dbg::testing::hudProviderText() == "session-B");

    // Re-binding A restores A's content untouched — two sessions with
    // distinct HUD providers each render their own strip.
    dbg::internal::bindContext(a);
    CHECK(dbg::testing::lineVertexCount() == 2);
    CHECK(dbg::testing::hudProviderText() == "session-A");

    // A's clear() must not clear B.
    dbg::clear();
    CHECK(dbg::testing::lineVertexCount() == 0);
    dbg::internal::bindContext(b);
    CHECK(dbg::testing::lineVertexCount() == 4);

    // Restore the process-default session for the other test cases.
    dbg::testing::bindProcessDefault();
    reset(true);
}

TEST_CASE("🎯T174: binding the same Context twice reuses its state") {
    using ge::Context;
    using ge::DeviceClass;
    namespace dbg = ge::debug;

    Context a(640, 480, DeviceClass::Desktop, ":memory:", "");
    dbg::internal::bindContext(a);
    dbg::setEnabled(true);
    dbg::clear();
    dbg::line(float2{0, 0}, float2{1, 1});
    Context aCopy = a;  // shared M — same session
    dbg::internal::bindContext(aCopy);
    CHECK(dbg::testing::lineVertexCount() == 2);
    dbg::testing::bindProcessDefault();
    reset(true);
}
