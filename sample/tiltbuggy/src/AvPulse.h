// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// AV_PULSE=1 — audio/video sync probe for streamed sessions (ge 🎯T218).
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

namespace tiltbuggy {

class AvPulse {
public:
    // nullptr unless AV_PULSE is set.
    static std::unique_ptr<AvPulse> fromEnv();
    ~AvPulse();

    void update(float dt);                    // onUpdate: fires pulses
    void drawFlash(const ge::Context& c);     // inside the swapchain pass

private:
    AvPulse();
    struct M;
    std::unique_ptr<M> m;
};

} // namespace tiltbuggy
