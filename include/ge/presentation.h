// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T231 Discovery for code that must deal with the OS in its own frame
// while ge presents the game rotated (Context::presentRotation()).
//
// Everything a game reads through ge, and the SDL calls listed in
// ge/present_sdl_redirect.h, already describe the game's frame. The OS does
// not: system UI (keyboard, alerts, share and purchase sheets) is laid out
// on the physical window, and a game that positions something relative to it
// or calls the real SDL — `(SDL_GetWindowSize)(win, &w, &h)`, the name in
// parentheses — gets physical values. These convert between the two.
//
// "Frame" is what the game draws and touches; "surface" is the physical
// window. Both in GE points (divide Android SDL pixels by pixelsPerPt), y down.
#pragma once

#include <ge/Linalg.h>
#include <ge/SessionHost.h>

namespace ge::presentation {

// The rotation in force right now (the same value Context::presentRotation()
// had at the last layout pass). Safe from any thread.
PresentRotation rotation();

// The physical window's size in points, whatever the rotation.
la::float2 surfaceSizeInPts();

la::float2 frameToSurface(la::float2 framePt);
la::float2 surfaceToFrame(la::float2 surfacePt);
Rect frameToSurface(Rect frameRect);
Rect surfaceToFrame(Rect surfaceRect);

}  // namespace ge::presentation
