// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T219.2 / 🎯T219.5 proving ground: device effects from a game event.
//
// Always on: a wall hit plays an impact haptic scaled by approach speed.
// In a streamed session it plays on the glass; on the server host it never
// does.
//
// GLASS_FX_DEMO=1 additionally turns every playfield tap into the next
// system-UI effect, in a fixed cycle, logging each step. GLASS_FX_DEMO=auto
// runs the six steps once on a timer instead (for glasses a script cannot
// tap, such as an iPad over USB):
//   1. clipboard set     (raw SDL_SetClipboardText — exercises the redirect)
//   2. clipboard get     (ge::clipboard::getText — the async read)
//   3. haptic            (ge::haptics::notification(Success))
//   4. share sheet       (ge::share)
//   5. review prompt     (ge::requestReview)
//   6. open URL          (raw SDL_OpenURL — exercises the redirect)
#pragma once

#include <cstdint>
#include <string>

namespace tiltbuggy {

class GlassFx {
public:
    GlassFx();

    // Fastest wall approach speed this frame (Scene::takeWallHitSpeed).
    void onWallHit(float approachSpeed);

    // A pointer went down on the playfield. Returns true when the demo
    // consumed it (GLASS_FX_DEMO set).
    bool onTap();

    // Every frame: advances the GLASS_FX_DEMO=auto timer.
    void update();

private:
    void runStep();

    bool demo_ = false;
    bool auto_ = false;
    std::uint64_t autoStartMs_ = 0;
    int step_ = 0;
    std::uint64_t lastHapticMs_ = 0;
    std::uint64_t lastTapMs_ = 0;
    std::string token_;  // unique clipboard payload for this run
};

} // namespace tiltbuggy
