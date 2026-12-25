// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// See commentary_detect.h. Development builds only, like commentary.cpp:
// a store build carries none of it.

#ifndef NDEBUG

#include "commentary_detect.h"

#include <algorithm>
#include <cmath>

namespace ge::commentary::detect {

namespace {

// History kept for the pitch test: 30 ms, enough for a 70 Hz voice's
// period twice over at 8 kHz.
constexpr int kHistSamples = kFrameSamples * 3;
constexpr int kRate8k = kRate / 2;
constexpr int kMinPitchHz = 70;
constexpr int kMaxPitchHz = 400;
constexpr int kMaxLag = kRate8k / kMinPitchHz;  // 114
constexpr int kMinLag = kRate8k / kMaxPitchHz;  // 20
constexpr int kYinWindow = kHistSamples / 2 - kMaxLag - 1;
// One floor block is 100 ms.
constexpr int kFramesPerBlock = 10;
// The game's output is louder than this before its echo is learnt from.
constexpr float kLearnOutputDb = -45.f;
// The learnt echo coupling moves this far toward each frame's (a running
// median, so the owner's own unvoiced sounds, which are not speech frames
// but are not the game either, do not drag it up): dB per 10 ms frame.
constexpr float kCouplingStepDb = 0.1f;
// Before anything is learnt the microphone is assumed to hear the game as
// loud as it plays: the safe side, a missed word rather than a false send.
constexpr float kCouplingStartDb = 0.f;
// High-pass at about 100 Hz: one pole at 16 kHz.
constexpr float kHighPass = 0.9622f;

float db(double meanSquare) { return float(10.0 * std::log10(meanSquare + 1e-12)); }

} // namespace

Vad::Vad(VadParams p) : p_(p) { reset(); }

void Vad::reset() {
    hist_.assign(kHistSamples, 0.f);
    hpPrevIn_ = hpPrevOut_ = 0.f;
    minima_.assign(std::max(1, int(p_.floorWindowS * 1000.f) / (kFramesPerBlock * 10)), 120.f);
    minimaAt_ = 0;
    framesInBlock_ = 0;
    blockMin_ = 120.f;
    floorDb_ = -120.f;
    couplingDb_ = kCouplingStartDb;
    recent_ = 0;
    sinceSpeechMs_ = 1 << 20;
    active_ = false;
}

void Vad::hush() {
    std::fill(hist_.begin(), hist_.end(), 0.f);
    hpPrevIn_ = hpPrevOut_ = 0.f;
    recent_ = 0;
    sinceSpeechMs_ = 1 << 20;
    active_ = false;
}

float Vad::pitch(const float* x, int n) const {
    // YIN (de Cheveigné and Kawahara, 2002): the cumulative mean normalised
    // difference, first dip under the threshold.
    std::array<float, kMaxLag + 2> d{};
    for (int lag = 1; lag <= kMaxLag + 1 && lag + kYinWindow <= n; ++lag) {
        float sum = 0.f;
        for (int j = 0; j < kYinWindow; ++j) {
            const float diff = x[j] - x[j + lag];
            sum += diff * diff;
        }
        d[std::size_t(lag)] = sum;
    }
    float running = 0.f;
    std::array<float, kMaxLag + 2> cm{};
    cm[0] = 1.f;
    for (int lag = 1; lag <= kMaxLag + 1; ++lag) {
        running += d[std::size_t(lag)];
        cm[std::size_t(lag)] = running <= 0.f ? 1.f : d[std::size_t(lag)] * float(lag) / running;
    }
    for (int lag = kMinLag; lag <= kMaxLag; ++lag) {
        if (cm[std::size_t(lag)] < p_.yinVoiced) {
            while (lag + 1 <= kMaxLag && cm[std::size_t(lag + 1)] < cm[std::size_t(lag)]) ++lag;
            return float(kRate8k) / float(lag);
        }
    }
    return 0.f;
}

VadFrame Vad::push(const std::int16_t* samples, float outputDbfs) {
    VadFrame f;
    // High-pass into the history, and the frame's level.
    std::move(hist_.begin() + kFrameSamples, hist_.end(), hist_.begin());
    float* dst = hist_.data() + (kHistSamples - kFrameSamples);
    double ms = 0.0;
    for (int i = 0; i < kFrameSamples; ++i) {
        const float x = float(samples[i]) / 32768.f;
        const float y = kHighPass * (hpPrevOut_ + x - hpPrevIn_);
        hpPrevIn_ = x;
        hpPrevOut_ = y;
        dst[i] = y;
        ms += double(y) * double(y);
    }
    f.dbfs = db(ms / kFrameSamples);

    // The floor: the quietest 100 ms block of the window.
    blockMin_ = std::min(blockMin_, f.dbfs);
    if (++framesInBlock_ == kFramesPerBlock) {
        minima_[minimaAt_] = blockMin_;
        minimaAt_ = (minimaAt_ + 1) % minima_.size();
        framesInBlock_ = 0;
        blockMin_ = 120.f;
    }
    float floor = blockMin_;
    for (const float m : minima_) floor = std::min(floor, m);
    floorDb_ = floor;
    f.floorDb = floorDb_;

    // Pitch, on the history halved to 8 kHz.
    std::array<float, kHistSamples / 2> x8{};
    for (int i = 0; i < kHistSamples / 2; ++i) x8[std::size_t(i)] = 0.5f * (hist_[std::size_t(2 * i)] + hist_[std::size_t(2 * i + 1)]);
    const bool loud = f.dbfs > p_.minDbfs && f.dbfs - floorDb_ > p_.snrOnDb;
    f.pitchHz = loud ? pitch(x8.data(), int(x8.size())) : 0.f;

    // The game's own sound, as the microphone has been hearing it.
    const bool gamePlaying = outputDbfs > kLearnOutputDb;
    f.echoDb = outputDbfs <= -119.f ? -120.f : outputDbfs + couplingDb_;
    f.speech = loud && f.pitchHz > 0.f && f.dbfs > f.echoDb + p_.echoMarginDb;
    if (gamePlaying && !active_ && !f.speech) {
        const float c = f.dbfs - outputDbfs;
        couplingDb_ += c > couplingDb_ ? kCouplingStepDb : -kCouplingStepDb;
    }

    // Onset and hangover.
    recent_ = (recent_ << 1) | (f.speech ? 1u : 0u);
    int count = 0;
    for (int i = 0; i < p_.onsetWindow; ++i) count += int((recent_ >> i) & 1u);
    if (!active_ && count >= p_.onsetFrames) active_ = true;
    if (f.speech) sinceSpeechMs_ = 0;
    else sinceSpeechMs_ = std::min(sinceSpeechMs_ + 10, 1 << 20);
    if (active_ && sinceSpeechMs_ > p_.hangoverMs) active_ = false;
    f.active = active_;
    return f;
}

bool ThreeFingerTap::feed(Kind kind, std::uint64_t finger, float x, float y, std::uint64_t ms) {
    auto it = std::find_if(down_.begin(), down_.end(), [&](const Finger& f) { return f.id == finger; });
    switch (kind) {
    case Kind::Down:
        if (down_.empty()) {
            peak_ = 0;
            spoiled_ = false;
            firstMs_ = ms;
        }
        if (it == down_.end()) down_.push_back({finger, x, y, false});
        peak_ = std::max(peak_, int(down_.size()));
        if (peak_ > 3) spoiled_ = true;
        return false;
    case Kind::Motion:
        if (it != down_.end() && (std::fabs(x - it->x0) > kSlop || std::fabs(y - it->y0) > kSlop)) spoiled_ = true;
        return false;
    case Kind::Cancel:
        spoiled_ = true;
        if (it != down_.end()) down_.erase(it);
        return false;
    case Kind::Up:
        if (it == down_.end()) return false;
        if (std::fabs(x - it->x0) > kSlop || std::fabs(y - it->y0) > kSlop) spoiled_ = true;
        down_.erase(it);
        return down_.empty() && !spoiled_ && peak_ == 3 && ms - firstMs_ <= kTapMs;
    }
    return false;
}

} // namespace ge::commentary::detect

#endif  // NDEBUG
