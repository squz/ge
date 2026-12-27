// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <ge/UserGesture.h>
#include <SDL3/SDL_events.h>

namespace ge::detail {

// Both ge::Button (release) and custom menus (press or release) run inside
// this dispatch. Motion, cancellation and lifecycle events grant no gesture.
struct GestureDispatch {
    using Handler = std::function<void(const SDL_Event&)>;

    static Handler wrap(Handler handler) {
        if (!handler) return {};
        return [handler = std::move(handler)](const SDL_Event& e) {
            const bool finger = e.type == SDL_EVENT_FINGER_DOWN || e.type == SDL_EVENT_FINGER_UP;
            const bool mouse = (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
                                e.type == SDL_EVENT_MOUSE_BUTTON_UP) &&
                               e.button.which != SDL_TOUCH_MOUSEID;
            const UserGesture scope(finger || mouse);
            handler(e);
        };
    }
};

} // namespace ge::detail
