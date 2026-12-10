// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Engine-internal: ge's default pointing hand for gesture hints (🎯T230).
// The drawing is "candidate D", the hand the owner accepted for YourWorld's
// first-run hint (yourworld2 🎯T115, docs/imagery/hand-candidate-d.svg there),
// moved into ge so every game's single-pointer hint uses it. ge's hint Player
// supplies the fingertip path and press; this header is the drawing and
// where to put it. Pure (no GPU), so the placement is unit-tested.

#pragma once

#include <ge/Linalg.h>
#include <ge/SessionHost.h>  // ge::Rect

#include <algorithm>
#include <cmath>

namespace ge::hint::art {

inline constexpr const char* kSvg = R"SVG(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 150 205" width="300" height="410">
  <defs>
    <path id="body" d="M 46.4 100 C 45.6 80 46.6 58 48.4 42 C 50.2 26 68.8 26 70.6 42 C 72.6 58 74.6 78 75.6 94
             C 80 85 94 86 97 97 C 102 90 113 93 114 104 C 119 100 128 105 127 116
             C 128 132 124 147 117 158 C 113 165 111 173 111 183
             Q 86 191 63 183 C 63 174 60 167 53 161 C 42 154 30 143 26 128
             C 23 116 26 105 32 101 C 38 97 45 102 44 113 C 44.5 108 46 104 46.4 100 Z"/>
  </defs>
  <g transform="rotate(-12 80 120)" stroke-linejoin="round" stroke-linecap="round">
    <use href="#body" fill="none" stroke="#FFFFFF" stroke-width="10"/>
    <use href="#body" fill="#FBF7EF" stroke="#26262B" stroke-width="5.5"/>
    <path d="M 97 97 C 96 105 96 112 97 119" fill="none" stroke="#26262B" stroke-width="3"/>
    <path d="M 114 104 C 113 111 113 117 114 123" fill="none" stroke="#26262B" stroke-width="3"/>
    <path d="M 57 100 C 61.5 97 67.5 97 72 99" fill="none" stroke="#26262B" stroke-width="2.4"/>
    <path d="M 44 113 C 50 121 55 133 51 147" fill="none" stroke="#26262B" stroke-width="3"/>
  </g>
</svg>)SVG";

// The drawing's box, and the pixels it is rasterised at (3 px per unit:
// sharp at the largest size it is drawn, about 150 pt at 3 px per pt).
inline constexpr float kBoxW = 150.f;
inline constexpr float kBoxH = 205.f;
inline constexpr int   kRasterW = 450;
inline constexpr int   kRasterH = 615;

// Points in the box, as fractions of it, after the drawing's own 12 degree
// lean: the pad of the index fingertip (what touches the glass), and the
// middle of the wrist's lower edge.
inline constexpr la::float2 kTipFrac   = {0.283f, 0.205f};
inline constexpr la::float2 kWristFrac = {0.672f, 0.898f};

// A hand off the glass is drawn this much larger than one pressing on it.
inline constexpr float kHoverGrow = 0.08f;
// The wrist follows this fraction of the fingertip's sideways travel; the
// rest becomes a turn about the fingertip, so the hand swings from the wrist
// and does not slide as a rigid stamp.
inline constexpr float kWristFollow = 0.5f;
inline constexpr float kMaxSwingRad = 0.35f;

// The drawing's box on screen (points) and its turn, clockwise on screen
// about the box's centre (ge::frameRotated's convention in y-down space).
struct Pose {
    Rect  rect{};
    float angle = 0.f;
};

// Where a point of the drawing (a fraction of its box) lands on screen.
inline la::float2 pointOf(const Pose& p, la::float2 frac) {
    const float lx = (frac.x - 0.5f) * p.rect.w;
    const float ly = (frac.y - 0.5f) * p.rect.h;
    const float ca = std::cos(p.angle), sa = std::sin(p.angle);
    return {p.rect.x + p.rect.w * 0.5f + lx * ca - ly * sa,
            p.rect.y + p.rect.h * 0.5f + lx * sa + ly * ca};
}

// Place the hand with its fingertip pad exactly on `tip` (screen points).
// `restTip` is where the fingertip was when the hand appeared; `press` is
// the hint's 0..1 press amount; `heightPts` is the box height at full press.
inline Pose pose(la::float2 tip, la::float2 restTip, float press, float heightPts) {
    Pose p;
    const float h = heightPts * (1.f + kHoverGrow * (1.f - std::clamp(press, 0.f, 1.f)));
    const float w = h * kBoxW / kBoxH;
    // Fingertip to wrist, down the hand.
    const float reach = (kWristFrac.y - kTipFrac.y) * h;
    const float maxSin = std::sin(kMaxSwingRad);
    p.angle = std::asin(std::clamp((1.f - kWristFollow) * (tip.x - restTip.x) / reach,
                                   -maxSin, maxSin));
    // Centre the box so that the rotated fingertip lands on `tip`.
    p.rect = {0.f, 0.f, w, h};
    const la::float2 at = pointOf(p, kTipFrac);
    p.rect.x = tip.x - at.x;
    p.rect.y = tip.y - at.y;
    return p;
}

}  // namespace ge::hint::art
