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

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <random>
#include <thread>
#include <vector>

using ge::commentary::detect::kFrameSamples;
using ge::commentary::detect::kRate;
using ge::commentary::detect::MuteTap;
using ge::commentary::detect::OwnVoice;
using ge::commentary::detect::ThreeFingerTap;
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
    const auto quiet = pcm(noise(1.f, 0.002f));
    const auto talk = pcm(voice(1.f, 120.f, 0.2f));
    commentaryHearForTest(quiet, 1, false);
    // The device reads a step: nothing goes out.
    auto s = commentaryHearForTest(talk, 1, true);
    CHECK(s["held"] == true);
    CHECK(s["sending"] == false);
    CHECK(s["frames"] == 0);
    // The owner talks once it has finished, and is heard.
    s = commentaryHearForTest(quiet, 1, false);
    std::this_thread::sleep_for(std::chrono::milliseconds(OwnVoice::kTailMs + 20));
    s = commentaryHearForTest(talk, 1, false);
    CHECK(s["held"] == false);
    CHECK(s["sending"] == true);
    const int heard = s["frames"].get<int>();
    CHECK(heard >= 9);
    CHECK(heard <= 10);  // no pre-roll: the audio before was the device's
    // A step that starts while the owner talks ends the burst there.
    s = commentaryHearForTest(talk, 2, true);
    CHECK(s["sending"] == false);
    CHECK(s["frames"] == heard);
    ge::appchannel::detail::commentaryChannelDown();
}

TEST_CASE("three-finger tap: three fingers down together and lifted quickly") {
    ThreeFingerTap t;
    CHECK_FALSE(t.feed(ThreeFingerTap::Kind::Down, 1, 0.3f, 0.5f, 1000));
    CHECK_FALSE(t.feed(ThreeFingerTap::Kind::Down, 2, 0.4f, 0.5f, 1030));
    CHECK_FALSE(t.feed(ThreeFingerTap::Kind::Down, 3, 0.5f, 0.5f, 1050));
    CHECK_FALSE(t.feed(ThreeFingerTap::Kind::Up, 2, 0.4f, 0.5f, 1150));
    CHECK_FALSE(t.feed(ThreeFingerTap::Kind::Up, 1, 0.3f, 0.5f, 1160));
    CHECK(t.feed(ThreeFingerTap::Kind::Up, 3, 0.5f, 0.5f, 1170));
}

TEST_CASE("three-finger tap: not two fingers, not four, not a drag, not a hold") {
    ThreeFingerTap t;
    // Two fingers.
    t.feed(ThreeFingerTap::Kind::Down, 1, 0.3f, 0.5f, 0);
    t.feed(ThreeFingerTap::Kind::Down, 2, 0.4f, 0.5f, 10);
    t.feed(ThreeFingerTap::Kind::Up, 1, 0.3f, 0.5f, 100);
    CHECK_FALSE(t.feed(ThreeFingerTap::Kind::Up, 2, 0.4f, 0.5f, 110));
    // Four.
    for (std::uint64_t f = 1; f <= 4; ++f) t.feed(ThreeFingerTap::Kind::Down, f, 0.1f * float(f), 0.5f, 1000 + f);
    for (std::uint64_t f = 1; f <= 3; ++f) t.feed(ThreeFingerTap::Kind::Up, f, 0.1f * float(f), 0.5f, 1100 + f);
    CHECK_FALSE(t.feed(ThreeFingerTap::Kind::Up, 4, 0.4f, 0.5f, 1110));
    // A three-finger drag.
    for (std::uint64_t f = 1; f <= 3; ++f) t.feed(ThreeFingerTap::Kind::Down, f, 0.1f * float(f), 0.5f, 2000 + f);
    t.feed(ThreeFingerTap::Kind::Motion, 2, 0.2f, 0.8f, 2050);
    for (std::uint64_t f = 1; f <= 2; ++f) t.feed(ThreeFingerTap::Kind::Up, f, 0.1f * float(f), 0.5f, 2100 + f);
    CHECK_FALSE(t.feed(ThreeFingerTap::Kind::Up, 3, 0.3f, 0.5f, 2110));
    // A hold.
    for (std::uint64_t f = 1; f <= 3; ++f) t.feed(ThreeFingerTap::Kind::Down, f, 0.1f * float(f), 0.5f, 3000 + f);
    for (std::uint64_t f = 1; f <= 2; ++f) t.feed(ThreeFingerTap::Kind::Up, f, 0.1f * float(f), 0.5f, 4000 + f);
    CHECK_FALSE(t.feed(ThreeFingerTap::Kind::Up, 3, 0.3f, 0.5f, 4010));
    // And a real one still works after all that.
    for (std::uint64_t f = 1; f <= 3; ++f) t.feed(ThreeFingerTap::Kind::Down, f, 0.1f * float(f), 0.5f, 5000 + f);
    for (std::uint64_t f = 1; f <= 2; ++f) t.feed(ThreeFingerTap::Kind::Up, f, 0.1f * float(f), 0.5f, 5100 + f);
    CHECK(t.feed(ThreeFingerTap::Kind::Up, 3, 0.3f, 0.5f, 5110));
}

// The mute is the owner's privacy control: fingers on the glass toggle it,
// and events injected from the Mac (spyder's input_inject) can only close the
// microphone, never open it.
TEST_CASE("mute tap: real fingers toggle, injected fingers only mute, mixed do nothing") {
    using K = ThreeFingerTap::Kind;
    auto tap = [](MuteTap& t, bool f1, bool f2, bool f3, std::uint64_t at) {
        t.feed(K::Down, f1, 1, 0.3f, 0.5f, at);
        t.feed(K::Down, f2, 2, 0.4f, 0.5f, at + 10);
        t.feed(K::Down, f3, 3, 0.5f, 0.5f, at + 20);
        t.feed(K::Up, f1, 1, 0.3f, 0.5f, at + 100);
        t.feed(K::Up, f2, 2, 0.4f, 0.5f, at + 110);
        return t.feed(K::Up, f3, 3, 0.5f, 0.5f, at + 120);
    };
    MuteTap t;
    CHECK(tap(t, false, false, false, 1000) == MuteTap::Action::Toggle);
    CHECK(tap(t, true, true, true, 3000) == MuteTap::Action::Mute);
    // One real finger and two injected ones are not the owner's three fingers.
    CHECK(tap(t, false, true, true, 5000) == MuteTap::Action::None);
    CHECK(tap(t, true, true, false, 7000) == MuteTap::Action::None);
    // And neither detector is left half-fed by the mix.
    CHECK(tap(t, false, false, false, 9000) == MuteTap::Action::Toggle);
}
