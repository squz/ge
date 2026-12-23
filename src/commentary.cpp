// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// ge::commentary: microphone audio over the spyder app channel, for spoken
// play-test notes. See include/ge/commentary.h and docs/commentary.md.
// Compiled out entirely under NDEBUG.

#include <ge/commentary.h>

#ifndef NDEBUG

#include <ge/appchannel.h>

#include "appchannel_internal.h"

#include <SDL3/SDL.h>
#include <spdlog/spdlog.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace ge::commentary {

namespace {

// What goes on the wire: signed 16-bit little-endian mono at 16 kHz, the
// format the recogniser takes as is, in frames of a tenth of a second.
constexpr int kSampleRate = 16000;
constexpr int kBytesPerSample = 2;
constexpr int kFrameMs = 100;
constexpr int kFrameBytes = kSampleRate * kBytesPerSample * kFrameMs / 1000;

// How often the game's state rides along while listening.
constexpr int kContextEveryMs = 1000;

// Injected audio (commentary_feed) is bounded per call: ten seconds.
constexpr std::size_t kMaxFeedBytes = std::size_t(kSampleRate) * kBytesPerSample * 10;

// off -> opening -> listening -> off; opening -> denied | error.
// "denied" and "error" are off with a reason the status call reports.
enum class State { Off, Opening, Listening, Denied, Error };

const char* name(State s) {
    switch (s) {
    case State::Off:       return "off";
    case State::Opening:   return "opening";
    case State::Listening: return "listening";
    case State::Denied:    return "denied";
    case State::Error:     return "error";
    }
    return "off";
}

struct M {
    std::mutex mu;                 // guards everything below but the atomics
    State state = State::Off;
    std::string error;
    std::string source = "mic";    // "mic" | "feed" (injected audio, no device)
    std::string contextSlice;      // state slice sampled while listening
    SDL_AudioStream* stream = nullptr;
    std::vector<std::uint8_t> pending;  // captured bytes short of a frame
    std::uint64_t seq = 0;         // frames sent this session
    std::uint64_t session = 0;     // bumps on every start, so a late open is dropped
    std::int64_t lastContextMs = -kContextEveryMs;
    std::atomic<bool> listening{false};
};

M& m() {
    static M inst;
    return inst;
}

std::int64_t wallMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

// Caller holds mu. Tells the Mac where the session stands; the audio time of
// every frame is its seq, so the two clocks are tied here once.
void pushState(M& s) {
    ge::appchannel::push("mic_state", nlohmann::json{
        {"state", name(s.state)},
        {"source", s.source},
        {"rate", kSampleRate},
        {"frame_ms", kFrameMs},
        {"wall_ms", wallMs()},
        {"error", s.error},
    });
}

// Caller holds mu. Cut `bytes` into frames and push each.
void sendAudio(M& s, const std::uint8_t* bytes, std::size_t n) {
    s.pending.insert(s.pending.end(), bytes, bytes + n);
    std::size_t off = 0;
    for (; s.pending.size() - off >= kFrameBytes; off += kFrameBytes) {
        std::vector<std::uint8_t> frame(s.pending.begin() + off, s.pending.begin() + off + kFrameBytes);
        ge::appchannel::push("mic", nlohmann::json{
            {"seq", s.seq},
            {"t_ms", std::int64_t(s.seq) * kFrameMs},
            {"pcm", nlohmann::json::binary(std::move(frame))},
        });
        ++s.seq;
    }
    s.pending.erase(s.pending.begin(), s.pending.begin() + off);
}

// Caller holds mu.
void closeLocked(M& s, State to, std::string error) {
    SDL_AudioStream* stream = s.stream;
    s.stream = nullptr;
    s.listening.store(false);
    const bool told = s.state != State::Off || to != State::Off;
    s.state = to;
    s.error = std::move(error);
    s.pending.clear();
    ++s.session;
    if (told) pushState(s);
    // SDL waits for a running callback, and the callback takes mu: destroy
    // the stream on another thread so the two never meet.
    if (stream) std::thread([stream] { SDL_DestroyAudioStream(stream); }).detach();
}

// SDL's audio thread, whenever the device has new samples.
void SDLCALL onAudio(void* userdata, SDL_AudioStream* stream, int, int) {
    M& s = m();
    std::uint8_t buf[kFrameBytes * 4];
    std::lock_guard lk(s.mu);
    // A stream closed or replaced under us: drop what it holds.
    const bool mine = s.stream == stream && std::uint64_t(reinterpret_cast<std::uintptr_t>(userdata)) == s.session;
    for (;;) {
        const int got = SDL_GetAudioStreamData(stream, buf, sizeof buf);
        if (got <= 0) break;
        if (mine && s.state == State::Listening) sendAudio(s, buf, std::size_t(got));
    }
}

// Opening the default recording device asks for the microphone on Android,
// and SDL blocks the caller until the owner answers. Never on the game
// thread, never on the channel's reader.
void openMic(std::uint64_t session) {
    if (!SDL_WasInit(SDL_INIT_AUDIO) && !SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        std::lock_guard lk(m().mu);
        if (m().session == session) closeLocked(m(), State::Error, SDL_GetError());
        return;
    }
    const SDL_AudioSpec spec{SDL_AUDIO_S16LE, 1, kSampleRate};
    SDL_AudioStream* stream = SDL_OpenAudioDeviceStream(
        SDL_AUDIO_DEVICE_DEFAULT_RECORDING, &spec, onAudio,
        reinterpret_cast<void*>(std::uintptr_t(session)));
    const std::string err = stream ? "" : SDL_GetError();
    M& s = m();
    std::unique_lock lk(s.mu);
    if (s.session != session || s.state != State::Opening) {
        // Turned off (or restarted) while the prompt was up.
        lk.unlock();
        if (stream) SDL_DestroyAudioStream(stream);
        return;
    }
    if (!stream) {
        const bool denied = err.find("RECORD_AUDIO") != std::string::npos;
        SPDLOG_WARN("commentary: microphone did not open: {}", err);
        closeLocked(s, denied ? State::Denied : State::Error, err);
        return;
    }
    s.stream = stream;
    s.state = State::Listening;
    s.listening.store(true);
    pushState(s);
    SDL_ResumeAudioStreamDevice(stream);
    SPDLOG_INFO("commentary: listening");
}

// Injected audio may arrive as base64 text, so a JSON caller (spyder's
// app_call) can send it. Returns false on anything that is not base64.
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

nlohmann::json status(M& s) {
    return nlohmann::json{
        {"state", name(s.state)},
        {"on", s.state == State::Opening || s.state == State::Listening},
        {"source", s.source},
        {"frames", s.seq},
        {"rate", kSampleRate},
        {"error", s.error},
    };
}

// source "mic" opens the device; "feed" opens none and takes its audio from
// commentary_feed, for checks that must not record a room.
nlohmann::json start(const std::string& source, const std::string& contextSlice) {
    M& s = m();
    std::lock_guard lk(s.mu);
    if (!ge::appchannel::active()) throw ge::appchannel::Error{-32000, "commentary: no app channel"};
    if (s.state == State::Opening || s.state == State::Listening) return status(s);
    ++s.session;
    s.source = source;
    s.contextSlice = contextSlice;
    s.seq = 0;
    s.lastContextMs = -kContextEveryMs;
    s.error.clear();
    s.pending.clear();
    if (source == "feed") {
        s.state = State::Listening;
        s.listening.store(true);
        pushState(s);
    } else {
        s.state = State::Opening;
        pushState(s);
        std::thread(openMic, s.session).detach();
    }
    return status(s);
}

nlohmann::json stop() {
    M& s = m();
    std::lock_guard lk(s.mu);
    closeLocked(s, State::Off, "");
    return status(s);
}

} // namespace

bool listening() { return m().listening.load(); }

void setListening(bool on) {
    try {
        if (on) start("mic", "");
        else stop();
    } catch (const ge::appchannel::Error& e) {
        SPDLOG_WARN("{}", e.message);
    }
}

} // namespace ge::commentary

namespace ge::appchannel::detail {

void registerCommentaryMethods(const std::function<void(const char*, Handler)>& reg) {
    using ge::commentary::m;
    // {on, source?: "mic"|"feed", context?: slice name} -> status.
    reg("commentary_set", [](const nlohmann::json& p) {
        if (!p.contains("on") || !p["on"].is_boolean())
            throw Error{-32602, "commentary_set requires boolean on"};
        if (!p["on"].get<bool>()) return ge::commentary::stop();
        const std::string source = p.value("source", std::string{"mic"});
        if (source != "mic" && source != "feed")
            throw Error{-32602, "commentary_set: source is mic|feed"};
        return ge::commentary::start(source, p.value("context", std::string{}));
    });
    reg("commentary_status", [](const nlohmann::json&) {
        std::lock_guard lk(m().mu);
        return ge::commentary::status(m());
    });
    // {pcm: bin | base64 text}: audio in the wire format, sent on as if the microphone had
    // heard it. Only while a "feed" session is listening.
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
        if (s.state != ge::commentary::State::Listening || s.source != "feed")
            throw Error{-32000, "commentary_feed: no feed session is listening"};
        ge::commentary::sendAudio(s, pcm.data(), pcm.size());
        return nlohmann::json{{"frames", s.seq}};
    });
}

void commentaryFrame(const std::function<nlohmann::json(const std::string&)>& slice) {
    auto& s = ge::commentary::m();
    if (!s.listening.load()) return;
    std::string name;
    std::int64_t tMs = 0;
    {
        std::lock_guard lk(s.mu);
        tMs = std::int64_t(s.seq) * ge::commentary::kFrameMs;
        if (tMs - s.lastContextMs < ge::commentary::kContextEveryMs) return;
        s.lastContextMs = tMs;
        name = s.contextSlice;
    }
    // The getter is the game's own; it runs here, on the game thread. With no
    // slice named, a game's "commentary" slice (the few values worth a line
    // under a note) is preferred to its whole "game" slice.
    nlohmann::json state = name.empty() ? slice("commentary") : slice(name);
    if (state.is_null() && name.empty()) state = slice("game");
    if (state.is_null()) return;
    ge::appchannel::push("mic_context", nlohmann::json{{"t_ms", tMs}, {"state", std::move(state)}});
}

void commentaryChannelDown() {
    auto& s = ge::commentary::m();
    std::lock_guard lk(s.mu);
    if (s.state == ge::commentary::State::Off) return;
    SPDLOG_INFO("commentary: app channel dropped, microphone closed");
    ge::commentary::closeLocked(s, ge::commentary::State::Off, "");
}

} // namespace ge::appchannel::detail

#else  // NDEBUG

namespace ge::commentary {
bool listening() { return false; }
void setListening(bool) {}
} // namespace ge::commentary

#endif
