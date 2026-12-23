// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// The platform half of ge::tts (src/tts.cpp): tts_android.cpp, tts_apple.mm,
// and a stand-in that cannot speak everywhere else. Debug builds only.

#pragma once

#ifndef NDEBUG

#include <cstdint>
#include <string>

namespace ge::tts::platform {

// What the platform says about the utterance it was last given.
struct Report {
    std::uint64_t utterance = 0;
    // 0 waiting for the engine, 1 speaking, 2 finished, 3 failed, 4 stopped.
    int state = 0;
    bool volumeZero = false;
    std::string error;
};

void say(const std::string& text, std::uint64_t utterance);
void stop();
Report report();

} // namespace ge::tts::platform

#endif
