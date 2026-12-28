// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T231 Rotated presentation, made transparent to game code that calls SDL
// directly. While ge presents the game's frame rotated a quarter turn
// (Context::presentRotation(), SessionHostConfig::LargeScreenOrientation::
// Rotate), the window SDL describes is the physical one, in the other
// aspect. ge's build force-includes this header into the game's C++ and
// Objective-C++ translation units (Module.mk, cmake/android-arm64.cmake, the
// iOS project generator), so these calls describe the frame the game draws
// instead:
//
//   SDL_GetWindowSize, SDL_GetWindowSizeInPixels      swapped
//   SDL_GetWindowSafeArea                              in frame coordinates
//   SDL_GetCurrentDisplayOrientation                   the frame's orientation
//   SDL_GetDisplayBounds, SDL_GetDisplayUsableBounds   swapped
//   SDL_GetCurrentDisplayMode, SDL_GetDesktopDisplayMode  swapped
//   SDL_GetMouseState, SDL_GetRelativeMouseState       in frame points
//   SDL_GetTouchFingers                                in frame coordinates
//   SDL_SetTextInputArea, SDL_GetTextInputArea         taken / given in frame coordinates
//   SDL_WarpMouseInWindow                              taken in frame points
//
// Mouse positions and deltas use points even on unrotated Android windows. Events, the
// Context and parallax are converted by the host itself and need nothing
// here. SDL_GetSensorData passes through: it is in the device's frame, and
// code that frames it by SDL_GetCurrentDisplayOrientation (as above) gets the
// frame's screen axes.
//
// Reaching the real OS. These are function-like macros, so the real call is
// the name in parentheses: `(SDL_GetWindowSize)(win, &w, &h)` returns the
// physical window. ge/presentation.h converts between the two frames.
//
// ge's own sources are built with GE_BUILDING_ENGINE and never see the
// rename; neither does C code (SDL itself, box2d) nor a server build, whose
// frames are never rotated.
#pragma once

#if defined(__cplusplus) && !defined(GE_BUILDING_ENGINE) && !defined(GE_SERVER_BUILD)

// SDL's real prototypes first, under their real names; the include guards
// keep later includes from re-declaring them under the new ones.
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_touch.h>
#include <SDL3/SDL_video.h>

extern "C" {
bool ge_present_SDL_GetWindowSize(SDL_Window* window, int* w, int* h);
bool ge_present_SDL_GetWindowSizeInPixels(SDL_Window* window, int* w, int* h);
bool ge_present_SDL_GetWindowSafeArea(SDL_Window* window, SDL_Rect* rect);
SDL_DisplayOrientation ge_present_SDL_GetCurrentDisplayOrientation(SDL_DisplayID displayID);
bool ge_present_SDL_GetDisplayBounds(SDL_DisplayID displayID, SDL_Rect* rect);
bool ge_present_SDL_GetDisplayUsableBounds(SDL_DisplayID displayID, SDL_Rect* rect);
const SDL_DisplayMode* ge_present_SDL_GetCurrentDisplayMode(SDL_DisplayID displayID);
const SDL_DisplayMode* ge_present_SDL_GetDesktopDisplayMode(SDL_DisplayID displayID);
SDL_MouseButtonFlags ge_present_SDL_GetMouseState(float* x, float* y);
SDL_MouseButtonFlags ge_present_SDL_GetRelativeMouseState(float* x, float* y);
SDL_Finger** ge_present_SDL_GetTouchFingers(SDL_TouchID touchID, int* count);
bool ge_present_SDL_SetTextInputArea(SDL_Window* window, const SDL_Rect* rect, int cursor);
bool ge_present_SDL_GetTextInputArea(SDL_Window* window, SDL_Rect* rect, int* cursor);
void ge_present_SDL_WarpMouseInWindow(SDL_Window* window, float x, float y);
}

#define SDL_GetWindowSize(...) ge_present_SDL_GetWindowSize(__VA_ARGS__)
#define SDL_GetWindowSizeInPixels(...) ge_present_SDL_GetWindowSizeInPixels(__VA_ARGS__)
#define SDL_GetWindowSafeArea(...) ge_present_SDL_GetWindowSafeArea(__VA_ARGS__)
#define SDL_GetCurrentDisplayOrientation(...) ge_present_SDL_GetCurrentDisplayOrientation(__VA_ARGS__)
#define SDL_GetDisplayBounds(...) ge_present_SDL_GetDisplayBounds(__VA_ARGS__)
#define SDL_GetDisplayUsableBounds(...) ge_present_SDL_GetDisplayUsableBounds(__VA_ARGS__)
#define SDL_GetCurrentDisplayMode(...) ge_present_SDL_GetCurrentDisplayMode(__VA_ARGS__)
#define SDL_GetDesktopDisplayMode(...) ge_present_SDL_GetDesktopDisplayMode(__VA_ARGS__)
#define SDL_GetMouseState(...) ge_present_SDL_GetMouseState(__VA_ARGS__)
#define SDL_GetRelativeMouseState(...) ge_present_SDL_GetRelativeMouseState(__VA_ARGS__)
#define SDL_GetTouchFingers(...) ge_present_SDL_GetTouchFingers(__VA_ARGS__)
#define SDL_SetTextInputArea(...) ge_present_SDL_SetTextInputArea(__VA_ARGS__)
#define SDL_GetTextInputArea(...) ge_present_SDL_GetTextInputArea(__VA_ARGS__)
#define SDL_WarpMouseInWindow(...) ge_present_SDL_WarpMouseInWindow(__VA_ARGS__)

#endif
