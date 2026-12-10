// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T227 Pure layout decisions shared by the render hosts: which
// ScreenOrientation a surface is in, which DeviceClass a mobile surface
// belongs to, and how a platform's hinge report becomes a ge::Fold. Kept
// free of platform calls so src/LayoutState_test.cpp can pin them down on
// desktop.
#pragma once

#include <ge/Protocol.h>
#include <ge/SessionHost.h>

#include <SDL3/SDL_video.h>

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace ge::detail {

// The surface's orientation. The platform's answer (SDL's display
// orientation, or UIKit's interface orientation) gives the flip; the
// surface's own aspect decides portrait vs landscape, because on a foldable
// the display a window is on can change shape without the platform
// reporting a rotation (and the Context's rects follow the surface). A
// square surface keeps the platform's answer.
inline ScreenOrientation toScreenOrientation(SDL_DisplayOrientation platform,
                                             int surfaceW, int surfaceH) {
    const bool flipped = platform == SDL_ORIENTATION_PORTRAIT_FLIPPED ||
                         platform == SDL_ORIENTATION_LANDSCAPE_FLIPPED;
    if (surfaceW > 0 && surfaceH > 0 && surfaceW != surfaceH) {
        if (surfaceW > surfaceH)
            return flipped ? ScreenOrientation::LandscapeFlipped
                           : ScreenOrientation::Landscape;
        return flipped ? ScreenOrientation::PortraitFlipped
                       : ScreenOrientation::Portrait;
    }
    switch (platform) {
    case SDL_ORIENTATION_PORTRAIT:          return ScreenOrientation::Portrait;
    case SDL_ORIENTATION_PORTRAIT_FLIPPED:  return ScreenOrientation::PortraitFlipped;
    case SDL_ORIENTATION_LANDSCAPE:         return ScreenOrientation::Landscape;
    case SDL_ORIENTATION_LANDSCAPE_FLIPPED: return ScreenOrientation::LandscapeFlipped;
    default:                                return ScreenOrientation::Unknown;
    }
}

// Smallest width, in points, at which a mobile surface is laid out as a
// tablet. Android's own large-screen threshold (sw600dp: tablets, the inner
// screen of a book foldable); also where an iPhone Duo's inner screen lands.
constexpr float kTabletShortSidePt = 600.0f;

// A mobile surface is a Tablet when the platform says the device is one
// (iPad idiom; Android's 7-inch diagonal) or when the surface itself is
// tablet-sized. The second test is what makes a foldable change class: the
// iPhone Duo is a phone idiom on both screens, and its inner screen is
// tablet-sized.
inline DeviceClass mobileDeviceClass(bool platformSaysTablet, int surfacePxW,
                                     int surfacePxH, float pixelsPerPt) {
    if (platformSaysTablet) return DeviceClass::Tablet;
    if (pixelsPerPt <= 0.0f || surfacePxW <= 0 || surfacePxH <= 0)
        return DeviceClass::Phone;
    const float shortPt = float(std::min(surfacePxW, surfacePxH)) / pixelsPerPt;
    return shortPt >= kTabletShortSidePt ? DeviceClass::Tablet : DeviceClass::Phone;
}

// A hinge report as the platforms give it: the crease in surface pixels.
// state uses FoldState's values. Bounds of zero size are a seamless crease
// (a line); all-zero bounds mean "not reported".
struct PlatformFold {
    FoldState state = FoldState::None;
    bool vertical = false;
    bool separating = false;
    float angleDeg = -1.0f;
    int left = 0, top = 0, right = 0, bottom = 0;  // pixels
};

inline Fold toFold(const PlatformFold& p, float pixelsPerPt) {
    Fold f;
    f.state = p.state;
    f.vertical = p.vertical;
    // A partly-open hinge always splits the surface, whatever the platform
    // flag says (Jetpack reports isSeparating true then; UIKit has no flag).
    f.separating = p.separating || p.state == FoldState::HalfOpened;
    f.angleDeg = p.angleDeg;
    if (p.state != FoldState::None && pixelsPerPt > 0.0f &&
        (p.right > p.left || p.bottom > p.top)) {
        f.boundsInPts = Rect{float(p.left) / pixelsPerPt, float(p.top) / pixelsPerPt,
                             float(p.right - p.left) / pixelsPerPt,
                             float(p.bottom - p.top) / pixelsPerPt};
    }
    if (p.state == FoldState::None) f.vertical = f.separating = false;
    return f;
}

// SDL_HINT_ORIENTATIONS value for a wire::kOrientation* lock (nullptr for
// 0 / unknown: no lock). SDL reads the hint when it sizes the window, so the
// hint has to agree with any lock applied directly or SDL re-applies its own.
// 🎯T231 Engine-internal lock request: keep the screen at whatever rotation
// it has now (Android SCREEN_ORIENTATION_LOCKED). Under
// LargeScreenOrientation::Rotate on an Android large screen: the screen fills
// (no letterbox) and stays put while the player turns the device, and ge
// turns the frame by gravity instead. Not a wire value; SDL gets no hint.
constexpr uint8_t kOrientationLockCurrent = 0xFD;

inline const char* orientationHint(uint8_t wireOrientation) {
    switch (wireOrientation) {
    case wire::kOrientationLandscape:        return "LandscapeLeft";
    case wire::kOrientationLandscapeFlipped: return "LandscapeRight";
    case wire::kOrientationPortrait:         return "Portrait";
    case wire::kOrientationPortraitFlipped:  return "PortraitUpsideDown";
    case wire::kOrientationAnyLandscape:     return "LandscapeLeft LandscapeRight";
    default:                                 return nullptr;
    }
}

// 🎯T120 SDL_HINT_ORIENTATIONS value for an Info.plist
// UISupportedInterfaceOrientations list (UIInterfaceOrientation* names), for
// a direct iOS host with no lock. Without a hint, SDL's UIKit layer infers
// the orientations from the window's width and height (ge's iOS window is not
// SDL_WINDOW_RESIZABLE), so a 1024x768 config locks landscape whatever the
// plist allows. Names SDL has no hint for are skipped; an empty result means
// the plist gave nothing usable and SDL should keep its own answer.
inline std::string orientationHintFromPlist(const std::vector<std::string>& names) {
    constexpr std::string_view kPrefix = "UIInterfaceOrientation";
    // Canonical order, so the hint does not depend on the plist's order.
    constexpr std::string_view kKnown[] = {"Portrait", "PortraitUpsideDown",
                                           "LandscapeLeft", "LandscapeRight"};
    std::string hint;
    for (std::string_view want : kKnown) {
        const bool listed = std::any_of(names.begin(), names.end(), [&](const std::string& n) {
            std::string_view v = n;
            return v.size() == kPrefix.size() + want.size() &&
                   v.substr(0, kPrefix.size()) == kPrefix &&
                   v.substr(kPrefix.size()) == want;
        });
        if (!listed) continue;
        if (!hint.empty()) hint += ' ';
        hint += want;
    }
    return hint;
}

} // namespace ge::detail
