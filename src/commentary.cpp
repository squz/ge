// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// ge::commentary: speech from the microphone over the spyder app channel, for
// spoken play-test notes. See include/ge/commentary.h and docs/commentary.md.
// Compiled out entirely under NDEBUG.

#include <ge/appchannel.h>
#include <ge/commentary.h>

#include "appchannel_internal.h"

#ifndef NDEBUG

#include <ge/audio.h>
#include <ge/tts.h>

#include "commentary_detect.h"
#include "render/SensorControl.h"  // kAppChannelTouchId: injected touches

#include <SDL3/SDL.h>
#include <spdlog/spdlog.h>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#if TARGET_OS_IOS
#include <CoreFoundation/CoreFoundation.h>
#endif
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace ge::commentary {

namespace {

namespace det = ge::commentary::detect;

// What goes on the wire: signed 16-bit little-endian mono at 16 kHz, the
// format the recogniser takes as is, in frames of a tenth of a second.
constexpr int kSampleRate = det::kRate;
constexpr int kBytesPerSample = 2;
constexpr int kFrameMs = 100;
constexpr int kFrameSamples = kSampleRate * kFrameMs / 1000;
constexpr int kFrameBytes = kFrameSamples * kBytesPerSample;
constexpr int kVadFramesPerFrame = kFrameSamples / det::kFrameSamples;  // 10

// Speech is sent with the 400 ms before the detector was sure, so the first
// word is whole.
constexpr std::size_t kPreRollFrames = 4;

// How often the game's state rides along while speech is going out.
constexpr std::uint64_t kContextEveryMs = 1000;

// While no lease is held, the app says it is here this often, so a Jevons
// that starts (or restarts) finds it.
constexpr std::uint64_t kAnnounceEveryMs = 3000;
// A lease the Mac sends is honoured for at most this long, whatever it asks.
constexpr std::uint64_t kMaxLeaseMs = 10000;
// At start the app waits this long for a first lease before it says nobody
// is listening.
constexpr std::uint64_t kFirstLeaseGraceMs = 5000;

// The game's sound while the owner speaks: about -12 dB. Down fast, back
// slowly, so a pause between words does not pump the music.
constexpr float kDuckGain = 0.25f;
constexpr float kDuckAttackPerS = 8.f;
constexpr float kDuckReleasePerS = 1.5f;

// Why the owner is not heard, in the listener's words: short, for the mark.
constexpr std::size_t kMaxReason = 80;
constexpr const char* kLaunchedReason = "opened by spyder, reopen to talk";

// The mute, kept: this file in the app's data directory exists while the
// owner has the microphone muted.
constexpr const char* kMutedFile = "ge-commentary-muted";

// Injected audio (commentary_feed) is bounded per call: ten seconds.
constexpr std::size_t kMaxFeedBytes = std::size_t(kSampleRate) * kBytesPerSample * 10;

// The microphone: off -> opening -> open; opening -> denied | error.
enum class Mic { Off, Opening, Open, Denied, Error };

const char* name(Mic s) {
    switch (s) {
    case Mic::Off:     return "off";
    case Mic::Opening: return "opening";
    case Mic::Open:    return "listening";
    case Mic::Denied:  return "denied";
    case Mic::Error:   return "error";
    }
    return "off";
}

struct Frame {
    std::int64_t tMs = 0;
    std::vector<std::uint8_t> pcm;
};

struct M {
    std::mutex mu;  // guards everything below but the atomics

    // Until the host has said where the mute is kept (commentaryUseStore) it
    // is not known whether the owner muted an earlier run: stay closed.
    bool muteKnown = false;
    std::string mutedPath;     // "" when there is nowhere to keep it
    bool muted = false;
    bool background = false;   // not on the screen: never listening
    std::string source = "mic";  // "mic" | "feed" (injected audio, no device)
    std::string contextSlice;    // state slice sampled while sending

    // The lease: someone on the Mac is listening until leaseUntil.
    std::uint64_t leaseUntil = 0;
    std::string leaseReason;   // why the last refusal said nobody is
    bool everLeased = false;   // this run of the app
    std::uint64_t waitingSince = 0;
    std::uint64_t lastAnnounce = 0;
    ge::appchannel::detail::VoicePeer peer = ge::appchannel::detail::VoicePeer::None;  // at the last tick
    bool channel = false;      // it was the owner's spyder (VoicePeer::Owner)

    Mic mic = Mic::Off;
    std::string error;
    SDL_AudioStream* stream = nullptr;
    std::uint64_t session = 0;  // bumps on every open, so a late open is dropped

    // Capture: the detector, the frame being filled, the pre-roll.
    det::Vad vad;
    det::OwnVoice ownVoice;             // the device reading aloud (ge::tts)
    std::vector<std::int16_t> pending;  // samples short of a 10 ms frame
    std::vector<std::uint8_t> frame;    // the 100 ms frame being filled
    bool frameSpeech = false;
    // Audio time, one clock for the app's run: it starts at the first open
    // and, on a later open, jumps on by the time the microphone was closed,
    // so two listens' notes and game states never share a time.
    std::int64_t capturedMs = 0;
    std::uint64_t clockOrigin = 0;      // SDL ticks at the first open; 0 before
    std::deque<Frame> preRoll;
    bool sending = false;
    std::uint64_t seq = 0;              // frames sent since the microphone opened
    std::uint64_t lastContextMs = 0;
    bool contextDue = false;

    // What the game shows.
    Mark shown = Mark::None;
    std::string shownReason;
    std::uint64_t shownSince = 0;

    float duck = 1.f;
    std::uint64_t lastTick = 0;

    std::atomic<bool> listening{false};
};

M& m() {
    static M inst;
    return inst;
}

// Tests stand in for the channel's peer. Guarded by M::mu.
std::function<ge::appchannel::detail::VoicePeer()> g_peerForTest;

// The three-finger gesture. Game thread only.
det::MuteControl& muteControl() {
    static det::MuteControl c;
    return c;
}

// Whether this build could ever be listened through: it dials the owner's
// spyder. Game thread.
bool canListen();

// Caller holds mu.
ge::appchannel::detail::VoicePeer currentPeer() {
    return g_peerForTest ? g_peerForTest() : ge::appchannel::detail::voicePeer();
}

// Caller holds mu. Set the mute and keep it for the next run. The file is
// the whole state, so a run that dies at any point leaves one or the other.
void keepMute(M& s, bool on) {
    s.muted = on;
    s.error.clear();
    if (s.mutedPath.empty()) return;
    std::error_code ec;
    if (on) {
        if (!std::ofstream(s.mutedPath)) ec = std::make_error_code(std::errc::io_error);
    } else {
        std::filesystem::remove(s.mutedPath, ec);
    }
    if (ec) {
        // Heard about now, not at the next launch.
        s.error = on ? "the mute could not be saved: the next launch will not be muted"
                     : "the unmute could not be saved: the next launch will be muted";
        SPDLOG_ERROR("commentary: {} ({}: {})", s.error, s.mutedPath, ec.message());
    }
}

// What the listener says goes on the screen: one short line of it.
std::string shortLine(std::string t) {
    for (char& c : t)
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) c = ' ';
    if (t.size() > kMaxReason) {
        std::size_t cut = kMaxReason;
        while (cut > 0 && (static_cast<unsigned char>(t[cut]) & 0xC0) == 0x80) --cut;
        t.resize(cut);
    }
    return t;
}

std::int64_t wallMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

// Caller holds mu. Where the listen stands, for the Mac.
void pushState(M& s, const char* state) {
    ge::appchannel::push("mic_state", nlohmann::json{
        {"state", state},
        {"source", s.source},
        {"rate", kSampleRate},
        {"frame_ms", kFrameMs},
        {"wall_ms", wallMs()},
        {"error", s.error},
    });
}

// Caller holds mu.
void sendFrame(M& s, Frame f) {
    ge::appchannel::push("mic", nlohmann::json{
        {"seq", s.seq},
        {"t_ms", f.tMs},
        {"pcm", nlohmann::json::binary(std::move(f.pcm))},
    });
    ++s.seq;
}

// Caller holds mu. Speech started or stopped at audio time tMs.
void pushSpeech(M& s, bool on, std::int64_t tMs) {
    s.sending = on;
    ge::appchannel::push("mic_speech", nlohmann::json{{"on", on}, {"t_ms", tMs}});
    if (on) s.contextDue = true;
}

// Caller holds mu. Ten milliseconds of audio through the detector; a full
// 100 ms frame is sent when it holds speech, or kept as pre-roll.
void takeVadFrame(M& s, const std::int16_t* x) {
    if (s.ownVoice.holds(SDL_GetTicks())) {
        // The device is reading aloud: none of this is the owner's, and none
        // of it may ride along as the next burst's pre-roll.
        s.vad.hush();
        s.capturedMs += 10;
        s.frame.clear();
        s.frameSpeech = false;
        s.preRoll.clear();
        if (s.sending) pushSpeech(s, false, s.capturedMs);
        return;
    }
    const det::VadFrame v = s.vad.push(x, ge::audio::outputLevelDb());
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(x);
    s.frame.insert(s.frame.end(), bytes, bytes + det::kFrameSamples * kBytesPerSample);
    s.frameSpeech = s.frameSpeech || v.active;
    s.capturedMs += 10;
    if (s.frame.size() < std::size_t(kFrameBytes)) return;

    Frame f{s.capturedMs - kFrameMs, std::move(s.frame)};
    s.frame = {};
    s.frame.reserve(kFrameBytes);
    const bool speech = s.frameSpeech;
    s.frameSpeech = false;
    if (s.sending) {
        sendFrame(s, std::move(f));
        if (!v.active) pushSpeech(s, false, s.capturedMs);
        return;
    }
    if (!speech) {
        s.preRoll.push_back(std::move(f));
        while (s.preRoll.size() > kPreRollFrames) s.preRoll.pop_front();
        return;
    }
    pushSpeech(s, true, s.preRoll.empty() ? f.tMs : s.preRoll.front().tMs);
    while (!s.preRoll.empty()) {
        sendFrame(s, std::move(s.preRoll.front()));
        s.preRoll.pop_front();
    }
    sendFrame(s, std::move(f));
    if (!v.active) pushSpeech(s, false, s.capturedMs);
}

// Caller holds mu.
void takeAudio(M& s, const std::uint8_t* bytes, std::size_t n) {
    const std::size_t samples = n / kBytesPerSample;
    const auto* x = reinterpret_cast<const std::int16_t*>(bytes);
    s.pending.insert(s.pending.end(), x, x + samples);
    std::size_t off = 0;
    for (; s.pending.size() - off >= std::size_t(det::kFrameSamples); off += det::kFrameSamples)
        takeVadFrame(s, s.pending.data() + off);
    s.pending.erase(s.pending.begin(), s.pending.begin() + std::ptrdiff_t(off));
}

void resetCapture(M& s) {
    s.vad.reset();
    s.pending.clear();
    s.frame.clear();
    s.frameSpeech = false;
    s.preRoll.clear();
    s.seq = 0;
    s.lastContextMs = 0;
    s.contextDue = false;
}

// Caller holds mu. Close the microphone; `state` is what the Mac is told.
void closeMic(M& s, Mic to, const char* state) {
    SDL_AudioStream* stream = s.stream;
    s.stream = nullptr;
    const bool was = s.mic == Mic::Open || s.mic == Mic::Opening;
    if (s.sending) pushSpeech(s, false, s.capturedMs);
    s.listening.store(false);
    s.mic = to;
    resetCapture(s);
    ++s.session;
    if (was && state) pushState(s, state);
    // SDL waits for a running callback, and the callback takes mu: destroy
    // the stream on another thread so the two never meet.
    if (stream) std::thread([stream] { SDL_DestroyAudioStream(stream); }).detach();
}

// Caller holds mu. Mute: the microphone closes now, the mute is kept, and
// the Mac is told, so it stops listening too.
void muteLocked(M& s) {
    closeMic(s, Mic::Off, nullptr);
    s.leaseUntil = 0;
    keepMute(s, true);
    if (ge::appchannel::active()) {
        const std::string kept = std::exchange(s.error, "muted");
        pushState(s, "off");
        s.error = kept;
    }
}

// SDL's audio thread, whenever the device has new samples.
void SDLCALL onAudio(void* userdata, SDL_AudioStream* stream, int, int) {
    M& s = m();
    alignas(std::int16_t) std::uint8_t buf[kFrameBytes * 4];
    std::lock_guard lk(s.mu);
    // The lease is checked where the audio is taken, not only on the game
    // thread, which may be stalled in a load or stopped by the OS while this
    // one runs on.
    if (s.stream == stream && s.mic == Mic::Open && SDL_GetTicks() >= s.leaseUntil) {
        SPDLOG_WARN("commentary: the lease ran out; microphone closed");
        closeMic(s, Mic::Off, "ready");
    }
    // A stream closed or replaced under us: drop what it holds.
    const bool mine = s.stream == stream && std::uint64_t(reinterpret_cast<std::uintptr_t>(userdata)) == s.session;
    for (;;) {
        const int got = SDL_GetAudioStreamData(stream, buf, sizeof buf);
        if (got <= 0) break;
        if (mine && s.mic == Mic::Open) takeAudio(s, buf, std::size_t(got));
    }
}

// iOS kills an app that opens the microphone with no
// NSMicrophoneUsageDescription in its Info.plist. Only a dev-purpose build
// has one (tools/ios-build/build_project.rb), and a Debug build made for
// another purpose still carries this code, so the key is looked for before
// the device is touched.
bool microphoneDeclared() {
#if defined(__APPLE__) && TARGET_OS_IOS
    CFBundleRef bundle = CFBundleGetMainBundle();
    return bundle && CFBundleGetValueForInfoDictionaryKey(bundle, CFSTR("NSMicrophoneUsageDescription")) != nullptr;
#else
    return true;
#endif
}

// Opening the default recording device asks for the microphone the first
// time, and SDL blocks the caller until the owner answers. Never on the game
// thread, never on the channel's reader.
void openMic(std::uint64_t session) {
    if (!microphoneDeclared()) {
        std::lock_guard lk(m().mu);
        if (m().session == session) {
            SPDLOG_WARN("commentary: this build has no NSMicrophoneUsageDescription; the microphone stays closed");
            m().error = "this build declares no microphone use";
            closeMic(m(), Mic::Denied, "denied");
        }
        return;
    }
    if (!SDL_WasInit(SDL_INIT_AUDIO) && !SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        std::lock_guard lk(m().mu);
        if (m().session == session) {
            m().error = SDL_GetError();
            closeMic(m(), Mic::Error, "error");
        }
        return;
    }
    const SDL_AudioSpec spec{SDL_AUDIO_S16LE, 1, kSampleRate};
    SDL_AudioStream* stream = SDL_OpenAudioDeviceStream(
        SDL_AUDIO_DEVICE_DEFAULT_RECORDING, &spec, onAudio,
        reinterpret_cast<void*>(std::uintptr_t(session)));
    const std::string err = stream ? "" : SDL_GetError();
    M& s = m();
    std::unique_lock lk(s.mu);
    if (s.session != session || s.mic != Mic::Opening) {
        // Muted, or nobody listening any more, while the prompt was up.
        lk.unlock();
        if (stream) SDL_DestroyAudioStream(stream);
        return;
    }
    if (!stream) {
        const bool denied = err.find("RECORD_AUDIO") != std::string::npos ||
                            err.find("ermission") != std::string::npos;
        SPDLOG_WARN("commentary: microphone did not open: {}", err);
        s.error = err;
        s.mic = Mic::Opening;  // so closeMic tells the Mac
        closeMic(s, denied ? Mic::Denied : Mic::Error, denied ? "denied" : "error");
        return;
    }
    s.stream = stream;
    s.mic = Mic::Open;
    s.listening.store(true);
    pushState(s, "listening");
    SDL_ResumeAudioStreamDevice(stream);
    SPDLOG_INFO("commentary: microphone open");
}

// Caller holds mu. Open the microphone (or the feed).
void openLocked(M& s) {
    ++s.session;
    resetCapture(s);
    const std::uint64_t now = SDL_GetTicks();
    if (s.clockOrigin == 0) s.clockOrigin = now;
    s.capturedMs = std::max(s.capturedMs, std::int64_t((now - s.clockOrigin) / 10 * 10));
    s.error.clear();
    if (s.source == "feed") {
        s.mic = Mic::Open;
        s.listening.store(true);
        pushState(s, "listening");
        return;
    }
    s.mic = Mic::Opening;
    std::thread(openMic, s.session).detach();
}

// Caller holds mu. The mark the game shows, from where things stand.
std::pair<Mark, std::string> markOf(const M& s, std::uint64_t now) {
    using Peer = ge::appchannel::detail::VoicePeer;
    if (s.muted) return {Mark::Muted, ""};
    switch (s.peer) {
    case Peer::Owner: break;
    case Peer::None:
        if (s.everLeased) return {Mark::NotHeard, "spyder not connected"};
        return {Mark::None, ""};
    // Something answered this build's dial, and is not the owner's spyder.
    case Peer::Unproven: return {Mark::NotHeard, "Mac not recognised"};
    case Peer::Local: return {Mark::NotHeard, "not on the tailnet"};
    // A build that dials in by itself listens when it is opened by hand.
    case Peer::Launch:
        if (ge::appchannel::detail::dialsIn()) return {Mark::NotHeard, kLaunchedReason};
        return {Mark::None, ""};
    }
    if (s.muteKnown && s.mutedPath.empty()) return {Mark::NotHeard, "nowhere to keep the mute"};
    if (s.mic == Mic::Denied) return {Mark::NotHeard, "microphone not allowed"};
    if (s.mic == Mic::Error) return {Mark::NotHeard, "microphone failed"};
    if (now < s.leaseUntil) {
        // The device is reading aloud and drops what the owner says.
        if (s.mic == Mic::Open && s.ownVoice.holds(now)) return {Mark::Held, "reading aloud"};
        if (s.mic == Mic::Open) return {s.sending ? Mark::Sending : Mark::Listening, ""};
        return {Mark::Listening, ""};  // opening: the prompt may be up
    }
    if (!s.leaseReason.empty()) return {Mark::NotHeard, s.leaseReason};
    if (!s.everLeased && now - s.waitingSince < kFirstLeaseGraceMs) return {Mark::None, ""};
    return {Mark::NotHeard, "Jevons not answering"};
}

nlohmann::json statusJson(M& s) {
    const auto [mark, reason] = markOf(s, SDL_GetTicks());
    static constexpr const char* kMarks[] = {"none", "muted", "listening", "sending", "not_heard", "held"};
    return nlohmann::json{
        {"mark", kMarks[int(mark)]},
        {"reason", reason},
        {"mic", name(s.mic)},
        {"muted", s.muted},
        {"background", s.background},
        {"leased", SDL_GetTicks() < s.leaseUntil},
        {"source", s.source},
        {"frames", s.seq},
        {"sending", s.sending},
        {"held", s.ownVoice.holds(SDL_GetTicks())},
        {"duck", s.duck},
        {"rate", kSampleRate},
        {"error", s.error},
    };
}

// Base64, so a JSON caller (spyder's app_call) can inject audio.
bool decodeBase64(const std::string& in, std::vector<std::uint8_t>& out) {
    std::uint32_t acc = 0;
    int bits = 0;
    for (const char c : in) {
        int v;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '+') v = 62;
        else if (c == '/') v = 63;
        else if (c == '=') break;
        else return false;
        acc = (acc << 6) | std::uint32_t(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(std::uint8_t(acc >> bits));
        }
    }
    return true;
}

} // namespace

namespace {
bool canListen() {
    if (ge::appchannel::detail::dialsIn()) return true;
    std::lock_guard lk(m().mu);
    return bool(g_peerForTest);
}
} // namespace

bool listening() { return m().listening.load(); }

Status status() {
    M& s = m();
    std::lock_guard lk(s.mu);
    const std::uint64_t now = SDL_GetTicks();
    return Status{s.shown, s.shownReason, float(now - s.shownSince) / 1000.f};
}

void setMuted(bool on) {
    M& s = m();
    std::lock_guard lk(s.mu);
    if (s.muted == on) return;
    SPDLOG_INFO("commentary: {}", on ? "muted" : "unmuted");
    if (on) {
        muteLocked(s);
    } else {
        keepMute(s, false);
        // Ask again at once; a refused microphone is asked again too.
        if (s.mic == Mic::Denied || s.mic == Mic::Error) s.mic = Mic::Off;
        s.lastAnnounce = 0;
    }
}

bool muted() {
    std::lock_guard lk(m().mu);
    return m().muted;
}

} // namespace ge::commentary

namespace ge::appchannel::detail {

using ge::commentary::Mic;

void registerCommentaryMethods(const std::function<void(const char*, Handler)>& reg) {
    using ge::commentary::m;
    // From the Mac (Jevons, through spyder): {ready, ttl_ms, reason}. ready
    // true: someone is listening for ttl_ms; false: nobody is, and why.
    reg("commentary_heard", [](const nlohmann::json& p) {
        if (!p.contains("ready") || !p["ready"].is_boolean())
            throw Error{-32602, "commentary_heard requires boolean ready"};
        auto& s = m();
        std::lock_guard lk(s.mu);
        const std::uint64_t now = SDL_GetTicks();
        if (p["ready"].get<bool>()) {
            const auto ttl = std::uint64_t(std::clamp<std::int64_t>(
                p.value("ttl_ms", std::int64_t{3000}), 0, std::int64_t(ge::commentary::kMaxLeaseMs)));
            s.leaseUntil = now + ttl;
            s.leaseReason.clear();
            s.everLeased = true;
        } else {
            s.leaseUntil = 0;
            s.leaseReason = ge::commentary::shortLine(p.value("reason", std::string{"nobody listening"}));
        }
        return ge::commentary::statusJson(s);
    });
    // {on, source?: "mic"|"feed", context?: slice name} -> status. on false
    // mutes, and the mute is kept like the owner's own. on true sets the
    // source and the context slice; it never unmutes: only the owner's
    // fingers on the device do (or the game's own setMuted, for a control
    // the owner touches). source "feed" opens no
    // device and takes its audio from commentary_feed, for checks that must
    // not record a room.
    reg("commentary_set", [](const nlohmann::json& p) {
        if (!p.contains("on") || !p["on"].is_boolean())
            throw Error{-32602, "commentary_set requires boolean on"};
        const std::string source = p.value("source", std::string{"mic"});
        if (source != "mic" && source != "feed")
            throw Error{-32602, "commentary_set: source is mic|feed"};
        auto& s = m();
        std::lock_guard lk(s.mu);
        if (p["on"].get<bool>()) {
            if (s.muted)
                throw Error{-32000, "commentary_set: muted on the device; only a three-finger hold there unmutes"};
            if (s.source != source || s.mic == Mic::Denied || s.mic == Mic::Error) {
                ge::commentary::closeMic(s, Mic::Off, "off");
                s.source = source;
            }
            s.contextSlice = p.value("context", std::string{});
            s.lastAnnounce = 0;
        } else {
            ge::commentary::muteLocked(s);
        }
        return ge::commentary::statusJson(s);
    });
    reg("commentary_status", [](const nlohmann::json&) {
        std::lock_guard lk(m().mu);
        return ge::commentary::statusJson(m());
    });
    // {pcm: bin | base64 text}: audio in the wire format, taken as if the
    // microphone had heard it: through the same detector, so silence in it
    // sends nothing. Only while a "feed" listen is open.
    reg("commentary_feed", [](const nlohmann::json& p) {
        std::vector<std::uint8_t> pcm;
        if (p.contains("pcm") && p["pcm"].is_binary()) pcm = p["pcm"].get_binary();
        else if (!p.contains("pcm") || !p["pcm"].is_string() ||
                 !ge::commentary::decodeBase64(p["pcm"].get_ref<const std::string&>(), pcm))
            throw Error{-32602, "commentary_feed requires pcm: binary or base64 text"};
        if (pcm.empty() || pcm.size() % ge::commentary::kBytesPerSample || pcm.size() > ge::commentary::kMaxFeedBytes)
            throw Error{-32602, "commentary_feed: pcm is 16-bit samples, at most ten seconds"};
        auto& s = m();
        std::lock_guard lk(s.mu);
        if (s.mic != Mic::Open || s.source != "feed" || SDL_GetTicks() >= s.leaseUntil)
            throw Error{-32000, "commentary_feed: no feed listen is open (nobody listening, or muted)"};
        const std::uint64_t before = s.seq;
        ge::commentary::takeAudio(s, pcm.data(), pcm.size());
        return nlohmann::json{{"frames", s.seq}, {"sent", s.seq - before}, {"sending", s.sending}};
    });
}

void commentaryFrame(const std::function<nlohmann::json(const std::string&)>& slice) {
    namespace c = ge::commentary;
    auto& s = c::m();
    std::string sliceName;
    std::int64_t tMs = 0;
    bool wantContext = false;
    float duck = 1.f;
    const ge::tts::Status voice = ge::tts::status();
    auto mute = c::det::MuteControl::Action::None;
    {
        std::lock_guard lk(s.mu);
        const std::uint64_t now = SDL_GetTicks();
        s.ownVoice.tick(voice.utterance,
                        voice.phase == ge::tts::Phase::Pending || voice.phase == ge::tts::Phase::Speaking, now);
        const float dt = s.lastTick ? float(now - s.lastTick) / 1000.f : 0.f;
        s.lastTick = now;
        if (const auto act = c::muteControl().tick(s.muted, now); act != c::det::MuteControl::Action::None)
            mute = act;
        s.peer = c::currentPeer();
        const bool channel = s.peer == VoicePeer::Owner;
        if (channel && !s.channel) {
            s.waitingSince = now;
            s.lastAnnounce = 0;
            s.leaseUntil = 0;
            s.leaseReason.clear();
        }
        s.channel = channel;

        // Never open without knowing the mute, or where to keep one.
        if (channel && !s.muted && !s.background && !s.mutedPath.empty()) {
            const bool leased = now < s.leaseUntil;
            if (leased && s.mic == Mic::Off) c::openLocked(s);
            if (!leased && (s.mic == Mic::Open || s.mic == Mic::Opening)) {
                SPDLOG_WARN("commentary: nobody is listening ({}); microphone closed",
                            s.leaseReason.empty() ? "no lease" : s.leaseReason);
                c::closeMic(s, Mic::Off, "ready");
            }
            const bool refused = s.mic == Mic::Denied || s.mic == Mic::Error;
            if (!leased && !refused && now - s.lastAnnounce >= c::kAnnounceEveryMs) {
                s.lastAnnounce = now;
                c::pushState(s, "ready");
            }
        }

        // The mark, and when it changed.
        // Listening and Sending are one state to the owner (heard); the
        // age counts from the last change between heard, muted and not.
        auto [mark, reason] = c::markOf(s, now);
        const auto heard = [](commentary::Mark k) { return k == commentary::Mark::Sending ? commentary::Mark::Listening : k; };
        if (heard(mark) != heard(s.shown) || reason != s.shownReason) s.shownSince = now;
        s.shown = mark;
        s.shownReason = std::move(reason);

        // Duck the game while speech is going out.
        const float target = s.sending ? c::kDuckGain : 1.f;
        const float rate = target < s.duck ? c::kDuckAttackPerS : c::kDuckReleasePerS;
        if (dt > 0.f) {
            s.duck = target < s.duck ? std::max(target, s.duck - rate * dt) : std::min(target, s.duck + rate * dt);
        }
        duck = s.duck;

        // The game's state rides along with speech, once a second.
        if (s.sending && channel) {
            tMs = s.capturedMs;
            if (s.contextDue || now - s.lastContextMs >= c::kContextEveryMs) {
                s.contextDue = false;
                s.lastContextMs = now;
                wantContext = true;
                sliceName = s.contextSlice;
            }
        }
    }
    if (mute != c::det::MuteControl::Action::None) c::setMuted(mute == c::det::MuteControl::Action::Mute);
    if (std::abs(ge::audio::outputDucked() - duck) > 0.01f || (duck == 1.f && ge::audio::outputDucked() != 1.f))
        ge::audio::setOutputDucked(duck);
    if (!wantContext) return;
    // The getter is the game's own; it runs here, on the game thread. With no
    // slice named, a game's "commentary" slice (the few values worth a line
    // under a note) is preferred to its whole "game" slice.
    nlohmann::json state = sliceName.empty() ? slice("commentary") : slice(sliceName);
    if (state.is_null() && sliceName.empty()) state = slice("game");
    if (state.is_null()) return;
    ge::appchannel::push("mic_context", nlohmann::json{{"t_ms", tMs}, {"state", std::move(state)}});
}

nlohmann::json commentaryHearForTest(const std::vector<std::int16_t>& pcm, std::uint64_t utterance, bool speaking) {
    namespace c = ge::commentary;
    auto& s = c::m();
    std::lock_guard lk(s.mu);
    if (s.mic != Mic::Open || s.source != "feed") {
        s.source = "feed";
        c::openLocked(s);
    }
    s.ownVoice.tick(utterance, speaking, SDL_GetTicks());
    c::takeAudio(s, reinterpret_cast<const std::uint8_t*>(pcm.data()), pcm.size() * c::kBytesPerSample);
    return c::statusJson(s);
}

void commentaryChannelDown() {
    auto& s = ge::commentary::m();
    std::lock_guard lk(s.mu);
    s.leaseUntil = 0;
    if (s.mic == Mic::Off) return;
    SPDLOG_INFO("commentary: app channel dropped, microphone closed");
    ge::commentary::closeMic(s, Mic::Off, nullptr);
}

void commentaryUseStore(const std::string& dir) {
    namespace c = ge::commentary;
    auto& s = c::m();
    std::lock_guard lk(s.mu);
    s.muteKnown = true;
    s.mutedPath = dir.empty() ? "" : dir + c::kMutedFile;
    if (dir.empty()) {
        SPDLOG_WARN("commentary: no data directory to keep the mute in; the microphone stays closed");
        return;
    }
    // A mute that cannot be read counts as one.
    std::error_code ec;
    const bool there = std::filesystem::exists(s.mutedPath, ec);
    if (there || ec) {
        s.muted = true;
        SPDLOG_INFO("commentary: muted since an earlier run{}", ec ? " (" + ec.message() + ")" : "");
    } else if (s.muted) {
        c::keepMute(s, true);  // muted before the host was up
    }
}

void commentaryBackground(bool on) {
    namespace c = ge::commentary;
    auto& s = c::m();
    std::lock_guard lk(s.mu);
    if (s.background == on) return;
    s.background = on;
    if (on) {
        if (s.mic == Mic::Open || s.mic == Mic::Opening) SPDLOG_INFO("commentary: in the background; microphone closed");
        c::closeMic(s, Mic::Off, "off");
        s.leaseUntil = 0;
    } else {
        s.lastAnnounce = 0;  // ask at once
        s.waitingSince = SDL_GetTicks();
    }
}

bool commentaryEvent(const SDL_Event& e, const std::function<void(const SDL_Event&)>& deliver) {
    namespace c = ge::commentary;
    using Press = c::det::ThreeFingerPress;
    using Action = c::det::MuteControl::Action;
    Press::Kind kind;
    switch (e.type) {
    case SDL_EVENT_FINGER_DOWN:     kind = Press::Kind::Down; break;
    case SDL_EVENT_FINGER_UP:       kind = Press::Kind::Up; break;
    case SDL_EVENT_FINGER_MOTION:   kind = Press::Kind::Motion; break;
    case SDL_EVENT_FINGER_CANCELED: kind = Press::Kind::Cancel; break;
    default: return false;
    }
    // A build nobody can listen through has nothing to mute, and its three
    // fingers are the game's.
    if (!c::canListen()) return false;
    // Touches that came over the app channel (input_inject) can close the
    // microphone and never open it.
    const bool injected = e.tfinger.touchID == SDL_TouchID(ge::detail::kAppChannelTouchId);
    const auto r = c::muteControl().feed(kind, injected, c::muted(), std::uint64_t(e.tfinger.fingerID),
                                         e.tfinger.x, e.tfinger.y, SDL_NS_TO_MS(e.tfinger.timestamp));
    for (const Press::Finger& f : r.takeBack) {
        SDL_Event back = e;
        back.type = SDL_EVENT_FINGER_CANCELED;
        back.tfinger.fingerID = SDL_FingerID(f.id);
        back.tfinger.x = f.x;
        back.tfinger.y = f.y;
        back.tfinger.dx = back.tfinger.dy = 0.f;
        deliver(back);
    }
    if (r.action != Action::None) c::setMuted(r.action == Action::Mute);
    return r.consumed;
}

void commentarySetPeerForTest(std::function<VoicePeer()> peer) {
    std::lock_guard lk(ge::commentary::m().mu);
    ge::commentary::g_peerForTest = std::move(peer);
}

void commentaryResetForTest() {
    namespace c = ge::commentary;
    auto& s = c::m();
    std::lock_guard lk(s.mu);
    c::closeMic(s, Mic::Off, nullptr);
    s.muteKnown = s.muted = s.background = s.everLeased = s.channel = false;
    s.mutedPath.clear();
    s.source = "mic";
    s.contextSlice.clear();
    s.leaseUntil = s.waitingSince = s.lastAnnounce = s.shownSince = 0;
    s.leaseReason.clear();
    s.error.clear();
    s.peer = VoicePeer::None;
    s.ownVoice = {};
    s.shown = c::Mark::None;
    s.shownReason.clear();
    c::muteControl() = {};
}

} // namespace ge::appchannel::detail

#else  // NDEBUG

namespace ge::commentary {
Status status() { return {}; }
bool listening() { return false; }
void setMuted(bool) {}
bool muted() { return false; }
} // namespace ge::commentary
namespace ge::appchannel::detail {
void commentaryUseStore(const std::string&) {}
void commentaryBackground(bool) {}
bool commentaryEvent(const SDL_Event&, const std::function<void(const SDL_Event&)>&) { return false; }
} // namespace ge::appchannel::detail

#endif
