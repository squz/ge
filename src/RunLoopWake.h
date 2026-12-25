// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <ge/SessionHost.h>

#include <SDL3/SDL_events.h>

namespace ge::detail {

// Wake a run loop that idles between frames (render on demand), from any
// thread. The host drops the event; whoever wakes it has already stored what
// the next pass is to find.
inline void wakeRunLoop() {
    SDL_Event e{};
    e.type = SDL_EVENT_USER;
    e.user.code = Context::kRedrawEventCode;
    SDL_PushEvent(&e);
}

} // namespace ge::detail
