// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#include "GlassFx.h"

#include <ge/haptics.h>
#include <ge/system_ui.h>

#include <SDL3/SDL.h>
#include <spdlog/spdlog.h>

#include <cstdlib>
#include <optional>

namespace tiltbuggy {

namespace {

// Below this approach speed a wall touch is a graze, not a hit (m/s).
constexpr float kHitSpeedMin = 1.5f;
// At or above this it is a heavy hit.
constexpr float kHitSpeedHeavy = 5.0f;
// One haptic per bounce: a fresh hit within this window is the same one.
constexpr std::uint64_t kHapticCooldownMs = 150;

// One demo step per tap: a second pointer-down within this window (a touch
// echoed as a mouse press, or a double tap) is the same tap.
constexpr std::uint64_t kTapDebounceMs = 400;

// GLASS_FX_DEMO=auto: the first step runs this long after the first frame
// (the glass has attached by then), the rest at kAutoStepMs intervals, once.
constexpr std::uint64_t kAutoFirstStepMs = 10000;
constexpr std::uint64_t kAutoStepMs = 8000;

constexpr int kDemoSteps = 6;
constexpr const char* kShareText = "I'm racing a buggy in TiltBuggy";
constexpr const char* kShareUrl = "https://github.com/squz/ge";
constexpr const char* kOpenUrl = "https://example.com/?from=tiltbuggy-glassfx";

} // namespace

GlassFx::GlassFx() {
    const char* d = std::getenv("GLASS_FX_DEMO");
    demo_ = d && *d && *d != '0';
    auto_ = demo_ && std::string(d) == "auto";
    token_ = "tiltbuggy-glassfx-" + std::to_string(SDL_GetTicksNS());
    if (auto_) SPDLOG_INFO("GlassFx: demo on (auto) — one effect every {} s", kAutoStepMs / 1000);
    else if (demo_) SPDLOG_INFO("GlassFx: demo on — each playfield tap runs the next effect");
}

void GlassFx::update() {
    if (!auto_ || step_ >= kDemoSteps) return;
    const std::uint64_t now = SDL_GetTicks();
    if (autoStartMs_ == 0) autoStartMs_ = now;
    if (now - autoStartMs_ >= kAutoFirstStepMs + std::uint64_t(step_) * kAutoStepMs)
        runStep();
}

void GlassFx::onWallHit(float approachSpeed) {
    if (approachSpeed < kHitSpeedMin) return;
    const std::uint64_t now = SDL_GetTicks();
    if (now - lastHapticMs_ < kHapticCooldownMs) return;
    lastHapticMs_ = now;
    const bool heavy = approachSpeed >= kHitSpeedHeavy;
    SPDLOG_INFO("GlassFx: wall hit {:.1f} m/s → haptic impact-{}", approachSpeed,
                heavy ? "heavy" : "medium");
    ge::haptics::impact(heavy ? ge::haptics::Impact::Heavy : ge::haptics::Impact::Medium);
}

bool GlassFx::onTap() {
    if (!demo_ || auto_) return false;
    const std::uint64_t now = SDL_GetTicks();
    if (lastTapMs_ != 0 && now - lastTapMs_ < kTapDebounceMs) return true;
    lastTapMs_ = now;
    runStep();
    return true;
}

void GlassFx::runStep() {
    const int step = step_ % kDemoSteps;
    ++step_;
    switch (step) {
    case 0: {
        const bool ok = SDL_SetClipboardText(token_.c_str());
        SPDLOG_INFO("GlassFx step 1: SDL_SetClipboardText('{}') → {}", token_, ok);
        break;
    }
    case 1:
        SPDLOG_INFO("GlassFx step 2: ge::clipboard::getText requested");
        ge::clipboard::getText([](std::optional<std::string> text) {
            if (text) SPDLOG_INFO("GlassFx step 2: clipboard read back '{}'", *text);
            else SPDLOG_INFO("GlassFx step 2: clipboard read back nothing");
        });
        break;
    case 2:
        SPDLOG_INFO("GlassFx step 3: haptic notify-success");
        ge::haptics::notification(ge::haptics::Notification::Success);
        break;
    case 3:
        SPDLOG_INFO("GlassFx step 4: ge::share → {}",
                    ge::share(kShareText, kShareUrl));
        break;
    case 4:
        SPDLOG_INFO("GlassFx step 5: ge::requestReview → {}", ge::requestReview());
        break;
    case 5: {
        const bool ok = SDL_OpenURL(kOpenUrl);
        SPDLOG_INFO("GlassFx step 6: SDL_OpenURL('{}') → {}", kOpenUrl, ok);
        break;
    }
    }
}

} // namespace tiltbuggy
