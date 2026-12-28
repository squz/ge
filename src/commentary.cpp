// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// ge::commentary: speech from the microphone over the spyder app channel, for
// spoken play-test notes. See include/ge/commentary.h and docs/commentary.md.
// Compiled out entirely under NDEBUG.

#include <cmath>
#include <ge/appchannel.h>
#include <ge/commentary.h>

#include "appchannel_internal.h"

#ifndef NDEBUG

#include <ge/audio.h>
#include <ge/debug.h>
#include <ge/tts.h>

#include "commentary_clip.h"
#include "commentary_commands.h"
#include "commentary_detect.h"
#include "commentary_ears.h"
#include "commentary_mark.h"
#include "commentary_picture.h"
#include "commentary_testing.h"
#include "commentary_worker.h"
#include "RunLoopWake.h"
#include "render/ScreenshotBridge.h"
#include "TouchSource.h"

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
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace ge::commentary {

namespace {

namespace det = ge::commentary::detect;
namespace cmd = ge::commentary::spoken;
namespace pic = ge::commentary::picture;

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

// Only the device's recogniser hears commands: without it there are none, and
// everything said is a note. After this many bursts in a row that it failed on,
// commands are off for this long, and the mark says why.
constexpr int kEarFailures = 3;
constexpr std::uint64_t kEarRestMs = 10000;
// A device without one is asked again this often: it may be updating.
constexpr std::uint64_t kEarsAskEveryMs = 3000;
// The microphone waits this long to learn whether there is one, so a command
// said at once is not taken for a note; notes wait no longer than that.
constexpr std::uint64_t kEarsAnswerMs = 1000;
constexpr const char* kEarsFailing = "speech recognition is failing";
constexpr std::size_t kMaxCommands = 200;
// A command the game thread did not get to for this long (the app was in the
// background, or loading) is not sprung on the player.
constexpr std::uint64_t kStaleMs = 5000;
// How long the game's end waits for a screenshot or the recogniser to let go.
constexpr std::chrono::milliseconds kShutdownWait{2000};

// Text on screen: this many lines at once, so it stays below the top of a
// phone held sideways, and the rest after it.
constexpr std::size_t kToastLines = 5;
constexpr std::size_t kListLine = 56;  // letters to a line of "what can I say"
// Commands named under the next note; Jevons shows about 80 characters of it.
constexpr std::size_t kMaxDone = 20;
constexpr std::size_t kDoneChars = 78;

// Pictures asked for by voice, kept for the next note. Bigger than the one a
// note gets by itself (the developer asked to see something), and small
// enough for the thread's attachment (190 KB).
constexpr int kShotSide = 1400;
constexpr std::size_t kMaxShots = 3;
constexpr std::size_t kShotBytes = 180 * 1000;
constexpr int kShotFiles = 20;  // kept on the device, the oldest overwritten
constexpr std::size_t kClipFiles = 5;  // videos, likewise

// "Slow motion" and "double speed".
constexpr float kSlowSpeed = 0.25f;
constexpr float kFastSpeed = 2.f;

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

std::vector<Command> engineCommands();

// The game's state as it was in a burst, and the last Done it tells of.
struct GameState {
    nlohmann::json params;
    std::uint64_t upTo = 0;
};

// A command that was heard, on its way to the game thread.
struct Heard {
    std::string id;
    std::string words;
    std::int64_t tMs = 0;       // when the burst began, audio time
    int sinceVoiceMs = 0;       // from the last voiced frame to the decision
    std::uint64_t decided = 0;  // SDL ticks at the decision
    int number = -1;            // said in the phrase's slot, if it has one
    std::string phrase;         // the phrase it was, as registered
};

// The last video made. One being filmed is known to the recorder alone.
struct Clip {
    std::shared_ptr<const clip::Take> take;  // null: none has been made
    int ms = 0, w = 0, h = 0;
    std::uintmax_t bytes = 0;
    std::string why;        // why it ended early, or ""
    bool waiting = false;   // for the next note, as a screenshot does
};

void clipDone(clip::Result r);

// Under a note's state: the videos waiting to go with it, oldest first,
// "<name>, N s, asked for at mm:ss" each, "; " between.
constexpr const char* kClipKey = "Video clip";

struct M;
M& m();

struct Done {
    std::int64_t tMs;
    std::string what;
    std::uint64_t n = 0;
    bool told = false;  // sent under a note; forgotten once that note's picture is asked for
};

struct M {
    std::mutex mu;  // guards everything below but the atomics and the workers

    // Held while a command's handler is looked up and run, and while one is
    // replaced or removed: whoever took a handler away knows it is not running.
    // Taken before mu. A handler may itself add and remove commands.
    std::recursive_mutex running;

    // What must not be done under mu, or on SDL's audio thread: calls to the
    // recogniser (other processes, Java) and closing the audio device.
    Worker jobs;          // burst start, feed, end and cancellation, in order
    Worker probes;        // availability may wait on the OS
    Worker audioCleanup;  // releasing the microphone must not wait on the recogniser
    Worker shooting;  // screenshots: each waits for a frame
    Worker filming;   // a video's frames, in order, to the encoder
    std::atomic<bool> ending{false};

    M()
        : film([](std::string& why) { return m().encoder(why); },
               [](std::function<void()> job) { m().filming.post(std::move(job)); }, clipDone),
          book(engineCommands()) {
        rephrase();
    }

    // The video being made. Its own lock; the game thread's but for Done.
    clip::Recorder film;
    clip::Recorder::Make makeEncoder;  // a unit test's stand-in
    std::string clipDir;               // and where it keeps its clips
    Clip lastVideo;
    // The ones made before it whose files are still kept (kClipFiles in all,
    // as prune() keeps), oldest first. Each is given by its name, and each
    // still waiting is told under the next note: a video made before
    // another was fetched is not lost to it.
    std::deque<Clip> earlierVideos;
    std::string clipWhy;               // why the last one failed, or ""
    // How a video ended while the game was off the screen: said on return,
    // when somebody can read it.
    std::string clipNews;
    std::atomic<bool> clipEnded{false};  // the end's flash is the game thread's
    std::unique_ptr<clip::Encoder> encoder(std::string& why) {
        clip::Recorder::Make make;
        {
            std::lock_guard lk(mu);
            make = makeEncoder;
        }
        return make ? make(why) : clip::deviceEncoder(why);
    }

    // The app channel and the recogniser, or a unit test's stand-ins
    // (commentary_testing.h).
    testing::Sink sink;
    std::shared_ptr<const testing::Ears> ears = deviceEars();
    static std::shared_ptr<const testing::Ears> deviceEars() {
        return std::make_shared<testing::Ears>(
            testing::Ears{ears::available, ears::start, ears::feed, ears::end, ears::cancel});
    }
    static void push(const char* method, nlohmann::json params);  // caller holds mu
    static bool channelUp();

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
    std::optional<std::uint64_t> startedAt;  // this run's first pass; unset before it
    std::uint64_t lastAnnounce = 0;
    ge::appchannel::detail::VoicePeer peer = ge::appchannel::detail::VoicePeer::None;  // at the last tick
    bool channel = false;      // it was the owner's spyder (VoicePeer::Owner)

    Mic mic = Mic::Off;
    std::string error;
    SDL_AudioStream* stream = nullptr;
    std::uint64_t session = 1;  // one identity from the first probe to the close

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

    // Commands. `book` is what may be said, `phrases` the same as compared.
    std::vector<Command> book;
    std::vector<cmd::Phrase> phrases;
    std::optional<bool> earsThere;  // whether this device can hear them; asked at each open
    std::string earsWhy;            // and why not
    std::optional<std::uint64_t> earsAskedAt;
    int earFailures = 0;            // in a row
    std::uint64_t earsRestUntil = 0;
    // A burst being judged: its frames and game states wait here until it is
    // a command (dropped) or a note (sent).
    bool judging = false;
    int burst = 0;                  // names it to the recogniser
    cmd::Judge judge;
    std::vector<Frame> held;
    std::vector<GameState> heldContexts;
    std::int64_t burstStart = 0;    // audio time of the burst's first frame
    std::vector<Heard> heard;       // for the game thread to run
    std::vector<Done> done;         // since the last note, for the next one
    std::uint64_t doneCount = 0;
    std::int64_t runningAt = -1;    // when the command now running was said
    std::string lastCommand;        // for commentary_status
    int lastLatencyMs = -1;
    std::string lastNote;  // what the last burst taken as a note was heard as
    // Time control a spoken command changed. Given back when nobody is
    // listening any more: "resume the game" could not be heard then.
    bool timeHeld = false;

    std::vector<pic::Captioned> shots;
    int shotFile = 0;

    std::vector<std::string> toast;  // a screenful each, one after the other
    std::uint64_t toastAt = 0;
    std::uint64_t toastEachMs = 0;
    // The screenful showing now, or "".
    std::string toastNow(std::uint64_t now) const {
        const std::uint64_t i = toastEachMs ? (now - toastAt) / toastEachMs : toast.size();
        return i < toast.size() ? toast[std::size_t(i)] : std::string{};
    }

    // What the game shows.
    Mark shown = Mark::None;
    std::string shownReason;
    std::string shownOff;  // why commands are off
    std::uint64_t shownSince = 0;

    float duck = 1.f;
    std::uint64_t lastTick = 0;

    std::atomic<bool> listening{false};

    void rephrase() {
        phrases.clear();
        for (const Command& c : book)
            for (const std::string& p : c.phrases) phrases.push_back(cmd::phrase(c.id, p, c.disruptive));
    }
};

// Never destroyed: SDL's audio thread, the recogniser's and the workers' may
// still be in here when the process exits.
M& m() {
    static M& inst = *new M;
    return inst;
}

void M::push(const char* method, nlohmann::json params) {
    if (m().sink) m().sink(method, std::move(params));
    else ge::appchannel::push(method, std::move(params));
}
bool M::channelUp() { return m().sink || ge::appchannel::active(); }

// Tests stand in for the channel's peer. Guarded by M::mu.
std::function<ge::appchannel::detail::VoicePeer()> g_peerForTest;

// What kind of build this is to the mark: whether it is one that is meant to
// dial the owner's spyder (an Android debug build: Module.mk bakes the address
// in, and a build that came out without one can never be heard), whether it
// does, and how long a build that does may take to get through before the
// mark says it has not.
struct Build {
    bool meantToDial, dials;
    std::uint64_t connectGraceMs;
};
std::optional<Build> g_buildForTest;
Build build() {
    if (g_buildForTest) return *g_buildForTest;
#if defined(__ANDROID__)
    const bool meant = true;
#else
    const bool meant = false;
#endif
    return {meant, ge::appchannel::detail::dialsIn(), 10000};
}
constexpr const char* kNoAddressReason = "build has no spyder address";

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
    if (g_peerForTest) return g_peerForTest();
    if (m().sink) return ge::appchannel::detail::VoicePeer::Owner;  // commentary_testing.h
    return ge::appchannel::detail::voicePeer();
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
    M::push("mic_state", nlohmann::json{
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
    M::push("mic", nlohmann::json{
        {"seq", s.seq},
        {"t_ms", f.tMs},
        {"pcm", nlohmann::json::binary(std::move(f.pcm))},
    });
    ++s.seq;
}

// Caller holds mu. Speech started or stopped at audio time tMs.
void pushSpeech(M& s, bool on, std::int64_t tMs) {
    s.sending = on;
    M::push("mic_speech", nlohmann::json{{"on", on}, {"t_ms", tMs}});
    if (on) s.contextDue = true;
}

std::string clock(std::int64_t ms) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "%02d:%02d", int(ms / 60000), int(ms / 1000 % 60));
    return buf;
}

// Caller holds mu. Text on screen from now, each screenful for `seconds`.
void showToast(M& s, const std::string& text, float seconds) {
    std::vector<std::string> lines;
    for (std::size_t from = 0; from <= text.size();) {
        const std::size_t nl = std::min(text.find('\n', from), text.size());
        if (nl > from) lines.push_back(text.substr(from, nl - from));
        from = nl + 1;
    }
    s.toast.clear();
    const std::size_t pages = (lines.size() + kToastLines - 1) / kToastLines;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (i % kToastLines == 0) s.toast.emplace_back();
        std::string& page = s.toast.back();
        page += (page.empty() ? "" : "\n") + lines[i];
        if (pages > 1 && (i % kToastLines == kToastLines - 1 || i + 1 == lines.size()))
            page += "   (" + std::to_string(s.toast.size()) + " of " + std::to_string(pages) + ")";
    }
    s.toastAt = SDL_GetTicks();
    s.toastEachMs = std::uint64_t(std::max(0.f, seconds) * 1000.f);
    ge::detail::wakeRunLoop();
}

// Long enough to read: two seconds for a line, more for a list.
float readingTime(const std::string& text) {
    const auto lines = 1 + std::size_t(std::count(text.begin(), text.end(), '\n'));
    return 1.4f + 0.6f * float(std::min(lines, kToastLines));
}

// Caller holds mu. A command for the game thread to run.
void hear(M& s, Heard h) {
    s.heard.push_back(std::move(h));
    ge::detail::wakeRunLoop();
}

// Caller holds mu. Commands are off, and the screen says so.
void sayCommandsOff(M& s, const std::string& why) {
    showToast(s, "Voice commands off: " + why + "\nNotes still go through", 5.f);
}

// Caller holds mu. Find out whether this device can hear commands.
void askEars(M& s) {
    s.earsAskedAt = SDL_GetTicks();
    s.probes.post([ears = s.ears, session = s.session] {
        std::string why;
        const bool there = ears->available(why);
        M& s = m();
        std::lock_guard lk(s.mu);
        if (s.session != session || s.ears != ears || SDL_GetTicks() >= s.leaseUntil) return;
        if (s.earsThere != there || s.earsWhy != why) {
            if (there) SPDLOG_INFO("commentary: {} spoken commands, heard on this device", s.book.size());
            else SPDLOG_WARN("commentary: no spoken commands, only notes: {}", why);
        }
        // Beside the mark's own word, which is small and soon gone.
        if (!there && why != s.earsWhy) sayCommandsOff(s, why);
        if (s.earsThere != there) ge::detail::wakeRunLoop();
        s.earsThere = there;
        s.earsWhy = std::move(why);
    }, /*replacePending=*/true);
}

// Caller holds mu. Whether the next burst can be judged on the device.
bool earsReady(const M& s) {
    return !s.phrases.empty() && s.earsThere.value_or(false) && SDL_GetTicks() >= s.earsRestUntil;
}

// Caller holds mu. Why no spoken command is heard, or "".
std::string commandsOff(const M& s, std::uint64_t now) {
    if (now < s.earsRestUntil) return kEarsFailing;
    if (s.earsThere) return *s.earsThere ? "" : s.earsWhy.empty() ? "no speech recogniser" : s.earsWhy;
    return s.mic == Mic::Open ? "speech recogniser not answering" : "";
}

// Caller holds mu, as for the three after it. The recogniser is asked on the
// worker, in the order things happened.
void earsStart(M& s) {
    std::vector<std::string> say;
    // A hint of what a number in a phrase sounds like.
    for (const cmd::Phrase& p : s.phrases) say.push_back(p.numbered ? cmd::filled(p.text, 10) : p.text);
    s.jobs.post([ears = s.ears, id = s.burst, say = std::move(say)] {
        if (!ears->start(id, say)) ears::failed(id, -2);
    });
}
void earsFeed(M& s, const std::int16_t* pcm, std::size_t samples) {
    s.jobs.post([ears = s.ears, id = s.burst, x = std::vector<std::int16_t>(pcm, pcm + samples)] {
        ears->feed(id, x.data(), x.size());
    });
}
void earsEnd(M& s) {
    s.jobs.post([ears = s.ears, id = s.burst] { ears->end(id); });
}
void earsCancel(M& s) {
    s.jobs.post([ears = s.ears, id = s.burst] { ears->cancel(id); });
}

// Caller holds mu. The game's state goes out under the note now being sent,
// and with it what it says was done by voice.
void sendContext(M& s, GameState c) {
    M::push("mic_context", std::move(c.params));
    if (!M::channelUp()) return;
    for (Done& d : s.done) d.told = d.told || d.n <= c.upTo;
}

// Caller holds mu. The burst being judged is play-test talk: what was held
// goes out, and the rest of it as it is said.
void settleNote(M& s) {
    if (!s.judging) return;
    s.judging = false;
    earsCancel(s);
    const bool over = s.judge.over();
    // What the device's recogniser wrote, so a command that was not taken can
    // be told from one that was misheard.
    s.lastNote = s.judge.heard();
    SPDLOG_INFO("commentary: a note at {}, heard here as {}{}", clock(s.burstStart), s.judge.readings(),
                over ? s.judge.answered() ? "" : " with no last answer" : " so far");
    std::vector<Frame> held = std::move(s.held);
    s.held.clear();
    pushSpeech(s, true, s.burstStart);
    // A state taken while the burst was judged is the one it began in.
    if (!s.heldContexts.empty()) s.contextDue = false;
    for (GameState& c : s.heldContexts) sendContext(s, std::move(c));
    s.heldContexts.clear();
    std::int64_t endMs = s.burstStart;
    for (Frame& f : held) {
        endMs = f.tMs + kFrameMs;
        sendFrame(s, std::move(f));
    }
    if (over) pushSpeech(s, false, endMs);
}

// Caller holds mu. The burst being judged is a command: it is not sent, and
// the game thread runs it. What is said next is a burst of its own.
void settleCommand(M& s, const cmd::Phrase& p) {
    s.judging = false;
    earsCancel(s);
    if (s.judge.awaiting()) s.earFailures = 0;  // an exact command that needed no terminal reply
    s.held.clear();
    s.heldContexts.clear();
    s.contextDue = false;
    s.vad.endBurst();
    s.frameSpeech = false;  // the frame being filled is its tail, not the next words
    hear(s, {p.id, s.judge.readings(), s.burstStart, s.judge.quietMs(), SDL_GetTicks(),
             s.judge.number(s.phrases), p.text});
}

// Caller holds mu. The recogniser cannot say whether it was a command. A
// remark is not lost for that: it goes as a note. One short enough to have been
// a command says that none was heard, unless the screen says already that
// commands are off.
void settleUnheard(M& s) {
    SPDLOG_WARN("commentary: no command heard at {}: the recogniser {}", clock(s.burstStart),
                s.judge.broke() ? "failed" : s.judge.answered() ? "made out no remark or command" : "did not finish");
    const bool tell = s.judge.lengthMs() < cmd::Judge::kMostMs && earsReady(s);
    settleNote(s);
    if (tell) showToast(s, "No command heard: sent as a note", 2.f);
}

// Caller holds mu.
void settle(M& s, cmd::Judge::Verdict v) {
    switch (v) {
    case cmd::Judge::Verdict::Waiting: return;
    case cmd::Judge::Verdict::Command: return settleCommand(s, *s.judge.command(s.phrases));
    case cmd::Judge::Verdict::Note:    return settleNote(s);
    case cmd::Judge::Verdict::Unheard: return settleUnheard(s);
    }
}

// Caller holds mu. The burst has one terminal outcome. Partials neither
// clear the streak nor turn an error into a successful final answer.
void recogniserFailed(M& s) {
    s.judge.failed();
    if (++s.earFailures < kEarFailures) return;
    s.earFailures = 0;
    s.earsRestUntil = SDL_GetTicks() + kEarRestMs;
    SPDLOG_WARN("commentary: spoken commands rest for {} s: {} failures in a row", kEarRestMs / 1000, kEarFailures);
    sayCommandsOff(s, kEarsFailing);
}

void judge(M& s, bool interrupted = false) {
    if (!s.judging) return;
    const auto now = SDL_GetTicks();
    if (s.judge.timedOut(now)) {
        SPDLOG_WARN("commentary: the recogniser did not answer a burst");
        recogniserFailed(s);
    }
    settle(s, interrupted ? s.judge.cutShort(s.phrases, now) : s.judge.verdict(s.phrases, now));
}

// End a note when capture stops between 100 ms wire frames. Pad only the
// final frame, so the samples already captured still reach the listener.
void finishNote(M& s, bool closing = false) {
    const auto start = s.capturedMs - std::int64_t(s.frame.size() / (kFrameBytes / kFrameMs));
    if (!s.sending && s.frameSpeech) {
        pushSpeech(s, true, s.preRoll.empty() ? start : s.preRoll.front().tMs);
        for (Frame& f : s.preRoll) sendFrame(s, std::move(f));
        s.preRoll.clear();
    }
    if (!s.sending) return;
    if (closing && !s.pending.empty()) {
        const auto* bytes = reinterpret_cast<const std::uint8_t*>(s.pending.data());
        s.frame.insert(s.frame.end(), bytes, bytes + s.pending.size() * kBytesPerSample);
    }
    if (!s.frame.empty()) {
        s.frame.resize(kFrameBytes, 0);
        sendFrame(s, {start, std::exchange(s.frame, {})});
        s.capturedMs = start + kFrameMs;
    }
    pushSpeech(s, false, s.capturedMs);
}

// Caller holds mu. Speech began: `s.preRoll` and then `f` hold it so far.
void beginBurst(M& s, Frame f) {
    std::vector<Frame> first(std::make_move_iterator(s.preRoll.begin()), std::make_move_iterator(s.preRoll.end()));
    s.preRoll.clear();
    first.push_back(std::move(f));
    s.burstStart = first.front().tMs;
    ++s.burst;
    if (!earsReady(s)) {  // nothing to wait for
        pushSpeech(s, true, s.burstStart);
        for (Frame& x : first) sendFrame(s, std::move(x));
        return;
    }
    earsStart(s);
    for (const Frame& x : first)
        earsFeed(s, reinterpret_cast<const std::int16_t*>(x.pcm.data()), x.pcm.size() / kBytesPerSample);
    s.judging = true;
    s.judge.begin(int(first.size()) * kFrameMs);
    s.held = std::move(first);
    s.contextDue = true;
}

// Caller holds mu. Ten milliseconds of audio through the detector; a full
// 100 ms frame is sent (or held, while its burst may be a command) when it
// holds speech, or kept as pre-roll.
void takeVadFrame(M& s, const std::int16_t* x) {
    if (s.ownVoice.holds(SDL_GetTicks())) {
        // The device is reading aloud: none of this is the owner's, and none
        // of it may ride along as the next burst's pre-roll.
        s.vad.hush();
        if (s.judging && !s.judge.over()) judge(s, /*interrupted=*/true);
        finishNote(s);
        s.capturedMs += 10;
        s.frame.clear();
        s.frameSpeech = false;
        s.preRoll.clear();
        return;
    }
    const det::VadFrame v = s.vad.push(x, ge::audio::outputLevelDb());
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(x);
    s.frame.insert(s.frame.end(), bytes, bytes + det::kFrameSamples * kBytesPerSample);
    s.frameSpeech = s.frameSpeech || v.active;
    s.capturedMs += 10;
    if (s.judging && !s.judge.over()) {
        // The recogniser hears each step at once, not a tenth of a second late.
        earsFeed(s, x, det::kFrameSamples);
        s.judge.audio(v.speech);
        judge(s);
    }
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
    if (s.judging && !s.judge.over()) {
        s.held.push_back(std::move(f));
        if (!v.active) {
            s.judge.ended(SDL_GetTicks());
            earsEnd(s);
            judge(s);
        }
        return;
    }
    if (!speech) {
        s.preRoll.push_back(std::move(f));
        while (s.preRoll.size() > kPreRollFrames) s.preRoll.pop_front();
        return;
    }
    // Speech again before the last burst was settled.
    judge(s, /*interrupted=*/true);
    beginBurst(s, std::move(f));
    if (!v.active) {
        if (s.judging) {
            s.judge.ended(SDL_GetTicks());
            earsEnd(s);
        } else {
            pushSpeech(s, false, s.capturedMs);
        }
    }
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
    judge(s, /*interrupted=*/true);
    finishNote(s, /*closing=*/true);
    s.listening.store(false);
    s.mic = to;
    resetCapture(s);
    s.earsThere.reset();  // asked anew before it opens again
    s.earsAskedAt.reset();
    ++s.session;
    if (was && state) pushState(s, state);
    // SDL waits for a running callback, and the callback takes mu: destroy
    // the stream on another thread so the two never meet.
    if (stream) s.audioCleanup.post([stream] { SDL_DestroyAudioStream(stream); });
}

// Includes the time when only the session's first probe is running.
bool hasListen(const M& s) {
    return s.earsAskedAt.has_value() || s.mic == Mic::Open || s.mic == Mic::Opening;
}

// Caller holds mu. Mute: the microphone closes now, the mute is kept, and
// the Mac is told, so it stops listening too.
void muteLocked(M& s) {
    closeMic(s, Mic::Off, nullptr);
    s.leaseUntil = 0;
    keepMute(s, true);
    if (M::channelUp()) {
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
// thread, never on the channel's reader, and not on a worker the game's end
// waits for.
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
    if (SDL_GetTicks() >= s.leaseUntil) {
        s.stream = stream;
        closeMic(s, Mic::Off, "ready");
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
    if (!SDL_ResumeAudioStreamDevice(stream)) {
        s.error = SDL_GetError();
        SPDLOG_WARN("commentary: microphone could not start: {}", s.error);
        closeMic(s, Mic::Error, "error");
        return;
    }
    s.mic = Mic::Open;
    s.listening.store(true);
    pushState(s, "listening");
    SPDLOG_INFO("commentary: microphone open");
}

// Caller holds mu. Open the microphone (or the feed).
void openLocked(M& s) {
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
    // SDL's subsystems are started on the main thread only, which this is;
    // the thread below just opens the device.
    if (microphoneDeclared() && !SDL_WasInit(SDL_INIT_AUDIO) && !SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        s.error = SDL_GetError();
        SPDLOG_WARN("commentary: no audio for the microphone: {}", s.error);
        closeMic(s, Mic::Error, "error");
        return;
    }
    std::thread(openMic, s.session).detach();
}

// Caller holds mu. Stamp the run's first pass.
void startRun(M& s, std::uint64_t now) {
    if (!s.startedAt) s.startedAt = now;
}

// Caller holds mu. The mark the game shows, from where things stand.
std::pair<Mark, std::string> markOf(const M& s, std::uint64_t now) {
    using Peer = ge::appchannel::detail::VoicePeer;
    // A build meant to dial that came out with no address can never be
    // listened through, so it has no three-finger unmute either (canListen):
    // a kept mute must not stand as "MIC OFF" over the reason.
    if (const Build b = build(); b.meantToDial && !b.dials) {
        if (s.peer == Peer::None) return {Mark::NotHeard, kNoAddressReason};
        if (s.peer == Peer::Launch) return {Mark::None, ""};
    }
    if (s.muted) return {Mark::Muted, ""};
    switch (s.peer) {
    case Peer::Owner: break;
    case Peer::None:
        if (s.everLeased) return {Mark::NotHeard, "spyder not connected"};
        // Never silently deaf: a build whose spyder never answered says so
        // after a moment.
        if (const Build b = build(); b.dials && s.startedAt && now - *s.startedAt >= b.connectGraceMs)
            return {Mark::NotHeard, "spyder not connected"};
        return {Mark::None, ""};
    // Something answered this build's dial, and is not the owner's spyder.
    case Peer::Unproven: return {Mark::NotHeard, "Mac not recognised"};
    case Peer::Local: return {Mark::NotHeard, "not on the tailnet"};
    // A build that dials in by itself listens when it is opened by hand.
    case Peer::Launch:
        if (build().dials) return {Mark::NotHeard, kLaunchedReason};
        return {Mark::None, ""};
    }
    if (s.muteKnown && s.mutedPath.empty()) return {Mark::NotHeard, "nowhere to keep the mute"};
    if (s.mic == Mic::Denied) return {Mark::NotHeard, "microphone not allowed"};
    if (s.mic == Mic::Error) return {Mark::NotHeard, "microphone failed"};
    if (now < s.leaseUntil) {
        // The device is reading aloud and drops what the owner says.
        if (s.mic == Mic::Open && s.ownVoice.holds(now)) return {Mark::Held, "reading aloud"};
        if (s.mic == Mic::Open) return {s.sending || s.judging ? Mark::Sending : Mark::Listening, ""};
        return {Mark::NotHeard, s.background ? "app in background" : "microphone opening"};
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
        {"commands", {
            {"available", s.earsThere ? nlohmann::json(*s.earsThere) : nlohmann::json(nullptr)},
            {"why", commandsOff(s, SDL_GetTicks())},
            {"resting", SDL_GetTicks() < s.earsRestUntil},
            {"judging", s.judging},
            {"last", s.lastCommand},
            {"latency_ms", s.lastLatencyMs},
            {"note", s.lastNote},
            {"shots", s.shots.size()},
        }},
        {"clip", {
            {"recording", s.film.recording()},
            {"left_s", s.film.secondsLeft(SDL_GetTicks())},
            {"saving", s.film.ending()},
            {"last", s.lastVideo.take ? s.lastVideo.take->name : std::string{}},
            {"ms", s.lastVideo.ms},
            {"bytes", s.lastVideo.bytes},
            {"waiting", s.lastVideo.waiting},
            {"earlier_waiting", std::count_if(s.earlierVideos.begin(), s.earlierVideos.end(),
                                              [](const Clip& v) { return v.waiting; })},
            {"ended_early", s.lastVideo.why},
            {"error", s.clipWhy},
        }},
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

// ── The engine's own commands ──────────────────────────────────────────

namespace {

namespace chan = ge::appchannel::detail;

std::string setTime(bool paused, float speed, std::string say) {
    chan::setTimeControl(paused, speed);
    std::lock_guard lk(m().mu);
    m().timeHeld = paused || speed != 1.f;
    return say;
}

// Where this app may keep a file, or "".
std::string storageDir() {
    {
        std::lock_guard lk(m().mu);
        if (!m().clipDir.empty()) return m().clipDir;  // a unit test's
    }
#if defined(__ANDROID__)
    const char* d = SDL_GetAndroidInternalStoragePath();
    return d ? d : "";
#else
    char* d = SDL_GetPrefPath("ge", "playtest");
    std::string out = d ? d : "";
    SDL_free(d);
    if (!out.empty() && (out.back() == '/' || out.back() == '\\')) out.pop_back();
    return out;
#endif
}

// The frame after this one, kept for the next note and as a file. The
// capture waits for the render loop, so it has a thread of its own.
void takeScreenshot(std::int64_t tMs) {
    m().shooting.post([tMs] {
        M& s = m();
        pic::Image shot;
        bool ok = false;
        // Another capture may be under way (one at a time): ask again.
        for (int tries = 0; tries < 5 && !ok && !s.ending; ++tries) {
            ok = ge::detail::captureFrameRGBA(shot.rgba, shot.w, shot.h) && shot.w > 0 && shot.h > 0;
            if (!ok) SDL_Delay(50);
        }
        if (s.ending) return;
        if (!ok) {
            SPDLOG_WARN("commentary: the screenshot asked for was not taken");
            std::lock_guard lk(s.mu);
            if (!s.ending) showToast(s, "Screenshot failed", 2.f);
            return;
        }
        std::string file;
        {
            std::lock_guard lk(s.mu);
            file = "playtest-shot-" + std::to_string(s.shotFile++ % kShotFiles) + ".jpg";
        }
        const std::vector<std::uint8_t> full = pic::jpeg(shot, 90);
        const std::string dir = storageDir();
        bool saved = false;
        if (!full.empty() && !dir.empty()) {
            std::ofstream out(dir + "/" + file, std::ios::binary | std::ios::trunc);
            saved = bool(out.write(reinterpret_cast<const char*>(full.data()), std::streamsize(full.size())));
        }
        SPDLOG_INFO("commentary: screenshot {}x{} at {} kept for the next note{}{}", shot.w, shot.h, clock(tMs),
                    saved ? ", saved as " : ", not saved", saved ? dir + "/" + file : "");
        pic::Image small = pic::shrink(std::move(shot), kShotSide);
        std::lock_guard lk(s.mu);
        // The game may have ended while the picture was being made: its
        // shots were cleared then and must stay so.
        if (s.ending) return;
        s.shots.push_back({std::move(small), "Asked for at " + clock(tMs)});
        if (s.shots.size() > kMaxShots) s.shots.erase(s.shots.begin());
        showToast(s, s.shots.size() == 1 ? "Screenshot: goes with your next note"
                                         : std::to_string(s.shots.size()) + " screenshots: go with your next note", 2.f);
    });
}

std::string secondsText(int n) { return std::to_string(n) + " s"; }

// Film the game for `asked` seconds (none asked: clip::kDefaultSeconds). The
// frames come from the render host; clipDone says how it went.
std::string takeVideo(std::int64_t tMs, int asked) {
    M& s = m();
    const std::string dir = storageDir();
    if (dir.empty()) return "Video failed: nowhere to keep it";
    {
        std::lock_guard lk(s.mu);
        if (s.background) return "Video failed: the game is not on the screen";
    }
    const std::string name = clip::clipName();
    const int seconds = clip::seconds(asked);
    std::string why;
    if (!s.film.start({name, dir + "/" + name, seconds, tMs}, SDL_GetTicks(), why)) return why;
    {
        std::lock_guard lk(s.mu);
        s.clipWhy.clear();
    }
    SPDLOG_INFO("commentary: video {}, {} s, asked for at {}{}", name, seconds, clock(tMs),
                asked > seconds ? " (" + std::to_string(asked) + " s asked)" : "");
    return asked > clip::kMaxSeconds
               ? "Recording " + secondsText(seconds) + ", the most (" + std::to_string(asked) + " asked)"
               : "Recording " + secondsText(seconds);
}

// A capture: what "take a screenshot" and "take a video ten seconds" share.
// Each is dated when it was said, flashes the screen the moment it is heard,
// and is given the number said with it (-1: none). A new kind of capture is
// a row here.
struct Capture {
    const char* id;
    std::vector<std::string> phrases;
    std::string (*take)(std::int64_t tMs, int number);
};

const std::vector<Capture>& captures() {
    static const std::vector<Capture> all{
        {"screenshot",
         {"take a screenshot", "take screenshot", "screenshot", "grab a screenshot", "save a screenshot",
          "take a picture", "capture the screen"},
         [](std::int64_t tMs, int) {
             takeScreenshot(tMs);  // says so itself, once it is taken
             return std::string("Taking a screenshot");
         }},
        {"video",
         {"take a video {n} seconds", "take a video {n} second", "take a {n} second video",
          "take a video for {n} seconds", "take a video of {n} seconds", "take {n} seconds of video",
          "record a video {n} seconds", "record a {n} second video", "record {n} seconds", "record for {n} seconds",
          "take a video", "record a video", "record video", "start recording"},
         takeVideo},
    };
    return all;
}

Command captureCommand(const Capture& k) {
    const auto take = [take = k.take](int number) {
        std::int64_t at;
        {
            std::lock_guard lk(m().mu);
            at = m().runningAt >= 0 ? m().runningAt : m().capturedMs;
        }
        // Now, not once the capture is there: it says "heard".
        ge::detail::flashScreenshotHeard();
        return take(at, number);
    };
    Command c{k.id, k.phrases, [take] { return take(-1); }};
    c.runWith = take;
    return c;
}

// A command's name on screen and under a note: what was said for it when that
// took a number, else its first phrase.
std::string nameOf(const Command& c, const Heard& h) {
    if (cmd::slots(h.phrase)) return cmd::filled(h.phrase, h.number);
    const std::string& first = c.phrases.front();
    if (!cmd::slots(first)) return first;
    return h.phrase.empty() ? cmd::filled(first, -1) : h.phrase;
}

std::vector<Command> engineCommands() {
    namespace dbg = ge::debug;
    std::vector<Command> c;
    for (const Capture& k : captures()) c.push_back(captureCommand(k));
    c.push_back({"stop_video", {"stop recording", "stop the video", "stop the recording", "end the recording"},
                 [] {
                     return std::string(m().film.stop(SDL_GetTicks()) ? "Stopping the video"
                                                                      : "No video is being recorded");
                 }});
    c.push_back({"stats_show", {"show game stats", "show stats", "game stats on", "stats on"},
                 [] { dbg::setHudEnabled(true); return std::string("Game stats on"); }});
    c.push_back({"stats_hide", {"hide game stats", "hide stats", "game stats off", "stats off"},
                 [] { dbg::setHudEnabled(false); return std::string("Game stats off"); }});
    c.push_back({"debug_show",
                 {"show debug drawing", "debug drawing on", "show wireframe", "wireframe on", "show physics shapes",
                  "show collision shapes"},
                 [] {
                     dbg::setEnabled(true);
                     return std::string(dbg::internal::everFlushed() ? "Debug drawing on"
                                                                     : "This game has no debug drawing");
                 }});
    c.push_back({"debug_hide",
                 {"hide debug drawing", "debug drawing off", "hide wireframe", "wireframe off", "hide physics shapes",
                  "hide collision shapes"},
                 [] { dbg::setEnabled(false); return std::string("Debug drawing off"); }});
    c.push_back({"pause", {"pause the game", "pause game", "freeze the game"},
                 [] { return setTime(true, chan::timeControl().speed, "Paused: say \"resume the game\""); }});
    c.push_back({"resume", {"resume the game", "resume game", "unpause the game", "unpause", "unfreeze the game"},
                 [] { return setTime(false, 1.f, "Resumed"); }});
    c.push_back({"step", {"next frame", "step one frame", "advance one frame"},
                 [] {
                     setTime(true, chan::timeControl().speed, "");
                     chan::stepFrames(1);
                     return std::string("One frame on, paused");
                 }});
    c.push_back({"slow", {"slow motion", "slow motion on", "go slow motion"},
                 [] { return setTime(false, kSlowSpeed, "Slow motion: say \"normal speed\""); }});
    c.push_back({"fast", {"double speed", "fast forward"},
                 [] { return setTime(false, kFastSpeed, "Double speed: say \"normal speed\""); }});
    c.push_back({"normal", {"normal speed", "back to normal speed", "slow motion off", "regular speed"},
                 [] { return setTime(false, 1.f, "Normal speed"); }});
    c.push_back({"sound_off", {"mute the game", "game sound off", "turn the sound off"},
                 [] { ge::audio::setOutputMuted(true); return std::string("Game sound off"); }});
    c.push_back({"sound_on", {"unmute the game", "game sound on", "turn the sound on"},
                 [] { ge::audio::setOutputMuted(false); return std::string("Game sound on"); }});
    c.push_back({"mic_off", {"microphone off", "mic off", "mike off", "stop listening"},
                 [] { setMuted(true); return std::string("Microphone off: hold three fingers for on"); },
                 /*disruptive=*/true});
    c.push_back({"help", {"what can I say", "list commands", "show commands", "list the commands", "voice commands"},
                 [] {
                     // Several to a line: a line each would cover the game.
                     std::string all;
                     std::size_t line = 0;
                     for (const Command& x : commands()) {
                         if (x.id == "help") continue;
                         const std::string p = cmd::filled(x.phrases.front(), -1);
                         const bool wrap = line && line + p.size() + 3 > kListLine;
                         all += all.empty() ? "" : wrap ? "\n" : "   ";
                         line = (wrap || !line ? 0 : line + 3) + p.size();
                         all += p;
                     }
                     return all;
                 }});
    return c;
}

// The game thread: run what was heard. True: a command ran.
bool runHeard() {
    M& s = m();
    bool ran = false;
    std::vector<Heard> heard;
    {
        std::lock_guard lk(s.mu);
        heard.swap(s.heard);
    }
    for (const Heard& h : heard) {
        Command c;  // goes after the locks, as in addCommand
        // Until the handler has returned, nobody can take it away.
        std::lock_guard running(s.running);
        {
            std::lock_guard lk(s.mu);
            const auto it = std::find_if(s.book.begin(), s.book.end(), [&](const Command& x) { return x.id == h.id; });
            if (it == s.book.end()) continue;  // removed since
            c = *it;
            if (SDL_GetTicks() - h.decided > kStaleMs) {
                SPDLOG_WARN("commentary: command {} not run: heard {} ms ago", h.id, SDL_GetTicks() - h.decided);
                showToast(s, "Too late for \"" + nameOf(c, h) + "\": say it again", 3.f);
                continue;
            }
            s.lastCommand = h.id;
            s.lastLatencyMs = h.sinceVoiceMs + int(SDL_GetTicks() - h.decided);
            s.runningAt = h.tMs;
            s.done.push_back({h.tMs, nameOf(c, h), ++s.doneCount});
            if (s.done.size() > kMaxDone) s.done.erase(s.done.begin());
            SPDLOG_INFO("commentary: command {} at {}, heard as {}, acted on {} ms after the last word", h.id,
                        clock(h.tMs), h.words, s.lastLatencyMs);
        }
        ran = true;
        std::string say;
        try {
            say = c.runWith && (h.number >= 0 || !c.run) ? c.runWith(h.number) : c.run();
        } catch (const std::exception& e) {
            SPDLOG_ERROR("commentary: command {} threw: {}", h.id, e.what());
            say = "Failed: " + nameOf(c, h);
        }
        if (say.empty()) say = nameOf(c, h);
        std::lock_guard lk(s.mu);
        s.runningAt = -1;
        showToast(s, say, readingTime(say));
    }
    return ran;
}

// Caller holds mu. What was done by voice since the last note, as one short
// line: the newest that fit, in the order they were said.
std::string doneLine(const std::vector<Done>& done) {
    std::string out;
    std::size_t kept = 0;
    for (auto it = done.rbegin(); it != done.rend(); ++it, ++kept) {
        std::string one = clock(it->tMs) + " " + it->what;
        if (out.size() + one.size() + 2 > kDoneChars - 8) break;
        out = out.empty() ? one : one + ", " + out;
    }
    if (kept < done.size()) out = "+" + std::to_string(done.size() - kept) + (out.empty() ? " done" : ", ") + out;
    return out;
}

// The video is finished, or was not made. On the encoder's thread. All that is
// told here is of r.take, whatever has been asked for since.
void clipDone(clip::Result r) {
    M& s = m();
    std::error_code ec;
    const std::uintmax_t bytes = r.ok ? std::filesystem::file_size(r.take->path, ec) : 0;
    if (r.ok && (ec || !bytes)) {
        r.ok = false;
        r.why = "the file was not written";
    }
    if (r.ok) clip::prune(std::filesystem::path(r.take->path).parent_path().string(), r.take->name, kClipFiles);
    std::lock_guard lk(s.mu);
    if (s.ending) return;
    s.clipEnded = true;  // the recording mark is gone: the game thread flashes
    const auto tell = [&](const std::string& text, float seconds) {
        if (s.background) s.clipNews = text;
        else showToast(s, text, seconds);
    };
    if (!r.ok) {
        s.clipWhy = r.why.empty() ? "the encoder failed" : r.why;
        SPDLOG_ERROR("commentary: video {}, asked for at {}, was not made: {}", r.take->name, clock(r.take->tMs),
                     s.clipWhy);
        return tell("Video failed: " + s.clipWhy, 5.f);
    }
    const bool fits = bytes <= clip::kMaxBytes;
    if (s.lastVideo.take) s.earlierVideos.push_back(std::move(s.lastVideo));
    while (s.earlierVideos.size() >= kClipFiles) s.earlierVideos.pop_front();
    s.lastVideo = {r.take, r.ms, r.size.w, r.size.h, bytes, r.why, fits};
    const bool heard = M::channelUp() && SDL_GetTicks() < s.leaseUntil;
    SPDLOG_INFO("commentary: video {} made: {} ms, {}x{}, {} frames ({} dropped), {} bytes{}{}", r.take->path, r.ms,
                r.size.w, r.size.h, r.frames, r.dropped, bytes, r.why.empty() ? "" : ", ended early: ", r.why);
    std::string say = "Video " + secondsText((r.ms + 500) / 1000);
    if (!r.why.empty()) say += " (ended early: " + r.why + ")";
    say += !fits                   ? ": too big to send, kept on the device"
           : heard || s.background ? ": goes with your next note"  // off the screen nobody listens, for now
                                   : ": kept on the device, nobody is listening";
    tell(say, 3.f);
}

} // namespace

bool addCommand(Command c) {
    M& s = m();
    // Declared before the locks, so it goes after both: what its handler holds
    // may come back here, or wait for a thread that does.
    Command old;
    std::lock_guard running(s.running);
    std::lock_guard lk(s.mu);
    // On screen as well: a command that is not there otherwise looks like one
    // that is not heard.
    const auto refuse = [&](const std::string& why) {
        SPDLOG_WARN("commentary: command \"{}\" refused: {}", c.id, why);
        showToast(s, "Voice command \"" + c.id + "\" refused:\n" + why, 5.f);
        return false;
    };
    if (c.id.empty()) return refuse("it has no id");
    if (!c.run && !c.runWith) return refuse("it has no handler");
    if (c.phrases.empty()) return refuse("it has no phrases");
    for (const std::string& p : c.phrases) {
        if (!cmd::distinct(p)) return refuse("\"" + p + "\" is too short to be told from chatter");
        if (cmd::slots(p) > 1) return refuse("\"" + p + "\" has more than one number");
        if (cmd::slots(p) && !c.runWith) return refuse("\"" + p + "\" takes a number and the command has no runWith");
        const cmd::Phrase* other = cmd::match(s.phrases, p);
        if (other && other->id != c.id) return refuse("\"" + p + "\" is already said for " + other->id);
    }
    const auto it = std::find_if(s.book.begin(), s.book.end(), [&](const Command& x) { return x.id == c.id; });
    if (it != s.book.end()) old = std::exchange(*it, std::move(c));
    else if (s.book.size() >= kMaxCommands) return refuse("there are too many commands");
    else s.book.push_back(std::move(c));
    s.rephrase();
    return true;
}

void removeCommand(const std::string& id) {
    M& s = m();
    Command old;  // as in addCommand
    std::lock_guard running(s.running);
    std::lock_guard lk(s.mu);
    const auto it = std::find_if(s.book.begin(), s.book.end(), [&](const Command& c) { return c.id == id; });
    if (it == s.book.end()) return;
    old = std::move(*it);
    s.book.erase(it);
    s.rephrase();
}

std::vector<Command> commands() {
    M& s = m();
    std::lock_guard lk(s.mu);
    return s.book;
}

void toast(std::string text, float seconds) {
    M& s = m();
    std::lock_guard lk(s.mu);
    showToast(s, text, seconds);
}

// ── The recogniser's answers (commentary_ears.h), on its thread ────────

void ears::heard(int id, std::vector<std::string> readings, bool last) {
    M& s = m();
    std::lock_guard lk(s.mu);
    if (!s.judging || id != s.burst || !s.judge.awaiting()) return;
    if (s.judge.timedOut(SDL_GetTicks())) return judge(s);
    s.judge.words(std::move(readings), last);
    if (last) s.earFailures = 0;
    judge(s);
}

void ears::failed(int id, int code) {
    M& s = m();
    std::lock_guard lk(s.mu);
    if (!s.judging || id != s.burst || !s.judge.awaiting()) return;
    SPDLOG_WARN("commentary: the recogniser failed on a burst ({})", code);
    recogniserFailed(s);
    judge(s);
}

void testing::listen(Sink sink, Ears with) {
    M& s = m();
    {
        std::lock_guard lk(s.mu);
        s.ownVoice = {};
        s.sink = std::move(sink);
        s.ears = std::make_shared<Ears>(std::move(with));
        s.earsThere.reset();
        s.earsWhy.clear();
        s.earFailures = 0;
        s.earsRestUntil = 0;
        s.muted = false;
        s.source = "feed";
        s.channel = true;
        s.leaseUntil = SDL_GetTicks() + 3600 * 1000;
        s.done.clear();
        s.shots.clear();
        askEars(s);
    }
    settled();
    std::lock_guard lk(s.mu);
    openLocked(s);  // as the run loop does
}

void testing::useClips(clip::Recorder::Make encoder, std::string dir) {
    M& s = m();
    s.film.abandon();
    s.filming.idle(kShutdownWait);
    std::lock_guard lk(s.mu);
    s.makeEncoder = std::move(encoder);
    s.clipDir = std::move(dir);
    s.lastVideo = {};
    s.earlierVideos.clear();
    s.clipWhy.clear();
    s.clipNews.clear();
    s.clipEnded = false;
}

void testing::useEars(Ears with) {
    M& s = m();
    std::lock_guard lk(s.mu);
    s.ears = with.available ? std::make_shared<Ears>(std::move(with)) : M::deviceEars();
    s.earsThere.reset();
    s.earsAskedAt.reset();
    s.earsWhy.clear();
}

void testing::hear(const std::int16_t* pcm, std::size_t samples) {
    {
        M& s = m();
        std::lock_guard lk(s.mu);
        takeAudio(s, reinterpret_cast<const std::uint8_t*>(pcm), samples * sizeof *pcm);
    }
    settled();
}

void testing::ageHeard(std::uint64_t ms) {
    M& s = m();
    std::lock_guard lk(s.mu);
    for (Heard& h : s.heard) h.decided -= ms;
}

bool testing::captureReleased(std::uint64_t mostMs) {
    return m().audioCleanup.idle(std::chrono::milliseconds(mostMs));
}

bool testing::settled() {
    auto& s = m();
    const auto most = std::chrono::seconds(10);
    return s.probes.idle(most) && s.jobs.idle(most) && s.audioCleanup.idle(most);
}

void testing::stop() {
    M& s = m();
    {
        std::lock_guard lk(s.mu);
        closeMic(s, Mic::Off, nullptr);
    }
    settled();
    std::lock_guard lk(s.mu);
    s.leaseUntil = 0;
    s.sink = nullptr;
    s.ears = M::deviceEars();
    s.earsThere.reset();
    s.source = "mic";
    s.channel = false;
    s.done.clear();
}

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
    return Status{s.shown, s.shownReason, float(now - s.shownSince) / 1000.f, s.shownOff};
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
            if ((now >= s.leaseUntil || ttl == 0) && ge::commentary::hasListen(s))
                ge::commentary::closeMic(s, Mic::Off, "ready");
            s.leaseUntil = now + ttl;
            s.leaseReason.clear();
            s.everLeased = true;
        } else {
            s.leaseUntil = 0;
            s.leaseReason = ge::commentary::shortLine(p.value("reason", std::string{"nobody listening"}));
            if (ge::commentary::hasListen(s)) ge::commentary::closeMic(s, Mic::Off, "ready");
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
    // {say}: act as if these words had been heard, for checks and for an agent
    // at the Mac. {} lists the commands. Answers which command it was.
    reg("commentary_command", [](const nlohmann::json& p) {
        namespace c = ge::commentary;
        auto& s = m();
        std::lock_guard lk(s.mu);
        if (!p.contains("say")) {
            nlohmann::json all = nlohmann::json::array();
            for (const c::Command& x : s.book) all.push_back({{"id", x.id}, {"phrases", x.phrases}});
            return nlohmann::json{{"commands", std::move(all)}};
        }
        if (!p["say"].is_string()) throw Error{-32602, "commentary_command: say is text"};
        const std::string say = p["say"].get<std::string>();
        const auto* hit = c::spoken::match(s.phrases, say);
        if (!hit) throw Error{-32602, "commentary_command: \"" + say + "\" is no command"};
        const int number = hit->numbered ? c::spoken::number(say) : -1;
        c::hear(s, {hit->id, "\"" + say + "\"", s.capturedMs, 0, SDL_GetTicks(), number, hit->text});
        nlohmann::json out{{"command", hit->id}};
        if (number >= 0) out["number"] = number;
        return out;
    });
    // A video asked for by voice: {format: "mp4", name, t_ms, seconds,
    // ms, width, height, bytes, offset, data}. With no name, the last one;
    // with a name, that one, if its file is still kept. The listener asks when a note's
    // state says one is waiting ("Video clip"). {offset, limit} ask for a part
    // of it, for a carrier that caps what one answer may hold; {name} says
    // which video that is, and a part of any other is refused: no two videos
    // share a name, and past the first byte it must be given. The video has
    // gone with a note once its last byte has been given.
    reg("commentary_clip", [](const nlohmann::json& p) {
        namespace c = ge::commentary;
        const auto whole = [&](const char* key, std::int64_t least, std::int64_t otherwise) {
            if (!p.is_object() || !p.contains(key)) return otherwise;
            // A number that crossed spyder arrives as a double (Go reads
            // every JSON number as one), so 4.0 is as whole as 4.
            const auto& n = p[key];
            const double d = n.is_number() ? n.get<double>() : -1.0;
            if (!n.is_number() || d != std::floor(d) || d < double(least) || d > 9.0e15)
                throw Error{-32602, std::string("commentary_clip: ") + key + " is a whole number, " +
                                        std::to_string(least) + " or more"};
            return std::int64_t(d);
        };
        const std::int64_t offset = whole("offset", 0, 0);
        const std::int64_t limit = whole("limit", 1, std::int64_t(c::clip::kMaxBytes));
        const bool named = p.is_object() && p.contains("name");
        c::Clip v;
        {
            auto& s = m();
            std::lock_guard lk(s.mu);
            v = s.lastVideo;
            if (v.take && named && p["name"] != v.take->name) {
                const auto it = std::find_if(s.earlierVideos.begin(), s.earlierVideos.end(),
                                             [&](const c::Clip& e) { return p["name"] == e.take->name; });
                if (it == s.earlierVideos.end())
                    throw Error{-32000, "commentary_clip: that video is no longer kept; the newest is " +
                                            v.take->name};
                v = *it;
            }
        }
        if (!v.take) throw Error{-32000, "commentary_clip: no video has been made"};
        if (!named && offset > 0) throw Error{-32602, "commentary_clip: a later part needs the video's name"};
        if (v.bytes > c::clip::kMaxBytes) throw Error{-32000, "commentary_clip: the video is too big to send"};
        const std::int64_t bytes = std::int64_t(v.bytes);
        if (offset >= bytes) throw Error{-32602, "commentary_clip: offset is past the end of the video"};
        const std::int64_t end = limit < bytes - offset ? offset + limit : bytes;
        // The part alone is read; the file must still be the one that was made.
        std::error_code ec;
        std::vector<std::uint8_t> data(std::size_t(end - offset));
        std::ifstream in(v.take->path, std::ios::binary);
        if (std::filesystem::file_size(v.take->path, ec) != v.bytes || ec || !in.seekg(offset) ||
            !in.read(reinterpret_cast<char*>(data.data()), std::streamsize(data.size())))
            throw Error{-32000, "commentary_clip: the video could not be read"};
        if (end == bytes) {
            auto& s = m();
            std::lock_guard lk(s.mu);
            // All given: it has gone with a note.
            if (s.lastVideo.take == v.take) s.lastVideo.waiting = false;
            for (auto& e : s.earlierVideos)
                if (e.take == v.take) e.waiting = false;
        }
        return nlohmann::json{{"format", "mp4"}, {"name", v.take->name}, {"t_ms", v.take->tMs},
                              {"seconds", v.take->seconds}, {"ms", v.ms}, {"width", v.w}, {"height", v.h},
                              {"bytes", bytes}, {"offset", offset},
                              {"data", nlohmann::json::binary(std::move(data))}};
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

bool commentaryFrame(const std::function<nlohmann::json(const std::string&)>& slice) {
    namespace c = ge::commentary;
    auto& s = c::m();
    std::string sliceName;
    std::int64_t tMs = 0;
    bool wantContext = false;
    std::uint64_t contextSession = 0;
    int contextBurst = 0;
    float duck = 1.f;
    std::string done, video;
    std::uint64_t doneUpTo = 0;
    s.ending = false;
    bool acted = c::runHeard();
    // A video: ended when its time is up, and while it runs every frame is
    // wanted, whatever the game would draw by itself.
    s.film.tick(SDL_GetTicks());
    if (s.clipEnded.exchange(false)) {
        ge::detail::flashScreenshotHeard();  // as it began
        acted = true;
    }
    acted = acted || s.film.recording();
    const ge::tts::Status voice = ge::tts::status();
    auto mute = c::det::MuteControl::Action::None;
    {
        std::lock_guard lk(s.mu);
        const std::uint64_t now = SDL_GetTicks();
        const float dt = s.lastTick ? float(now - s.lastTick) / 1000.f : 0.f;
        s.lastTick = now;
        c::startRun(s, now);
        s.ownVoice.tick(voice.utterance,
                        voice.phase == ge::tts::Phase::Pending || voice.phase == ge::tts::Phase::Speaking, now);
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
        if (!channel && c::hasListen(s)) {
            s.leaseUntil = 0;
            c::closeMic(s, Mic::Off, nullptr);
        }

        // Never open without knowing the mute, or where to keep one.
        if (channel && !s.muted && !s.background && !s.mutedPath.empty()) {
            const bool leased = now < s.leaseUntil;
            if (leased && s.mic == Mic::Off) {
                if (!s.earsAskedAt) c::askEars(s);
                if (s.earsThere || now >= *s.earsAskedAt + c::kEarsAnswerMs) c::openLocked(s);  // asked a moment after `now`
            } else if (leased && s.earsAskedAt && s.earsThere && !*s.earsThere && now >= *s.earsAskedAt + c::kEarsAskEveryMs) {
                c::askEars(s);
            }
            if (!leased && c::hasListen(s)) {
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

        // A burst whose recogniser never answered is a note.
        c::judge(s);
        // Paused or slowed by voice, and nobody to hear "resume": give the
        // game its time back.
        if (s.timeHeld && (s.muted || !channel || now >= s.leaseUntil)) {
            s.timeHeld = false;
            acted = true;
            setTimeControl(false, 1.f);
            // Beside what ended it ("Microphone off"), not in its place.
            const std::string also = now - s.toastAt < 1000 ? s.toastNow(now) : std::string{};
            c::showToast(s, (also.empty() ? "" : also + "\n") + "Normal speed: nobody is listening", 3.f);
            SPDLOG_INFO("commentary: time control given back, nobody is listening");
        }

        // The mark, and when it changed.
        // Listening and Sending are one state to the owner (heard); the
        // age counts from the last change between heard, muted and not.
        auto [mark, reason] = c::markOf(s, now);
        const auto heard = [](commentary::Mark k) { return k == commentary::Mark::Sending ? commentary::Mark::Listening : k; };
        std::string off = heard(mark) == commentary::Mark::Listening ? c::commandsOff(s, now) : std::string{};
        if (heard(mark) != heard(s.shown) || reason != s.shownReason || off != s.shownOff) s.shownSince = now;
        s.shown = mark;
        s.shownOff = std::move(off);
        s.shownReason = std::move(reason);

        // Duck the game while speech is going out.
        const float target = s.sending || s.judging ? c::kDuckGain : 1.f;
        const float rate = target < s.duck ? c::kDuckAttackPerS : c::kDuckReleasePerS;
        if (dt > 0.f) {
            s.duck = target < s.duck ? std::max(target, s.duck - rate * dt) : std::min(target, s.duck + rate * dt);
        }
        duck = s.duck;

        // The game's state rides along with speech, once a second. The first
        // is dated from the burst's first frame, so it is the note's own.
        if ((s.sending || s.judging) && channel) {
            if (s.contextDue || now - s.lastContextMs >= c::kContextEveryMs) {
                tMs = s.contextDue ? s.burstStart : s.capturedMs;
                s.contextDue = false;
                s.lastContextMs = now;
                wantContext = true;
                contextSession = s.session;
                contextBurst = s.burst;
                sliceName = s.contextSlice;
                done = c::doneLine(s.done);
                // Every video still waiting, oldest first, "; " between:
                // no clip's name holds a comma or a semicolon (isClipName).
                const auto tell = [&](const c::Clip& v) {
                    if (!v.waiting) return;
                    if (!video.empty()) video += "; ";
                    video += v.take->name + ", " + c::secondsText((v.ms + 500) / 1000) + ", asked for at " +
                             c::clock(v.take->tMs);
                };
                for (const auto& e : s.earlierVideos) tell(e);
                tell(s.lastVideo);
                doneUpTo = s.doneCount;
            }
        }
    }
    if (mute != c::det::MuteControl::Action::None) c::setMuted(mute == c::det::MuteControl::Action::Mute);
    if (std::abs(ge::audio::outputDucked() - duck) > 0.01f || (duck == 1.f && ge::audio::outputDucked() != 1.f))
        ge::audio::setOutputDucked(duck);
    if (!wantContext) return acted;
    // The getter is the game's own; it runs here, on the game thread. With no
    // slice named, a game's "commentary" slice (the few values worth a line
    // under a note) is preferred to its whole "game" slice.
    nlohmann::json state = sliceName.empty() ? slice("commentary") : slice(sliceName);
    if (state.is_null() && sliceName.empty()) state = slice("game");
    // What was done by voice since the last note goes under this one. Jevons
    // writes the values in key order and a capital sorts first, so a long
    // state cannot push it off the line.
    if (!done.empty() && (state.is_null() || state.is_object())) state["Voice commands"] = done;
    // A video waiting for a note: the listener reads this and asks for it
    // (commentary_clip).
    if (!video.empty() && (state.is_null() || state.is_object())) state[c::kClipKey] = video;
    if (state.is_null()) return acted;
    nlohmann::json context{{"t_ms", tMs}, {"state", std::move(state)}};
    std::lock_guard lk(s.mu);
    if (s.session != contextSession || s.burst != contextBurst) return acted;
    if (s.judging) s.heldContexts.push_back({std::move(context), doneUpTo});
    else if (s.sending) c::sendContext(s, {std::move(context), doneUpTo});
    return acted;
}

void commentaryShutdown() {
    namespace c = ge::commentary;
    auto& s = c::m();
    s.ending = true;
    {
        std::vector<c::Command> gone;  // goes after the locks, as in addCommand
        std::lock_guard running(s.running);
        std::lock_guard lk(s.mu);
        c::closeMic(s, Mic::Off, "off");
        s.leaseUntil = 0;
        s.heard.clear();
        s.done.clear();
        s.shots.clear();
        s.toast.clear();
        s.clipNews.clear();
        if (std::exchange(s.timeHeld, false)) setTimeControl(false, 1.f);
        gone = std::exchange(s.book, c::engineCommands());
        s.rephrase();
    }
    s.film.abandon();
    const bool filmed = s.filming.idle(c::kShutdownWait);
    // A screenshot waits for a frame that will not come now. It may be about
    // to ask for one still, so it is told more than once.
    ge::detail::clearScreenshotFlash();
    bool free = false;
    for (int i = 0; i < 40 && !free; ++i) {
        ge::detail::cancelScreenshot();
        free = s.shooting.idle(c::kShutdownWait / 40);
    }
    const bool released = s.audioCleanup.idle(c::kShutdownWait);
    const bool cancelled = s.jobs.idle(c::kShutdownWait);
    if (!released || !cancelled || !free || !filmed)
        SPDLOG_WARN("commentary: a screenshot, a video, the microphone or the recogniser did not let go in time");
    // Closing the microphone can queue the whole held note. Give the sender
    // time to write it before the app exits.
    ge::appchannel::flush();
}

std::string commentaryToast() {
    auto& s = ge::commentary::m();
    std::lock_guard lk(s.mu);
    return s.toastNow(SDL_GetTicks());
}

int commentaryClipLeft() { return ge::commentary::m().film.secondsLeft(SDL_GetTicks()); }

bool commentaryClipWants(int fw, int fh, int& w, int& h) {
    ge::commentary::clip::Size ask;
    if (!ge::commentary::m().film.wants(SDL_GetTicks(), fw, fh, ask)) return false;
    w = ask.w;
    h = ask.h;
    return true;
}

void commentaryClipFrame(const std::uint8_t* rgba, int w, int h) {
    ge::commentary::m().film.frame(rgba, w, h, SDL_GetTicks());
}

bool commentaryPicture(const nlohmann::json& p, nlohmann::json& out) {
    namespace c = ge::commentary;
    // Only the listener's request for a note's picture looks like this
    // (Jevons, through spyder: a small JPEG, while it holds the lease).
    if (p.value("format", std::string{}) != "jpeg" || p.value("max_side", 0) <= 0 || p.value("fresh", false)) return false;
    std::vector<c::picture::Captioned> shots;
    {
        auto& s = c::m();
        std::lock_guard lk(s.mu);
        if (SDL_GetTicks() >= s.leaseUntil) return false;
        // Notes are being sent now: what they already told of is done with.
        std::erase_if(s.done, [](const c::Done& d) { return d.told; });
        if (s.shots.empty()) return false;
        shots.swap(s.shots);
    }
    int w = 0, h = 0;
    std::vector<std::uint8_t> jpeg = c::picture::sheetJpeg(shots, c::kShotBytes, w, h);
    if (jpeg.empty()) return false;
    SPDLOG_INFO("commentary: {} asked-for screenshot(s) sent with the note ({} bytes)", shots.size(), jpeg.size());
    out = nlohmann::json{{"format", "jpeg"}, {"width", w}, {"height", h}, {"asked_for", shots.size()},
                         {"data", nlohmann::json::binary(std::move(jpeg))}};
    return true;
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
    if (!ge::commentary::hasListen(s)) return;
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
        // The game thread stops here, and with it the ticks and frames a
        // video is made of: what was filmed is finished now.
        if (s.film.suspend("the game left the screen")) SPDLOG_INFO("commentary: in the background; the video ends");
    } else {
        s.lastAnnounce = 0;  // ask at once
        s.waitingSince = SDL_GetTicks();
        if (!s.clipNews.empty()) c::showToast(s, std::exchange(s.clipNews, {}), 5.f);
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
    // Synthetic touches can close the microphone but never open it.
    const bool injected = ge::detail::touchSource(e.tfinger) != ge::detail::TouchSource::Device;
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

void commentarySetBuildForTest(bool meantToDial, bool dials, std::uint64_t connectGraceMs) {
    std::lock_guard lk(ge::commentary::m().mu);
    ge::commentary::g_buildForTest = ge::commentary::Build{meantToDial, dials, connectGraceMs};
}

std::string commentaryReasonAtForTest(std::uint64_t now, bool frame) {
    namespace c = ge::commentary;
    auto& s = c::m();
    std::lock_guard lk(s.mu);
    if (frame) c::startRun(s, now);
    return c::markOf(s, now).second;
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
    s.startedAt.reset();
    s.leaseReason.clear();
    s.error.clear();
    s.peer = VoicePeer::None;
    s.ownVoice = {};
    s.shown = c::Mark::None;
    s.shownReason.clear();
    s.shownOff.clear();
    c::muteControl() = {};
    c::g_buildForTest.reset();
}

} // namespace ge::appchannel::detail

#else  // NDEBUG

namespace ge::commentary {
bool addCommand(Command) { return false; }
void removeCommand(const std::string&) {}
std::vector<Command> commands() { return {}; }
void toast(std::string, float) {}
} // namespace ge::commentary
namespace ge::appchannel::detail {
void commentaryUseStore(const std::string&) {}
void commentaryBackground(bool) {}
bool commentaryEvent(const SDL_Event&, const std::function<void(const SDL_Event&)>&) { return false; }
} // namespace ge::appchannel::detail

#endif
