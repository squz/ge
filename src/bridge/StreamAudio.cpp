// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// StreamAudio — server-build game audio capture (🎯T218). See StreamAudio.h.

#include "StreamAudio.h"

#include <ge/Protocol.h>
#include <ge/audio.h>

#include <SDL3/SDL.h>
#include <opus.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

namespace ge {

namespace {

using Clock = std::chrono::steady_clock;

// The physical (dummy) device format every logical device mixes into, and
// the codec's native rate. 10 ms blocks keep Opus frames and mix passes 1:1.
constexpr int kRate = 48000;
constexpr int kChannels = 2;
constexpr int kBlockFrames = 480;
constexpr int kBlockSamples = kBlockFrames * kChannels;
constexpr auto kBlockPeriod = std::chrono::microseconds(1'000'000LL * kBlockFrames / kRate);
constexpr const char* kBlockFramesHint = "480";
constexpr const char* kRateHint = "48000";
constexpr const char* kChannelsHint = "2";

// The dummy driver sleeps an integer number of milliseconds per block and
// so drifts from real time. It is made to run at twice real time (5 ms of
// sleep per 10 ms block) and the pacer waits out the remainder against a
// real-time schedule, holding SDL's device lock for at most ~5 ms per block.
// The headroom matters on a loaded host: a pass that starts late runs the
// next ones back to back until the schedule is met again, so the stream
// keeps real time instead of slowing down (0.8 left too little headroom on
// a Mac at load average 80, and the stream ran at ~60% speed).
constexpr const char* kDummyTimescale = "0.5";

// A mix pass later than its schedule by more than this (host sleep, a
// debugger stop) restarts the schedule instead of bursting to catch up.
constexpr auto kResyncAfter = std::chrono::milliseconds(500);

// Blocks waiting for the encoder; past this the encoder is wedged and the
// oldest blocks are dropped (a discontinuity on the glass).
constexpr size_t kMaxQueuedBlocks = 50;

// Opus: CELT-only low-delay mode (2.5 ms lookahead), 10 ms frames.
constexpr int kBitrate = 96000;
constexpr int kComplexity = 5;
constexpr int kMaxOpusPacket = 1500;

constexpr size_t kSendStatsEvery = 1000;  // ~10 s of packets

// How often the encoder thread looks for logical devices the game opened
// without registering them, and how far past the newest known id it probes.
constexpr auto kScanInterval = std::chrono::milliseconds(50);
constexpr uint32_t kScanAhead = 16;

// SDL 3 instance ids: (counter << 2) | playback-bit(0) | physical-bit(1).
constexpr uint32_t kLogicalPlaybackTag = 1u;
constexpr int kIdCounterShift = 2;

uint64_t epochUs() {
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<microseconds>(system_clock::now().time_since_epoch()).count());
}

struct Block {
    std::vector<float> pcm;
    uint64_t serverUs = 0;   // the block's slot on the real-time schedule
    uint32_t frameSeq = 0;
    bool resync = false;     // the schedule restarted before this block
};

} // namespace

struct StreamAudio::Impl {
    Sink sink;
    Listening listening;
    FrameSeq frameSeq;

    SDL_AudioDeviceID pacer = 0;
    bool audioInit = false;

    // Audio-thread state. SDL runs every logical device's postmix callback
    // for one physical device on that device's thread, one after another,
    // so these need no lock: taps add, the pacer (always last) drains.
    std::vector<float> accum = std::vector<float>(kBlockSamples, 0.0f);
    uint64_t blockIndex = 0;
    Clock::time_point t0{};   // schedule origin (block 0's slot)
    uint64_t t0EpochUs = 0;   // the same instant on the unix-epoch clock
    std::atomic<bool> formatWarned{false};

    // Tapped logical devices (game devices whose mix we sum).
    std::mutex tapMu;
    std::set<SDL_AudioDeviceID> tapped;
    uint32_t maxKnownCounter = 0;

    // Pacer → encoder hand-off.
    std::mutex qMu;
    std::condition_variable qCv;
    std::deque<Block> queue;
    bool quit = false;
    uint64_t dropped = 0;
    std::thread encoder;

    // Encoder-thread state.
    OpusEncoder* enc = nullptr;
    uint64_t samplePos = 0;
    uint32_t seq = 0;
    bool wasListening = false;
    // Slot → handed-to-wire lag of data packets, logged every kSendStatsEvery
    // packets: separates server-side lateness from the network's share.
    std::vector<double> sendLagMs;

    void tap(SDL_AudioDeviceID id);
    void scan();
    void encoderLoop();
    void emit(uint8_t kind, uint8_t flags, const Block& b,
              const uint8_t* body, size_t bodyBytes);

    static void SDLCALL tapPostmix(void* ud, const SDL_AudioSpec* spec,
                                   float* buf, int buflen);
    static void SDLCALL pacerPostmix(void* ud, const SDL_AudioSpec* spec,
                                     float* buf, int buflen);
    static void onRegistered(ge_audio_DeviceID id);
};

namespace {
// One capture per process (each session is its own process, 🎯T163); the
// ge::audio observer is a plain function pointer, so it finds it here.
std::atomic<void*> g_active{nullptr};
} // namespace

void StreamAudio::prepareHostAudio() {
    // OVERRIDE so an inherited SDL_AUDIO_DRIVER cannot route the game to
    // the host's speakers.
    SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, "dummy", SDL_HINT_OVERRIDE);
    SDL_SetHintWithPriority(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, kBlockFramesHint,
                            SDL_HINT_OVERRIDE);
    SDL_SetHintWithPriority(SDL_HINT_AUDIO_DUMMY_TIMESCALE, kDummyTimescale,
                            SDL_HINT_OVERRIDE);
    SDL_SetHint(SDL_HINT_AUDIO_FREQUENCY, kRateHint);
    SDL_SetHint(SDL_HINT_AUDIO_CHANNELS, kChannelsHint);
    SDL_SetHint(SDL_HINT_AUDIO_FORMAT, "F32");
}

void SDLCALL StreamAudio::Impl::tapPostmix(void* ud, const SDL_AudioSpec* spec,
                                           float* buf, int buflen) {
    auto* m = static_cast<Impl*>(ud);
    if (spec->channels != kChannels || spec->freq != kRate) {
        if (!m->formatWarned.exchange(true))
            SPDLOG_WARN("StreamAudio: device mixes {} ch @ {} Hz, expected {} @ {} — "
                        "not captured", spec->channels, spec->freq, kChannels, kRate);
        return;
    }
    const size_t n = std::min(m->accum.size(), size_t(buflen) / sizeof(float));
    for (size_t k = 0; k < n; ++k) m->accum[k] += buf[k];
}

void SDLCALL StreamAudio::Impl::pacerPostmix(void* ud, const SDL_AudioSpec*,
                                             float*, int) {
    auto* m = static_cast<Impl*>(ud);
    const auto now = Clock::now();
    const auto sinceT0 = [m] { return kBlockPeriod * static_cast<int64_t>(m->blockIndex); };
    bool resync = false;
    if (m->blockIndex == 0) {
        m->t0 = now;
        m->t0EpochUs = epochUs();
    }
    auto due = m->t0 + sinceT0();
    if (now > due + kResyncAfter) {
        SPDLOG_WARN("StreamAudio: mix pass {} ms late — restarting real-time schedule",
                    std::chrono::duration_cast<std::chrono::milliseconds>(now - due).count());
        const auto shift = now - due;
        m->t0 += shift;
        m->t0EpochUs += static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(shift).count());
        due = now;
        resync = true;
    }
    // Early: wait for the slot. Late: run now; the passes after this one
    // follow back to back (the dummy device sleeps only half a block) until
    // the schedule is met again.
    if (due > now) std::this_thread::sleep_until(due);

    Block b;
    // Stamp the slot, not the wall-clock moment of this pass: samplePos and
    // serverUs then advance together at exactly real time, and a pass that
    // ran late still names the instant its samples belong to.
    b.serverUs = m->t0EpochUs + static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(sinceT0()).count());
    b.frameSeq = m->frameSeq ? m->frameSeq() : 0;
    b.resync = resync;
    b.pcm.assign(m->accum.begin(), m->accum.end());
    std::fill(m->accum.begin(), m->accum.end(), 0.0f);
    ++m->blockIndex;
    {
        std::lock_guard<std::mutex> lk(m->qMu);
        if (m->queue.size() >= kMaxQueuedBlocks) {
            m->queue.pop_front();
            ++m->dropped;
        }
        m->queue.push_back(std::move(b));
    }
    m->qCv.notify_one();
}

void StreamAudio::Impl::onRegistered(ge_audio_DeviceID id) {
    if (auto* m = static_cast<Impl*>(g_active.load())) m->tap(id);
}

void StreamAudio::Impl::tap(SDL_AudioDeviceID id) {
    if (id == 0 || id == pacer || SDL_IsAudioDevicePhysical(id) ||
        !SDL_IsAudioDevicePlayback(id))
        return;
    std::lock_guard<std::mutex> lk(tapMu);
    if (tapped.count(id)) return;
    if (!SDL_SetAudioPostmixCallback(id, tapPostmix, this)) {
        SPDLOG_WARN("StreamAudio: cannot tap device {}: {}", id, SDL_GetError());
        return;
    }
    tapped.insert(id);
    maxKnownCounter = std::max(maxKnownCounter, uint32_t(id) >> kIdCounterShift);
    SPDLOG_INFO("StreamAudio: capturing game audio device {} ({} tapped)", id,
                tapped.size());
}

void StreamAudio::Impl::scan() {
    // Registration (onRegistered) taps a device the moment the game hands it
    // to ge::audio. This catches devices opened without registering, by
    // probing logical playback ids past the newest one known (SDL 3 assigns
    // ids from one increasing counter). A gain query fails for ids that are
    // not open logical devices.
    uint32_t top = 0;
    {
        std::lock_guard<std::mutex> lk(tapMu);
        for (auto it = tapped.begin(); it != tapped.end();) {
            if (SDL_GetAudioDeviceGain(*it) < 0.0f) it = tapped.erase(it);
            else ++it;
        }
        top = maxKnownCounter + kScanAhead;
    }
    for (uint32_t n = 1; n <= top; ++n) {
        const SDL_AudioDeviceID id = (n << kIdCounterShift) | kLogicalPlaybackTag;
        if (id == pacer) continue;
        {
            std::lock_guard<std::mutex> lk(tapMu);
            if (tapped.count(id)) continue;
        }
        if (SDL_GetAudioDeviceGain(id) < 0.0f) continue;
        tap(id);
    }
}

void StreamAudio::Impl::emit(uint8_t kind, uint8_t flags, const Block& b,
                             const uint8_t* body, size_t bodyBytes) {
    wire::AudioPacketHeader h{};
    h.headerBytes = sizeof(h);
    h.kind = kind;
    h.flags = flags;
    h.seq = seq++;
    h.samplePos = samplePos;
    h.serverUs = b.serverUs;
    h.frameSeq = b.frameSeq;
    h.payloadBytes = static_cast<uint32_t>(bodyBytes);
    std::vector<uint8_t> msg(sizeof(h) + bodyBytes);
    std::memcpy(msg.data(), &h, sizeof(h));
    if (bodyBytes) std::memcpy(msg.data() + sizeof(h), body, bodyBytes);
    sink(msg.data(), msg.size(), kind == wire::kAudioKindConfig);
    if (kind != wire::kAudioKindOpus) return;
    sendLagMs.push_back((double(epochUs()) - double(b.serverUs)) / 1e3);
    if (sendLagMs.size() < kSendStatsEvery) return;
    std::sort(sendLagMs.begin(), sendLagMs.end());
    const auto at = [&](double q) { return sendLagMs[size_t(q * double(sendLagMs.size() - 1))]; };
    SPDLOG_INFO("StreamAudio: {} packets, slot→send p50={:.1f} p90={:.1f} max={:.1f} ms",
                sendLagMs.size(), at(0.5), at(0.9), sendLagMs.back());
    sendLagMs.clear();
}

void StreamAudio::Impl::encoderLoop() {
    auto nextScan = Clock::now();
    uint64_t lastDropped = 0;
    std::vector<uint8_t> packet(kMaxOpusPacket);
    for (;;) {
        Block b;
        {
            std::unique_lock<std::mutex> lk(qMu);
            qCv.wait_until(lk, nextScan, [&] { return quit || !queue.empty(); });
            if (quit) return;
            if (!queue.empty()) {
                b = std::move(queue.front());
                queue.pop_front();
            }
        }
        if (Clock::now() >= nextScan) {
            scan();
            nextScan = Clock::now() + kScanInterval;
        }
        if (b.pcm.empty()) continue;

        uint8_t flags = 0;
        if (b.resync) flags |= wire::kAudioFlagDiscontinuity;
        if (dropped != lastDropped) {
            SPDLOG_WARN("StreamAudio: encoder fell behind — {} block(s) dropped",
                        dropped - lastDropped);
            lastDropped = dropped;
            flags |= wire::kAudioFlagDiscontinuity;
        }
        const bool listen = listening && listening();
        if (!listen) {
            // Keep the stream clock running so samplePos tracks real time.
            wasListening = false;
            samplePos += kBlockFrames;
            continue;
        }
        if (!wasListening) {
            wasListening = true;
            opus_encoder_ctl(enc, OPUS_RESET_STATE);
            flags |= wire::kAudioFlagDiscontinuity;
            wire::AudioStreamConfig cfg{};
            cfg.codec = wire::kAudioCodecOpus;
            cfg.channels = kChannels;
            cfg.frameSamples = kBlockFrames;
            cfg.sampleRate = kRate;
            cfg.bitrate = kBitrate;
            emit(wire::kAudioKindConfig, 0, b,
                 reinterpret_cast<const uint8_t*>(&cfg), sizeof(cfg));
            SPDLOG_INFO("StreamAudio: streaming Opus {} Hz x{} {} ms @ {} kb/s",
                        kRate, kChannels, kBlockFrames * 1000 / kRate, kBitrate / 1000);
        }
        for (float& s : b.pcm) s = std::clamp(s, -1.0f, 1.0f);
        const int bytes = opus_encode_float(enc, b.pcm.data(), kBlockFrames,
                                            packet.data(), int(packet.size()));
        if (bytes < 0) {
            SPDLOG_WARN("StreamAudio: opus_encode_float failed: {}", opus_strerror(bytes));
            samplePos += kBlockFrames;
            continue;
        }
        emit(wire::kAudioKindOpus, flags, b, packet.data(), size_t(bytes));
        samplePos += kBlockFrames;
    }
}

StreamAudio::StreamAudio(Sink sink, Listening listening, FrameSeq frameSeq)
    : i_(std::make_unique<Impl>()) {
    i_->sink = std::move(sink);
    i_->listening = std::move(listening);
    i_->frameSeq = std::move(frameSeq);
}

StreamAudio::~StreamAudio() { stop(); }

bool StreamAudio::start() {
    int err = 0;
    i_->enc = opus_encoder_create(kRate, kChannels, OPUS_APPLICATION_RESTRICTED_LOWDELAY, &err);
    if (!i_->enc || err != OPUS_OK) {
        SPDLOG_ERROR("StreamAudio: opus_encoder_create failed: {}", opus_strerror(err));
        return false;
    }
    opus_encoder_ctl(i_->enc, OPUS_SET_BITRATE(kBitrate));
    opus_encoder_ctl(i_->enc, OPUS_SET_COMPLEXITY(kComplexity));

    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        SPDLOG_ERROR("StreamAudio: SDL audio init failed: {} — no audio on the glass",
                     SDL_GetError());
        return false;
    }
    i_->audioInit = true;
    const char* driver = SDL_GetCurrentAudioDriver();
    if (!driver || std::strcmp(driver, "dummy") != 0) {
        // prepareHostAudio() must run before anything initialises SDL audio.
        SPDLOG_ERROR("StreamAudio: audio driver is '{}', not 'dummy' — refusing to "
                     "capture (game audio may reach the host)", driver ? driver : "?");
        return false;
    }
    // The first logical device fixes the physical device's format; open the
    // pacer before the game opens anything so every device mixes at 48k/2/F32.
    const SDL_AudioSpec spec{SDL_AUDIO_F32, kChannels, kRate};
    i_->pacer = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec);
    if (!i_->pacer) {
        SPDLOG_ERROR("StreamAudio: pacer open failed: {}", SDL_GetError());
        return false;
    }
    SDL_AudioSpec got{};
    int frames = 0;
    SDL_GetAudioDeviceFormat(i_->pacer, &got, &frames);
    {
        std::lock_guard<std::mutex> lk(i_->tapMu);
        i_->maxKnownCounter = uint32_t(i_->pacer) >> kIdCounterShift;
    }
    if (!SDL_SetAudioPostmixCallback(i_->pacer, Impl::pacerPostmix, i_.get())) {
        SPDLOG_ERROR("StreamAudio: pacer postmix failed: {}", SDL_GetError());
        return false;
    }
    g_active.store(i_.get());
    ge::audio::setRegistrationObserver(&Impl::onRegistered);
    i_->encoder = std::thread([m = i_.get()] { m->encoderLoop(); });
    SPDLOG_INFO("StreamAudio: host audio on SDL '{}' driver ({} Hz x{} F32, {} frames) — "
                "game audio goes to the player only", driver, got.freq, got.channels, frames);
    return true;
}

void StreamAudio::stop() {
    if (!i_) return;
    {
        std::lock_guard<std::mutex> lk(i_->qMu);
        if (i_->quit) return;
        i_->quit = true;
    }
    i_->qCv.notify_all();
    if (i_->encoder.joinable()) i_->encoder.join();
    ge::audio::setRegistrationObserver(nullptr);
    g_active.store(nullptr);
    if (SDL_WasInit(SDL_INIT_AUDIO) == 0) {
        // SDL audio is already down (SDL_Quit freed every device): the
        // handles are dangling, so release nothing through SDL.
        i_->pacer = 0;
        i_->tapped.clear();
        i_->audioInit = false;
    }
    if (i_->pacer) {
        SDL_CloseAudioDevice(i_->pacer);
        i_->pacer = 0;
    }
    {
        std::lock_guard<std::mutex> lk(i_->tapMu);
        for (SDL_AudioDeviceID id : i_->tapped) SDL_SetAudioPostmixCallback(id, nullptr, nullptr);
        i_->tapped.clear();
    }
    if (i_->audioInit) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        i_->audioInit = false;
    }
    if (i_->enc) {
        opus_encoder_destroy(i_->enc);
        i_->enc = nullptr;
    }
}

} // namespace ge
