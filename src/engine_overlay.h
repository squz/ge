// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// The engine's own layer over a debug build: what ge has to say to whoever is
// playing, drawn by the render host after the game's last draw, in the pass
// the game has already given up. Private to ge: no game can see it, cause it
// or ask about it, and no engine screenshot has it (the host leaves it out of
// the frame it captures).
//
// Drawn in the pass that is already open rather than one of its own: a second
// pass would make a tile-based GPU store and reload the whole frame.

#pragma once

#include "commentary_mark.h"

#include <ge/SessionHost.h>

#include <atomic>
#include <cstdint>
#include <string_view>

namespace ge::detail {

// The white flash that says "take a screenshot" was heard: full white on its
// first frame, gone on the tenth after that.
class ScreenshotFlash {
public:
    static constexpr int kFrames = 10;
    // Repeated full-screen flashes above three a second can bring on a seizure,
    // so they stay under it however often one is asked for.
    static constexpr std::uint64_t kLeastGapMs = 500;

    void begin(std::uint64_t nowMs) {
        if (begun_ && nowMs - at_ < kLeastGapMs) return;
        begun_ = true;
        at_ = nowMs;
        left_ = kFrames;
    }
    // A frame is still owed: a fading one, or the first without any white.
    bool pending() const { return left_ >= 0; }
    // How white this frame is.
    float level() const { return left_ > 0 ? float(left_) / float(kFrames) : 0.f; }
    // This frame was put on the screen: on to the next one. Not before, or a
    // frame the system dropped could be the clean one, and leave a veil.
    void shown() {
        if (left_ >= 0) --left_;
    }

private:
    bool begun_ = false;
    std::uint64_t at_ = 0;
    int left_ = -1;
};

struct EngineOverlay {
    std::string_view toast;     // lines near the bottom of the safe area
    float toastBelow = 0.f;     // a y in points they stay above; 0: none
    commentary::Status mic;     // the microphone's dot
    SessionHostConfig::MicDot micDot;
    float flash = 0.f;          // 0..1
    int recLeft = -1;           // seconds of video still to record; -1: none
};

// Draw it, and the perf HUD when it is enabled and the game's own flush() did
// not draw it this frame, into the open pass. With nothing to show it touches
// no GPU state and allocates nothing. Game thread. src/debug.cpp.
#ifndef NDEBUG
void drawEngineOverlay(const Context& ctx, const EngineOverlay& o);
#endif

} // namespace ge::detail
