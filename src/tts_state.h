// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// The state machine behind one platform utterance, shared by the Apple
// backend (tts_apple.mm) and its unit test (tts_state_test.cpp). Android keeps
// the same rule in GeTts.java's `mark`: a stop or a failure is final, and an
// engine callback that arrives afterwards (didStart, didFinish, onDone,
// onStop) cannot undo it. A callback for an older utterance changes nothing.
// Debug builds only.

#pragma once

#ifndef NDEBUG

#include <cstdint>
#include <mutex>
#include <string>

namespace ge::tts::platform {

class UtteranceState {
public:
    enum : int { Waiting = 0, Speaking = 1, Finished = 2, Failed = 3, Stopped = 4 };

    // A new utterance replaces whatever came before.
    void begin(std::uint64_t id) {
        std::lock_guard lk(mu_);
        id_ = id;
        state_ = Waiting;
        error_.clear();
    }

    // Whether the engine may be started for `id`: it is current and nothing
    // (a stop, a failure) has happened to it since begin().
    bool startable(std::uint64_t id) const {
        std::lock_guard lk(mu_);
        return id == id_ && state_ == Waiting;
    }

    // The engine started speaking `id`.
    bool started(std::uint64_t id) { return move(id, Speaking, {}, /*fromWaiting=*/true); }
    // The engine finished `id`.
    bool finished(std::uint64_t id) { return move(id, Finished, {}, false); }
    // `id` was cancelled by the engine (including by our own stop).
    bool cancelled(std::uint64_t id) { return move(id, Stopped, {}, false); }
    // `id` cannot be spoken.
    bool failed(std::uint64_t id, const std::string& why) { return move(id, Failed, why, false); }
    // The app asked to stop whatever is current.
    bool stop() {
        std::lock_guard lk(mu_);
        return moveLocked(id_, Stopped, {}, false);
    }

    struct Snapshot {
        std::uint64_t id;
        int state;
        std::string error;
    };
    Snapshot snapshot() const {
        std::lock_guard lk(mu_);
        return {id_, state_, error_};
    }

private:
    bool move(std::uint64_t id, int to, const std::string& why, bool fromWaiting) {
        std::lock_guard lk(mu_);
        return moveLocked(id, to, why, fromWaiting);
    }
    // Only a live utterance (waiting or speaking) moves, and only for its own
    // id. Stopped, Failed and Finished are final.
    bool moveLocked(std::uint64_t id, int to, const std::string& why, bool fromWaiting) {
        if (id != id_) return false;
        if (state_ != Waiting && state_ != Speaking) return false;
        if (fromWaiting && state_ != Waiting) return false;
        state_ = to;
        error_ = why;
        return true;
    }

    mutable std::mutex mu_;
    std::uint64_t id_ = 0;
    int state_ = Waiting;
    std::string error_;
};

} // namespace ge::tts::platform

#endif
