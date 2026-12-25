// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T44 The queue between the thread that sees a system Back (Android's UI
// thread) and the game thread that answers it.
//
// ge owns system Back. On Android every Back, whether the button, the gesture
// or a legacy KEYCODE_BACK, reaches GeActivity.handleBack and nothing else:
// SDL and the game never see it on their own. handleBack asks press() once per
// press, and each press ends as exactly one of
//
//   Queued    the game has RunConfig::onBackPressed; it runs once, on the game
//             thread, for this press.
//   Ignored   the game is starting or shutting down, so nobody can answer yet.
//             Nothing happens: a press at a loading screen must not send the
//             game away, and one during shutdown must not outlive the session.
//   Unclaimed the running game has no handler. The activity decides (it leaves
//             the game).

#pragma once

#include <mutex>
#include <utility>

namespace ge::detail {

class BackPresses {
public:
    // The values cross JNI (GeActivity.BACK_*).
    enum class Answer : int { Unclaimed = 0, Queued = 1, Ignored = 2 };

    // Game thread: the game is running and can answer.
    void open(bool hasHandler) {
        std::lock_guard<std::mutex> lk(mu_);
        state_ = hasHandler ? State::Handled : State::Unhandled;
    }

    // Game thread: the run loop is over. Drops presses it never got to, so
    // they cannot reach the process's next session.
    void close() {
        std::lock_guard<std::mutex> lk(mu_);
        state_ = State::Closed;
        pending_ = 0;
    }

    // Any thread: one system Back.
    Answer press() {
        std::lock_guard<std::mutex> lk(mu_);
        if (state_ == State::Closed) return Answer::Ignored;
        if (state_ == State::Unhandled) return Answer::Unclaimed;
        ++pending_;
        return Answer::Queued;
    }

    // Any thread: a Back a stream viewer already passed to us. It is not asked
    // for an answer; the viewer's own device keeps its task navigation.
    void inject() {
        std::lock_guard<std::mutex> lk(mu_);
        ++pending_;
    }

    // Game thread: how many presses arrived since the last call.
    int take() {
        std::lock_guard<std::mutex> lk(mu_);
        return std::exchange(pending_, 0);
    }

private:
    enum class State { Closed, Unhandled, Handled };
    std::mutex mu_;
    State state_ = State::Closed;
    int pending_ = 0;
};

// Game thread: runs `handler` once per press. A handler that returns false has
// no use for Back, so `leave` runs and the presses behind it are dropped: the
// player is already on the way out. Returns whether a handler ran, that is
// whether the screen may need a new frame.
template <class Handler, class Leave>
bool drainBackPresses(BackPresses& presses, const Handler& handler, Leave&& leave) {
    const int n = presses.take();
    if (n == 0 || !handler) return false;
    for (int i = 0; i < n; ++i) {
        if (!handler()) {
            leave();
            break;
        }
    }
    return true;
}

} // namespace ge::detail
