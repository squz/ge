// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <functional>
#include <utility>

union SDL_Event;

namespace ge {

// A synchronous pointer press or release delivered to RunConfig::onEvent.
// Bind the action of a specific button or menu item. Invoking the bound
// callback at startup, on a timer, during a hint, script or app-channel
// injection, or on another thread does nothing.
// Pass the gesture by reference through synchronous helpers only.
class UserGesture final {
public:
    UserGesture(const UserGesture&) = delete;
    UserGesture& operator=(const UserGesture&) = delete;

    static std::function<void()> bind(std::function<void(const UserGesture&)> action) {
        return [action = std::move(action)] {
            if (!action) return;
            if (!current_) return logRejected();
            action(*current_);
        };
    }

    bool active() const {
        // At -O2 a reference is assumed non-null. Keep liveness independent
        // of the pointer comparison so an idle null cannot match current_.
        return live_ && current_ == this;
    }

private:
    static void logRejected();

    // Hidden from ordinary lookup. Only the engine declares the dispatcher,
    // whose single definition lives alongside the real restore operation.
    friend void dispatchUserGesture(const SDL_Event&, const std::function<void(const SDL_Event&)>&);

    // Nesting a non-pointer event must mask an outer gesture. Restore the
    // previous dispatch on every exit, including an exception in the game.
    explicit UserGesture(bool pointer)
        : previous_(std::exchange(current_, pointer ? this : nullptr)) {
        live_ = pointer;
    }
    ~UserGesture() {
        current_ = previous_;
        live_ = previous_ != nullptr;
    }

    inline static thread_local bool live_ = false;

    inline static thread_local const UserGesture* current_ = nullptr;
    const UserGesture* previous_;
};

} // namespace ge
