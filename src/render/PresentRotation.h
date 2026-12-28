// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T231 Rotated presentation: the pure half. When an app that keeps one
// aspect (LargeScreenOrientation::Rotate) is handed a surface of the other
// aspect, the host renders the app's frame at the rotated size and turns it a
// quarter onto the surface. Everything the app sees must then be expressed in
// the frame's coordinates; these functions do that conversion, decide when to
// rotate, and pick the side from gravity. No platform calls, so
// src/PresentRotation_test.cpp pins them down on desktop.
//
// Conventions. Surface and frame coordinates are y-down (SDL screen space).
// Sensor vectors (accelerometer, gyro, parallax, presentation tilt) are in
// ge's screen frame: +x right, +y UP, +z out of the screen
// (rotateAccelToScreen). An accelerometer at rest reads the reaction to
// gravity, so it points physically up.
//
// BottomRight: the frame's bottom edge lies on the surface's right edge, its
// top on the surface's left, its left edge on the surface's bottom.
//   surface (sx, sy) of frame (fx, fy):  sx = fy,          sy = frameW - fx
//   frame of surface:                    fx = surfH - sy,  fy = sx
// BottomLeft: the frame's bottom on the surface's left edge.
//   surface of frame:                    sx = surfW - fy,  sy = fx
//   frame of surface:                    fx = sy,          fy = surfW - sx
#pragma once

#include <ge/Linalg.h>
#include <ge/SessionHost.h>
#include "../TouchSource.h"

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_video.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace ge::detail {

// The frame's size for a surface of w × h: swapped while rotated.
inline void frameSize(PresentRotation r, int w, int h, int& fw, int& fh) {
    if (r == PresentRotation::None) { fw = w; fh = h; }
    else                            { fw = h; fh = w; }
}

// Should a surface of w × h be rotated for an app locked to `wantPortrait`
// (true) or landscape (false)? Only when it is against the lock by at least
// minAspect (long side / short side): a near-square screen fits either way.
inline bool shouldRotate(bool wantPortrait, int w, int h, float minAspect) {
    if (w <= 0 || h <= 0 || w == h) return false;
    const bool surfacePortrait = h > w;
    if (surfacePortrait == wantPortrait) return false;
    const float aspect = float(std::max(w, h)) / float(std::min(w, h));
    return aspect >= std::max(1.0f, minAspect);
}

// A point on a surface of surfW × surfH (any unit) to the frame.
inline la::float2 surfaceToFramePoint(PresentRotation r, la::float2 s,
                                      float surfW, float surfH) {
    switch (r) {
    case PresentRotation::BottomRight: return {surfH - s.y, s.x};
    case PresentRotation::BottomLeft:  return {s.y, surfW - s.x};
    default:                           return s;
    }
}

// A point in the frame to the surface (surfW × surfH, same unit): the inverse
// of surfaceToFramePoint.
inline la::float2 frameToSurfacePoint(PresentRotation r, la::float2 f,
                                      float surfW, float surfH) {
    switch (r) {
    case PresentRotation::BottomRight: return {f.y, surfH - f.x};
    case PresentRotation::BottomLeft:  return {surfW - f.y, f.x};
    default:                           return f;
    }
}

// A displacement on the surface to the frame (y-down).
inline la::float2 surfaceToFrameDelta(PresentRotation r, la::float2 d) {
    switch (r) {
    case PresentRotation::BottomRight: return {-d.y, d.x};
    case PresentRotation::BottomLeft:  return {d.y, -d.x};
    default:                           return d;
    }
}

// A screen-frame (y-up) sensor vector to the frame's screen frame, in place:
// d[0], d[1]; d[2] (out of the screen) is unchanged. A device turned until
// the frame is upright reads +y in the frame, as an upright portrait phone
// reads +y on its screen.
inline void surfaceToFrameSensor(PresentRotation r, float d[/*>=2*/]) {
    const float x = d[0], y = d[1];
    switch (r) {
    case PresentRotation::BottomRight: d[0] = y;  d[1] = -x; break;
    case PresentRotation::BottomLeft:  d[0] = -y; d[1] = x;  break;
    default: break;
    }
}
inline la::float2 surfaceToFrameSensor(PresentRotation r, la::float2 v) {
    float d[2] = {v.x, v.y};
    surfaceToFrameSensor(r, d);
    return {d[0], d[1]};
}

// Safe-area insets of the surface as insets of the frame.
inline SafeAreaInsets surfaceToFrameInsets(PresentRotation r, SafeAreaInsets s) {
    switch (r) {
    // Frame top = surface left, bottom = right, left = surface bottom,
    // right = surface top.
    case PresentRotation::BottomRight: return {s.x0, s.x1, s.y1, s.y0};
    // Frame top = surface right, bottom = left, left = surface top,
    // right = surface bottom.
    case PresentRotation::BottomLeft:  return {s.x1, s.x0, s.y0, s.y1};
    default:                           return s;
    }
}

// A rect on the surface (surfW × surfH, same unit) as a rect in the frame.
inline Rect surfaceToFrameRect(PresentRotation r, Rect s, float surfW, float surfH) {
    if (r == PresentRotation::None) return s;
    const la::float2 a = surfaceToFramePoint(r, {s.x, s.y}, surfW, surfH);
    const la::float2 b = surfaceToFramePoint(r, {s.x + s.w, s.y + s.h}, surfW, surfH);
    return Rect{std::min(a.x, b.x), std::min(a.y, b.y),
                std::fabs(b.x - a.x), std::fabs(b.y - a.y)};
}

// A rect in the frame as a rect on the surface (surfW × surfH).
inline Rect frameToSurfaceRect(PresentRotation r, Rect f, float surfW, float surfH) {
    if (r == PresentRotation::None) return f;
    const la::float2 a = frameToSurfacePoint(r, {f.x, f.y}, surfW, surfH);
    const la::float2 b = frameToSurfacePoint(r, {f.x + f.w, f.y + f.h}, surfW, surfH);
    return Rect{std::min(a.x, b.x), std::min(a.y, b.y),
                std::fabs(b.x - a.x), std::fabs(b.y - a.y)};
}

// The display orientation the frame is in, given the surface's: the
// physical orientation turned a quarter. Framing a device-frame sensor
// sample with the result (rotateAccelToScreen) gives the same vector as
// framing it with the physical orientation and then surfaceToFrameSensor,
// so code that frames raw sensor data itself, from
// SDL_GetCurrentDisplayOrientation, stays right.
inline SDL_DisplayOrientation composeOrientation(SDL_DisplayOrientation physical,
                                                 PresentRotation r) {
    if (r == PresentRotation::None || physical == SDL_ORIENTATION_UNKNOWN)
        return physical;
    // Quarter turns, counted the way rotateAccelToScreen turns a vector:
    // portrait 0, landscape 1, portrait-flipped 2, landscape-flipped 3.
    int q = 0;
    switch (physical) {
    case SDL_ORIENTATION_LANDSCAPE:         q = 1; break;
    case SDL_ORIENTATION_PORTRAIT_FLIPPED:  q = 2; break;
    case SDL_ORIENTATION_LANDSCAPE_FLIPPED: q = 3; break;
    default:                                q = 0; break;
    }
    q = (q + (r == PresentRotation::BottomRight ? 3 : 1)) % 4;
    static constexpr SDL_DisplayOrientation kByQuarter[4] = {
        SDL_ORIENTATION_PORTRAIT, SDL_ORIENTATION_LANDSCAPE,
        SDL_ORIENTATION_PORTRAIT_FLIPPED, SDL_ORIENTATION_LANDSCAPE_FLIPPED};
    return kByQuarter[q];
}

// The rotation in force, for code outside the host that must convert:
// the SDL wrappers (ge/present_sdl_redirect.h) and ge/presentation.h. The
// direct host publishes it each frame (game thread); readers may be on any
// thread. Defined in src/present_sdl.cpp.
void publishPresentRotation(PresentRotation r);
PresentRotation publishedPresentRotation();
// The window the game is presented in (the host's), for conversions that
// need the physical window's size and have no window argument.
void publishPresentWindow(SDL_Window* w);
SDL_Window* publishedPresentWindow();

inline Fold surfaceToFrameFold(PresentRotation r, Fold f, float surfWPt, float surfHPt) {
    if (r == PresentRotation::None || f.state == FoldState::None) return f;
    f.vertical = !f.vertical;
    f.boundsInPts = surfaceToFrameRect(r, f.boundsInPts, surfWPt, surfHPt);
    return f;
}

// The matrix that draws the frame onto the surface: it maps ge::Sprite's
// unit square (u, v), v down, to clip space (y up), where (u, v) is where a
// sampler reads the frame's render target. A render target sampled at v = 0
// holds the frame's top row on top-left-origin backends (Metal, Vulkan) and
// its bottom row on OpenGL.
inline la::float4x4 blitMatrix(PresentRotation r, bool originTopLeft) {
    // Frame point (normalised, y-down) of the texel at (u, v).
    // fx = u; fy = originTopLeft ? v : 1 - v.
    // Surface point (normalised, y-down) of a frame point:
    //   BottomRight: nsx = fy, nsy = 1 - fx.  BottomLeft: nsx = 1 - fy, nsy = fx.
    //   None: nsx = fx, nsy = fy.
    // Clip: cx = 2 nsx - 1, cy = 1 - 2 nsy.
    // Each of cx, cy is affine in (u, v): write c = a*u + b*v + k.
    float ax = 0, bx = 0, kx = 0, ay = 0, by = 0, ky = 0;
    const float fyV = originTopLeft ? 1.0f : -1.0f;  // d fy / d v
    const float fyK = originTopLeft ? 0.0f : 1.0f;   // fy at v = 0
    switch (r) {
    case PresentRotation::BottomRight:
        // cx = 2 fy - 1; cy = 1 - 2 (1 - u) = 2u - 1.
        bx = 2 * fyV; kx = 2 * fyK - 1;
        ay = 2;       ky = -1;
        break;
    case PresentRotation::BottomLeft:
        // cx = 2 (1 - fy) - 1 = 1 - 2 fy; cy = 1 - 2u.
        bx = -2 * fyV; kx = 1 - 2 * fyK;
        ay = -2;       ky = 1;
        break;
    default:
        // cx = 2u - 1; cy = 1 - 2 fy.
        ax = 2;        kx = -1;
        by = -2 * fyV; ky = 1 - 2 * fyK;
        break;
    }
    // linalg is column-major: columns are the images of u, v, z, and the
    // translation.
    return la::float4x4{{ax, ay, 0, 0}, {bx, by, 0, 0}, {0, 0, 1, 0}, {kx, ky, 0, 1}};
}

// Picks the side from gravity, with hysteresis, for a surface against the
// app's aspect. Fed the accelerometer in the surface's screen frame (y up;
// it points physically up at rest). The frame's bottom belongs on the edge
// that points down. The side only changes when the in-plane reading lies
// within kEngageDeg of the surface's x axis and is at least kMinInPlane of a
// gravity: an upright landscape grip (reading along y), a device lying flat,
// or one being swung keeps the current side. Before any decisive reading
// the side is BottomRight — the one a clockwise turn makes upright, the
// usual way back to portrait from a landscape-left grip.
struct GravitySide {
    static constexpr float kEngageDeg = 30.0f;     // ±30° of the x axis
    static constexpr float kMinInPlane = 0.5f;     // of standard gravity
    static constexpr float kStandardGravity = 9.80665f;

    PresentRotation side = PresentRotation::BottomRight;

    PresentRotation update(float ax, float ay) {
        const float inPlane = std::sqrt(ax * ax + ay * ay);
        if (inPlane < kMinInPlane * kStandardGravity) return side;
        const float offAxisDeg =
            std::atan2(std::fabs(ay), std::fabs(ax)) * 180.0f / 3.14159265f;
        if (offAxisDeg > kEngageDeg) return side;
        // Reading points up. ax < 0: the right edge is down.
        side = ax < 0 ? PresentRotation::BottomRight : PresentRotation::BottomLeft;
        return side;
    }
};

// A frame-sized copy of a surface capture (RGBA8, rows top-down): the
// pixels the app drew, turned back. App-channel screenshots are in the
// app's frame, like its hit targets.
inline std::vector<std::uint8_t> surfaceToFramePixels(PresentRotation r, const std::uint8_t* src,
                                                      int surfW, int surfH, int& frameW,
                                                      int& frameH) {
    frameSize(r, surfW, surfH, frameW, frameH);
    std::vector<std::uint8_t> out(size_t(frameW) * size_t(frameH) * 4);
    for (int fy = 0; fy < frameH; ++fy) {
        for (int fx = 0; fx < frameW; ++fx) {
            int sx = fx, sy = fy;
            if (r == PresentRotation::BottomRight) { sx = fy; sy = surfH - 1 - fx; }
            else if (r == PresentRotation::BottomLeft) { sx = surfW - 1 - fy; sy = fx; }
            const std::uint8_t* p = src + (size_t(sy) * size_t(surfW) + size_t(sx)) * 4;
            std::uint8_t* q = out.data() + (size_t(fy) * size_t(frameW) + size_t(fx)) * 4;
            q[0] = p[0]; q[1] = p[1]; q[2] = p[2]; q[3] = p[3];
        }
    }
    return out;
}

// SDL already uses points on Apple platforms, even on Retina displays.
inline float windowUnitsPerPoint([[maybe_unused]] float displayScale) {
#if defined(__ANDROID__)
    if (displayScale > 0) return displayScale;
#endif
    return 1.0f;
}

// Android SDL window coordinates are pixels. Convert to GE points before
// rotating or hit-testing. Wheel scroll amounts and normalized fingers
// have their own units and are independent of display density.
inline void mousePixelsToPoints(SDL_Event& e, float pixelsPerPt) {
    if (pixelsPerPt <= 0 || pixelsPerPt == 1) return;
    switch (e.type) {
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        e.button.x /= pixelsPerPt;
        e.button.y /= pixelsPerPt;
        break;
    case SDL_EVENT_MOUSE_MOTION:
        e.motion.x /= pixelsPerPt;
        e.motion.y /= pixelsPerPt;
        e.motion.xrel /= pixelsPerPt;
        e.motion.yrel /= pixelsPerPt;
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        e.wheel.mouse_x /= pixelsPerPt;
        e.wheel.mouse_y /= pixelsPerPt;
        break;
    }
}

// Rewrites a pointer or sensor event from surface coordinates into the
// frame's. winW × winH is the window in the unit SDL uses for mouse events
// (points). Sensor events must already be in the screen frame. Other events
// pass through.
inline void surfaceToFrameEvent(PresentRotation r, SDL_Event& e, float winW, float winH) {
    if (r == PresentRotation::None) return;
    switch (e.type) {
    case SDL_EVENT_FINGER_DOWN:
    case SDL_EVENT_FINGER_UP:
    case SDL_EVENT_FINGER_MOTION:
    case SDL_EVENT_FINGER_CANCELED: {
        if (touchSource(e.tfinger) == TouchSource::SyntheticFrame) break;
        const la::float2 p = surfaceToFramePoint(r, {e.tfinger.x, e.tfinger.y}, 1.0f, 1.0f);
        const la::float2 d = surfaceToFrameDelta(r, {e.tfinger.dx, e.tfinger.dy});
        e.tfinger.x = p.x;
        e.tfinger.y = p.y;
        e.tfinger.dx = d.x;
        e.tfinger.dy = d.y;
        break;
    }
    case SDL_EVENT_MOUSE_MOTION: {
        const la::float2 p = surfaceToFramePoint(r, {e.motion.x, e.motion.y}, winW, winH);
        const la::float2 d = surfaceToFrameDelta(r, {e.motion.xrel, e.motion.yrel});
        e.motion.x = p.x;
        e.motion.y = p.y;
        e.motion.xrel = d.x;
        e.motion.yrel = d.y;
        break;
    }
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP: {
        const la::float2 p = surfaceToFramePoint(r, {e.button.x, e.button.y}, winW, winH);
        e.button.x = p.x;
        e.button.y = p.y;
        break;
    }
    case SDL_EVENT_MOUSE_WHEEL: {
        const la::float2 p =
            surfaceToFramePoint(r, {e.wheel.mouse_x, e.wheel.mouse_y}, winW, winH);
        e.wheel.mouse_x = p.x;
        e.wheel.mouse_y = p.y;
        break;
    }
    case SDL_EVENT_SENSOR_UPDATE:
        surfaceToFrameSensor(r, e.sensor.data);
        break;
    default:
        break;
    }
}

}  // namespace ge::detail
