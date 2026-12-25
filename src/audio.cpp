// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// ge::audio — core state machine for engine-driven audio pause/resume.
//
// Two orthogonal "silence reasons" must BOTH be absent before audio plays:
//   1. Background: app is not in the foreground.
//   2. Focus lost: platform audio focus was taken by another app.
//
// Both are tracked as reference counts so nested calls don't accidentally
// re-enable audio mid-interruption. The SDL operations (Pause/Resume) are
// thread-safe per SDL3 docs; the global mutex protects the device list and
// the count pair, not the SDL call itself.

#include <ge/audio.h>

#include <SDL3/SDL.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace ge::audio {

namespace detail {
// The app-channel address a launch injected, for dev builds only. A store build
// has no Spyder surface, and the literal "SPYDER_APP_CHANNEL" in its libge.a is
// what the iOS "Verify prebuilt cook" phase and the Android release-clean check
// refuse, so a store build never names the variable at all.
const char* appChannelEnv() {
#if defined(GE_SERVER_BUILD) || defined(NDEBUG)
    return nullptr;
#else
    return std::getenv("SPYDER_APP_CHANNEL");
#endif
}

bool mutedAtStart(const char* audioMuted, const char* appChannel) {
    if (audioMuted) return std::strcmp(audioMuted, "1") == 0;
#if defined(GE_SERVER_BUILD) || defined(NDEBUG)
    // Store builds contain no Spyder surface; use GE_AUDIO_MUTED for
    // their external tests. Stream servers feed a separate player.
    (void)appChannel;
    return false;
#else
    // A run spyder launched is muted. A dev build that dials in on its own
    // (SPYDER_DIAL) is usually the owner playing it by hand, so it stays
    // audible; spyder mutes it over the channel (audio_set_muted) if needed.
    return appChannel && *appChannel;
#endif
}
} // namespace detail

namespace {

struct State {
    std::mutex mu;
    std::vector<SDL_AudioDeviceID> devices;
    bool outputMuted = detail::mutedAtStart(std::getenv("GE_AUDIO_MUTED"),
                                            detail::appChannelEnv());
    // Commentary's duck (1: none). Applied with the mute through the same
    // saved gain, so the game's own gain comes back exactly.
    float duck = 1.f;
    std::unordered_map<SDL_AudioDeviceID, float> gainBeforeMute;

    bool syncOutputGain(SDL_AudioDeviceID device) {
        if (outputMuted || duck < 1.f) {
            if (!gainBeforeMute.contains(device)) {
                const float gain = SDL_GetAudioDeviceGain(device);
                if (gain < 0.f) return false;
                gainBeforeMute.emplace(device, gain);
            }
            return SDL_SetAudioDeviceGain(device, outputMuted ? 0.f : gainBeforeMute[device] * duck);
        }
        return restoreOutputGain(device);
    }

    bool restoreOutputGain(SDL_AudioDeviceID device) {
        const auto it = gainBeforeMute.find(device);
        if (it == gainBeforeMute.end()) return true;
        if (!SDL_SetAudioDeviceGain(device, it->second)) return false;
        gainBeforeMute.erase(it);
        return true;
    }

    void unregisterDevice(SDL_AudioDeviceID device) {
        if (!restoreOutputGain(device))
            SPDLOG_WARN("ge::audio: restoring device {} gain failed: {}", device, SDL_GetError());
        gainBeforeMute.erase(device);
        const auto it = std::find(devices.begin(), devices.end(), device);
        if (it != devices.end()) devices.erase(it);
    }
    // Counts rather than bools: each nested onBackground/onForeground pair
    // is balanced. On a real device we'll never see nesting, but unit tests
    // call in arbitrary order.
    int backgroundDepth  = 0;  // > 0 → app is backgrounded
    int focusLostDepth   = 0;  // > 0 → platform focus lost

    bool isSilenced() const { return backgroundDepth > 0 || focusLostDepth > 0; }

    void applyAll(bool pause) {
        for (SDL_AudioDeviceID dev : devices) {
            if (dev == 0) continue;
            if (pause) {
                SDL_PauseAudioDevice(dev);
            } else {
                SDL_ResumeAudioDevice(dev);
            }
        }
    }

    // Pause or resume depending on current silence state.
    void sync() { applyAll(isSilenced()); }
};

State& g() {
    static auto* s = new State();
    return *s;
}

std::atomic<RegistrationObserver> g_observer{nullptr};

// The game's output level, for commentary (outputLevelDb).
std::atomic<float> g_levelDb{-120.f};
std::atomic<std::uint64_t> g_levelAtMs{0};

#if !defined(NDEBUG) && !defined(GE_SERVER_BUILD)
void SDLCALL levelTap(void*, const SDL_AudioSpec* spec, float* buffer, int buflen) {
    const int n = buflen / int(sizeof(float));
    if (n <= 0 || !spec) return;
    double sum = 0.0;
    for (int i = 0; i < n; ++i) sum += double(buffer[i]) * double(buffer[i]);
    const float level = float(10.0 * std::log10(sum / n + 1e-12));
    g_levelDb.store(std::max(level, -120.f));
    g_levelAtMs.store(SDL_GetTicks());
}
#endif

} // namespace

void setRegistrationObserver(RegistrationObserver observer) {
    g_observer.store(observer);
}

// ── Registration RAII ───────────────────────────────────────────────────────

Registration registerDevice(ge_audio_DeviceID device) {
    if (device == 0) return {};
    auto& s = g();
    {
        std::lock_guard<std::mutex> lock(s.mu);
        s.devices.push_back(device);
        if (!s.syncOutputGain(device))
            SPDLOG_ERROR("ge::audio: suppressing device {} output failed: {}", device, SDL_GetError());
#if !defined(NDEBUG) && !defined(GE_SERVER_BUILD)
        if (!SDL_SetAudioPostmixCallback(device, levelTap, nullptr))
            SPDLOG_DEBUG("ge::audio: no level tap on device {}: {}", device, SDL_GetError());
#endif
        // If already silenced, pause the new device immediately.
        if (s.isSilenced()) {
            SDL_PauseAudioDevice(device);
        }
    }
    SPDLOG_DEBUG("ge::audio: registered device {}", device);
    if (auto observe = g_observer.load()) observe(device);
    return Registration{device};
}

Registration::Registration(Registration&& o) noexcept : id_(o.id_) {
    o.id_ = 0;
}

Registration& Registration::operator=(Registration&& o) noexcept {
    if (this != &o) {
        if (id_ != 0) {
            auto& s = g();
            std::lock_guard<std::mutex> lock(s.mu);
            s.unregisterDevice(id_);
        }
        id_ = o.id_;
        o.id_ = 0;
    }
    return *this;
}

Registration::~Registration() {
    if (id_ == 0) return;
    auto& s = g();
    std::lock_guard<std::mutex> lock(s.mu);
    s.unregisterDevice(id_);
    SPDLOG_DEBUG("ge::audio: unregistered device {}", id_);
}

// ── Manual pause / resume ───────────────────────────────────────────────────

void pauseAll() {
    auto& s = g();
    std::lock_guard<std::mutex> lock(s.mu);
    s.applyAll(/*pause=*/true);
    SPDLOG_DEBUG("ge::audio: pauseAll ({} device(s))", s.devices.size());
}

void resumeAll() {
    auto& s = g();
    std::lock_guard<std::mutex> lock(s.mu);
    if (!s.isSilenced()) {
        s.applyAll(/*pause=*/false);
        SPDLOG_DEBUG("ge::audio: resumeAll ({} device(s))", s.devices.size());
    }
}

// ── State query ─────────────────────────────────────────────────────────────

bool setOutputMuted(bool muted) {
    auto& s = g();
    std::lock_guard<std::mutex> lock(s.mu);
    s.outputMuted = muted;
    bool ok = true;
    for (const auto device : s.devices) {
        if (!s.syncOutputGain(device)) {
            SPDLOG_ERROR("ge::audio: setting device {} output mute failed: {}", device, SDL_GetError());
            ok = false;
        }
    }
    return ok;
}

bool setOutputDucked(float factor) {
    factor = std::clamp(factor, 0.f, 1.f);
    auto& s = g();
    std::lock_guard<std::mutex> lock(s.mu);
    if (factor == s.duck) return true;
    s.duck = factor;
    bool ok = true;
    for (const auto device : s.devices) {
        if (!s.syncOutputGain(device)) {
            SPDLOG_ERROR("ge::audio: ducking device {} failed: {}", device, SDL_GetError());
            ok = false;
        }
    }
    return ok;
}

float outputDucked() {
    auto& s = g();
    std::lock_guard<std::mutex> lock(s.mu);
    return s.duck;
}

float outputLevelDb() {
    if (SDL_GetTicks() - g_levelAtMs.load() > 100) return -120.f;
    return g_levelDb.load();
}

bool outputMuted() {
    auto& s = g();
    std::lock_guard<std::mutex> lock(s.mu);
    return s.outputMuted;
}

FocusState state() {
    auto& s = g();
    std::lock_guard<std::mutex> lock(s.mu);
    return s.isSilenced() ? FocusState::Paused : FocusState::Active;
}

// ── Lifecycle hooks (called by engine internals) ────────────────────────────

void onBackground() {
    auto& s = g();
    std::lock_guard<std::mutex> lock(s.mu);
    const bool wasSilenced = s.isSilenced();
    ++s.backgroundDepth;
    if (!wasSilenced) {
        SPDLOG_INFO("ge::audio: backgrounded — pausing {} device(s)", s.devices.size());
        s.applyAll(/*pause=*/true);
    }
}

void onForeground() {
    auto& s = g();
    std::lock_guard<std::mutex> lock(s.mu);
    if (s.backgroundDepth > 0) --s.backgroundDepth;
    if (!s.isSilenced()) {
        SPDLOG_INFO("ge::audio: foregrounded — resuming {} device(s)", s.devices.size());
        s.applyAll(/*pause=*/false);
    }
}

void onAudioFocusLost() {
    auto& s = g();
    std::lock_guard<std::mutex> lock(s.mu);
    const bool wasSilenced = s.isSilenced();
    ++s.focusLostDepth;
    if (!wasSilenced) {
        SPDLOG_INFO("ge::audio: audio focus lost — pausing {} device(s)", s.devices.size());
        s.applyAll(/*pause=*/true);
    }
}

void onAudioFocusGained() {
    auto& s = g();
    std::lock_guard<std::mutex> lock(s.mu);
    if (s.focusLostDepth > 0) --s.focusLostDepth;
    if (!s.isSilenced()) {
        SPDLOG_INFO("ge::audio: audio focus gained — resuming {} device(s)", s.devices.size());
        s.applyAll(/*pause=*/false);
    }
}

// Engine-internal testing hook — stays inside ge::audio so it can access
// the file-scoped g() singleton.
namespace testing {

void reset() {
    auto& s = g();
    std::lock_guard<std::mutex> lock(s.mu);
    // Drop all device registrations (tests should have let RAII handles
    // drop before calling reset, but be defensive). Do NOT call SDL
    // Pause/Resume on the device IDs — tests use stub IDs that don't
    // correspond to real SDL devices.
    s.devices.clear();
    s.gainBeforeMute.clear();
    s.outputMuted = false;
    s.duck = 1.f;
    s.backgroundDepth = 0;
    s.focusLostDepth  = 0;
}

} // namespace testing

} // namespace ge::audio
