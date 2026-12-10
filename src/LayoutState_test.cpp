// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T227 Layout passes: the Context records exactly what changed between
// passes (the bits RunConfig::onLayoutChange receives), and the host's pure
// decisions — surface orientation, mobile device class across a fold, a
// platform hinge report as a ge::Fold — behave on the shapes real foldables
// produce. Sizes are the spyder_fold AVD (Pixel Fold) and the iPhone Duo
// simulator.

#include <doctest.h>
#include <ge/Protocol.h>
#include <ge/SessionHost.h>

#include "Immersive.h"
#include "render/LayoutState.h"

#include <cstring>

using ge::Context;
using ge::DeviceClass;
using ge::Fold;
using ge::FoldState;
using ge::LayoutChange;
using ge::ScreenOrientation;
using ge::detail::mobileDeviceClass;
using ge::detail::PlatformFold;
using ge::detail::toFold;
using ge::detail::toScreenOrientation;

namespace {
Context makeContext() {
    return Context(2208, 1840, DeviceClass::Tablet, ":memory:", "");
}
}  // namespace

TEST_CASE("the first layout pass carries Initial, later passes only what changed") {
    Context ctx = makeContext();
    const LayoutChange first = ctx.takeLayoutChanges();
    CHECK(first.has(LayoutChange::Initial));
    CHECK(ctx.layoutGeneration() == 1);

    // A host refresh that writes the same values is not a change.
    ctx.setSurfaceDimensions(2208, 1840);
    ctx.setDeviceClass(DeviceClass::Tablet);
    ctx.setPixelsPerPt(1.0f);
    ctx.setDrawSafeInsets({});
    ctx.setUiSafeInsets({});
    ctx.setOrientation(ScreenOrientation::Unknown);
    ctx.setFold(Fold{});
    CHECK_FALSE(ctx.takeLayoutChanges().any());
    CHECK(ctx.layoutGeneration() == 1);
}

TEST_CASE("folding the Pixel Fold reports size, class, density, insets and orientation") {
    Context ctx = makeContext();
    ctx.setPixelsPerPt(2.625f);
    ctx.setOrientation(ScreenOrientation::Landscape);
    (void)ctx.takeLayoutChanges();
    const auto gen = ctx.layoutGeneration();

    // Inner 2208x1840 → cover 1080x2092, a different density, a status bar.
    ctx.setSurfaceDimensions(1080, 2092);
    ctx.setDeviceClass(DeviceClass::Phone);
    ctx.setPixelsPerPt(2.75f);
    ctx.setUiSafeInsets({.y0 = 24.0f});
    ctx.setOrientation(ScreenOrientation::Portrait);
    const LayoutChange c = ctx.takeLayoutChanges();
    CHECK(c.has(LayoutChange::Size));
    CHECK(c.has(LayoutChange::DeviceClass));
    CHECK(c.has(LayoutChange::Density));
    CHECK(c.has(LayoutChange::SafeArea));
    CHECK(c.has(LayoutChange::Orientation));
    CHECK_FALSE(c.has(LayoutChange::Fold));
    CHECK_FALSE(c.has(LayoutChange::Initial));
    CHECK(ctx.layoutGeneration() == gen + 1);
    CHECK(ctx.fullRectInPts().w == doctest::Approx(1080.0f / 2.75f));
    CHECK(ctx.deviceClass() == DeviceClass::Phone);
    CHECK(ctx.orientation() == ScreenOrientation::Portrait);
}

TEST_CASE("half-opening changes only the fold; the angle alone is not a layout change") {
    Context ctx = makeContext();
    Fold flat;
    flat.state = FoldState::Flat;
    flat.vertical = true;
    flat.angleDeg = 180.0f;
    flat.boundsInPts = {420, 0, 0, 700};
    ctx.setFold(flat);
    (void)ctx.takeLayoutChanges();

    Fold moving = flat;
    moving.angleDeg = 172.0f;
    ctx.setFold(moving);
    CHECK_FALSE(ctx.takeLayoutChanges().any());
    CHECK(ctx.fold().angleDeg == doctest::Approx(172.0f));  // still readable

    Fold half = flat;
    half.state = FoldState::HalfOpened;
    half.separating = true;
    half.angleDeg = 90.0f;
    ctx.setFold(half);
    const LayoutChange c = ctx.takeLayoutChanges();
    CHECK(c.bits == LayoutChange::Fold);
    CHECK(ctx.fold().state == FoldState::HalfOpened);
}

TEST_CASE("requestOrientation reaches the host's hook, and fails with none") {
    Context ctx = makeContext();
    CHECK_FALSE(ctx.requestOrientation(wire::kOrientationPortrait));
    uint8_t seen = 0xFF;
    ctx.setOrientationRequestFn([&](uint8_t o) { seen = o; return true; });
    CHECK(ctx.requestOrientation(wire::kOrientationAnyLandscape));
    CHECK(seen == wire::kOrientationAnyLandscape);
    CHECK(ctx.requestOrientation(0));
    CHECK(seen == 0);
}

TEST_CASE("surface orientation follows the surface's shape, flips from the platform") {
    // Unfolding a book foldable: the platform still says portrait for a
    // frame while the surface is already wide.
    CHECK(toScreenOrientation(SDL_ORIENTATION_PORTRAIT, 2208, 1840) ==
          ScreenOrientation::Landscape);
    CHECK(toScreenOrientation(SDL_ORIENTATION_LANDSCAPE, 1080, 2092) ==
          ScreenOrientation::Portrait);
    CHECK(toScreenOrientation(SDL_ORIENTATION_PORTRAIT_FLIPPED, 1080, 2092) ==
          ScreenOrientation::PortraitFlipped);
    CHECK(toScreenOrientation(SDL_ORIENTATION_PORTRAIT_FLIPPED, 2208, 1840) ==
          ScreenOrientation::LandscapeFlipped);
    // Square or unknown size: the platform decides.
    CHECK(toScreenOrientation(SDL_ORIENTATION_LANDSCAPE_FLIPPED, 1000, 1000) ==
          ScreenOrientation::LandscapeFlipped);
    CHECK(toScreenOrientation(SDL_ORIENTATION_UNKNOWN, 0, 0) ==
          ScreenOrientation::Unknown);
}

TEST_CASE("a foldable's inner screen is a tablet, its cover screen a phone") {
    // Pixel Fold: 420 dpi = 2.625 px/dp. Inner 2208x1840 → 701 dp short side.
    CHECK(mobileDeviceClass(false, 2208, 1840, 2.625f) == DeviceClass::Tablet);
    CHECK(mobileDeviceClass(false, 1080, 2092, 2.625f) == DeviceClass::Phone);
    // iPhone Duo (@3x, phone idiom on both screens): inner 2007x2853 → 669 pt,
    // cover 1398x2034 → 466 pt.
    CHECK(mobileDeviceClass(false, 2007, 2853, 3.0f) == DeviceClass::Tablet);
    CHECK(mobileDeviceClass(false, 1398, 2034, 3.0f) == DeviceClass::Phone);
    // The platform's own answer wins (an iPad in a narrow split view).
    CHECK(mobileDeviceClass(true, 900, 2000, 2.0f) == DeviceClass::Tablet);
    CHECK(mobileDeviceClass(false, 1290, 2796, 3.0f) == DeviceClass::Phone);  // Pro Max
    CHECK(mobileDeviceClass(false, 0, 0, 0.0f) == DeviceClass::Phone);
}

TEST_CASE("a platform hinge report becomes a Fold in surface points") {
    // Jetpack on the Pixel Fold, unfolded: a seamless vertical crease.
    PlatformFold p;
    p.state = FoldState::Flat;
    p.vertical = true;
    p.left = 1104; p.right = 1104; p.top = 0; p.bottom = 1840;
    Fold f = toFold(p, 2.0f);
    CHECK(f.state == FoldState::Flat);
    CHECK(f.vertical);
    CHECK_FALSE(f.separating);
    CHECK(f.boundsInPts.x == doctest::Approx(552.0f));
    CHECK(f.boundsInPts.w == doctest::Approx(0.0f));
    CHECK(f.boundsInPts.h == doctest::Approx(920.0f));
    CHECK(f.angleDeg < 0.0f);

    // Half-opened always separates, whatever the platform flag.
    p.state = FoldState::HalfOpened;
    p.separating = false;
    CHECK(toFold(p, 2.0f).separating);

    // No hinge: nothing else survives.
    PlatformFold none;
    none.vertical = true;
    none.separating = true;
    none.right = 10; none.bottom = 10;
    const Fold n = toFold(none, 2.0f);
    CHECK(n.state == FoldState::None);
    CHECK_FALSE(n.vertical);
    CHECK_FALSE(n.separating);
    CHECK(n.boundsInPts == ge::Rect{});

    // iOS reports a state and angle but no bounds until the view has a region.
    PlatformFold ios;
    ios.state = FoldState::Closed;
    ios.angleDeg = 3.0f;
    const Fold c = toFold(ios, 3.0f);
    CHECK(c.state == FoldState::Closed);
    CHECK(c.boundsInPts == ge::Rect{});
}

TEST_CASE("orientationHint maps every wire lock to SDL's hint") {
    CHECK(std::strcmp(ge::detail::orientationHint(wire::kOrientationPortrait), "Portrait") == 0);
    CHECK(std::strcmp(ge::detail::orientationHint(wire::kOrientationAnyLandscape),
                      "LandscapeLeft LandscapeRight") == 0);
    CHECK(ge::detail::orientationHint(0) == nullptr);
}

TEST_CASE("orientationHintFromPlist turns UISupportedInterfaceOrientations into SDL's hint") {  // 🎯T120
    using ge::detail::orientationHintFromPlist;
    // The template's landscape-only list.
    CHECK(orientationHintFromPlist({"UIInterfaceOrientationLandscapeLeft",
                                    "UIInterfaceOrientationLandscapeRight"}) ==
          "LandscapeLeft LandscapeRight");
    // esfera2's list, in its plist order: the hint comes out in canonical order.
    CHECK(orientationHintFromPlist({"UIInterfaceOrientationPortrait",
                                    "UIInterfaceOrientationLandscapeLeft",
                                    "UIInterfaceOrientationLandscapeRight"}) ==
          "Portrait LandscapeLeft LandscapeRight");
    CHECK(orientationHintFromPlist({"UIInterfaceOrientationLandscapeRight",
                                    "UIInterfaceOrientationPortraitUpsideDown",
                                    "UIInterfaceOrientationPortrait",
                                    "UIInterfaceOrientationLandscapeLeft"}) ==
          "Portrait PortraitUpsideDown LandscapeLeft LandscapeRight");
    CHECK(orientationHintFromPlist({"UIInterfaceOrientationPortrait"}) == "Portrait");
    // Nothing usable: no hint, SDL keeps its own answer.
    CHECK(orientationHintFromPlist({}).empty());
    CHECK(orientationHintFromPlist({"UIInterfaceOrientationPortraitish", "Portrait",
                                    "UIInterfaceOrientation"}).empty());
}

TEST_CASE("a direct iOS host hides the status bar unless the app asks for it") {  // 🎯T162
    ge::SessionHostConfig c;
    CHECK_FALSE(c.immersive);
    CHECK_FALSE(c.showStatusBar);
    CHECK(ge::hidesStatusBar(c));  // the default: hidden, no plist key or code
    c.showStatusBar = true;
    CHECK_FALSE(ge::hidesStatusBar(c));  // the opt-out
    c.immersive = true;
    CHECK(ge::hidesStatusBar(c));  // immersive always takes the whole screen
}
