// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#include <doctest.h>
#include <ge/audio.h>
#include <SDL3/SDL.h>

#include <memory>
#include <vector>

// Testing-only reset — declared here; defined in audio.cpp inside ge::audio.
namespace ge::audio::testing { void reset(); }

namespace {

// RAII test fixture: resets the ge::audio state machine before and after
// each test case so tests are isolated from each other.
struct Fixture {
    Fixture()  { ge::audio::testing::reset(); }
    ~Fixture() { ge::audio::testing::reset(); }
};

} // namespace

TEST_CASE("audio: test output mute silences real SDL devices without stopping playback") {
    Fixture f;
    REQUIRE(SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
    REQUIRE(SDL_InitSubSystem(SDL_INIT_AUDIO));
    struct QuitAudio {
        ~QuitAudio() { SDL_QuitSubSystem(SDL_INIT_AUDIO); }
    } quitAudio;
    REQUIRE(std::string(SDL_GetCurrentAudioDriver()) == "dummy");
    const SDL_AudioSpec spec{SDL_AUDIO_F32, 1, 48000};
    using Stream = std::unique_ptr<SDL_AudioStream, decltype(&SDL_DestroyAudioStream)>;
    Stream stream(SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec,
                                           nullptr, nullptr), SDL_DestroyAudioStream);
    REQUIRE(stream);
    const auto device = SDL_GetAudioStreamDevice(stream.get());
    REQUIRE(SDL_SetAudioDeviceGain(device, 0.4f));
    auto registration = ge::audio::registerDevice(device);
    REQUIRE(ge::audio::setOutputMuted(true));
    CHECK(ge::audio::outputMuted());
    CHECK(SDL_GetAudioDeviceGain(device) == 0.f);
    REQUIRE(ge::audio::setOutputMuted(true));  // repeated mute must preserve 0.4

    const std::vector<float> pcm(48000, 0.25f);
    REQUIRE(SDL_PutAudioStreamData(stream.get(), pcm.data(), int(pcm.size() * sizeof(float))));
    const int queued = SDL_GetAudioStreamQueued(stream.get());
    REQUIRE(queued > 0);
    REQUIRE(SDL_ResumeAudioDevice(device));
    const auto deadline = SDL_GetTicks() + 3000;
    while (SDL_GetAudioStreamQueued(stream.get()) >= queued && SDL_GetTicks() < deadline)
        SDL_Delay(10);
    CHECK(SDL_GetAudioStreamQueued(stream.get()) < queued);
    CHECK_FALSE(SDL_AudioDevicePaused(device));
    ge::audio::onBackground();
    ge::audio::onForeground();
    ge::audio::onAudioFocusLost();
    ge::audio::onAudioFocusGained();
    CHECK(SDL_GetAudioDeviceGain(device) == 0.f);

    Stream later(SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec,
                                          nullptr, nullptr), SDL_DestroyAudioStream);
    REQUIRE(later);
    const auto laterDevice = SDL_GetAudioStreamDevice(later.get());
    REQUIRE(SDL_SetAudioDeviceGain(laterDevice, 0.6f));
    auto laterRegistration = ge::audio::registerDevice(laterDevice);
    CHECK(SDL_GetAudioDeviceGain(laterDevice) == 0.f);
    laterRegistration = ge::audio::Registration{};
    CHECK(SDL_GetAudioDeviceGain(laterDevice) == doctest::Approx(0.6f));
    REQUIRE(ge::audio::setOutputMuted(false));
    CHECK_FALSE(ge::audio::outputMuted());
    CHECK(SDL_GetAudioDeviceGain(device) == doctest::Approx(0.4f));
    CHECK_FALSE(SDL_AudioDevicePaused(device));
}

TEST_CASE("audio: ducking scales the device gain and gives way to mute") {
    Fixture f;
    REQUIRE(SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
    REQUIRE(SDL_InitSubSystem(SDL_INIT_AUDIO));
    struct QuitAudio {
        ~QuitAudio() { SDL_QuitSubSystem(SDL_INIT_AUDIO); }
    } quitAudio;
    const SDL_AudioSpec spec{SDL_AUDIO_F32, 1, 48000};
    using Stream = std::unique_ptr<SDL_AudioStream, decltype(&SDL_DestroyAudioStream)>;
    Stream stream(SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec,
                                           nullptr, nullptr), SDL_DestroyAudioStream);
    REQUIRE(stream);
    const auto device = SDL_GetAudioStreamDevice(stream.get());
    REQUIRE(SDL_SetAudioDeviceGain(device, 0.8f));
    auto registration = ge::audio::registerDevice(device);
    CHECK(ge::audio::outputDucked() == doctest::Approx(1.f));
    REQUIRE(ge::audio::setOutputDucked(0.25f));
    CHECK(SDL_GetAudioDeviceGain(device) == doctest::Approx(0.2f));
    REQUIRE(ge::audio::setOutputMuted(true));
    CHECK(SDL_GetAudioDeviceGain(device) == 0.f);
    REQUIRE(ge::audio::setOutputMuted(false));
    CHECK(SDL_GetAudioDeviceGain(device) == doctest::Approx(0.2f));
    REQUIRE(ge::audio::setOutputDucked(1.f));
    CHECK(SDL_GetAudioDeviceGain(device) == doctest::Approx(0.8f));
    registration = ge::audio::Registration{};
    CHECK(SDL_GetAudioDeviceGain(device) == doctest::Approx(0.8f));
}

// ── FocusState ──────────────────────────────────────────────────────────────

TEST_CASE("audio: initial state is Active") {
    Fixture f;
    CHECK(ge::audio::state() == ge::audio::FocusState::Active);
}

// ── Background / Foreground ─────────────────────────────────────────────────

TEST_CASE("audio: onBackground → Paused; onForeground → Active") {
    Fixture f;
    ge::audio::onBackground();
    CHECK(ge::audio::state() == ge::audio::FocusState::Paused);
    ge::audio::onForeground();
    CHECK(ge::audio::state() == ge::audio::FocusState::Active);
}

TEST_CASE("audio: nested onBackground requires matching onForeground") {
    Fixture f;
    ge::audio::onBackground();
    ge::audio::onBackground();
    CHECK(ge::audio::state() == ge::audio::FocusState::Paused);
    ge::audio::onForeground();
    // Still backgrounded — one onForeground doesn't undo two onBackground calls.
    CHECK(ge::audio::state() == ge::audio::FocusState::Paused);
    ge::audio::onForeground();
    CHECK(ge::audio::state() == ge::audio::FocusState::Active);
}

TEST_CASE("audio: spurious onForeground when Active is a no-op") {
    Fixture f;
    ge::audio::onForeground();  // depth is already 0 — clamped
    CHECK(ge::audio::state() == ge::audio::FocusState::Active);
}

// ── Audio focus ─────────────────────────────────────────────────────────────

TEST_CASE("audio: onAudioFocusLost → Paused; onAudioFocusGained → Active") {
    Fixture f;
    ge::audio::onAudioFocusLost();
    CHECK(ge::audio::state() == ge::audio::FocusState::Paused);
    ge::audio::onAudioFocusGained();
    CHECK(ge::audio::state() == ge::audio::FocusState::Active);
}

TEST_CASE("audio: nested focus lost requires matching gained") {
    Fixture f;
    ge::audio::onAudioFocusLost();
    ge::audio::onAudioFocusLost();
    CHECK(ge::audio::state() == ge::audio::FocusState::Paused);
    ge::audio::onAudioFocusGained();
    CHECK(ge::audio::state() == ge::audio::FocusState::Paused);
    ge::audio::onAudioFocusGained();
    CHECK(ge::audio::state() == ge::audio::FocusState::Active);
}

// ── Independent orthogonal reasons ──────────────────────────────────────────

TEST_CASE("audio: background + focus lost require both to clear") {
    Fixture f;
    ge::audio::onBackground();
    ge::audio::onAudioFocusLost();
    CHECK(ge::audio::state() == ge::audio::FocusState::Paused);

    // Clear background — still silenced because focus is lost.
    ge::audio::onForeground();
    CHECK(ge::audio::state() == ge::audio::FocusState::Paused);

    // Clear focus — now Active.
    ge::audio::onAudioFocusGained();
    CHECK(ge::audio::state() == ge::audio::FocusState::Active);
}

TEST_CASE("audio: focus lost + background require both to clear (reversed order)") {
    Fixture f;
    ge::audio::onAudioFocusLost();
    ge::audio::onBackground();
    CHECK(ge::audio::state() == ge::audio::FocusState::Paused);

    ge::audio::onAudioFocusGained();
    CHECK(ge::audio::state() == ge::audio::FocusState::Paused);

    ge::audio::onForeground();
    CHECK(ge::audio::state() == ge::audio::FocusState::Active);
}

// ── Registration RAII ────────────────────────────────────────────────────────

TEST_CASE("audio: registerDevice with id=0 returns empty registration") {
    Fixture f;
    auto reg = ge::audio::registerDevice(0);
    CHECK_FALSE(static_cast<bool>(reg));
}

TEST_CASE("audio: Registration move semantics") {
    Fixture f;
    // We use device ID 0 to avoid calling SDL. The registration handle
    // is empty (id_==0) but move semantics still apply.
    auto r1 = ge::audio::registerDevice(0);
    CHECK_FALSE(static_cast<bool>(r1));

    ge::audio::Registration r2 = std::move(r1);
    CHECK_FALSE(static_cast<bool>(r1));
    CHECK_FALSE(static_cast<bool>(r2));
}

// ── pauseAll / resumeAll ─────────────────────────────────────────────────────

TEST_CASE("audio: pauseAll / resumeAll don't crash with no registered devices") {
    Fixture f;
    // No devices registered — SDL functions are never called. This is a
    // no-crash / no-assert check.
    ge::audio::pauseAll();
    ge::audio::resumeAll();
    CHECK(ge::audio::state() == ge::audio::FocusState::Active);
}

TEST_CASE("audio: resumeAll is suppressed while backgrounded") {
    Fixture f;
    ge::audio::onBackground();
    // resumeAll should NOT resume devices when the engine thinks we're
    // backgrounded. State stays Paused.
    ge::audio::resumeAll();
    CHECK(ge::audio::state() == ge::audio::FocusState::Paused);
    ge::audio::onForeground();
    CHECK(ge::audio::state() == ge::audio::FocusState::Active);
}

// ── Registration observer (🎯T218: server-build stream capture) ────────────

namespace {
std::vector<ge_audio_DeviceID> g_seen;
void recordRegistration(ge_audio_DeviceID id) { g_seen.push_back(id); }
} // namespace

TEST_CASE("audio: registration observer sees each registered device once") {
    Fixture f;
    g_seen.clear();
    ge::audio::setRegistrationObserver(&recordRegistration);
    {
        auto a = ge::audio::registerDevice(41);
        auto b = ge::audio::registerDevice(45);
        auto none = ge::audio::registerDevice(0);  // invalid: not observed
        CHECK(!none);
    }
    ge::audio::setRegistrationObserver(nullptr);
    auto c = ge::audio::registerDevice(49);  // observer cleared
    REQUIRE(g_seen.size() == 2);
    CHECK(g_seen[0] == 41);
    CHECK(g_seen[1] == 45);
}

TEST_CASE("audio: only a run spyder launched starts muted") {
    CHECK(ge::audio::detail::mutedAtStart("1", nullptr));
    CHECK_FALSE(ge::audio::detail::mutedAtStart("0", "127.0.0.1:3034"));
#if defined(GE_SERVER_BUILD) || defined(NDEBUG)
    CHECK_FALSE(ge::audio::detail::mutedAtStart(nullptr, "127.0.0.1:3034"));
#else
    CHECK(ge::audio::detail::mutedAtStart(nullptr, "127.0.0.1:3034"));
#endif
    // A dev build that dials in by itself is the owner's own run: audible.
    CHECK_FALSE(ge::audio::detail::mutedAtStart(nullptr, nullptr));
    CHECK_FALSE(ge::audio::detail::mutedAtStart(nullptr, ""));
}
