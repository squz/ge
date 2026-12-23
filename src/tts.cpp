// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// ge::tts: see include/ge/tts.h. Compiled out entirely under NDEBUG.

#include <ge/tts.h>

#ifndef NDEBUG

#include "tts_platform.h"

#include <SDL3/SDL_timer.h>

#include <mutex>

namespace ge::tts {

namespace {

struct State {
    std::mutex mu;
    std::uint64_t next = 0;
    Status last;
    std::uint64_t polledAt = 0;
};

State& st() {
    static State s;
    return s;
}

Phase phaseOf(int state) {
    switch (state) {
    case 1: return Phase::Speaking;
    case 2: return Phase::Finished;
    case 3: return Phase::Failed;
    case 4: return Phase::Stopped;
    default: return Phase::Pending;
    }
}

// The platform's word on the current utterance, folded into `last`. A report
// about an older utterance says nothing about this one.
void refresh(State& s) {
    const platform::Report r = platform::report();
    s.last.volumeZero = r.volumeZero;
    if (s.last.utterance == 0 || r.utterance != s.last.utterance) return;
    s.last.phase = phaseOf(r.state);
    s.last.error = r.state == 3 ? r.error : std::string();
}

} // namespace

std::uint64_t say(const std::string& text) {
    State& s = st();
    std::lock_guard lk(s.mu);
    const std::uint64_t id = ++s.next;
    s.last = Status{Phase::Pending, id, {}, s.last.volumeZero};
    s.polledAt = 0;
    platform::say(text, id);
    return id;
}

void stop() {
    State& s = st();
    std::lock_guard lk(s.mu);
    platform::stop();
    if (s.last.phase == Phase::Pending || s.last.phase == Phase::Speaking) s.last.phase = Phase::Stopped;
}

Status status() {
    State& s = st();
    std::lock_guard lk(s.mu);
    const std::uint64_t now = SDL_GetTicks();
    if (s.polledAt == 0 || now - s.polledAt >= 50) {
        s.polledAt = now ? now : 1;
        refresh(s);
    }
    return s.last;
}

bool speaking() {
    const Phase p = status().phase;
    return p == Phase::Pending || p == Phase::Speaking;
}

} // namespace ge::tts

#if !defined(__ANDROID__) && !defined(__APPLE__)
// No speech on this platform (web): every utterance fails, and says why.
namespace ge::tts::platform {
namespace {
std::uint64_t g_last = 0;
}
void say(const std::string&, std::uint64_t utterance) { g_last = utterance; }
void stop() {}
Report report() { return {g_last, g_last ? 3 : 0, false, "no speech engine"}; }
} // namespace ge::tts::platform
#endif

#else  // NDEBUG

namespace ge::tts {
std::uint64_t say(const std::string&) { return 0; }
void stop() {}
bool speaking() { return false; }
Status status() { return {}; }
} // namespace ge::tts

#endif
