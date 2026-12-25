// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Detectors behind spoken play-test commentary (src/commentary.cpp,
// docs/commentary.md): a voice activity detector that decides which audio is
// worth sending, and the three-finger tap that mutes the microphone. Plain
// arithmetic with no platform calls, so the unit tests and the offline
// evaluation tool (tools/commentary-vad-eval) run exactly what a device runs.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace ge::commentary::detect {

// ── Voice activity ─────────────────────────────────────────────────────
//
// Speech is told from the room and from the game's own sound by three tests
// on each 10 ms of 16 kHz audio, all of which must pass:
//
//   loud    the frame stands kSnrOnDb above the room's floor, which is the
//           quietest 100 ms of the last three seconds. A steady sound (an
//           engine, a fan, a held music bed) raises the floor within three
//           seconds and stops counting.
//   voiced  the frame has a pitch in a speaking voice's range (YIN on the
//           audio halved to 8 kHz, the method Jevons' owner-voice check uses).
//           Explosions, impacts, wind and hiss have none.
//   not the game  when the game is playing sound, the frame stands
//           kEchoMarginDb above what the game's own output, at the level the
//           microphone has been hearing it, would explain.
//
// A burst starts when kOnsetFrames of the last kOnsetWindow frames are
// speech, and ends kHangoverMs after the last one.

constexpr int kRate = 16000;
constexpr int kFrameSamples = kRate / 100;  // 10 ms

struct VadParams {
    float snrOnDb = 9.f;
    // Quieter than this is never speech. The owner talking to the device
    // at arm's length is well above it; talk across a room (-60 to -45
    // dBFS on a Tab A9 in the device lab) is below it. 2026-12-23: in 30 s
    // of the lab room the detector was active 93% of the time at -62 and
    // 14% at -45, with no change on the speech clips
    // (tools/commentary-vad-eval.cpp).
    float minDbfs = -45.f;
    float yinVoiced = 0.30f;     // YIN dip below this: a voice
    float echoMarginDb = 8.f;
    int onsetFrames = 3;
    int onsetWindow = 5;
    int hangoverMs = 700;
    float floorWindowS = 3.f;
};

struct VadFrame {
    float dbfs = -120.f;    // this frame's level
    float floorDb = -120.f; // the room's floor
    float pitchHz = 0.f;    // 0: unvoiced
    float echoDb = -120.f;  // what the game's sound explains
    bool speech = false;    // this frame passed all three tests
    bool active = false;    // inside a burst (onset to hangover)
};

class Vad {
public:
    explicit Vad(VadParams p = {});

    // One 10 ms frame (kFrameSamples) of microphone audio, and the game's
    // output level over the same 10 ms in dBFS (-120 when silent or unknown).
    VadFrame push(const std::int16_t* samples, float outputDbfs = -120.f);

    bool active() const { return active_; }
    void reset();

    // The microphone is hearing the device's own voice: end any burst and
    // take no speech. Frames pushed after this are judged afresh, and what
    // was learnt of the room and of the game's echo is kept.
    void hush();

private:
    float pitch(const float* x8k, int n) const;

    VadParams p_;
    std::vector<float> hist_;          // last 30 ms at 16 kHz, high-passed
    float hpPrevIn_ = 0.f, hpPrevOut_ = 0.f;
    // Floor: minimum of each 100 ms, over floorWindowS.
    std::vector<float> minima_;
    std::size_t minimaAt_ = 0;
    int framesInBlock_ = 0;
    float blockMin_ = 120.f;
    float floorDb_ = -120.f;
    // Echo: how much louder (or quieter) the microphone hears the game than
    // the game plays it, learnt on frames that are not speech.
    float couplingDb_ = -40.f;
    std::uint32_t recent_ = 0;  // bit i: frame -i was speech
    int sinceSpeechMs_ = 1 << 20;
    bool active_ = false;
};

// ── The device's own voice ─────────────────────────────────────────────
//
// Review mode reads checklist steps aloud with the platform's speech engine
// (ge::tts). That is a voice at a human pitch beside the microphone, and it
// does not pass through the game's audio, so the echo test above cannot know
// it. Nothing is taken as the owner's while the device speaks, nor for
// kTailMs after (docs/design/review-mode.md, "Not transcribing itself").

class OwnVoice {
public:
    static constexpr std::uint64_t kTailMs = 250;
    // An engine that never says it finished must not keep the owner unheard:
    // no one utterance holds the microphone longer than this.
    static constexpr std::uint64_t kMaxMs = 60000;

    // Every pass of the run loop: the utterance ge::tts is on, and whether it
    // is still being spoken (or about to be).
    void tick(std::uint64_t utterance, bool speaking, std::uint64_t nowMs) {
        if (utterance != utterance_) {
            utterance_ = utterance;
            since_ = nowMs;
        }
        const bool was = speaking_;
        speaking_ = speaking && nowMs - since_ < kMaxMs;
        if (was && !speaking_) until_ = nowMs + kTailMs;
    }
    bool holds(std::uint64_t nowMs) const { return speaking_ || nowMs < until_; }

private:
    std::uint64_t utterance_ = 0, since_ = 0, until_ = 0;
    bool speaking_ = false;
};

// ── Three-finger tap ───────────────────────────────────────────────────
//
// Exactly three fingers down together and all lifted within kTapMs, none
// having moved more than kSlop of the screen. Fed every finger event; fires
// on the last lift.

class ThreeFingerTap {
public:
    static constexpr std::uint64_t kTapMs = 600;
    static constexpr float kSlop = 0.06f;  // of the screen's width or height

    enum class Kind { Down, Up, Motion, Cancel };
    // Coordinates normalised to [0,1]. Returns true when a tap completes.
    bool feed(Kind kind, std::uint64_t finger, float x, float y, std::uint64_t ms);

private:
    struct Finger { std::uint64_t id; float x0, y0; bool moved; };
    std::vector<Finger> down_;
    int peak_ = 0;
    std::uint64_t firstMs_ = 0;
    bool spoiled_ = false;
};

// The mute gesture as the owner's control. A tap by fingers on the glass
// toggles the mute. A tap made of events injected over the app channel
// (input_inject) may only mute: nothing on the Mac opens a microphone its
// owner closed. Real and injected fingers are told apart by the caller
// (SDL's touch id) and never add up to one tap.
class MuteTap {
public:
    enum class Action { None, Toggle, Mute };
    Action feed(ThreeFingerTap::Kind kind, bool injected, std::uint64_t finger, float x, float y, std::uint64_t ms) {
        if (injected) return injected_.feed(kind, finger, x, y, ms) ? Action::Mute : Action::None;
        return real_.feed(kind, finger, x, y, ms) ? Action::Toggle : Action::None;
    }

private:
    ThreeFingerTap real_, injected_;
};

} // namespace ge::commentary::detect
