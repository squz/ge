// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <ge/hint_input.h>
#include <SDL3/SDL_events.h>

namespace ge::detail {

inline constexpr SDL_TouchID kAppChannelTouchId = 0x1ABC;

// Only device touches can authorize an action. Coordinate space is a
// separate concern: InputScript uses the surface, hints and RPCs the frame.
enum class TouchSource { Device, SyntheticSurface, SyntheticFrame };

inline TouchSource touchSource(const SDL_TouchFingerEvent& finger) {
    if (finger.touchID == kAppChannelTouchId || finger.touchID == hint::kSyntheticTouchId)
        return TouchSource::SyntheticFrame;
    // SDL delivers device contacts to a window. GE injectors start with
    // zeroed events, so assigning a new touch id alone cannot grant access.
    // A forwarded SDL event keeps the player's window id.
    if (!finger.windowID || !finger.touchID || finger.touchID == SDL_MOUSE_TOUCHID)
        return TouchSource::SyntheticSurface;
    return TouchSource::Device;
}

} // namespace ge::detail
