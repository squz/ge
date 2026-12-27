// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T231 Rotated presentation: the conversions between the physical surface
// and the frame the app draws, the decision to rotate, and the gravity side
// picker. Sizes are real screens: the Pixel Fold's inner screen (2208×1840),
// the Galaxy Z TriFold unfolded (2160×1584) and the iPhone Duo's inner
// screen (2853×2007 held landscape).

#include <doctest.h>
#include <ge/AccelScreen.h>
#include <ge/SessionHost.h>

#include "render/PresentRotation.h"

#include <vector>

using ge::Context;
using ge::DeviceClass;
using ge::Fold;
using ge::FoldState;
using ge::LayoutChange;
using ge::PresentRotation;
using ge::Rect;
using ge::SafeAreaInsets;
namespace la = ge::la;
namespace d = ge::detail;

namespace {
constexpr PresentRotation kRotations[] = {PresentRotation::None, PresentRotation::BottomRight,
                                          PresentRotation::BottomLeft};
bool near(la::float2 a, la::float2 b) {
    return std::fabs(a.x - b.x) < 1e-4f && std::fabs(a.y - b.y) < 1e-4f;
}
}  // namespace

TEST_CASE("a near-square screen stays unrotated; a long one against the lock rotates") {
    // Portrait lock, landscape surfaces, at the default 1.25.
    CHECK_FALSE(d::shouldRotate(true, 2208, 1840, 1.25f));  // Pixel Fold, 1.20
    CHECK(d::shouldRotate(true, 2160, 1584, 1.25f));        // TriFold, 1.36
    CHECK(d::shouldRotate(true, 2853, 2007, 1.25f));        // iPhone Duo, 1.42
    // A surface already in the lock's aspect never rotates.
    CHECK_FALSE(d::shouldRotate(true, 1584, 2160, 1.25f));
    CHECK_FALSE(d::shouldRotate(true, 1000, 1000, 1.0f));
    // A landscape lock on a portrait surface.
    CHECK(d::shouldRotate(false, 2007, 2853, 1.25f));
    // 1.0 rotates on anything against the lock; nonsense minima act as 1.0.
    CHECK(d::shouldRotate(true, 2208, 1840, 1.0f));
    CHECK(d::shouldRotate(true, 2208, 1840, 0.0f));
    CHECK_FALSE(d::shouldRotate(true, 0, 0, 1.0f));
}

TEST_CASE("the frame is the surface turned: its bottom lies on the named edge") {
    const float W = 2160, H = 1584;  // landscape surface
    int fw = 0, fh = 0;
    d::frameSize(PresentRotation::BottomRight, int(W), int(H), fw, fh);
    CHECK(fw == 1584);
    CHECK(fh == 2160);

    // BottomRight: the frame's bottom edge (y = fh) is the surface's right
    // edge (x = W); its top-left corner is the surface's bottom-left.
    CHECK(near(d::frameToSurfacePoint(PresentRotation::BottomRight, {0, 0}, W, H), {0, H}));
    CHECK(near(d::frameToSurfacePoint(PresentRotation::BottomRight, {0, float(fh)}, W, H), {W, H}));
    CHECK(near(d::frameToSurfacePoint(PresentRotation::BottomRight, {float(fw), float(fh)}, W, H), {W, 0}));
    // BottomLeft: the frame's bottom on the surface's left edge.
    CHECK(near(d::frameToSurfacePoint(PresentRotation::BottomLeft, {0, 0}, W, H), {W, 0}));
    CHECK(near(d::frameToSurfacePoint(PresentRotation::BottomLeft, {0, float(fh)}, W, H), {0, 0}));

    // Point maps are inverses; deltas are the points' differences.
    for (PresentRotation r : kRotations) {
        const la::float2 a{123, 456}, b{700, 50};
        CHECK(near(d::surfaceToFramePoint(r, d::frameToSurfacePoint(r, a, W, H), W, H), a));
        const la::float2 fa = d::surfaceToFramePoint(r, a, W, H);
        const la::float2 fb = d::surfaceToFramePoint(r, b, W, H);
        CHECK(near(d::surfaceToFrameDelta(r, b - a), fb - fa));
    }
}

TEST_CASE("sensor vectors: a device turned until the frame is upright reads up the frame") {
    // Surface landscape, held so its right edge points down: the
    // accelerometer (pointing up) reads -x in the surface's screen frame.
    float g[3] = {-9.8f, 0.0f, 0.0f};
    d::surfaceToFrameSensor(PresentRotation::BottomRight, g);
    CHECK(g[0] == doctest::Approx(0.0f));
    CHECK(g[1] == doctest::Approx(9.8f));
    // Left edge down: +x; BottomLeft makes it upright.
    float h[3] = {9.8f, 0.0f, 1.0f};
    d::surfaceToFrameSensor(PresentRotation::BottomLeft, h);
    CHECK(h[0] == doctest::Approx(0.0f));
    CHECK(h[1] == doctest::Approx(9.8f));
    CHECK(h[2] == doctest::Approx(1.0f));  // out of the screen: unchanged

    // Code that frames raw device data itself, by the orientation the SDL
    // wrapper reports, gets the same vector.
    const SDL_DisplayOrientation all[] = {SDL_ORIENTATION_PORTRAIT, SDL_ORIENTATION_LANDSCAPE,
                                          SDL_ORIENTATION_PORTRAIT_FLIPPED,
                                          SDL_ORIENTATION_LANDSCAPE_FLIPPED};
    for (SDL_DisplayOrientation o : all) {
        for (PresentRotation r : kRotations) {
            float twoStep[3] = {1.0f, 2.0f, 3.0f};
            ge::rotateAccelToScreen(o, twoStep);
            d::surfaceToFrameSensor(r, twoStep);
            float composed[3] = {1.0f, 2.0f, 3.0f};
            ge::rotateAccelToScreen(d::composeOrientation(o, r), composed);
            CHECK(composed[0] == doctest::Approx(twoStep[0]));
            CHECK(composed[1] == doctest::Approx(twoStep[1]));
        }
    }
    // A landscape surface whose right edge is down is a portrait frame.
    CHECK(d::composeOrientation(SDL_ORIENTATION_LANDSCAPE, PresentRotation::BottomRight) ==
          SDL_ORIENTATION_PORTRAIT);
    CHECK(d::composeOrientation(SDL_ORIENTATION_UNKNOWN, PresentRotation::BottomLeft) ==
          SDL_ORIENTATION_UNKNOWN);
}

TEST_CASE("insets, rects and the crease follow the frame") {
    // A camera cutout on the surface's left edge is the frame's top under
    // BottomRight, its bottom under BottomLeft.
    const SafeAreaInsets s{.y0 = 10, .y1 = 20, .x0 = 40, .x1 = 0};
    const SafeAreaInsets br = d::surfaceToFrameInsets(PresentRotation::BottomRight, s);
    CHECK(br.y0 == 40);
    CHECK(br.y1 == 0);
    CHECK(br.x0 == 20);  // surface bottom
    CHECK(br.x1 == 10);  // surface top
    const SafeAreaInsets bl = d::surfaceToFrameInsets(PresentRotation::BottomLeft, s);
    CHECK(bl.y0 == 0);
    CHECK(bl.y1 == 40);
    CHECK(bl.x0 == 10);
    CHECK(bl.x1 == 20);

    // Rects round-trip and keep positive size.
    const Rect r{100, 50, 300, 200};
    for (PresentRotation p : kRotations) {
        const Rect f = d::surfaceToFrameRect(p, r, 1000, 800);
        CHECK(f.w > 0);
        CHECK(f.h > 0);
        CHECK(d::frameToSurfaceRect(p, f, 1000, 800) == r);
    }

    // A vertical crease across a landscape surface is horizontal in the
    // rotated frame, at the same distance from the frame's top as it is
    // from the surface's left.
    Fold fold;
    fold.state = FoldState::Flat;
    fold.vertical = true;
    fold.boundsInPts = {420, 0, 0, 700};
    const Fold f = d::surfaceToFrameFold(PresentRotation::BottomRight, fold, 840, 700);
    CHECK_FALSE(f.vertical);
    CHECK(f.boundsInPts.y == doctest::Approx(420));
    CHECK(f.boundsInPts.h == doctest::Approx(0));
    CHECK(f.boundsInPts.w == doctest::Approx(700));
    // No hinge stays no hinge.
    CHECK(d::surfaceToFrameFold(PresentRotation::BottomRight, Fold{}, 840, 700) == Fold{});
}

TEST_CASE("the blit puts every texel where the frame's point lies on the surface") {
    // For each rotation and texture origin: the texel at (u, v) holds frame
    // point (u, v) (top-left origin) or (u, 1 - v) (OpenGL); the blit must
    // put it at that frame point's surface position, in clip space.
    const la::float2 uvs[] = {{0, 0}, {1, 0}, {0, 1}, {1, 1}, {0.25f, 0.75f}};
    for (bool topLeft : {true, false}) {
        for (PresentRotation r : kRotations) {
            const la::float4x4 m = d::blitMatrix(r, topLeft);
            for (la::float2 uv : uvs) {
                const la::float4 c = la::mul(m, la::float4{uv.x, uv.y, 0, 1});
                const la::float2 framePt{uv.x, topLeft ? uv.y : 1.0f - uv.y};
                // Normalised frame and surface: both 1 × 1.
                const la::float2 s = d::frameToSurfacePoint(r, framePt, 1, 1);
                CHECK(c.x == doctest::Approx(2 * s.x - 1));
                CHECK(c.y == doctest::Approx(1 - 2 * s.y));
            }
        }
    }
}

TEST_CASE("the side follows gravity, with hysteresis") {
    d::GravitySide g;
    CHECK(g.side == PresentRotation::BottomRight);  // before any reading
    // Upright landscape grip (reading along +y), flat on a table (along z),
    // weak or diagonal readings: no change.
    CHECK(g.update(0, 9.8f) == PresentRotation::BottomRight);
    CHECK(g.update(0.5f, 0.5f) == PresentRotation::BottomRight);
    // Left edge down (reads +x): bottom on the left.
    CHECK(g.update(9.8f, 0) == PresentRotation::BottomLeft);
    // Swinging back through the diagonal keeps it until well past.
    CHECK(g.update(-6.9f, 6.9f) == PresentRotation::BottomLeft);    // 45°
    CHECK(g.update(-8.0f, 5.5f) == PresentRotation::BottomLeft);    // 34.5° off the axis
    CHECK(g.update(-9.0f, 4.0f) == PresentRotation::BottomRight);   // 24° off: engage
    CHECK(g.update(0, -9.8f) == PresentRotation::BottomRight);      // upside down: keep
}

TEST_CASE("Android mouse motion and wheel anchors use points before rotation") {
    SDL_Event m{};
    m.type = SDL_EVENT_MOUSE_MOTION;
    m.motion.x = 1800;
    m.motion.y = 100;
    m.motion.xrel = 5;
    m.motion.yrel = -10;
    d::mousePixelsToPoints(m, 2.5f);
    d::surfaceToFrameEvent(PresentRotation::BottomLeft, m, 720, 528);
    CHECK(m.motion.x == 40);
    CHECK(m.motion.y == 0);
    CHECK(m.motion.xrel == -4);
    CHECK(m.motion.yrel == -2);

    SDL_Event w{};
    w.type = SDL_EVENT_MOUSE_WHEEL;
    w.wheel.mouse_x = 1800;
    w.wheel.mouse_y = 100;
    w.wheel.y = 1;
    d::mousePixelsToPoints(w, 2.5f);
    CHECK(w.wheel.mouse_x == 720);
    CHECK(w.wheel.mouse_y == 40);
    CHECK(w.wheel.y == 1);
}

TEST_CASE("pointer and sensor events are rewritten into the frame") {
    SDL_Event e{};
    e.type = SDL_EVENT_FINGER_DOWN;
    e.tfinger.x = 1.0f;  // the surface's right edge, half way down
    e.tfinger.y = 0.5f;
    e.tfinger.dx = 0.1f;
    d::surfaceToFrameEvent(PresentRotation::BottomRight, e, 2160, 1584);
    CHECK(e.tfinger.x == doctest::Approx(0.5f));  // the frame's bottom, half way across
    CHECK(e.tfinger.y == doctest::Approx(1.0f));
    CHECK(e.tfinger.dx == doctest::Approx(0.0f));
    CHECK(e.tfinger.dy == doctest::Approx(0.1f));  // moving right on the surface = down the frame

    SDL_Event m{};
    m.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    m.button.x = 720;  // window points, surface 720 × 528
    m.button.y = 0;
    d::surfaceToFrameEvent(PresentRotation::BottomLeft, m, 720, 528);
    CHECK(m.button.x == doctest::Approx(0));    // surface top = frame left
    CHECK(m.button.y == doctest::Approx(0));    // surface right = frame top

    SDL_Event s{};
    s.type = SDL_EVENT_SENSOR_UPDATE;
    s.sensor.data[0] = -9.8f;
    d::surfaceToFrameEvent(PresentRotation::BottomRight, s, 1, 1);
    CHECK(s.sensor.data[1] == doctest::Approx(9.8f));

    SDL_Event k{};
    k.type = SDL_EVENT_KEY_DOWN;
    k.key.scancode = SDL_SCANCODE_A;
    d::surfaceToFrameEvent(PresentRotation::BottomRight, k, 1, 1);
    CHECK(k.key.scancode == SDL_SCANCODE_A);

    // No rotation: untouched.
    SDL_Event n{};
    n.type = SDL_EVENT_FINGER_MOTION;
    n.tfinger.x = 0.3f;
    d::surfaceToFrameEvent(PresentRotation::None, n, 1, 1);
    CHECK(n.tfinger.x == doctest::Approx(0.3f));
}

TEST_CASE("starting, stopping or flipping the rotation is a layout change") {
    Context ctx(2160, 1584, DeviceClass::Tablet, ":memory:", "");
    (void)ctx.takeLayoutChanges();
    ctx.setPresentRotation(PresentRotation::BottomRight);
    CHECK(ctx.takeLayoutChanges().has(LayoutChange::Presentation));
    CHECK(ctx.presentRotation() == PresentRotation::BottomRight);
    ctx.setPresentRotation(PresentRotation::BottomRight);
    CHECK_FALSE(ctx.takeLayoutChanges().any());
    ctx.setPresentRotation(PresentRotation::BottomLeft);
    CHECK(ctx.takeLayoutChanges().bits == LayoutChange::Presentation);
}

TEST_CASE("fingers ge makes in the frame are not turned again; captures turn back") {
    SDL_Event e{};
    e.type = SDL_EVENT_FINGER_DOWN;
    e.tfinger.touchID = SDL_TouchID(ge::detail::kAppChannelTouchId);
    e.tfinger.x = 0.25f;
    e.tfinger.y = 0.75f;
    d::surfaceToFrameEvent(PresentRotation::BottomRight, e, 100, 50);
    CHECK(e.tfinger.x == doctest::Approx(0.25f));
    CHECK(e.tfinger.y == doctest::Approx(0.75f));
    e.tfinger.touchID = ge::hint::kSyntheticTouchId;
    d::surfaceToFrameEvent(PresentRotation::BottomLeft, e, 100, 50);
    CHECK(e.tfinger.x == doctest::Approx(0.25f));

    // A 3 × 2 surface capture; each pixel's red channel is its index.
    std::vector<std::uint8_t> surf(3 * 2 * 4, 0);
    for (int i = 0; i < 6; ++i) surf[size_t(i) * 4] = std::uint8_t(i);
    int fw = 0, fh = 0;
    // BottomRight: the frame's top row is the surface's left column, read
    // bottom to top; its bottom row the right column.
    auto br = d::surfaceToFramePixels(PresentRotation::BottomRight, surf.data(), 3, 2, fw, fh);
    REQUIRE(fw == 2);
    REQUIRE(fh == 3);
    // surface indices: row0 = 0 1 2, row1 = 3 4 5.
    CHECK(br[0 * 4] == 3);  // frame (0,0) = surface (0,1)
    CHECK(br[1 * 4] == 0);  // frame (1,0) = surface (0,0)
    CHECK(br[(2 * 2 + 0) * 4] == 5);  // frame (0,2) = surface (2,1)
    // The same, checked against the point map at pixel centres.
    for (PresentRotation r : kRotations) {
        auto px = d::surfaceToFramePixels(r, surf.data(), 3, 2, fw, fh);
        for (int fy = 0; fy < fh; ++fy)
            for (int fx = 0; fx < fw; ++fx) {
                const la::float2 s = d::frameToSurfacePoint(r, {fx + 0.5f, fy + 0.5f}, 3, 2);
                const int idx = int(s.y) * 3 + int(s.x);
                CHECK(px[size_t(fy * fw + fx) * 4] == idx);
            }
    }
}
