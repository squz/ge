// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T231 The SDL calls ge/present_sdl_redirect.h renames in game code, and
// ge/presentation.h. Each asks SDL for the physical answer and converts it
// into the frame the game draws while ge presents it rotated; mouse coordinates use GE
// points even without rotation. This file is engine code
// (GE_BUILDING_ENGINE), so the SDL names below are the real ones.

#include "render/PresentRotation.h"

#include <ge/presentation.h>

#include <SDL3/SDL.h>

#include <atomic>
#include <cmath>
#include <utility>

#if defined(SDL_GetWindowSize)
#error "present_sdl.cpp must call the real SDL: build engine sources with -DGE_BUILDING_ENGINE"
#endif

namespace ge {
namespace detail {
namespace {
std::atomic<uint8_t> g_rotation{0};
std::atomic<SDL_Window*> g_window{nullptr};
}  // namespace

void publishPresentRotation(PresentRotation r) { g_rotation.store(uint8_t(r)); }
PresentRotation publishedPresentRotation() { return PresentRotation(g_rotation.load()); }
void publishPresentWindow(SDL_Window* w) { g_window.store(w); }
SDL_Window* publishedPresentWindow() { return g_window.load(); }
}  // namespace detail

namespace {
using detail::publishedPresentRotation;

float windowScale(SDL_Window* w) {
    if (!w) w = detail::publishedPresentWindow();
    return detail::windowUnitsPerPoint(w ? SDL_GetWindowDisplayScale(w) : 1.0f);
}

// Safe areas and text input use SDL window units on both sides.
la::float2 windowSize(SDL_Window* w) {
    if (!w) w = detail::publishedPresentWindow();
    int pw = 0, ph = 0;
    if (w) SDL_GetWindowSize(w, &pw, &ph);
    return {float(pw), float(ph)};
}

SDL_Rect toSdl(const Rect& r) {
    return SDL_Rect{int(std::lround(r.x)), int(std::lround(r.y)),
                    int(std::lround(r.w)), int(std::lround(r.h))};
}
Rect fromSdl(const SDL_Rect& r) { return Rect{float(r.x), float(r.y), float(r.w), float(r.h)}; }

void swapIfRotated(int* w, int* h) {
    if (publishedPresentRotation() != PresentRotation::None && w && h) std::swap(*w, *h);
}
}  // namespace

namespace presentation {
PresentRotation rotation() { return publishedPresentRotation(); }
la::float2 surfaceSizeInPts() { return windowSize(nullptr) / windowScale(nullptr); }
la::float2 frameToSurface(la::float2 p) {
    const la::float2 s = surfaceSizeInPts();
    return detail::frameToSurfacePoint(publishedPresentRotation(), p, s.x, s.y);
}
la::float2 surfaceToFrame(la::float2 p) {
    const la::float2 s = surfaceSizeInPts();
    return detail::surfaceToFramePoint(publishedPresentRotation(), p, s.x, s.y);
}
Rect frameToSurface(Rect r) {
    const la::float2 s = surfaceSizeInPts();
    return detail::frameToSurfaceRect(publishedPresentRotation(), r, s.x, s.y);
}
Rect surfaceToFrame(Rect r) {
    const la::float2 s = surfaceSizeInPts();
    return detail::surfaceToFrameRect(publishedPresentRotation(), r, s.x, s.y);
}
}  // namespace presentation
}  // namespace ge

using ge::PresentRotation;
using ge::detail::publishedPresentRotation;

extern "C" {

bool ge_present_SDL_GetWindowSize(SDL_Window* window, int* w, int* h) {
    const bool ok = SDL_GetWindowSize(window, w, h);
    if (ok) ge::swapIfRotated(w, h);
    return ok;
}

bool ge_present_SDL_GetWindowSizeInPixels(SDL_Window* window, int* w, int* h) {
    const bool ok = SDL_GetWindowSizeInPixels(window, w, h);
    if (ok) ge::swapIfRotated(w, h);
    return ok;
}

bool ge_present_SDL_GetWindowSafeArea(SDL_Window* window, SDL_Rect* rect) {
    if (!SDL_GetWindowSafeArea(window, rect)) return false;
    const PresentRotation r = publishedPresentRotation();
    if (r != PresentRotation::None && rect) {
        const ge::la::float2 s = ge::windowSize(window);
        *rect = ge::toSdl(ge::detail::surfaceToFrameRect(r, ge::fromSdl(*rect), s.x, s.y));
    }
    return true;
}

SDL_DisplayOrientation ge_present_SDL_GetCurrentDisplayOrientation(SDL_DisplayID displayID) {
    return ge::detail::composeOrientation(SDL_GetCurrentDisplayOrientation(displayID),
                                          publishedPresentRotation());
}

bool ge_present_SDL_GetDisplayBounds(SDL_DisplayID displayID, SDL_Rect* rect) {
    const bool ok = SDL_GetDisplayBounds(displayID, rect);
    if (ok && rect) ge::swapIfRotated(&rect->w, &rect->h);
    return ok;
}

bool ge_present_SDL_GetDisplayUsableBounds(SDL_DisplayID displayID, SDL_Rect* rect) {
    const bool ok = SDL_GetDisplayUsableBounds(displayID, rect);
    if (ok && rect) ge::swapIfRotated(&rect->w, &rect->h);
    return ok;
}

namespace {
const SDL_DisplayMode* rotatedMode(const SDL_DisplayMode* m) {
    if (!m || publishedPresentRotation() == PresentRotation::None) return m;
    thread_local SDL_DisplayMode copy;
    copy = *m;
    std::swap(copy.w, copy.h);
    return &copy;
}
}  // namespace

const SDL_DisplayMode* ge_present_SDL_GetCurrentDisplayMode(SDL_DisplayID displayID) {
    return rotatedMode(SDL_GetCurrentDisplayMode(displayID));
}

const SDL_DisplayMode* ge_present_SDL_GetDesktopDisplayMode(SDL_DisplayID displayID) {
    return rotatedMode(SDL_GetDesktopDisplayMode(displayID));
}

SDL_MouseButtonFlags ge_present_SDL_GetMouseState(float* x, float* y) {
    float sx = 0, sy = 0;
    const SDL_MouseButtonFlags b = SDL_GetMouseState(&sx, &sy);
    SDL_Window* window = SDL_GetMouseFocus();
    const float scale = ge::windowScale(window);
    const ge::la::float2 s = ge::windowSize(window) / scale;
    const ge::la::float2 f =
        ge::detail::surfaceToFramePoint(publishedPresentRotation(), {sx / scale, sy / scale}, s.x, s.y);
    if (x) *x = f.x;
    if (y) *y = f.y;
    return b;
}

SDL_MouseButtonFlags ge_present_SDL_GetRelativeMouseState(float* x, float* y) {
    float dx = 0, dy = 0;
    const SDL_MouseButtonFlags b = SDL_GetRelativeMouseState(&dx, &dy);
    const float scale = ge::windowScale(SDL_GetMouseFocus());
    const ge::la::float2 f =
        ge::detail::surfaceToFrameDelta(publishedPresentRotation(), {dx / scale, dy / scale});
    if (x) *x = f.x;
    if (y) *y = f.y;
    return b;
}

SDL_Finger** ge_present_SDL_GetTouchFingers(SDL_TouchID touchID, int* count) {
    int n = 0;
    SDL_Finger** fingers = SDL_GetTouchFingers(touchID, &n);
    const PresentRotation r = publishedPresentRotation();
    if (fingers && r != PresentRotation::None) {
        for (int i = 0; i < n; ++i) {
            const ge::la::float2 f = ge::detail::surfaceToFramePoint(
                r, {fingers[i]->x, fingers[i]->y}, 1.0f, 1.0f);
            fingers[i]->x = f.x;
            fingers[i]->y = f.y;
        }
    }
    if (count) *count = n;
    return fingers;
}

bool ge_present_SDL_SetTextInputArea(SDL_Window* window, const SDL_Rect* rect, int cursor) {
    const PresentRotation r = publishedPresentRotation();
    if (r == PresentRotation::None || !rect) return SDL_SetTextInputArea(window, rect, cursor);
    const ge::la::float2 s = ge::windowSize(window);
    const SDL_Rect phys =
        ge::toSdl(ge::detail::frameToSurfaceRect(r, ge::fromSdl(*rect), s.x, s.y));
    return SDL_SetTextInputArea(window, &phys, cursor);
}

bool ge_present_SDL_GetTextInputArea(SDL_Window* window, SDL_Rect* rect, int* cursor) {
    if (!SDL_GetTextInputArea(window, rect, cursor)) return false;
    const PresentRotation r = publishedPresentRotation();
    if (r != PresentRotation::None && rect) {
        const ge::la::float2 s = ge::windowSize(window);
        *rect = ge::toSdl(ge::detail::surfaceToFrameRect(r, ge::fromSdl(*rect), s.x, s.y));
    }
    return true;
}

void ge_present_SDL_WarpMouseInWindow(SDL_Window* window, float x, float y) {
    const ge::la::float2 s = ge::windowSize(window);
    const ge::la::float2 p =
        ge::detail::frameToSurfacePoint(publishedPresentRotation(),
                                        ge::la::float2{x, y} * ge::windowScale(window), s.x, s.y);
    SDL_WarpMouseInWindow(window, p.x, p.y);
}

}  // extern "C"
