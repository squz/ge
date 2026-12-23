// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Measures the commentary voice detector (src/commentary_detect.h) on real
// audio, silently: nothing is played or recorded. Speech clips and game
// sound clips (16 kHz mono 16-bit WAV) are mixed as a microphone would hear
// them — the room, the game's own sound through the phone's speaker at a
// given coupling, and the owner — and run through the detector with the
// device's own framing (100 ms frames, 400 ms pre-roll, the duck while
// speech goes out). It reports how much speech was missed, how often the
// game alone set it off, and how much audio was sent (the transcription
// cost).
//
//   c++ -std=c++20 -O2 -Ivendor/include -Isrc tools/commentary-vad-eval.cpp \
//       src/commentary_detect.cpp -o build/commentary-vad-eval
//   build/commentary-vad-eval <speech-dir> <game-dir>
//
// docs/commentary.md has the clips used and the numbers measured.

#include "commentary_detect.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

namespace det = ge::commentary::detect;
namespace fs = std::filesystem;

namespace {

constexpr int kRate = det::kRate;
constexpr int kVad = det::kFrameSamples;      // 10 ms
constexpr int kPreRoll = 4;                   // chunks
constexpr float kDuck = 0.25f;

std::vector<float> readWav(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::vector<char> b((std::istreambuf_iterator<char>(f)), {});
    std::vector<float> out;
    for (std::size_t i = 12; i + 8 <= b.size();) {
        std::uint32_t len;
        std::memcpy(&len, &b[i + 4], 4);
        if (std::memcmp(&b[i], "data", 4) == 0) {
            const std::size_t n = std::min<std::size_t>(len, b.size() - i - 8) / 2;
            out.resize(n);
            for (std::size_t k = 0; k < n; ++k) {
                std::int16_t s;
                std::memcpy(&s, &b[i + 8 + 2 * k], 2);
                out[k] = float(s) / 32768.f;
            }
            return out;
        }
        i += 8 + len + (len & 1);
    }
    return out;
}

std::vector<std::vector<float>> readDir(const fs::path& dir) {
    std::vector<fs::path> files;
    for (const auto& e : fs::directory_iterator(dir))
        if (e.path().extension() == ".wav") files.push_back(e.path());
    std::sort(files.begin(), files.end());
    std::vector<std::vector<float>> out;
    for (const auto& f : files) out.push_back(readWav(f));
    return out;
}

float frameDb(const float* x, int n) {
    double s = 0;
    for (int i = 0; i < n; ++i) s += double(x[i]) * x[i];
    return float(10.0 * std::log10(s / n + 1e-12));
}

float db2lin(float db) { return std::pow(10.f, db / 20.f); }

struct Scene {
    std::vector<float> speech;  // the owner, at the mic
    std::vector<float> game;    // what the game plays (its output, before the duck)
    std::vector<bool> truth;    // per 10 ms: the owner is speaking
};

// `minutes` of play: game music throughout (if any), effects every few
// seconds, a buzzing engine, and (if speech) an utterance every 8-25 s.
Scene makeScene(float minutes, const std::vector<std::vector<float>>& speech,
                const std::vector<std::vector<float>>& game, bool withSpeech, bool withGame,
                float speechDb, unsigned seed) {
    std::mt19937 rng(seed);
    const std::size_t n = std::size_t(minutes * 60.f * kRate);
    Scene s{std::vector<float>(n, 0.f), std::vector<float>(n, 0.f), {}};
    if (withGame) {
        // Music: the longest clips, looped, at -18 dBFS-ish.
        std::vector<const std::vector<float>*> music, sfx;
        for (const auto& g : game) (g.size() > std::size_t(kRate) * 20 ? music : sfx).push_back(&g);
        if (!music.empty()) {
            const auto& m = *music[rng() % music.size()];
            for (std::size_t i = 0; i < n; ++i) s.game[i] += 0.5f * m[i % m.size()];
        }
        // An engine whose pitch follows the speed.
        float phase = 0.f;
        for (std::size_t i = 0; i < n; ++i) {
            const float t = float(i) / kRate;
            const float hz = 70.f + 40.f * (0.5f + 0.5f * std::sin(t * 0.7f)) + 20.f * std::sin(t * 2.3f);
            phase += hz / kRate;
            phase -= std::floor(phase);
            s.game[i] += 0.08f * (2.f * phase - 1.f);  // a sawtooth buzz
        }
        // Effects.
        if (!sfx.empty())
            for (std::size_t at = 0; at < n;) {
                at += std::size_t((2.f + float(rng() % 4000) / 1000.f) * kRate);
                const auto& e = *sfx[rng() % sfx.size()];
                for (std::size_t i = 0; i < e.size() && at + i < n; ++i) s.game[at + i] += 0.7f * e[i];
            }
    }
    if (withSpeech) {
        const float gain = db2lin(speechDb);
        for (std::size_t at = std::size_t(3 * kRate); at < n;) {
            const auto& u = speech[rng() % speech.size()];
            // Normalise the clip's loudest 10 ms to speechDb.
            float peak = -120.f;
            for (std::size_t i = 0; i + kVad <= u.size(); i += kVad) peak = std::max(peak, frameDb(&u[i], kVad));
            const float g = gain / db2lin(peak);
            for (std::size_t i = 0; i < u.size() && at + i < n; ++i) s.speech[at + i] += g * u[i];
            at += u.size() + std::size_t((8.f + float(rng() % 17000) / 1000.f) * kRate);
        }
    }
    s.truth.resize(n / kVad);
    for (std::size_t f = 0; f < s.truth.size(); ++f) s.truth[f] = frameDb(&s.speech[f * kVad], kVad) > speechDb - 30.f;
    return s;
}

struct Result {
    double speechS = 0, missedS = 0, sentS = 0, totalS = 0;
    int bursts = 0;
    // What Soniox bills, by how long Jevons keeps a stream open over a
    // pause (kLingers): seconds a stream is open, and streams opened.
    double billedS[2] = {0, 0};
    int streams[2] = {0, 0};
};

// Jevons' linger: none (a stream per burst) and 3 s (commentaryLingerMS).
constexpr double kLingers[2] = {0.0, 3.0};
// Jevons' prices (internal/service/voicebudget.go): audio $0.12 an hour,
// text 0.3 tokens a character at $4 a million; a commentary stream's start
// message is 306 characters.
constexpr double kAudioPerS = 0.12 / 3600.0;
constexpr double kStartCost = 306 * 0.3 * 4.0 / 1e6;

// The device's path: the detector over 10 ms, 100 ms chunks sent while
// active, with pre-roll; the game ducked while sending; the mic hears the
// room, the game at couplingDb (after the duck) and the owner.
Result simulate(const Scene& s, float couplingDb, bool reference, unsigned seed) {
    std::mt19937 rng(seed);
    std::normal_distribution<float> room(0.f, 0.0018f);  // about -55 dBFS
    det::Vad vad;
    const float coupling = db2lin(couplingDb);
    const std::size_t frames = s.truth.size();
    std::vector<bool> sentVad(frames, false);
    std::vector<std::int16_t> pcm(kVad);
    std::vector<float> out(kVad);
    bool sending = false, chunkSpeech = false;
    std::vector<std::size_t> preRoll;  // chunk indices
    float duck = 1.f;
    Result r;
    for (std::size_t f = 0; f < frames; ++f) {
        const std::size_t at = f * kVad;
        for (int i = 0; i < kVad; ++i) {
            out[std::size_t(i)] = duck * s.game[at + std::size_t(i)];
            const float x = room(rng) + coupling * out[std::size_t(i)] + s.speech[at + std::size_t(i)];
            pcm[std::size_t(i)] = std::int16_t(std::clamp(x, -1.f, 1.f) * 32767.f);
        }
        const float outDb = reference ? std::max(-120.f, frameDb(out.data(), kVad)) : -120.f;
        const det::VadFrame v = vad.push(pcm.data(), outDb);
        chunkSpeech = chunkSpeech || v.active;
        if ((f + 1) % 10 != 0) continue;
        const std::size_t chunk = f / 10;
        auto mark = [&](std::size_t c) {
            for (std::size_t k = c * 10; k < c * 10 + 10 && k < frames; ++k) sentVad[k] = true;
        };
        if (sending) {
            mark(chunk);
            if (!v.active) sending = false;
        } else if (chunkSpeech) {
            ++r.bursts;
            for (std::size_t c : preRoll) mark(c);
            preRoll.clear();
            mark(chunk);
            sending = v.active;
        } else {
            preRoll.push_back(chunk);
            if (preRoll.size() > kPreRoll) preRoll.erase(preRoll.begin());
        }
        chunkSpeech = false;
        // The duck follows sending: down in about 100 ms, back in about 500.
        duck = sending ? std::max(kDuck, duck - 0.8f) : std::min(1.f, duck + 0.15f);
    }
    for (std::size_t f = 0; f < frames; ++f) {
        r.speechS += s.truth[f] ? 0.01 : 0;
        r.missedS += s.truth[f] && !sentVad[f] ? 0.01 : 0;
        r.sentS += sentVad[f] ? 0.01 : 0;
    }
    r.totalS = double(frames) / 100.0;
    // Runs of sent audio are what Jevons sees; each linger joins runs whose
    // gap is shorter than it and keeps the stream open that long after.
    for (int l = 0; l < 2; ++l) {
        double openFrom = -1, lastEnd = -1;
        for (std::size_t f = 0; f <= frames; ++f) {
            const bool on = f < frames && sentVad[f];
            const bool wasOn = f > 0 && sentVad[f - 1];
            const double t = double(f) / 100.0;
            if (on && !wasOn) {
                if (openFrom < 0 || t - lastEnd >= kLingers[l]) {
                    if (openFrom >= 0) r.billedS[l] += lastEnd + kLingers[l] - openFrom;
                    ++r.streams[l];
                    openFrom = t;
                }
            }
            if (!on && wasOn) lastEnd = t;
        }
        if (openFrom >= 0) r.billedS[l] += std::min(r.totalS, lastEnd + kLingers[l]) - openFrom;
    }
    return r;
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 3) {
        std::fprintf(stderr, "usage: %s <speech-dir> <game-dir>\n", argv[0]);
        return 2;
    }
    const auto speech = readDir(argv[1]);
    const auto game = readDir(argv[2]);
    if (speech.empty() || game.empty()) {
        std::fprintf(stderr, "no .wav clips found\n");
        return 2;
    }
    const float kMinutes = 10.f;
    std::printf("%zu speech clips, %zu game clips, %.0f minutes a scene\n\n", speech.size(), game.size(), kMinutes);
    std::printf("%-44s %8s %8s %9s %9s %8s %10s %10s %10s\n", "scene", "speech", "missed", "sent", "sent/min", "bursts",
                "$/h always", "$/h burst", "$/h linger");
    struct Case { const char* name; bool speech, game; float coupling; bool reference; float speechDb; };
    const Case cases[] = {
        {"quiet room, owner talking", true, false, -40.f, true, -20.f},
        {"quiet room, owner talking softly", true, false, -40.f, true, -32.f},
        {"game only, speaker -30 dB at mic", false, true, -30.f, true, -20.f},
        {"game only, speaker -20 dB at mic", false, true, -20.f, true, -20.f},
        {"game only, speaker -10 dB at mic", false, true, -10.f, true, -20.f},
        {"game only, -20 dB, no output reference", false, true, -20.f, false, -20.f},
        {"game + owner, speaker -30 dB", true, true, -30.f, true, -20.f},
        {"game + owner, speaker -20 dB", true, true, -20.f, true, -20.f},
        {"game + owner, speaker -10 dB", true, true, -10.f, true, -20.f},
        {"game + owner softly, speaker -20 dB", true, true, -20.f, true, -32.f},
    };
    unsigned seed = 1;
    for (const auto& c : cases) {
        Result sum;
        for (int rep = 0; rep < 3; ++rep, ++seed) {
            const Scene s = makeScene(kMinutes, speech, game, c.speech, c.game, c.speechDb, seed);
            const Result r = simulate(s, c.coupling, c.reference, seed * 7);
            sum.speechS += r.speechS; sum.missedS += r.missedS; sum.sentS += r.sentS;
            sum.totalS += r.totalS; sum.bursts += r.bursts;
            for (int l = 0; l < 2; ++l) { sum.billedS[l] += r.billedS[l]; sum.streams[l] += r.streams[l]; }
        }
        const double minutes = sum.totalS / 60.0;
        const double hours = sum.totalS / 3600.0;
        const auto cost = [&](int l) { return (sum.billedS[l] * kAudioPerS + sum.streams[l] * kStartCost) / hours; };
        std::printf("%-44s %7.0fs %7.1f%% %8.1f%% %8.1fs %8.1f %10.3f %10.3f %10.3f\n", c.name, sum.speechS,
                    sum.speechS > 0 ? 100.0 * sum.missedS / sum.speechS : 0.0, 100.0 * sum.sentS / sum.totalS,
                    sum.sentS / minutes, double(sum.bursts) / minutes, 3600.0 * kAudioPerS + kStartCost / 1.0,
                    cost(0), cost(1));
    }
    std::printf("\nmissed: share of the owner's speech (10 ms frames above the clip's peak -30 dB) not sent.\n"
                "sent: share of play time sent to the recogniser; bursts: per minute.\n"
                "$/h: Soniox at Jevons' prices per hour of play: always streaming; a stream per burst; a stream\n"
                "kept open over pauses under 3 s.  Audio is billed for the whole time a stream is open.\n");
    return 0;
}
