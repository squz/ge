// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// The detectors behind spoken commentary (commentary_detect.h). The voice
// here is synthetic: a glottal pulse train through two formant resonators,
// enough to have a pitch and a voice's spectrum. Real speech and real game
// sound are measured by tools/commentary-vad-eval (docs/commentary.md).

#include <doctest.h>

#include "appchannel_internal.h"
#include "commentary_detect.h"
#include "commentary_ears.h"
#include "commentary_testing.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <random>
#include <string>
#include <thread>
#include <vector>

using ge::commentary::detect::kFrameSamples;
using ge::commentary::detect::kRate;
using ge::commentary::detect::MuteControl;
using ge::commentary::detect::OwnVoice;
using ge::commentary::detect::ThreeFingerPress;
using ge::commentary::detect::Vad;

namespace {

constexpr float kPi = 3.14159265f;

// A vowel-ish voice at f0 Hz, `amp` of full scale.
std::vector<float> voice(float seconds, float f0, float amp) {
    const int n = int(seconds * kRate);
    std::vector<float> out(std::size_t(n), 0.f);
    // Two resonators (formants near 700 and 1200 Hz).
    auto resonate = [](std::vector<float>& x, float hz, float bw) {
        const float r = std::exp(-kPi * bw / kRate);
        const float a1 = -2.f * r * std::cos(2.f * kPi * hz / kRate), a2 = r * r;
        float y1 = 0.f, y2 = 0.f;
        for (float& v : x) {
            const float y = v - a1 * y1 - a2 * y2;
            y2 = y1;
            y1 = y;
            v = y;
        }
    };
    float phase = 0.f;
    for (int i = 0; i < n; ++i) {
        // A little vibrato, as a voice has.
        const float f = f0 * (1.f + 0.03f * std::sin(2.f * kPi * 4.f * float(i) / kRate));
        phase += f / kRate;
        if (phase >= 1.f) {
            phase -= 1.f;
            out[std::size_t(i)] = 1.f;
        }
    }
    resonate(out, 700.f, 90.f);
    resonate(out, 1200.f, 110.f);
    float peak = 1e-9f;
    for (float v : out) peak = std::max(peak, std::fabs(v));
    for (float& v : out) v *= amp / peak;
    return out;
}

std::vector<float> noise(float seconds, float amp, unsigned seed = 7) {
    std::mt19937 rng(seed);
    std::normal_distribution<float> d(0.f, amp);
    std::vector<float> out(std::size_t(seconds * kRate));
    for (float& v : out) v = d(rng);
    return out;
}

std::vector<float> tone(float seconds, float hz, float amp) {
    std::vector<float> out(std::size_t(seconds * kRate));
    for (std::size_t i = 0; i < out.size(); ++i) {
        // A buzzy engine: the fundamental and its odd harmonics.
        const float t = float(i) / kRate;
        out[i] = amp * (std::sin(2.f * kPi * hz * t) + 0.5f * std::sin(6.f * kPi * hz * t) + 0.25f * std::sin(10.f * kPi * hz * t)) / 1.75f;
    }
    return out;
}

void add(std::vector<float>& into, const std::vector<float>& x, float at) {
    const std::size_t off = std::size_t(at * kRate);
    for (std::size_t i = 0; i < x.size() && off + i < into.size(); ++i) into[off + i] += x[i];
}

float levelDb(const std::vector<float>& x, std::size_t at) {
    double s = 0.0;
    for (int i = 0; i < kFrameSamples && at + std::size_t(i) < x.size(); ++i) s += double(x[at + std::size_t(i)]) * x[at + std::size_t(i)];
    return float(10.0 * std::log10(s / kFrameSamples + 1e-12));
}

// The fraction of each window's frames that were inside a burst.
struct Run {
    std::vector<bool> active;
    float fraction(float from, float to) const {
        const std::size_t a = std::size_t(from * 100), b = std::min(active.size(), std::size_t(to * 100));
        int on = 0;
        for (std::size_t i = a; i < b; ++i) on += active[i] ? 1 : 0;
        return b > a ? float(on) / float(b - a) : 0.f;
    }
};

// Runs mic through the detector, with `game` as the game's output (heard by
// the mic at couplingDb, which the caller has already mixed in).
Run run(const std::vector<float>& mic, const std::vector<float>* game = nullptr) {
    Vad vad;
    Run r;
    std::vector<std::int16_t> frame(kFrameSamples);
    for (std::size_t at = 0; at + kFrameSamples <= mic.size(); at += kFrameSamples) {
        for (int i = 0; i < kFrameSamples; ++i)
            frame[std::size_t(i)] = std::int16_t(std::clamp(mic[at + std::size_t(i)], -1.f, 1.f) * 32767.f);
        const float out = game ? levelDb(*game, at) : -120.f;
        r.active.push_back(vad.push(frame.data(), out).active);
    }
    return r;
}

} // namespace

TEST_CASE("commentary VAD: a voice over a quiet room is caught, the room is not") {
    auto mic = noise(8.f, 0.002f);                   // about -54 dBFS of room
    add(mic, voice(2.f, 120.f, 0.2f), 3.f);          // a man's voice, 3 s to 5 s
    const Run r = run(mic);
    CHECK(r.fraction(0.f, 2.9f) == doctest::Approx(0.f));
    CHECK(r.fraction(3.05f, 5.f) > 0.95f);
    // The hangover holds a short while, then lets go.
    CHECK(r.fraction(5.f, 5.6f) > 0.9f);
    CHECK(r.fraction(6.f, 8.f) == doctest::Approx(0.f));
}

TEST_CASE("commentary VAD: talk across the room is not the owner") {
    // A voice far off, peaking around -50 dBFS over a quiet floor, as the
    // device lab's room measured on a Tab A9: voiced, and well over the
    // floor, but too quiet to be someone talking to the device.
    auto mic = noise(6.f, 0.0003f);                  // about -70 dBFS of room
    add(mic, voice(3.f, 140.f, 0.004f), 1.f);
    const Run r = run(mic);
    CHECK(r.fraction(0.f, 6.f) == doctest::Approx(0.f));
}

TEST_CASE("commentary VAD: a higher voice is caught too") {
    auto mic = noise(5.f, 0.002f);
    add(mic, voice(1.5f, 220.f, 0.15f), 2.f);
    const Run r = run(mic);
    CHECK(r.fraction(2.05f, 3.5f) > 0.95f);
    CHECK(r.fraction(0.f, 1.9f) == doctest::Approx(0.f));
}

TEST_CASE("commentary VAD: an explosion is not speech") {
    auto mic = noise(6.f, 0.002f);
    // Half a second of loud broadband noise.
    add(mic, noise(0.5f, 0.3f, 11), 2.f);
    const Run r = run(mic);
    CHECK(r.fraction(0.f, 6.f) < 0.02f);
}

TEST_CASE("commentary VAD: a steady engine stops counting within the floor window") {
    auto mic = noise(12.f, 0.002f);
    add(mic, tone(10.f, 110.f, 0.1f), 1.f);  // starts at 1 s, a pitch in a voice's range
    const Run r = run(mic);
    // A new steady sound may trip it while the floor learns it (3 s), never after.
    CHECK(r.fraction(5.f, 11.f) == doctest::Approx(0.f));
}

TEST_CASE("commentary VAD: the game's own sound, heard through the mic, is not the owner") {
    // The game plays a voiced sound (music, a character's line) the mic hears
    // at -10 dB; the game's output level says what it played.
    auto game = noise(10.f, 0.f);
    add(game, voice(1.f, 150.f, 0.5f), 1.f);
    add(game, voice(1.f, 180.f, 0.5f), 4.f);
    add(game, voice(1.f, 130.f, 0.5f), 7.f);
    auto mic = noise(10.f, 0.002f);
    for (std::size_t i = 0; i < mic.size(); ++i) mic[i] += game[i] * 0.316f;
    const Run r = run(mic, &game);
    CHECK(r.fraction(0.f, 10.f) < 0.02f);
}

TEST_CASE("commentary VAD: the owner is heard over the game") {
    auto game = noise(10.f, 0.f);
    add(game, voice(9.f, 150.f, 0.3f), 0.5f);  // the game makes a voiced noise throughout
    auto mic = noise(10.f, 0.002f);
    for (std::size_t i = 0; i < mic.size(); ++i) mic[i] += game[i] * 0.1f;  // -20 dB
    add(mic, voice(2.f, 110.f, 0.3f), 6.f);                                 // the owner, much louder
    const Run r = run(mic, &game);
    CHECK(r.fraction(6.1f, 8.f) > 0.9f);
    CHECK(r.fraction(1.5f, 5.5f) < 0.05f);
}

TEST_CASE("own voice: held while the device speaks and a tail after, never for ever") {
    OwnVoice v;
    v.tick(0, false, 1000);
    CHECK_FALSE(v.holds(1000));
    v.tick(1, true, 2000);
    CHECK(v.holds(2000));
    CHECK(v.holds(9000));  // a slow frame does not let go
    v.tick(1, false, 10000);
    CHECK(v.holds(10000 + OwnVoice::kTailMs - 1));
    CHECK_FALSE(v.holds(10000 + OwnVoice::kTailMs));
    // The next step straight after is a new hold.
    v.tick(2, true, 10300);
    CHECK(v.holds(10300));
    // An engine that never finishes gives the microphone back.
    v.tick(2, true, 10300 + OwnVoice::kMaxMs);
    CHECK_FALSE(v.holds(10300 + OwnVoice::kMaxMs + OwnVoice::kTailMs));
    v.tick(3, true, 90000);
    CHECK(v.holds(90000));
}

TEST_CASE("commentary: a checklist step the device reads aloud is not sent as the owner's words") {
    using ge::appchannel::detail::commentaryHearForTest;
    auto pcm = [](const std::vector<float>& x) {
        std::vector<std::int16_t> out;
        for (float s : x) out.push_back(std::int16_t(std::clamp(s, -1.f, 1.f) * 32767.f));
        return out;
    };
    std::atomic<int> burst{0};
    ge::commentary::testing::useEars({[](std::string&) { return true; },
                                      [&](int id, const std::vector<std::string>&) { burst = id; return true; },
                                      [](int, const std::int16_t*, std::size_t) {}, [](int) {}, [](int) {}});
    // What the recogniser made of the burst; then what has gone out.
    const auto said = [&](const char* words) {
        ge::commentary::testing::settled();
        ge::commentary::ears::heard(burst, {words}, true);
        return ge::appchannel::detail::invokeMethodForTest("commentary_status", nlohmann::json::object());
    };
    const auto quiet = pcm(noise(1.f, 0.002f));
    const auto talk = pcm(voice(1.f, 120.f, 0.2f));
    commentaryHearForTest(quiet, 1, false);
    // The device reads a step: nothing goes out.
    auto s = commentaryHearForTest(talk, 1, true);
    CHECK(s["held"] == true);
    CHECK(s["commands"]["judging"] == false);
    CHECK(s["frames"] == 0);
    // The owner talks once it has finished, and is heard.
    s = commentaryHearForTest(quiet, 1, false);
    std::this_thread::sleep_for(std::chrono::milliseconds(OwnVoice::kTailMs + 20));
    s = commentaryHearForTest(talk, 1, false);
    CHECK(s["held"] == false);
    CHECK(s["commands"]["judging"] == true);
    // A step that starts while the owner talks ends the burst there.
    commentaryHearForTest(talk, 2, true);
    s = said("the corner is slippery");
    CHECK(s["sending"] == false);
    const int heard = s["frames"].get<int>();
    CHECK(heard >= 9);
    CHECK(heard <= 10);  // no pre-roll: the audio before was the device's
    ge::appchannel::detail::commentaryChannelDown();
    ge::appchannel::detail::commentaryResetForTest();
    ge::commentary::testing::useEars({});
}

namespace {
using K = ThreeFingerPress::Kind;
using Fired = ThreeFingerPress::Fired;
// n fingers down 10 ms apart from `at`, up together `heldMs` later; what the
// last lift said.
ThreeFingerPress::Result press(ThreeFingerPress& t, int n, std::uint64_t at, std::uint64_t heldMs, std::uint64_t apart = 10) {
    for (int f = 1; f <= n; ++f) t.feed(K::Down, std::uint64_t(f), 0.1f * float(f), 0.5f, at + apart * std::uint64_t(f - 1));
    ThreeFingerPress::Result r;
    for (int f = 1; f <= n; ++f) r = t.feed(K::Up, std::uint64_t(f), 0.1f * float(f), 0.5f, at + heldMs + std::uint64_t(f));
    return r;
}
} // namespace

TEST_CASE("three-finger press: a tap fires on the last lift, a hold while still down") {
    ThreeFingerPress t;
    auto r = press(t, 3, 1000, 120);
    CHECK(r.fired == Fired::Tap);
    CHECK(r.consumed);
    // A slow press short of the hold is a tap too.
    CHECK(press(t, 3, 3000, ThreeFingerPress::kHoldMs - 100).fired == Fired::Tap);
    // Held: fires once, from the run loop, with no event to carry it.
    for (std::uint64_t f = 1; f <= 3; ++f) t.feed(K::Down, f, 0.1f * float(f), 0.5f, 5000 + f);
    CHECK(t.tick(5003 + ThreeFingerPress::kHoldMs - 1) == Fired::None);
    CHECK(t.tick(5003 + ThreeFingerPress::kHoldMs) == Fired::Hold);
    CHECK(t.tick(9000) == Fired::None);
    for (std::uint64_t f = 1; f <= 3; ++f) {
        r = t.feed(K::Up, f, 0.1f * float(f), 0.5f, 9000 + f);
        CHECK(r.fired == Fired::None);
        CHECK(r.consumed);
    }
}

TEST_CASE("three-finger press: what is not one is the game's, untouched") {
    ThreeFingerPress t;
    const auto game = [](const ThreeFingerPress::Result& r) { return !r.consumed && r.takeBack.empty() && r.fired == Fired::None; };
    CHECK(game(press(t, 1, 0, 100)));
    CHECK(game(press(t, 2, 1000, 100)));
    // A third finger that joins two already playing.
    CHECK(game(press(t, 3, 2000, 900, 200)));
    // A third finger after a drag, or after one of them lifted.
    t.feed(K::Down, 1, 0.1f, 0.5f, 4000);
    t.feed(K::Down, 2, 0.2f, 0.5f, 4010);
    t.feed(K::Motion, 2, 0.2f, 0.7f, 4050);
    CHECK(game(t.feed(K::Down, 3, 0.3f, 0.5f, 4060)));
    for (std::uint64_t f = 1; f <= 3; ++f) CHECK(game(t.feed(K::Up, f, 0.1f * float(f), 0.5f, 4100)));
    t.feed(K::Down, 1, 0.1f, 0.5f, 5000);
    t.feed(K::Down, 2, 0.2f, 0.5f, 5010);
    t.feed(K::Up, 1, 0.1f, 0.5f, 5020);
    CHECK(game(t.feed(K::Down, 1, 0.1f, 0.5f, 5030)));
    CHECK(game(t.feed(K::Down, 3, 0.3f, 0.5f, 5040)));
    for (std::uint64_t f = 1; f <= 3; ++f) t.feed(K::Up, f, 0.1f * float(f), 0.5f, 5100);
    // Its state is clean after all that.
    CHECK(press(t, 3, 7000, 100).fired == Fired::Tap);
}

TEST_CASE("three-finger press: a fourth finger, a drag or a cancel spoils it, and the game still sees none of it") {
    ThreeFingerPress t;
    auto r = press(t, 4, 1000, 100);
    CHECK(r.fired == Fired::None);
    CHECK(r.consumed);
    for (std::uint64_t f = 1; f <= 3; ++f) t.feed(K::Down, f, 0.1f * float(f), 0.5f, 2000 + f);
    CHECK(t.feed(K::Motion, 2, 0.2f, 0.8f, 2050).consumed);
    CHECK(t.tick(2003 + ThreeFingerPress::kHoldMs) == Fired::None);
    for (std::uint64_t f = 1; f <= 3; ++f) r = t.feed(K::Up, f, 0.1f * float(f), 0.5f, 4000 + f);
    CHECK(r.fired == Fired::None);
    for (std::uint64_t f = 1; f <= 3; ++f) t.feed(K::Down, f, 0.1f * float(f), 0.5f, 5000 + f);
    for (std::uint64_t f = 1; f <= 3; ++f) r = t.feed(K::Cancel, f, 0.1f * float(f), 0.5f, 5100 + f);
    CHECK(r.fired == Fired::None);
    CHECK(press(t, 3, 7000, 100).fired == Fired::Tap);
}

// The mute is the owner's privacy control: any three-finger press mutes, only
// a deliberate hold by fingers on the glass unmutes, and events injected from
// the Mac (spyder's input_inject) never open the microphone.
TEST_CASE("mute control: tap mutes, hold unmutes, injected fingers only mute, mixed do nothing") {
    using A = MuteControl::Action;
    MuteControl c;
    const auto run = [&](bool muted, bool f1, bool f2, bool f3, std::uint64_t at, std::uint64_t heldMs) {
        const bool inj[] = {f1, f2, f3};
        for (int f = 0; f < 3; ++f) c.feed(K::Down, inj[f], muted, std::uint64_t(f + 1), 0.1f * float(f + 1), 0.5f, at + std::uint64_t(f));
        A got = c.tick(muted, at + heldMs);
        for (int f = 0; f < 3; ++f) {
            const auto r = c.feed(K::Up, inj[f], muted, std::uint64_t(f + 1), 0.1f * float(f + 1), 0.5f, at + heldMs + std::uint64_t(f));
            if (r.action != A::None) got = r.action;
        }
        return got;
    };
    CHECK(run(false, false, false, false, 1000, 100) == A::Mute);
    CHECK(run(true, false, false, false, 3000, 100) == A::Mute);
    CHECK(run(true, false, false, false, 5000, 1100) == A::Unmute);
    CHECK(run(false, false, false, false, 7000, 1100) == A::Mute);
    CHECK(run(true, true, true, true, 9000, 1100) == A::Mute);
    // One real finger and two injected ones are not the owner's three.
    CHECK(run(true, false, true, true, 11000, 1100) == A::None);
    CHECK(run(true, true, true, false, 13000, 1100) == A::None);
    CHECK(run(true, false, false, false, 15000, 1100) == A::Unmute);
}
