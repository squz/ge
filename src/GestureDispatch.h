// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <ge/UserGesture.h>
#include <ge/hint_input.h>
#include "render/SensorControl.h"
#include <SDL3/SDL_events.h>

namespace ge {

void dispatchUserGesture(const SDL_Event&, const std::function<void(const SDL_Event&)>&);

namespace detail {

// Both ge::Button (release) and custom menus (press or release) run inside
// this dispatch. Motion, cancellation and lifecycle events grant no gesture.
struct GestureDispatch {
    using Handler = std::function<void(const SDL_Event&)>;

    static bool isPointerAction(const SDL_Event& e) {
        // InputScript leaves the device id zero (invalid in SDL), including
        // when a player forwards its scripted events across the bridge.
        switch (e.type) {
        case SDL_EVENT_FINGER_DOWN:
        case SDL_EVENT_FINGER_UP:
            return e.tfinger.touchID != 0 && e.tfinger.touchID != SDL_MOUSE_TOUCHID &&
                   e.tfinger.touchID != hint::kSyntheticTouchId &&
                   e.tfinger.touchID != kAppChannelTouchId;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            return e.button.which != SDL_TOUCH_MOUSEID;
        default:
            return false;
        }
    }

    static Handler wrap(Handler handler) {
        if (!handler) return {};
        return [handler = std::move(handler)](const SDL_Event& e) {
            dispatchUserGesture(e, handler);
        };
    }
};

} // namespace detail
} // namespace ge
