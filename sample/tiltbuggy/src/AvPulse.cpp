// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#include "AvPulse.h"

#include <ge/audio.h>
#include <ge/ortho.h>
#include <ge/sprite.h>
#include <ge/svg.h>
#include <ge/transform.h>

#include <SDL3/SDL.h>
#include <spdlog/spdlog.h>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <numbers>
#include <unistd.h>
#include <string>
#include <string_view>
#include <vector>

namespace tiltbuggy {

namespace {
constexpr int kRate = 48000;
constexpr float kToneHz = 2000.0f;
constexpr float kToneSec = 0.050f;
constexpr float kRampSec = 0.002f;
constexpr float kAmplitude = 0.8f;
constexpr int kFlashFrames = 3;
constexpr float kDefaultPeriodSec = 1.0f;
// The first pulse waits for the stream to settle.
constexpr float kFirstPulseSec = 3.0f;
} // namespace

struct AvPulse::M {
    bool audioInit = false;
    SDL_AudioDeviceID dev = 0;
    SDL_AudioStream* stream = nullptr;
    ge::audio::Registration reg;
    std::vector<float> tone;
    float period = kDefaultPeriodSec;
    float untilNext = kFirstPulseSec;
    int pulses = 0;
    int flashLeft = 0;
    bool onTap = false;
    ge::Sprite white;
    ge::SpriteBatch batch;
};

AvPulse::AvPulse() : m(std::make_unique<M>()) {}

AvPulse::~AvPulse() {
    m->reg = {};
    // SDL_Quit frees every audio stream and device itself; once SDL audio is
    // down the handles are dangling, so only release them while it is up.
    if (SDL_WasInit(SDL_INIT_AUDIO) == 0) return;
    if (m->stream) SDL_DestroyAudioStream(m->stream);
    if (m->dev) SDL_CloseAudioDevice(m->dev);
    if (m->audioInit) SDL_QuitSubSystem(SDL_INIT_AUDIO);
}

std::unique_ptr<AvPulse> AvPulse::fromEnv() {
    if (!std::getenv("AV_PULSE")) return nullptr;
    std::unique_ptr<AvPulse> p(new AvPulse());
    p->m->onTap = std::string_view(std::getenv("AV_PULSE")) == "tap";
    if (const char* ms = std::getenv("AV_PULSE_MS"); ms && std::atoi(ms) > 0)
        p->m->period = float(std::atoi(ms)) / 1000.0f;
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        SPDLOG_ERROR("AvPulse: SDL audio init failed: {}", SDL_GetError());
        return p;
    }
    p->m->audioInit = true;
    const SDL_AudioSpec spec{SDL_AUDIO_F32, 1, kRate};
    p->m->dev = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, nullptr);
    p->m->stream = SDL_CreateAudioStream(&spec, nullptr);
    if (!p->m->dev || !p->m->stream || !SDL_BindAudioStream(p->m->dev, p->m->stream)) {
        SPDLOG_ERROR("AvPulse: audio open failed: {}", SDL_GetError());
        return p;
    }
    p->m->reg = ge::audio::registerDevice(p->m->dev);
    const int n = int(kToneSec * kRate);
    const int ramp = int(kRampSec * kRate);
    p->m->tone.resize(size_t(n));
    for (int i = 0; i < n; ++i) {
        const float env = std::min({1.0f, float(i) / ramp, float(n - 1 - i) / ramp});
        p->m->tone[size_t(i)] = kAmplitude * env *
            std::sin(2.0f * std::numbers::pi_v<float> * kToneHz * float(i) / kRate);
    }
    SPDLOG_INFO("AvPulse: on — {:.0f} ms tone + flash {} (device {}, driver {})",
                kToneSec * 1000,
                p->m->onTap ? std::string("on every touch")
                            : fmt::format("every {:.2f}s", p->m->period),
                p->m->dev, SDL_GetCurrentAudioDriver());
    return p;
}

void AvPulse::update(float dt) {
    if (m->onTap) return;
    m->untilNext -= dt;
    if (m->untilNext > 0.0f) return;
    m->untilNext += m->period;
    fire("timer");
}

void AvPulse::onEvent(const SDL_Event& e) {
    if (!m->onTap) return;
    if (e.type == SDL_EVENT_FINGER_DOWN ||
        (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.which != SDL_TOUCH_MOUSEID))
        fire("tap");
}

void AvPulse::fire(const char* cause) {
    if (m->stream)
        SDL_PutAudioStreamData(m->stream, m->tone.data(),
                               int(m->tone.size() * sizeof(float)));
    using namespace std::chrono;
    const auto us = duration_cast<microseconds>(system_clock::now().time_since_epoch()).count();
    m->flashLeft = kFlashFrames;
    SPDLOG_INFO("AVPULSE pid={} n={} event_us={} cause={}", getpid(), ++m->pulses, us, cause);
}

void AvPulse::drawFlash(const ge::Context& c) {
    if (m->flashLeft <= 0) return;
    --m->flashLeft;
    if (m->white.tex.id == SG_INVALID_ID)
        m->white = ge::rasterizeSvg(
            R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="4" height="4"><rect width="4" height="4" fill="#fff"/></svg>)SVG",
            4, 4);
    const ge::Rect full = c.fullRectInPts();
    m->batch.addSprite(ge::frame(full), m->white, 0xFFFFFFFFu);
    m->batch.submit(ge::ortho::pixelOrtho(full.w, full.h));
}

} // namespace tiltbuggy
