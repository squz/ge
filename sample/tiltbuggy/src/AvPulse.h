// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// AV_PULSE=1 — audio/video sync probe for streamed sessions (ge 🎯T218).
// AV_PULSE=tap — the same pulse on every touch instead of a timer (🎯T128.11).
//
// Once a period (AV_PULSE_MS, default 1000) the app plays a 50 ms 2 kHz tone
// through its own SDL audio device — opened and registered with ge::audio
// exactly as a game's would be — and draws a full-screen white flash on the
// same frame. Each pulse logs
//   AVPULSE pid=<pid> n=<i> event_us=<unix µs when the tone was queued>
// so the end-to-end audio latency (event → device speaker, e.g. via a
// microphone on the server host's clock) and the audio/video offset on the
// glass can be measured.
#pragma once

#include <ge/SessionHost.h>

#include <memory>

#include <SDL3/SDL_events.h>

namespace tiltbuggy {

class AvPulse {
public:
    // nullptr unless AV_PULSE is set.
    static std::unique_ptr<AvPulse> fromEnv();
    ~AvPulse();

    void update(float dt);                    // onUpdate: fires pulses
    // AV_PULSE=tap (🎯T128.11): pulse on each finger / mouse down instead of
    // on a timer, so touch-to-glass latency can be read off the player's
    // own clock (its touch time vs the flash frame's present).
    void onEvent(const SDL_Event& e);
    void drawFlash(const ge::Context& c);     // inside the swapchain pass

private:
    AvPulse();
    void fire(const char* cause);
    struct M;
    std::unique_ptr<M> m;
};

} // namespace tiltbuggy
