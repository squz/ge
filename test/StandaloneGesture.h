// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// For a consumer's recording store only. Include in exactly one test TU,
// compiled with -DGE_STANDALONE_IAP_TEST and SDL headers. The test can
// keep -DNDEBUG to exercise its release code. Never link with libge's IAP.
#pragma once

#ifndef GE_STANDALONE_IAP_TEST
#error "StandaloneGesture requires GE_STANDALONE_IAP_TEST"
#endif

#include <ge/UserGesture.h>
#include <SDL3/SDL_events.h>

namespace ge {

// The recording store runs without the engine logger.
void UserGesture::logRejected() {}

// Deliberately strong, with the same signature as the definition in
// iap.cpp. Pulling in the real restore must cause a duplicate symbol.
void dispatchUserGesture(const SDL_Event& e, const std::function<void(const SDL_Event&)>& handler) {
    const UserGesture scope(true);
    handler(e);
}

namespace testing {
inline void tap(const std::function<void(const UserGesture&)>& action) {
    const auto bound = UserGesture::bind(action);
    SDL_Event e{};
    e.type = SDL_EVENT_FINGER_UP;
    dispatchUserGesture(e, [&](const SDL_Event&) { bound(); });
}
} // namespace testing
} // namespace ge
