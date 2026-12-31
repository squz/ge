// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T92.1 — app side of spyder's bidirectional MessagePack-RPC channel.
// Transport + framing + hello handshake + request dispatch. Compiled out
// entirely under NDEBUG. See include/ge/appchannel.h for the wire format.

#include <ge/appchannel.h>
#include <ge/commentary.h>
#include <ge/SessionHost.h>  // 🎯T175 Context / liveSessionIds
#include <ge/MemoryFootprint.h>
#include <ge/metrics.h>
#include <ge/button.h>
#include <ge/audio.h>

#include <spdlog/spdlog.h>

#ifndef NDEBUG

#include <ge/Tweak.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <SDL3/SDL.h>
#include <SDL3_image/SDL_image.h>  // 🎯T92.6 IMG_SavePNG_IO

#include "commentary_mark.h"
#include "Immersive.h"                // 🎯T162 statusBarState for the system_ui slice
#include "peer_proof.h"               // who is on the other end, and what they may do
#include "render/LifecycleInject.h"   // ge::detail::injectMemoryWarning
#include "render/SensorControl.h"     // fine-grained accel stream authority
#include "TouchSource.h"
#include "render/ScreenshotBridge.h"  // ge::detail::captureFrameRGBA
#include "sokol_gfx.h"                 // 🎯T205.1 gfx_stats
#include "commentary_picture.h"        // small JPEGs for play-test notes
#include "devupdate.h"                 // 🎯T254 dev builds update themselves

#endif  // NDEBUG

// Both builds: the 🎯T205.1 layout hooks are declared here (no-ops in NDEBUG).
#include "appchannel_internal.h"      // ge::appchannel::detail::buildSliceDescriptors

namespace ge::appchannel {

#ifndef NDEBUG
namespace {

constexpr std::size_t kMaxBody = 16u * 1024 * 1024;  // 16 MB per spyder spec

// 🎯T92.2 Dev time-control, driven by app_pause/resume/step/speed and read
// once per frame by the SessionHost run loop via applyTimeControl(). All
// reads/writes are atomic so the channel worker thread can mutate while the
// game thread reads. Identity values (not paused, 1× speed, no steps) make
// applyTimeControl a pass-through when nothing has driven them.
// (🎯T175.10 moved into SessionScoped below — declared here only as the
// struct's members.)
// A single stepped frame advances this much nominal time — fixed (not the
// real wall-clock dt, which would be huge after a pause) so frame-stepping is
// reproducible. One constant with the header so hosts do not copy 1/60.
constexpr float kStepDt = kNominalStepDt;

constexpr float kPerfWindowMs = 1000.0f;  // ~1 s cadence

// ── 🎯T175.2/3/4/10 per-session app-channel state ───────────────────
// One store per session id, plus the *defaults* store at key 0 holding
// registrations made with no Context in scope (the classic register-
// before-ge::run flow). A session's view falls through to defaults per
// key, so pre-run registrations apply to every session while Context-
// scoped registrations are that session's own. Stores are created on
// demand and never destroyed (bounded: a handful of sessions per
// process; process-per-session streaming has exactly one).
struct SessionScoped {
    // 🎯T92.5/T175.2 state registry + hit-target extras/surface.
    std::unordered_map<std::string, StateGetter>    slices;
    std::unordered_map<std::string, nlohmann::json> sliceExamples;
    StateGetter    stateSaver;
    StateRestorer  stateRestorer;
    bool           extrasSet = false;  // session overlay: set → overrides defaults
    nlohmann::json extraHitTargets = nlohmann::json::array();
    float hitSurfaceW = 0.f;  // defaults-store fallback when no session Context
    float hitSurfaceH = 0.f;
    // 🎯T92.2/T175.10 time control.
    std::atomic<bool>  tcPaused{false};
    std::atomic<float> tcSpeed{1.0f};
    std::atomic<int>   tcStepFrames{0};
    // 🎯T92.4/T175.4 perf counters + window.
    std::mutex perfMu;
    std::unordered_map<std::string, double> perfCounters;
    float perfAccumMs = 0.0f;
    int   perfFrames  = 0;
    // 🎯T175.3 game-thread task queue (each session has its own game thread).
    std::mutex taskMu;
    std::deque<std::function<void()>> tasks;
};

std::mutex g_scopedMu;
std::unordered_map<uint32_t, std::shared_ptr<SessionScoped>> g_scoped;

// T109: the built-in hit_targets slice registers once into the defaults
// store (every session inherits it).
bool g_hitTargetsSliceRegistered = false;

std::shared_ptr<SessionScoped> scopedFor(uint32_t id) {
    std::lock_guard<std::mutex> lk(g_scopedMu);
    auto& sp = g_scoped[id];
    if (!sp) sp = std::make_shared<SessionScoped>();
    return sp;
}

// The store a Context-less engine/consumer call means: the sole live
// session, else defaults. (Direct mode and process-per-session streaming
// both have exactly one live session; unit tests usually have none.)
uint32_t lenientCurrentId() {
    const auto live = ge::liveSessionIds();
    return live.size() == 1 ? live.front() : 0u;
}

// The store an RPC addresses: explicit {"session": id} (validated live) >
// sole live session > defaults when none live > ambiguity error.
uint32_t rpcSessionId(const nlohmann::json& p) {
    if (p.is_object() && p.contains("session"))
        return detail::resolveSessionParam(p);
    const auto live = ge::liveSessionIds();
    if (live.size() == 1) return live.front();
    if (live.empty()) return 0;  // defaults store (tests / pre-session)
    throw Error{-32602,
                "ambiguous: multiple live sessions - name one with {\"session\": <id>}"};
}

// Time-control / perf / pump per-store helpers.
float applyTimeControlFor(uint32_t sid, float realDt) {
    auto sc = scopedFor(sid);
    if (sc->tcPaused.load()) {
        if (sc->tcStepFrames.load() > 0) {
            sc->tcStepFrames.fetch_sub(1);
            return kStepDt;     // advance exactly one frame; re-holds at 0
        }
        return 0.0f;            // held: render + input continue, no sim advance
    }
    return realDt * sc->tcSpeed.load();
}

nlohmann::json perfAccumulateFor(uint32_t sid, float frameMs) {
    auto sc = scopedFor(sid);
    std::lock_guard<std::mutex> lk(sc->perfMu);
    sc->perfAccumMs += frameMs;
    sc->perfFrames  += 1;
    if (sc->perfAccumMs < kPerfWindowMs) return nullptr;  // inside the window
    nlohmann::json samples = nlohmann::json::object();
    samples["frame_ms"] = sc->perfAccumMs / float(sc->perfFrames);
    for (const auto& kv : sc->perfCounters) samples[kv.first] = kv.second;
    sc->perfAccumMs = 0.0f;
    sc->perfFrames  = 0;
    return samples;
}

void pumpFor(uint32_t sid) {
    auto sc = scopedFor(sid);
    for (;;) {
        std::function<void()> task;
        {
            std::lock_guard<std::mutex> lk(sc->taskMu);
            if (sc->tasks.empty()) break;
            task = std::move(sc->tasks.front());
            sc->tasks.pop_front();
        }
        task();
    }
}

// 🎯T175.2 The session the current game-thread task is serving (set around
// slice-getter invocation so collectPublishedHitTargets can read the
// addressed session's Context). Game-thread only; 0 = none.
uint32_t g_currentRpcSession = 0;

// Marshal `fn` onto session `sid`'s game thread, block until it runs,
// return its result. `fn`'s exceptions propagate back to the caller (the
// dispatcher turns them into a JSON-RPC error). Caller's stack outlives
// the task (it blocks on the future), so the by-reference capture is safe.
nlohmann::json runOnGameThread(uint32_t sid, const std::function<nlohmann::json()>& fn) {
    auto scoped = scopedFor(sid);
    std::promise<nlohmann::json> prom;
    auto fut = prom.get_future();
    {
        std::lock_guard<std::mutex> lk(scoped->taskMu);
        scoped->tasks.push_back([&, sid] {
            g_currentRpcSession = sid;
            try { prom.set_value(fn()); }
            catch (...) { prom.set_exception(std::current_exception()); }
            g_currentRpcSession = 0;
        });
    }
    return fut.get();
}

// Registered request handlers, keyed by method name. Populated before
// installFromEnv (single-threaded), read-only on the worker thread after.
std::unordered_map<std::string, Handler>& handlers() {
    static std::unordered_map<std::string, Handler> h;
    return h;
}

// Optional discovery metadata for app-registered methods (example_params/doc).
// Keyed by method name; absent → bare-string hello entry.
struct MethodMeta {
    nlohmann::json example_params;
    std::string doc;
};
std::unordered_map<std::string, MethodMeta>& methodMeta() {
    static std::unordered_map<std::string, MethodMeta> m;
    return m;
}

// dialTCP attempts a single TCP connect to host:port. On failure the
// last errno is captured in *outErrno (when non-null) so callers can
// surface a useful diagnostic — the historical one-line
// "appchannel: connect to {}:{} failed" gave no signal whether the
// failure was ECONNREFUSED (listener down), EHOSTUNREACH (LAN
// unreachable / iOS local-network permission denial), ETIMEDOUT
// (network blip), or anything else.
int dialTCP(const std::string& host, int port, int* outErrno, int timeoutMs = 0) {
    if (outErrno) *outErrno = 0;
    addrinfo hints{};
    hints.ai_family   = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    int gai = getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res);
    if (gai != 0) {
        // getaddrinfo doesn't set errno; surface the gai-specific code
        // in outErrno (negative to disambiguate from POSIX errno values).
        if (outErrno) *outErrno = -gai;
        return -1;
    }
    int fd = -1;
    int lastErr = 0;
    for (addrinfo* a = res; a; a = a->ai_next) {
        fd = ::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (fd < 0) { lastErr = errno; continue; }
        if (timeoutMs <= 0) {
            if (::connect(fd, a->ai_addr, a->ai_addrlen) == 0) {
                lastErr = 0;
                break;
            }
            lastErr = errno;
        } else {
            // Bounded: an address that no longer answers (a launch's, long
            // after its spyder went away) must not hold the thread for the
            // kernel's connect timeout, minutes.
            const int flags = ::fcntl(fd, F_GETFL, 0);
            ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
            int rc = ::connect(fd, a->ai_addr, a->ai_addrlen);
            if (rc != 0 && errno == EINPROGRESS) {
                pollfd p{fd, POLLOUT, 0};
                const int ready = ::poll(&p, 1, timeoutMs);
                if (ready == 0) {
                    lastErr = ETIMEDOUT;
                } else if (ready > 0) {
                    int soErr = 0;
                    socklen_t len = sizeof soErr;
                    ::getsockopt(fd, SOL_SOCKET, SO_ERROR, &soErr, &len);
                    lastErr = soErr;
                    if (soErr == 0) rc = 0;
                } else {
                    lastErr = errno;
                }
            } else if (rc != 0) {
                lastErr = errno;
            }
            if (rc == 0) {
                ::fcntl(fd, F_SETFL, flags);
                lastErr = 0;
                break;
            }
        }
        ::close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0 && outErrno) *outErrno = lastErr;
    return fd;
}

class Channel {
public:
    // Never destroyed: its threads are detached and the dial-in one redials
    // for the life of the process, so a static destructor at exit would
    // destroy sendMu_ under it (lock on a destroyed mutex aborts).
    static Channel& instance() {
        static Channel* c = new Channel;
        return *c;
    }

    // `launch` is the address a spyder launch injected (SPYDER_APP_CHANNEL),
    // served once. `dial` is the standing dial-in address a dev build baked
    // in (SPYDER_DIAL): the app keeps that channel open itself, redialling
    // with backoff whenever it drops, for the life of the process. With both,
    // the launch goes first and dial-in takes over when it ends or fails.
    // `key` is the public key of the spyder this build was made for
    // (SPYDER_KEY; peer_proof.h), empty when the build carries none.
    void start(std::pair<std::string, int> launch, std::pair<std::string, int> dial,
               std::string key, std::string app, std::string ver) {
        if (started_.exchange(true)) return;
        launch_ = std::move(launch);
        dial_   = std::move(dial);
        key_    = std::move(key);
        dials_.store(dial_.second > 0);
        app_  = std::move(app);
        ver_  = std::move(ver);
        // Dev-only; detached — the OS reaps both on process exit. The receiver
        // owns the socket reads + request dispatch; the sender drains queued
        // pushes so the game thread never blocks on the socket (🎯T92.1/T92.4).
        std::thread([this] { run(); }).detach();
        std::thread([this] { senderLoop(); }).detach();
    }

    bool active() const { return live_.load(); }

    // Who the live peer is to spoken commentary.
    detail::VoicePeer voicePeer() const {
        if (!live_.load()) return detail::VoicePeer::None;
        if (voice_.load()) return detail::VoicePeer::Owner;
        if (!dialLeg_.load()) return detail::VoicePeer::Launch;
        return served_.load() ? detail::VoicePeer::Local : detail::VoicePeer::Unproven;
    }

    // Whether this build has a standing dial-in address.
    bool dials() const { return dials_.load(); }

    int launchConnectAttemptsForTest() const { return launchConnectAttempts_.load(); }

    void setBeforePushWriteForTest(std::function<void(const nlohmann::json&)> hook) {
        std::lock_guard<std::mutex> lk(queueMu_);
        beforePushWriteForTest_ = std::move(hook);
    }

    // Enqueue an async push ({method, params}); never blocks on the socket.
    // Dropped if the channel isn't live, if its peer is not one this build
    // serves (what the app says is a power too: its log, its state), or if
    // the backlog hits kMaxQueued (oldest first) so a stalled listener can't
    // grow memory without bound.
    void push(const std::string& method, nlohmann::json params) {
        if (!live_.load() || !served_.load()) return;
        nlohmann::json env{{"method", method}, {"params", std::move(params)}};
        {
            std::lock_guard<std::mutex> lk(queueMu_);
            if (sendQueue_.size() >= kMaxQueued) sendQueue_.pop_front();
            sendQueue_.push_back(std::move(env));
        }
        queueCv_.notify_one();
    }

    // Block until the push queue is fully drained to the socket. Used by the
    // app_flush handler as a precondition for app_quit.
    void flush() {
        std::unique_lock<std::mutex> lk(queueMu_);
        drainedCv_.wait(lk, [this] { return sendQueue_.empty() && !sendingPush_; });
    }

    // 🎯T136 Bounded flush before shutdown or on the crash path. The last
    // push may have left the queue while its socket write is still in flight.
    void flushFor(int timeoutMs) {
        std::unique_lock<std::mutex> lk(queueMu_);
        drainedCv_.wait_for(lk, std::chrono::milliseconds(timeoutMs),
                            [this] { return sendQueue_.empty() && !sendingPush_; });
    }

    // 🎯T254 App → spyder request: send {id, method, params} and wait up to
    // timeoutMs for the reply. Blocks the calling thread, never the receiver
    // (which fulfils the reply). False with *error set when the channel is
    // down, drops before the reply, spyder answers an error, or time runs out.
    //
    // Requests go only to the spyder this build dials itself (the baked
    // SPYDER_DIAL, which no launch extra can change): a launch's
    // SPYDER_APP_CHANNEL may name any listener, LAN included, and is never
    // asked for anything (callsOpen_ is set only on the dial-in leg).
    bool call(const std::string& method, nlohmann::json params, nlohmann::json* result,
              std::string* error, int timeoutMs) {
        auto fail = [&](std::string why) {
            if (error) *error = std::move(why);
            return false;
        };
        auto slot = std::make_shared<Reply>();
        const std::uint64_t id = nextId_++;
        {
            // Registered under the same lock failCalls closes, so a call
            // that races the socket dropping fails now instead of waiting
            // out its timeout.
            std::lock_guard<std::mutex> lk(callMu_);
            if (!callsOpen_) return fail(dialLeg_.load() ? "channel not live" : "not the dial-in channel");
            calls_[id] = slot;
        }
        if (!sendFrame(nlohmann::json{{"id", id}, {"method", method}, {"params", std::move(params)}})) {
            std::lock_guard<std::mutex> lk(callMu_);
            calls_.erase(id);
            return fail("send failed");
        }
        std::unique_lock<std::mutex> lk(callMu_);
        const bool done = callCv_.wait_for(lk, std::chrono::milliseconds(timeoutMs),
                                           [&] { return slot->done; });
        calls_.erase(id);
        if (!done) return fail("no reply within " + std::to_string(timeoutMs) + " ms");
        if (!slot->error.empty()) return fail(slot->error);
        if (result) *result = std::move(slot->result);
        return true;
    }

private:
    // Bounded retry across the dial — the first attempt can lose to a
    // race (spyder listener up but routed late after device wake), or
    // to the iOS local-network permission prompt (silent EHOSTUNREACH
    // until the user taps Allow). Schedule: 0/200/700/1700/3700/8700ms,
    // total ~9s. errno is logged per attempt so the failure mode is
    // diagnosable instead of "connect failed" with no signal.
    void run() {
        if (launch_.second > 0) {
            host_ = launch_.first;
            port_ = launch_.second;
            // With a dial-in leg to fall back on, the launch leg is a short
            // try: a launch can be stale (Android relaunches a task with its
            // original intent) and must not hold off the standing channel.
            runOnce(dial_.second > 0 ? kLaunchLegAttempts : 0,
                    dial_.second > 0 ? kLaunchLegConnectMs : 0);
        }
        if (dial_.second <= 0) {
            stopSender();
            return;
        }
        // Dial-in: spyder may be restarting, the Mac asleep or the tailnet
        // down. Retry for the life of the process, quickly at first, then
        // every kMaxRedialMs; a session that went live resets the backoff.
        host_ = dial_.first;
        port_ = dial_.second;
        dialLeg_.store(true);  // from here on, the only leg app requests use
        SPDLOG_INFO("appchannel: dial-in to {}:{}", host_, port_);
        static constexpr int kMaxRedialMs = 30000;
        int waitMs = 1000;
        for (;;) {
            if (runOnce()) waitMs = 1000;
            std::this_thread::sleep_for(std::chrono::milliseconds(waitMs));
            waitMs = std::min(waitMs * 2, kMaxRedialMs);
        }
    }

    // How hard the launch leg tries when a dial-in leg waits behind it:
    // three connects (0/200/500 ms apart), each bounded.
    static constexpr int kLaunchLegAttempts = 3;
    static constexpr int kLaunchLegConnectMs = 1500;

    // One connection: dial, hello, serve until the socket drops. Returns
    // whether the session went live. maxAttempts 0: the full ladder;
    // connectMs 0: connect blocks as the OS decides.
    bool runOnce(int maxAttempts = 0, int connectMs = 0) {
        static constexpr int kBackoffsMs[] = {200, 500, 1000, 2000, 5000};
        constexpr int kFullAttempts = sizeof(kBackoffsMs) / sizeof(kBackoffsMs[0]) + 1;
        const int kAttempts = maxAttempts > 0 ? std::min(maxAttempts, kFullAttempts) : kFullAttempts;
        int lastErr = 0;
        for (int attempt = 0; attempt < kAttempts; ++attempt) {
            if (attempt > 0) {
                std::this_thread::sleep_for(
                    std::chrono::milliseconds(kBackoffsMs[attempt - 1]));
            }
            if (!dialLeg_.load()) ++launchConnectAttempts_;
            const int fd = dialTCP(host_, port_, &lastErr, connectMs);
            {
                std::lock_guard<std::mutex> lk(sendMu_);
                fd_ = fd;
            }
            if (fd >= 0) break;
            const char* reason = lastErr < 0
                ? gai_strerror(-lastErr)
                : std::strerror(lastErr);
            SPDLOG_WARN("appchannel: connect to {}:{} failed (attempt {}/{}, errno={}: {})",
                        host_, port_, attempt + 1, kAttempts, lastErr, reason);
        }
        if (fd_ < 0) {
            const char* reason = lastErr < 0
                ? gai_strerror(-lastErr)
                : std::strerror(lastErr);
            SPDLOG_WARN(
                "appchannel: giving up after {} attempts (last errno={}: {}). "
                "If this is iOS, check that NSLocalNetworkUsageDescription is "
                "declared in Info.plist and the local-network permission was "
                "granted; otherwise check that spyder is up and the listener "
                "address matches SPYDER_APP_CHANNEL.",
                kAttempts, lastErr, reason);
            return false;
        }
        wentLive_.store(false);
        served_.store(false);
        voice_.store(false);
        nonce_ = peer::freshNonce();
        // hello: advertise the methods we handle and the state slices
        // consumers registered (before ge::run). Mixed method descriptors:
        // bare string, or {name, example_params?, doc?} when registerMethod
        // volunteered discovery metadata (spyder app_methods / app_call).
        std::vector<detail::MethodAdvert> methodList;
        methodList.reserve(handlers().size());
        for (const auto& kv : handlers()) {
            detail::MethodAdvert a;
            a.name = kv.first;
            auto it = methodMeta().find(kv.first);
            if (it != methodMeta().end()) {
                a.example_params = it->second.example_params;
                a.doc = it->second.doc;
            }
            methodList.push_back(std::move(a));
        }
        nlohmann::json methods = detail::buildMethodDescriptors(methodList);
        // 🎯T116 Build mixed slice descriptors: bare name, or {name, example}
        // for slices that volunteered one. buildSliceDescriptors is pure (unit-
        // tested in appchannel_test.cpp against spyder's SliceDescriptor forms).
        // 🎯T175.2 union: defaults ∪ every live session's slices
        // (session entry wins for the example on a name collision).
        std::unordered_map<std::string, nlohmann::json> sliceUnion;
        auto addSlices = [&](uint32_t sid) {
            auto sc = scopedFor(sid);
            for (const auto& kv : sc->slices) {
                auto ex = sc->sliceExamples.find(kv.first);
                sliceUnion[kv.first] =
                    ex != sc->sliceExamples.end() ? ex->second : nlohmann::json(nullptr);
            }
        };
        addSlices(0);
        for (uint32_t sid : ge::liveSessionIds()) addSlices(sid);
        std::vector<std::pair<std::string, nlohmann::json>> sliceList(
            sliceUnion.begin(), sliceUnion.end());
        nlohmann::json slices = detail::buildSliceDescriptors(sliceList);
        sendFrame(nlohmann::json{
            {"id", nextId_++},
            {"method", "hello"},
            {"params", helloIdentity({{"app_name", app_}, {"app_version", ver_},
                        {"methods", methods}, {"slices", slices},
                        // 🎯T175.1 live session ids, so spyder can list and
                        // address sessions in this process.
                        {"sessions", ge::liveSessionIds()},
                        // spyder signs this to prove itself (admit()).
                        {"nonce", nonce_}})}});

        for (;;) {
            nlohmann::json msg;
            if (!recvFrame(msg)) break;
            // dispatch reads fields only through the checked accessors
            // below; this is the backstop, so a frame of the wrong shape
            // ends the session instead of std::terminate on this thread.
            try {
                dispatch(msg);
            } catch (const std::exception& e) {
                SPDLOG_WARN("appchannel: malformed frame from spyder ({}); closing", e.what());
                break;
            }
        }
        live_.store(false);
        served_.store(false);
        voice_.store(false);
        detail::commentaryChannelDown();  // never a microphone with nobody listening
        failCalls("channel closed");
        {
            // Pushes queued for the dead socket mean nothing to the next
            // session's spyder; drop them rather than replay stale state.
            std::lock_guard<std::mutex> lk(queueMu_);
            sendQueue_.clear();
        }
        drainedCv_.notify_all();
        {
            std::lock_guard<std::mutex> lk(sendMu_);
            if (fd_ >= 0) { ::close(fd_); fd_ = -1; }
        }
        SPDLOG_INFO("appchannel: channel closed");
        // A peer that refuses the hello must not be redialled every second.
        return wentLive_.exchange(false);
    }

    // A dial-in session is keyed by bundle id and device, which spyder knows
    // for a launch but not for an app that connects on its own. The platform
    // layer exports them (Android: ge.GeActivity.passLaunchEnv).
    nlohmann::json helloIdentity(nlohmann::json params) {
        auto env = [](const char* k) -> std::string {
            const char* v = std::getenv(k);
            return v ? v : "";
        };
        const auto bundle = env("GE_BUNDLE_ID");
        if (!bundle.empty()) params["bundle_id"] = bundle;
        const auto proof = peer::launchProof(env("SPYDER_APP_CHANNEL_TOKEN"), nonce_, bundle, dialLeg_.load());
        if (!proof.empty()) params["launch_proof"] = proof;
        // 🎯T254 The installed build's versionCode, so spyder shows which build
        // a dial-in is running (the self-updater's whole point).
        if (auto v = env("GE_VERSION_CODE"); !v.empty()) {
            try {
                params["version_code"] = std::stoll(v);
            } catch (...) {
            }
        }
        nlohmann::json device = nlohmann::json::object();
        if (auto m = env("GE_DEVICE_MODEL"); !m.empty()) device["model"] = m;
        if (auto m = env("GE_DEVICE_MANUFACTURER"); !m.empty()) device["manufacturer"] = m;
        if (!device.empty()) params["device"] = device;
        return params;
    }

    // Sender thread: drain queued pushes onto the wire. Frame writes share
    // sendMu_ with the receiver thread's request responses.
    void senderLoop() {
        for (;;) {
            nlohmann::json env;
            std::function<void(const nlohmann::json&)> beforeWrite;
            {
                std::unique_lock<std::mutex> lk(queueMu_);
                queueCv_.wait(lk, [this] { return senderStop_ || !sendQueue_.empty(); });
                if (senderStop_ && sendQueue_.empty()) return;
                env = std::move(sendQueue_.front());
                sendQueue_.pop_front();
                sendingPush_ = true;
                beforeWrite = beforePushWriteForTest_;
            }
            if (beforeWrite) beforeWrite(env);
            sendFrame(env);  // holds sendMu_ for the actual write
            {
                std::lock_guard<std::mutex> lk(queueMu_);
                sendingPush_ = false;
                if (sendQueue_.empty()) drainedCv_.notify_all();
            }
        }
    }

    void stopSender() {
        {
            std::lock_guard<std::mutex> lk(queueMu_);
            senderStop_ = true;
        }
        queueCv_.notify_all();
        drainedCv_.notify_all();
    }

    // Checked accessors for a frame from spyder: a field of another type
    // reads as absent, never as a json type_error.
    static const nlohmann::json* field(const nlohmann::json& m, const char* key) {
        if (!m.is_object()) return nullptr;
        auto it = m.find(key);
        return it == m.end() ? nullptr : &*it;
    }
    static std::string stringField(const nlohmann::json& m, const char* key) {
        const nlohmann::json* f = field(m, key);
        return f && f->is_string() ? f->get<std::string>() : std::string{};
    }

    // What the peer that answered the hello may do, from the proof in its
    // answer: {role, sig}, spyder's signature over this connection's nonce.
    // Asked once per connection, before it goes live, so neither a signature
    // seen on another connection nor a second answer on this one counts.
    void admit(const nlohmann::json& ack) {
        std::string role;
        const nlohmann::json* proof = field(ack, "proof");
        if (proof) {
            const std::string claimed = stringField(*proof, "role");
            const char* bundle = std::getenv("GE_BUNDLE_ID");
            if (peer::verify(key_, claimed, bundle ? bundle : "", nonce_, stringField(*proof, "sig"))) role = claimed;
        }
        nonce_.clear();
        const peer::Grant g = peer::grant(!key_.empty(), role, dialLeg_.load());
        voice_.store(g.voice);
        served_.store(g.served);
        if (!g.served) {
            SPDLOG_WARN("appchannel: the peer at {}:{} is not proved to be this build's spyder ({}); it is served nothing",
                        host_, port_,
                        key_.empty() ? "this build carries no spyder key"
                        : !proof     ? "it sent no proof: a spyder too old to sign, or not spyder"
                        : role.empty() ? "its proof does not verify: another Mac's spyder, a changed key, or not spyder"
                                       : "its proof is for another kind of connection");
        }
    }

    void dispatch(const nlohmann::json& msg) {
        if (!msg.is_object()) {
            SPDLOG_WARN("appchannel: ignoring a frame that is not a map");
            return;
        }
        const nlohmann::json* id = field(msg, "id");
        const nlohmann::json* method = field(msg, "method");
        const nlohmann::json* result = field(msg, "result");
        // hello response → channel goes live.
        if (!live_.load() && result && result->is_object() && field(*result, "spyder_version")) {
            admit(*result);
            live_.store(true);
            wentLive_.store(true);
            std::string sv = stringField(*result, "spyder_version");
            SPDLOG_INFO("appchannel: handshake ok (spyder {})", sv.empty() ? "?" : sv);
            if (dialLeg_.load()) {
                {
                    std::lock_guard<std::mutex> lk(callMu_);
                    callsOpen_ = true;
                }
                devupdate::onChannelLive();
            }
            return;
        }
        // 🎯T254 reply to one of our own calls.
        if (id && !method) {
            const std::uint64_t n = id->is_number_unsigned() ? id->get<std::uint64_t>() : 0;
            {
                std::lock_guard<std::mutex> lk(callMu_);
                auto it = calls_.find(n);
                if (it == calls_.end()) return;  // the caller gave up
                auto& r = *it->second;
                r.done = true;
                if (const nlohmann::json* e = field(msg, "error"); e && !e->is_null()) {
                    r.error = stringField(*e, "message");
                    if (r.error.empty()) r.error = "spyder error";
                } else if (result) {
                    r.result = *result;
                }
            }
            callCv_.notify_all();
            return;
        }
        if (method && !method->is_string()) {
            SPDLOG_WARN("appchannel: ignoring a frame whose method is not a string");
            if (id) sendFrame(nlohmann::json{{"id", *id}, {"error", {{"code", -32600}, {"message", "method must be a string"}}}});
            return;
        }
        const std::string name = method ? method->get<std::string>() : std::string{};
        // 🎯T254 spyder → app push: a newer dev build is published. Heard
        // only from the dial-in spyder, like every other update message.
        if (!id && name == "build_offered") {
            if (dialLeg_.load()) {
                const nlohmann::json* p = field(msg, "params");
                devupdate::onOffer(p ? *p : nlohmann::json());
            }
            return;
        }
        // request from spyder → dispatch + respond.
        if (id && method) {
            const nlohmann::json* p = field(msg, "params");
            const nlohmann::json params = p ? *p : nlohmann::json::object();
            nlohmann::json resp{{"id", *id}};
            auto it = handlers().find(name);
            // The one gate every power passes, this file's, commentary's,
            // review mode's and the game's own alike (peer_proof.h).
            if (const char* why = peer::refusal({served_.load(), voice_.load()}, name)) {
                resp["error"] = {{"code", kErrRefusedPeer}, {"message", name + " " + why}};
            } else if (it == handlers().end()) {
                resp["error"] = {{"code", -32601}, {"message", "method not found: " + name}};
            } else {
                try {
                    resp["result"] = it->second(params);
                } catch (const Error& e) {
                    resp["error"] = {{"code", e.code}, {"message", e.message}};
                } catch (const std::exception& e) {
                    resp["error"] = {{"code", -32000}, {"message", e.what()}};
                }
            }
            sendFrame(resp);
        }
    }

    bool sendFrame(const nlohmann::json& env) {
        std::vector<std::uint8_t> body = nlohmann::json::to_msgpack(env);
        if (body.size() > kMaxBody) return false;
        const std::uint32_t len = static_cast<std::uint32_t>(body.size());
        const std::uint8_t hdr[4] = {
            static_cast<std::uint8_t>(len & 0xff),
            static_cast<std::uint8_t>((len >> 8) & 0xff),
            static_cast<std::uint8_t>((len >> 16) & 0xff),
            static_cast<std::uint8_t>((len >> 24) & 0xff)};
        std::lock_guard<std::mutex> lk(sendMu_);
        if (fd_ < 0) return false;
        return writeAll(hdr, 4) && writeAll(body.data(), body.size());
    }

    bool recvFrame(nlohmann::json& out) {
        std::uint8_t hdr[4];
        if (!readAll(hdr, 4)) return false;
        const std::uint32_t len = std::uint32_t(hdr[0]) | (std::uint32_t(hdr[1]) << 8)
                                | (std::uint32_t(hdr[2]) << 16) | (std::uint32_t(hdr[3]) << 24);
        if (len == 0 || len > kMaxBody) return false;
        std::vector<std::uint8_t> body(len);
        if (!readAll(body.data(), len)) return false;
        try {
            out = nlohmann::json::from_msgpack(body);
        } catch (const std::exception& e) {
            SPDLOG_WARN("appchannel: msgpack decode failed: {}", e.what());
            return false;
        }
        return true;
    }

    bool writeAll(const std::uint8_t* p, std::size_t n) {
        while (n) {
            ssize_t w = ::send(fd_, p, n, 0);
            if (w <= 0) return false;
            p += w;
            n -= static_cast<std::size_t>(w);
        }
        return true;
    }
    bool readAll(std::uint8_t* p, std::size_t n) {
        while (n) {
            ssize_t r = ::recv(fd_, p, n, 0);
            if (r <= 0) return false;
            p += r;
            n -= static_cast<std::size_t>(r);
        }
        return true;
    }

    static constexpr std::size_t kMaxQueued = 4096;
    // spyder's ErrCodePeerUnproved, and not its own refusal of a caller
    // (-32004): the method is not for this peer (peer_proof.h).
    static constexpr int kErrRefusedPeer = -32005;

    // A pending app → spyder call (see call()).
    struct Reply {
        bool done = false;
        nlohmann::json result;
        std::string error;
    };
    std::mutex callMu_;
    std::condition_variable callCv_;
    std::unordered_map<std::uint64_t, std::shared_ptr<Reply>> calls_;
    bool callsOpen_ = false;              // callMu_; a live dial-in session
    std::atomic<bool> dialLeg_{false};    // run() is on the baked SPYDER_DIAL

    // Wake every caller still waiting on a socket that is gone, and refuse
    // new ones until the next dial-in session is live.
    void failCalls(const std::string& why) {
        {
            std::lock_guard<std::mutex> lk(callMu_);
            callsOpen_ = false;
            for (auto& [id, r] : calls_) {
                if (!r->done) {
                    r->done = true;
                    r->error = why;
                }
            }
        }
        callCv_.notify_all();
    }

    std::pair<std::string, int> launch_, dial_;
    std::string key_;    // this build's spyder, by public key; set at start
    std::string nonce_;  // receiver thread: this connection's, until it is answered
    std::atomic<bool> dials_{false};
    std::atomic<bool> served_{false};  // peer::Grant of the live connection
    std::atomic<bool> voice_{false};
    std::atomic<bool> wentLive_{false};
    std::atomic<bool> started_{false};
    std::atomic<bool> live_{false};
    std::atomic<int> launchConnectAttempts_{0};
    std::atomic<std::uint64_t> nextId_{1};
    std::string host_, app_, ver_;
    int port_ = 0;
    int fd_ = -1;
    std::mutex sendMu_;

    // Async push queue, drained by senderLoop().
    std::mutex queueMu_;
    std::condition_variable queueCv_;
    std::condition_variable drainedCv_;
    std::deque<nlohmann::json> sendQueue_;
    std::function<void(const nlohmann::json&)> beforePushWriteForTest_;
    bool sendingPush_ = false;
    bool senderStop_ = false;
};

// "host:port" → {host, port}; port <= 0 on any parse failure. Splits on the
// last colon so bare IPv4 / hostnames work (bracketed IPv6 isn't supported —
// dev-only, localhost / LAN is the use case).
std::pair<std::string, int> parseTarget(const std::string& target) {
    const auto colon = target.rfind(':');
    if (colon == std::string::npos || colon == 0 || colon + 1 >= target.size()) return {"", 0};
    int port = 0;
    try {
        port = std::stoi(target.substr(colon + 1));
    } catch (...) {
        return {"", 0};
    }
    if (port <= 0 || port > 65535) return {"", 0};
    return {target.substr(0, colon), port};
}

// 🎯T119 Spyder's app-channel address: SPYDER_APP_CHANNEL=host:port. spyder's
// launch_app / deploy_app inject it; on Android ge.GeActivity lifts the launch
// Intent's string-extras into the process env via setenv before the native
// thread starts, so getenv() works the same on every platform.
//
// Dial-in: SPYDER_DIAL=host:port is spyder's standing address baked into a
// dev build (Android: the ge_spyder_dial resource). Without a launch-injected
// SPYDER_APP_CHANNEL the app dials it on every start and keeps the channel
// open. Same frames, hello and methods either way; only who opens the
// connection differs. SPYDER_KEY, baked beside it (ge_spyder_key), is that
// spyder's public key: what answers the dial must prove it holds the other
// half before it is served anything (peer_proof.h).
std::string envOr(const char* key) {
    const char* e = std::getenv(key);
    return e ? e : "";
}

// Coerce a JSON field to float, tolerating spyder's RPC passthrough
// delivering extra (non-schema) args as strings ("0.14") rather than JSON
// numbers. Returns dflt when the field is absent or unparseable.
float jnum(const nlohmann::json& p, const char* key, float dflt) {
    if (!p.is_object() || !p.contains(key)) return dflt;
    const auto& v = p[key];
    if (v.is_number()) return v.get<float>();
    if (v.is_string()) {
        try { return std::stof(v.get<std::string>()); }
        catch (...) { return dflt; }
    }
    return dflt;
}

// Push an SDL event of just a type onto SDL's (thread-safe) event queue, so
// it surfaces in the consumer's next pumpEvents indistinguishably from a real
// OS event. Used for the lifecycle injections that map cleanly to SDL events.
void pushSdlType(Uint32 type) {
    SDL_Event e{};
    e.type = type;
    SDL_PushEvent(&e);
}

// Register ge-owned method handlers. Idempotent and consumer-friendly: a
// method already registered (e.g. by a consumer overriding "ping", or a
// re-entry) is left untouched.
void registerBuiltins() {
    auto reg = [](const char* name, Handler h) {
        if (handlers().find(name) == handlers().end())
            handlers().emplace(name, std::move(h));
    };
    const nlohmann::json kAck = nlohmann::json::object();

    // ── liveness ──
    // Echo the app's wall-clock millis so spyder's app_ping reports a real
    // round-trip timestamp (its documented "the timestamp the app saw").
    reg("ping", [](const nlohmann::json&) {
        const auto now = std::chrono::system_clock::now().time_since_epoch();
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
        return nlohmann::json{{"ts", static_cast<std::int64_t>(ms)}};
    });

    // Direct-mode test output control; independent of saved music preferences
    // and lifecycle pause/resume. It applies to the process's registered devices.
    reg("audio_set_muted", [](const nlohmann::json& p) {
        if (!p.contains("muted") || !p["muted"].is_boolean())
            throw Error{-32602, "audio_set_muted requires boolean muted"};
        if (!ge::audio::setOutputMuted(p["muted"].get<bool>()))
            throw Error{-32000, "audio_set_muted: SDL device gain operation failed"};
        return nlohmann::json{{"muted", ge::audio::outputMuted()}, {"scope", "process"}};
    });
    reg("audio_status", [](const nlohmann::json&) {
        return nlohmann::json{{"muted", ge::audio::outputMuted()}, {"scope", "process"}};
    });

    // Spoken play-test commentary (src/commentary.cpp): commentary_set,
    // commentary_status, commentary_feed.
    detail::registerCommentaryMethods(reg);

    // 🎯T205.1 Live sokol objects per pool, and sokol's commit count. A
    // soak that folds and unfolds a running app reads this before and after
    // and checks the counts come back (no resource leaked by a surface
    // rebuild) and the commit count moved (the app is still drawing, not
    // frozen on its last frame). Read on the game thread: sokol is not
    // thread-safe. Process-wide (one sokol device per process).
    reg("gfx_stats", [](const nlohmann::json& p) {
        return runOnGameThread(rpcSessionId(p), [] {
            if (!sg_isvalid()) throw Error{-32000, "gfx_stats: sokol is not set up"};
            const sg_stats s = sg_query_stats();
            auto pool = [](const sg_total_resource_stats& r) {
                return nlohmann::json{{"alive", r.alive}, {"free", r.free}};
            };
            return nlohmann::json{
                {"commits", s.prev_frame.frame_index},
                {"buffers", pool(s.total.buffers)},
                {"images", pool(s.total.images)},
                {"samplers", pool(s.total.samplers)},
                {"views", pool(s.total.views)},
                {"shaders", pool(s.total.shaders)},
                {"pipelines", pool(s.total.pipelines)},
            };
        });
    });

    // ── tweaks (🎯T91.2) ──
    // Expose the shared `tweak::` library over the app-channel so a
    // direct-mode app is tunable from spyder WITHOUT a separate broker daemon — this is what
    // lets the control plane live in spyder rather than a ge-side daemon. list/get
    // use the exact `tweak::allToJson` serialisation spyder app-channel proxies, so
    // the shapes match; set/reset apply + persist through the tweak DB.
    reg("tweak_list", [](const nlohmann::json&) {
        return nlohmann::json::parse(tweak::allToJson());
    });
    reg("tweak_get", [](const nlohmann::json& p) -> nlohmann::json {
        if (!p.contains("name"))
            throw Error{-32602, "tweak_get: 'name' is required"};
        const std::string name = p["name"].get<std::string>();
        for (auto& t : nlohmann::json::parse(tweak::allToJson()))
            if (t.value("name", std::string{}) == name) return t;
        throw Error{-32602, "tweak_get: no such tweak: " + name};
    });
    reg("tweak_set", [](const nlohmann::json& p) -> nlohmann::json {
        if (!p.contains("name") || !p.contains("value"))
            throw Error{-32602, "tweak_set: 'name' and 'value' are required"};
        if (!tweak::parseAndApply(p.dump()))
            throw Error{-32602, "tweak_set: no such tweak or invalid value: " +
                                    p.value("name", std::string{})};
        // Return the updated entry (JSON) — richer than a bare text ack; the
        // harness records this as an intentional divergence (Goodhart guard).
        const std::string name = p["name"].get<std::string>();
        for (auto& t : nlohmann::json::parse(tweak::allToJson()))
            if (t.value("name", std::string{}) == name) return t;
        return nlohmann::json::object();
    });
    reg("tweak_reset", [](const nlohmann::json& p) -> nlohmann::json {
        // {"name":..} resets one, {"all":true} resets all — same payload the old broker
        // forwards, applied locally via the shared library. Returns the fresh
        // list so the caller sees the result in one round-trip.
        tweak::parseAndReset(p.dump());
        return nlohmann::json::parse(tweak::allToJson());
    });

    // ── lifecycle ──
    // quit: enqueue SDL_QUIT → the run loop exits via shouldQuit(), onShutdown
    // runs, process exits 0 (no macOS crash notification). Acked before the
    // main thread processes the event, so spyder sees the ack.
    reg("quit", [kAck](const nlohmann::json&) {
        pushSdlType(SDL_EVENT_QUIT);
        return kAck;
    });
    // flush: drain the wire sender, then ack (precondition for app_quit).
    reg("flush", [kAck](const nlohmann::json&) {
        Channel::instance().flush();
        return kAck;
    });
    // backgrounded / foregrounded: post the SDL lifecycle events the engine
    // already acts on (🎯T7/T88 audio + render gating).
    reg("backgrounded", [kAck](const nlohmann::json&) {
        pushSdlType(SDL_EVENT_DID_ENTER_BACKGROUND);
        return kAck;
    });
    reg("foregrounded", [kAck](const nlohmann::json&) {
        pushSdlType(SDL_EVENT_DID_ENTER_FOREGROUND);
        return kAck;
    });
    // low_memory_warning: routed through the engine's pending-warning atomic
    // (see render/LifecycleInject.h) rather than an SDL event, to avoid double-
    // firing the iOS observer. iOS reports a single ungraded warning → Critical.
    reg("low_memory_warning", [kAck](const nlohmann::json&) {
        ge::detail::injectMemoryWarning(MemoryPressureLevel::Critical);
        return kAck;
    });

    // ── time-control ── (read by the run loop via applyTimeControl)
    reg("pause", [kAck](const nlohmann::json& p) {
        auto sc = scopedFor(rpcSessionId(p));  // 🎯T175.10 "pause" = one session
        sc->tcStepFrames.store(0);
        sc->tcPaused.store(true);
        return kAck;
    });
    reg("resume", [kAck](const nlohmann::json& p) {
        auto sc = scopedFor(rpcSessionId(p));
        sc->tcStepFrames.store(0);
        sc->tcSpeed.store(1.0f);    // "resume normal pacing" — clear any speed
        sc->tcPaused.store(false);
        return kAck;
    });
    reg("step", [kAck](const nlohmann::json& p) {
        auto sc = scopedFor(rpcSessionId(p));
        int frames = (p.is_object() && p.contains("frames")) ? p.value("frames", 1) : 1;
        if (frames < 1) frames = 1;
        sc->tcStepFrames.store(frames);
        sc->tcPaused.store(true);   // step implies "advance N then re-pause"
        return kAck;
    });
    reg("speed", [kAck](const nlohmann::json& p) {
        auto sc = scopedFor(rpcSessionId(p));
        float m = (p.is_object() && p.contains("multiplier")) ? p.value("multiplier", 1.0f) : 1.0f;
        if (m < 0.0f) m = 0.0f;
        sc->tcSpeed.store(m);       // orthogonal to pause; inert while paused
        return kAck;
    });

    // ── input injection (🎯T92.3) ──
    // Fabricate an SDL_Event and SDL_PushEvent it. SDL's event queue is
    // thread-safe, so the event surfaces in the consumer's onEvent on the
    // next pumpEvents indistinguishably from a real OS event — including the
    // engine's own transforms (sensor → screen-frame rotation, refresh-rate
    // press tracking). Touch coords are normalized 0–1 exactly as SDL
    // delivers real touches, so ge::input::fromSdl denormalizes them against
    // the surface size like any real finger. 🎯T231: finger coordinates are
    // in the app's frame (its hit targets and app-channel screenshots), so a
    // rotated presentation leaves them unturned; accel is device frame.
    reg("input_inject", [kAck](const nlohmann::json& p) {
        if (!p.is_object() || !p.contains("type"))
            throw Error{-32602, "input_inject: missing 'type'"};
        const std::string type = p.value("type", std::string{});
        SDL_Event e{};
        if (type == "finger_down" || type == "finger_up" || type == "finger_motion") {
            e.type = (type == "finger_down")  ? SDL_EVENT_FINGER_DOWN
                   : (type == "finger_up")    ? SDL_EVENT_FINGER_UP
                                              : SDL_EVENT_FINGER_MOTION;
            e.tfinger.touchID  = ge::detail::kAppChannelTouchId;  // frame coordinates (🎯T231)
            e.tfinger.fingerID = static_cast<SDL_FingerID>(jnum(p, "id", 1.0f));
            e.tfinger.x        = jnum(p, "x", 0.0f);
            e.tfinger.y        = jnum(p, "y", 0.0f);
            e.tfinger.dx       = jnum(p, "dx", 0.0f);
            e.tfinger.dy       = jnum(p, "dy", 0.0f);
            e.tfinger.pressure = jnum(p, "pressure", 1.0f);
        } else if (type == "key_down" || type == "key_up") {
            const std::string key = p.value("key", std::string{});
            const SDL_Keycode kc = SDL_GetKeyFromName(key.c_str());
            if (kc == SDLK_UNKNOWN)
                throw Error{-32602, "input_inject: unknown key '" + key + "'"};
            e.type         = (type == "key_down") ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
            e.key.scancode = SDL_GetScancodeFromKey(kc, nullptr);
            e.key.key      = kc;
            e.key.mod      = SDL_KMOD_NONE;
            e.key.down     = (type == "key_down");
            e.key.repeat   = false;
        } else if (type == "accel") {
            // Device-frame acceleration; engine rotates to screen frame in
            // pumpEvents. Prefer value=[x,y,z]; x/y/z still accepted.
            float ax = 0.f, ay = 0.f, az = 0.f;
            if (p.contains("value") && p["value"].is_array() && p["value"].size() >= 3) {
                ax = p["value"][0].get<float>();
                ay = p["value"][1].get<float>();
                az = p["value"][2].get<float>();
            } else {
                ax = jnum(p, "x", 0.0f);
                ay = jnum(p, "y", 0.0f);
                az = jnum(p, "z", 0.0f);
            }
            e.type           = SDL_EVENT_SENSOR_UPDATE;
            e.sensor.which   = static_cast<SDL_SensorID>(ge::detail::kSyntheticAccelWhich);
            e.sensor.data[0] = ax;
            e.sensor.data[1] = ay;
            e.sensor.data[2] = az;
            // While suppressed: update latch so pumpEvents re-asserts each frame.
            if (ge::detail::accelStreamMode(rpcSessionId(p)) == ge::detail::SensorStreamMode::Override) {
                ge::detail::setAccelLatch(rpcSessionId(p), ax, ay, az);
            }
        } else {
            throw Error{-32602, "input_inject: unknown type '" + type + "'"};
        }
        SDL_PushEvent(&e);
        return kAck;
    });

    // ── sensor stream authority (one concern per method; sticky suppress) ──
    //   sensor_suppress   {sensor?}              — drop real samples (sticky)
    //   sensor_set        {sensor?, value=[x,y,z]} — set scripted sample (while suppressed)
    //   sensor_unsuppress {sensor?}              — restore real device stream
    //   sensor_status     {sensor?}              — query {suppressed, value?}
    // Only "accel" today. Touch/keys never affected. suppress does NOT set a value.
    auto requireAccel = [](const nlohmann::json& p) {
        const std::string sensor = p.value("sensor", std::string{"accel"});
        if (sensor != "accel")
            throw Error{-32602, "unknown sensor '" + sensor + "' (supported: accel)"};
        return sensor;
    };
    auto parseValue3 = [](const nlohmann::json& p, float& x, float& y, float& z) {
        if (!p.contains("value") || !p["value"].is_array() || p["value"].size() < 3)
            throw Error{-32602, "value must be a 3-number array [x,y,z]"};
        x = p["value"][0].get<float>();
        y = p["value"][1].get<float>();
        z = p["value"][2].get<float>();
    };
    auto statusJson = [](uint32_t sid) -> nlohmann::json {
        using M = ge::detail::SensorStreamMode;
        const auto m = ge::detail::accelStreamMode(sid);
        nlohmann::json out{{"sensor", "accel"},
                           {"suppressed", m != M::Passthrough}};
        float x, y, z;
        if (m == M::Mute) {
            out["value"] = nlohmann::json::array({0.0, 0.0, 0.0});
        } else if (ge::detail::accelLatch(sid, x, y, z)) {
            out["value"] = nlohmann::json::array({x, y, z});
        }
        return out;
    };

    reg("sensor_suppress", [requireAccel, statusJson](const nlohmann::json& p) {
        requireAccel(p);
        // Sticky until sensor_unsuppress. Does not set a sample.
        ge::detail::setAccelStreamMode(rpcSessionId(p), ge::detail::SensorStreamMode::Override);
        return statusJson(rpcSessionId(p));
    });
    reg("sensor_set", [requireAccel, parseValue3, statusJson](const nlohmann::json& p) {
        requireAccel(p);
        if (ge::detail::accelStreamMode(rpcSessionId(p)) == ge::detail::SensorStreamMode::Passthrough)
            throw Error{-32602, "sensor_set: sensor is not suppressed "
                                "(call sensor_suppress first)"};
        float x, y, z;
        parseValue3(p, x, y, z);
        ge::detail::setAccelLatch(rpcSessionId(p), x, y, z);
        // Ensure we re-assert latch (not mute/neutral-only).
        ge::detail::setAccelStreamMode(rpcSessionId(p), ge::detail::SensorStreamMode::Override);
        return statusJson(rpcSessionId(p));
    });
    reg("sensor_unsuppress", [requireAccel, statusJson](const nlohmann::json& p) {
        requireAccel(p);
        ge::detail::setAccelStreamMode(rpcSessionId(p), ge::detail::SensorStreamMode::Passthrough);
        return statusJson(rpcSessionId(p));
    });
    reg("sensor_status", [requireAccel, statusJson](const nlohmann::json& p) {
        requireAccel(p);
        return statusJson(rpcSessionId(p));
    });

    // ── per-instance metrics ring (🎯T166) ──
    // All Scope ring mutations/reads must run on the game thread: Application
    // assigns + endFrame there; channel worker must not race them.
    auto resolveMetricsScope = [](const nlohmann::json& p) -> ge::metrics::Scope* {
        if (p.contains("instance") && p["instance"].is_string()) {
            auto* s = ge::metrics::Scope::find(p["instance"].get<std::string>());
            if (!s)
                throw Error{-32602, "metrics: unknown instance"};
            return s;
        }
        // T175.9 resolve within the addressed session first (its own scopes
        // plus untagged process-wide ones) before declaring ambiguity.
        auto all = ge::metrics::Scope::all(rpcSessionId(p));
        if (all.empty())
            throw Error{-32601, "metrics: no Scope registered (create ge::metrics::Scope per instance)"};
        if (all.size() > 1)
            throw Error{-32602, "metrics: multiple instances; pass 'instance' id"};
        return all[0];
    };
    reg("metrics_list", [resolveMetricsScope](const nlohmann::json& p) {
        return runOnGameThread(rpcSessionId(p), [resolveMetricsScope, p] {
            if (!p.contains("instance") && ge::metrics::Scope::all(rpcSessionId(p)).size() != 1) {
                nlohmann::json out = nlohmann::json::array();
                for (auto* s : ge::metrics::Scope::all(rpcSessionId(p)))
                    out.push_back(s->list());
                return nlohmann::json{{"instances", std::move(out)}};
            }
            return resolveMetricsScope(p)->list();
        });
    });
    reg("metrics_arm", [resolveMetricsScope](const nlohmann::json& p) {
        return runOnGameThread(rpcSessionId(p), [resolveMetricsScope, p] {
            auto* s = resolveMetricsScope(p);
            if (!p.contains("series") || !p["series"].is_array())
                throw Error{-32602, "metrics_arm: 'series' array required"};
            std::vector<std::string> series;
            for (const auto& el : p["series"]) {
                if (el.is_string()) series.push_back(el.get<std::string>());
            }
            std::size_t cap = 3600;
            if (p.contains("capacity")) {
                if (p["capacity"].is_number_unsigned())
                    cap = p["capacity"].get<std::size_t>();
                else if (p["capacity"].is_number_integer())
                    cap = (std::size_t)std::max(0, p["capacity"].get<int>());
            }
            s->arm(series, cap);
            return s->status();
        });
    });
    reg("metrics_disarm", [resolveMetricsScope](const nlohmann::json& p) {
        return runOnGameThread(rpcSessionId(p), [resolveMetricsScope, p] {
            auto* s = resolveMetricsScope(p);
            s->disarm();
            return s->status();
        });
    });
    reg("metrics_status", [resolveMetricsScope](const nlohmann::json& p) {
        return runOnGameThread(rpcSessionId(p), [resolveMetricsScope, p] {
            return resolveMetricsScope(p)->status();
        });
    });
    reg("metrics_dump", [resolveMetricsScope](const nlohmann::json& p) {
        return runOnGameThread(rpcSessionId(p), [resolveMetricsScope, p] {
            return resolveMetricsScope(p)->dump();
        });
    });

    // ── state registry (🎯T92.5) ── (getters marshalled to the game thread)
    reg("state_query", [](const nlohmann::json& p) {
        const std::string slice = p.value("slice", std::string{});
        const uint32_t sid = rpcSessionId(p);  // T175.2 session overlay
        auto sc = scopedFor(sid);
        auto d  = scopedFor(0);
        StateGetter getter;
        if (auto i = sc->slices.find(slice); i != sc->slices.end()) getter = i->second;
        else if (auto j = d->slices.find(slice); j != d->slices.end()) getter = j->second;
        if (!getter)
            throw Error{-32602, "state_query: unknown slice '" + slice + "'"};
        return runOnGameThread(sid, getter);
    });
    reg("save_state", [](const nlohmann::json& p) {
        const uint32_t sid = rpcSessionId(p);  // T175.2
        auto sc = scopedFor(sid);
        auto d  = scopedFor(0);
        StateGetter saver = sc->stateSaver ? sc->stateSaver : d->stateSaver;
        if (!saver)
            throw Error{-32601, "save_state: no serializer registered"};
        const nlohmann::json snap = runOnGameThread(sid, saver);
        // Return the snapshot as raw MessagePack bytes in a `state` bin field;
        // spyder base64-encodes it into the app_save_state {state_b64, size}.
        const std::vector<std::uint8_t> bytes = nlohmann::json::to_msgpack(snap);
        return nlohmann::json{{"state", nlohmann::json::binary(bytes)}};
    });
    reg("restore_state", [kAck](const nlohmann::json& p) {
        const uint32_t sid = rpcSessionId(p);  // T175.2
        auto sc = scopedFor(sid);
        auto d  = scopedFor(0);
        StateRestorer restorer = sc->stateRestorer ? sc->stateRestorer : d->stateRestorer;
        if (!restorer)
            throw Error{-32601, "restore_state: no serializer registered"};
        // spyder base64-decodes the tool's state_b64 and hands us the raw
        // bytes back as the `state` bin.
        if (!p.is_object() || !p.contains("state") || !p["state"].is_binary())
            throw Error{-32602, "restore_state: missing 'state' bin"};
        const auto& bytes = p["state"].get_binary();
        nlohmann::json snap;
        try { snap = nlohmann::json::from_msgpack(bytes); }
        catch (const std::exception& e) {
            throw Error{-32602, std::string("restore_state: bad blob: ") + e.what()};
        }
        runOnGameThread(sid, [snap, restorer] { restorer(snap); return nlohmann::json(nullptr); });
        return kAck;
    });

    // ── screenshot (🎯T92.6) ──
    // Capture the framebuffer (game thread, via the render host), PNG-encode
    // it here (off the render thread), and return {format, width, height,
    // data:<bin>} — the PNG rides as a MessagePack bin, no base64.
    reg("screenshot_app", [](const nlohmann::json& p) {
        rpcSessionId(p);  // T175.10 validate addressing; the capture below is
                          // the rendering host's frame — the addressed session
                          // under process-per-session.
        static constexpr int kMinShotSide = 16;
        const bool scaled = p.contains("max_side");
        const int maxSide = p.value("max_side", 0);
        if (scaled && maxSide < kMinShotSide)
            throw Error{-32602, "screenshot_app: max_side must be at least " + std::to_string(kMinShotSide)};
        // Pictures the developer asked for by voice stand in for the one a
        // note gets by itself.
        if (nlohmann::json asked; detail::commentaryPicture(p, asked)) return asked;
        std::vector<std::uint8_t> rgba;
        int w = 0, h = 0;
        if (!ge::detail::captureFrameRGBA(rgba, w, h) || w <= 0 || h <= 0)
            throw Error{-32000, "screenshot_app: capture failed (timed out or not rendering)"};

        // {max_side, format: "jpeg", quality}: a small picture for a note
        // (spoken commentary attaches one to each batch), not a pixel-exact
        // frame. Box-filtered down so the longer side is at most max_side.
        if (scaled) {
            auto small = ge::commentary::picture::shrink({std::move(rgba), w, h}, maxSide);
            rgba = std::move(small.rgba);
            w = small.w;
            h = small.h;
        }
        if (p.value("format", std::string{"png"}) == "jpeg") {
            std::vector<std::uint8_t> jpeg =
                ge::commentary::picture::jpeg({std::move(rgba), w, h}, p.value("quality", 70));
            if (jpeg.empty()) throw Error{-32000, "screenshot_app: JPEG encode failed"};
            return nlohmann::json{
                {"format", "jpeg"},
                {"width",  w},
                {"height", h},
                {"data",   nlohmann::json::binary(std::move(jpeg))},
            };
        }

        SDL_Surface* surf =
            SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_RGBA32, rgba.data(), w * 4);
        if (!surf)
            throw Error{-32000, std::string("screenshot_app: surface: ") + SDL_GetError()};

        std::vector<std::uint8_t> png;
        if (SDL_IOStream* io = SDL_IOFromDynamicMem()) {
            if (IMG_SavePNG_IO(surf, io, /*closeio=*/false)) {
                const Sint64 n = SDL_TellIO(io);
                void* ptr = SDL_GetPointerProperty(
                    SDL_GetIOProperties(io),
                    SDL_PROP_IOSTREAM_DYNAMIC_MEMORY_POINTER, nullptr);
                if (ptr && n > 0)
                    png.assign(static_cast<std::uint8_t*>(ptr),
                               static_cast<std::uint8_t*>(ptr) + n);
            }
            SDL_CloseIO(io);
        }
        SDL_DestroySurface(surf);
        if (png.empty())
            throw Error{-32000, "screenshot_app: PNG encode failed"};

        return nlohmann::json{
            {"format", "png"},
            {"width",  w},
            {"height", h},
            {"data",   nlohmann::json::binary(std::move(png))},
        };
    });
}

} // namespace

void registerMethod(std::string method, Handler handler,
                    nlohmann::json exampleParams, std::string doc) {
    const std::string name = method;
    // Consumer handlers run on the game thread (same as state_query /
    // restore_state) so they can safely mutate sim/UI. GE_FACTORY and other
    // no-window hosts must pumpMainThreadTasks in their idle loop.
    auto held = std::make_shared<Handler>(std::move(handler));
    handlers()[std::move(method)] = [held](const nlohmann::json& p) {
        return runOnGameThread(rpcSessionId(p), [held, p] { return (*held)(p); });
    };
    if (!exampleParams.is_null() || !doc.empty()) {
        methodMeta()[name] = MethodMeta{std::move(exampleParams), std::move(doc)};
    } else {
        methodMeta().erase(name);
    }
}

// Defined with the hit-target registry helpers below (must precede installFromEnv use).
void ensureHitTargetsSliceRegistered();

namespace {
// 🎯T205.1 Latest layout snapshot per session (see detail::recordLayout).
std::mutex g_layoutMu;
std::unordered_map<uint32_t, nlohmann::json> g_layouts;
}  // namespace

// 🎯T205.1 The "layout" slice body (dev builds only; unit-tested).
nlohmann::json detail::layoutSnapshot(const Context& c, uint32_t bits, uint64_t passes) {
    const auto rect = [](const Rect& r) { return nlohmann::json::array({r.x, r.y, r.w, r.h}); };
    const Rect full = c.fullRectInPts();
    const Fold f = c.fold();
    return {
        {"passes", passes},
        {"generation", c.layoutGeneration()},
        {"bits", bits},
        {"fullPts", rect(full)},
        {"drawSafePts", rect(c.drawSafeRectInPts())},
        {"uiSafePts", rect(c.uiSafeRectInPts())},
        {"pixelsPerPt", c.pixelsPerPt()},
        {"displayPts", {c.displaySizeInPts().x, c.displaySizeInPts().y}},
        {"surfacePx", {std::lround(full.w * c.pixelsPerPt()), std::lround(full.h * c.pixelsPerPt())}},
        {"deviceClass", int(c.deviceClass())},
        {"orientation", int(c.orientation())},
        {"presentRotation", int(c.presentRotation())},
        {"fold", {{"state", int(f.state)},
                  {"vertical", f.vertical},
                  {"separating", f.separating},
                  {"angleDeg", f.angleDeg},
                  {"boundsPts", rect(f.boundsInPts)}}},
    };
}

void detail::recordLayout(const Context& ctx, uint32_t bits) {
    std::lock_guard lk(g_layoutMu);
    auto& slot = g_layouts[ctx.sessionId()];
    const uint64_t passes = slot.is_object() ? slot.value("passes", uint64_t{0}) + 1 : 1;
    slot = layoutSnapshot(ctx, bits, passes);
}

void installFromEnv(const std::string& appName, const std::string& appVersion) {
    const auto launch = parseTarget(envOr("SPYDER_APP_CHANNEL"));
    const auto dial = parseTarget(envOr("SPYDER_DIAL"));
    if (launch.second <= 0 && dial.second <= 0) {
        // Said, not skipped: with no address there is no microphone and no
        // spoken command, and the mark on screen says the same.
        if (envOr("SPYDER_DIAL").empty() && envOr("SPYDER_APP_CHANNEL").empty())
            SPDLOG_WARN("appchannel: off, this build has no spyder address (SPYDER_DIAL) and spyder did not launch it");
        else
            SPDLOG_WARN("appchannel: off, {} is not host:port with a port of 1-65535",
                        envOr("SPYDER_DIAL").empty() ? "SPYDER_APP_CHANNEL" : "SPYDER_DIAL");
        return;
    }
    // 🎯T109 Advertise hit_targets in hello even before any Button publishes.
    ensureHitTargetsSliceRegistered();
    // 🎯T232 sensor_frame: the device's last accelerometer reading and what
    // the app was told (ge::detail::SensorFrameSample). Process default, so
    // every session inherits it; the getter reads the session it serves.
    registerStateSlice("sensor_frame", [] {
        const auto f = ge::detail::sensorFrame(g_currentRpcSession ? g_currentRpcSession : 0u);
        const auto g = f.samples ? f : ge::detail::sensorFrame();
        return nlohmann::json{
            {"samples", g.samples},
            {"displayRotation", g.displayRotation},
            {"orientation", g.orientation},
            {"presentRotation", g.presentRotation},
            {"device", {g.device[0], g.device[1], g.device[2]}},
            {"screen", {g.screen[0], g.screen[1], g.screen[2]}},
        };
    });
    // 🎯T205.1 layout: the session's last layout pass, unless the app
    // publishes its own "layout" slice (sample/tiltbuggy does).
    if (!scopedFor(0)->slices.count("layout")) {
        registerStateSlice("layout", [] {
            std::lock_guard lk(g_layoutMu);
            if (auto it = g_layouts.find(g_currentRpcSession); it != g_layouts.end())
                return it->second;
            return g_layouts.size() == 1 ? g_layouts.begin()->second
                                         : nlohmann::json::object();
        });
    }
    // 🎯T162 system_ui: what the platform says about its chrome (status bar
    // hidden: true / false / null when the platform has no such concept).
    registerStateSlice("system_ui", [] {
        const int sb = ge::statusBarState();
        return nlohmann::json{{"statusBarHidden", sb < 0 ? nlohmann::json(nullptr)
                                                         : nlohmann::json(sb == 1)}};
    });
    // Review mode: review_state, review_step and the `review` slice
    // (src/review.cpp).
    detail::registerReview();
    registerBuiltins();
    Channel::instance().start(launch, dial, envOr("SPYDER_KEY"), appName, appVersion);
    SPDLOG_INFO("appchannel: dialing spyder app-channel {} (app={}, dial-in {})",
                launch.second > 0 ? launch.first + ":" + std::to_string(launch.second) : "-",
                appName, dial.second > 0 ? dial.first + ":" + std::to_string(dial.second) : "-");
}

float applyTimeControl(float realDt) {
    return applyTimeControlFor(lenientCurrentId(), realDt);  // T175.10
}
float applyTimeControl(const Context& ctx, float realDt) {
    return applyTimeControlFor(ctx.sessionId(), realDt);
}

detail::TimeControl detail::timeControl() {
    auto sc = scopedFor(lenientCurrentId());
    return {sc->tcPaused.load(), sc->tcSpeed.load()};
}
void detail::setTimeControl(bool paused, float speed) {
    auto sc = scopedFor(lenientCurrentId());
    sc->tcStepFrames.store(0);
    sc->tcSpeed.store(speed);
    sc->tcPaused.store(paused);
}
void detail::stepFrames(int frames) { scopedFor(lenientCurrentId())->tcStepFrames.store(frames); }

bool timeControlEngaged() {
    return scopedFor(lenientCurrentId())->tcPaused.load();
}
bool timeControlEngaged(const Context& ctx) {
    return scopedFor(ctx.sessionId())->tcPaused.load();
}

void perfEmit(const std::string& name, double value) {
    auto sc = scopedFor(lenientCurrentId());  // T175.4
    std::lock_guard<std::mutex> lk(sc->perfMu);
    sc->perfCounters[name] = value;
}
void perfEmit(const Context& ctx, const std::string& name, double value) {
    auto sc = scopedFor(ctx.sessionId());
    std::lock_guard<std::mutex> lk(sc->perfMu);
    sc->perfCounters[name] = value;
}

namespace detail {
// 🎯T175.12 The window arithmetic, channel-independent so tests lock the
// shipped math. Returns the samples object when the window elapsed
// (resetting it), else null.
nlohmann::json perfAccumulate(float frameMs) {
    return perfAccumulateFor(lenientCurrentId(), frameMs);  // T175.4
}
}  // namespace detail

bool detail::stepPending(const Context& ctx) { return scopedFor(ctx.sessionId())->tcStepFrames.load() > 0; }

// Spoken commentary (src/commentary.cpp), every pass of the run loop whether
// or not a frame is drawn: the lease, the microphone, the duck, and the
// game's state riding along with speech. True when a frame is wanted: a command
// acted on the game, or what it shows of commentary changed.
bool detail::commentaryTick() {
    static std::string toast;  // as last seen: a line that came or went is worth a frame
    const auto before = ge::commentary::status();
    const bool acted = detail::commentaryFrame([](const std::string& slice) -> nlohmann::json {
        const uint32_t sid = lenientCurrentId();
        auto sc = scopedFor(sid);
        auto d  = scopedFor(0);
        StateGetter getter;
        if (auto i = sc->slices.find(slice); i != sc->slices.end()) getter = i->second;
        else if (auto j = d->slices.find(slice); j != d->slices.end()) getter = j->second;
        if (!getter) return nullptr;
        g_currentRpcSession = sid;
        nlohmann::json out = getter();
        g_currentRpcSession = 0;
        return out;
    });
    const auto after = ge::commentary::status();
    const std::string was = std::exchange(toast, detail::commentaryToast());
    // The dot's word goes by itself after a few seconds, with no change of mark.
    static bool word = false;
    const bool hadWord = std::exchange(word, ge::commentary::dotLook(after).word);
    return acted || after.mark != before.mark || after.reason != before.reason ||
           after.commandsOff != before.commandsOff || was != toast || word != hadWord;
}

void perfTick(float frameMs) {
    if (!Channel::instance().active()) return;  // nothing to push to
    // Footprint gauges, at most once a second, before the window snapshot
    // so the perf push that closes this second carries them. The gate
    // lives in sampleMemoryFootprintIfDue: a static last =
    // time_point::min() subtracted from now overflows and never fires.
    ge::sampleMemoryFootprintIfDue();
    // spyder's app_perf_get reads {timestamp, samples:{name→value}}; frame_ms
    // rides as just another sample alongside the consumer's perfEmit counters.
    // mem_footprint_bytes and mem_footprint_peak_bytes are two of those.
    nlohmann::json samples = detail::perfAccumulate(frameMs);
    if (samples.is_null()) return;  // still inside the window
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    Channel::instance().push("perf", nlohmann::json{
        {"session", lenientCurrentId()},  // T175.4
        {"ts",      static_cast<std::int64_t>(ms)},  // 🎯T119 spyder PerfPush is msgpack:"ts"
        {"samples", std::move(samples)},
    });
}

namespace detail {

nlohmann::json buildSliceDescriptors(
    const std::vector<std::pair<std::string, nlohmann::json>>& slices) {
    nlohmann::json out = nlohmann::json::array();
    for (const auto& [name, example] : slices) {
        if (example.is_null())
            out.push_back(name);                                    // bare string
        else
            out.push_back({{"name", name}, {"example", example}});  // {name, example}
    }
    return out;
}

nlohmann::json buildMethodDescriptors(const std::vector<MethodAdvert>& methods) {
    nlohmann::json out = nlohmann::json::array();
    for (const auto& m : methods) {
        if (m.example_params.is_null() && m.doc.empty()) {
            out.push_back(m.name);
            continue;
        }
        nlohmann::json o{{"name", m.name}};
        if (!m.example_params.is_null()) o["example_params"] = m.example_params;
        if (!m.doc.empty()) o["doc"] = m.doc;
        out.push_back(std::move(o));
    }
    return out;
}

nlohmann::json buildHitTargetsPayload(
    float surfaceW, float surfaceH,
    const std::vector<HitTargetExport>& items,
    const nlohmann::json& extras) {
    nlohmann::json targets = nlohmann::json::array();
    const bool haveSurface = surfaceW > 0.f && surfaceH > 0.f;
    auto appendOne = [&](const HitTargetExport& it) {
        if (it.id.empty() || it.w == 0.f || it.h == 0.f) return;
        nlohmann::json t{
            {"id", it.id},
            {"kind", it.kind.empty() ? "button" : it.kind},
            {"enabled", it.enabled},
            {"space", "pts"},
            {"bbox", {it.x, it.y, it.w, it.h}},
        };
        if (!it.role.empty()) t["role"] = it.role;
        if (!it.label.empty()) t["label"] = it.label;
        if (haveSurface) {
            t["bbox_norm"] = {it.x / surfaceW, it.y / surfaceH,
                              it.w / surfaceW, it.h / surfaceH};
            t["center_norm"] = {(it.x + 0.5f * it.w) / surfaceW,
                                (it.y + 0.5f * it.h) / surfaceH};
        }
        targets.push_back(std::move(t));
    };
    for (const auto& it : items) appendOne(it);
    if (extras.is_array()) {
        for (const auto& e : extras) {
            if (!e.is_object()) continue;
            HitTargetExport it;
            it.id      = e.value("id", "");
            it.kind    = e.value("kind", "region");
            it.role    = e.value("role", "");
            it.label   = e.value("label", "");
            it.enabled = e.value("enabled", true);
            if (e.contains("bbox") && e["bbox"].is_array() && e["bbox"].size() >= 4) {
                it.x = e["bbox"][0].get<float>();
                it.y = e["bbox"][1].get<float>();
                it.w = e["bbox"][2].get<float>();
                it.h = e["bbox"][3].get<float>();
            }
            // If caller already supplied norm fields only, pass through later.
            if (it.w == 0.f && e.contains("center_norm")) {
                // Still require bbox for contract; skip incomplete extras.
                continue;
            }
            appendOne(it);
            // Preserve precomputed center_norm/bbox_norm if present on extra.
            if (!targets.empty() && e.contains("center_norm")) {
                targets.back()["center_norm"] = e["center_norm"];
            }
            if (!targets.empty() && e.contains("bbox_norm")) {
                targets.back()["bbox_norm"] = e["bbox_norm"];
            }
        }
    }
    return nlohmann::json{{"targets", std::move(targets)}};
}

} // namespace detail

namespace {

nlohmann::json collectPublishedHitTargets() {
    std::vector<detail::HitTargetExport> items;
    // T175.5 the addressed session's buttons + process defaults.
    for (Button* b : publishedHitTargets(g_currentRpcSession)) {
        if (!b || b->id.empty() || b->hitBounds.empty()) continue;
        detail::HitTargetExport it;
        it.id      = b->id;
        it.kind    = "button";
        it.role    = b->role;
        it.label   = b->label;
        it.enabled = b->hitEnabled;
        it.x = b->hitBounds.x;
        it.y = b->hitBounds.y;
        it.w = b->hitBounds.w;
        it.h = b->hitBounds.h;
        items.push_back(std::move(it));
    }
    // T175.2: surface from the addressed session's Context when live;
    // defaults-store fallback (tests / pre-session). Extras: session
    // overlay over defaults.
    auto d = scopedFor(0);
    float sw = 0.f, sh = 0.f;
    const uint32_t sid = g_currentRpcSession;
    if (sid != 0) {
        if (auto ctx = ge::sessionById(sid)) {
            const ge::Rect r = ctx->fullRectInPts();
            sw = r.w;
            sh = r.h;
        }
    }
    if (sw <= 0.f || sh <= 0.f) {
        sw = d->hitSurfaceW;
        sh = d->hitSurfaceH;
    }
    auto sc = sid != 0 ? scopedFor(sid) : d;
    const nlohmann::json& extras = sc->extrasSet ? sc->extraHitTargets : d->extraHitTargets;
    return detail::buildHitTargetsPayload(sw, sh, items, extras);
}

} // namespace

void ensureHitTargetsSliceRegistered() {
    if (g_hitTargetsSliceRegistered) return;
    g_hitTargetsSliceRegistered = true;
    registerStateSlice(
        "hit_targets",
        [] { return collectPublishedHitTargets(); },
        nlohmann::json{
            {"targets", nlohmann::json::array({
                {{"id", "example"},
                 {"kind", "button"},
                 {"role", "reset"},
                 {"label", "Example"},
                 {"enabled", true},
                 {"space", "pts"},
                 {"bbox", {100.0, 8.0, 200.0, 40.0}},
                 {"bbox_norm", {0.1, 0.01, 0.2, 0.05}},
                 {"center_norm", {0.2, 0.035}}},
            })},
        });
}

void registerStateSlice(std::string name, StateGetter getter, nlohmann::json example) {
    auto d = scopedFor(0);  // T175.2 no-Context registration = process default
    if (!example.is_null()) d->sliceExamples[name] = std::move(example);
    d->slices[std::move(name)] = std::move(getter);
}
void registerStateSlice(const Context& ctx, std::string name, StateGetter getter,
                        nlohmann::json example) {
    auto sc = scopedFor(ctx.sessionId());  // T175.2 session-scoped
    if (!example.is_null()) sc->sliceExamples[name] = std::move(example);
    sc->slices[std::move(name)] = std::move(getter);
}

void registerStateSerializer(StateGetter save, StateRestorer restore) {
    auto d = scopedFor(0);
    d->stateSaver    = std::move(save);
    d->stateRestorer = std::move(restore);
}
void registerStateSerializer(const Context& ctx, StateGetter save, StateRestorer restore) {
    auto sc = scopedFor(ctx.sessionId());
    sc->stateSaver    = std::move(save);
    sc->stateRestorer = std::move(restore);
}

void pumpMainThreadTasks() {
    pumpFor(0);  // T175.3: defaults queue, then the sole session's own
    if (const uint32_t id = lenientCurrentId()) pumpFor(id);
}
void pumpMainThreadTasks(const Context& ctx) {
    pumpFor(0);
    pumpFor(ctx.sessionId());
}

namespace {
// 🎯T207 test seam: when set, ge::appchannel::push hands {method, params} to the
// hook instead of the channel (which drops pushes until the spyder handshake
// completes). Lets a unit test observe what a production caller pushes.
std::mutex g_pushHookMu;
detail::PushHook g_pushHook;
}  // namespace

namespace detail {
void setPushHookForTest(PushHook hook) {
    std::lock_guard<std::mutex> lk(g_pushHookMu);
    g_pushHook = std::move(hook);
}
void setBeforePushWriteForTest(std::function<void(const nlohmann::json&)> hook) {
    Channel::instance().setBeforePushWriteForTest(std::move(hook));
}
int launchConnectAttemptsForTest() {
    return Channel::instance().launchConnectAttemptsForTest();
}
}  // namespace detail

void push(std::string method, nlohmann::json params) {
    detail::PushHook hook;
    {
        std::lock_guard<std::mutex> lk(g_pushHookMu);
        hook = g_pushHook;
    }
    if (hook) {
        hook(method, params);
        return;
    }
    Channel::instance().push(method, std::move(params));
}

bool active() { return Channel::instance().active(); }

void flush(int timeoutMs) { Channel::instance().flushFor(timeoutMs); }

namespace detail {
bool call(const std::string& method, nlohmann::json params, nlohmann::json* result,
          std::string* error, int timeoutMs) {
    return Channel::instance().call(method, std::move(params), result, error, timeoutMs);
}
VoicePeer voicePeer() { return Channel::instance().voicePeer(); }
bool dialsIn() { return Channel::instance().dials(); }
}  // namespace detail

void setHitTargetSurfacePts(float width, float height) {
    auto d = scopedFor(0);  // T175.2 fallback surface (no live session Context)
    d->hitSurfaceW = width;
    d->hitSurfaceH = height;
}

void setExtraHitTargets(nlohmann::json targetsArray) {
    auto d = scopedFor(0);
    if (targetsArray.is_null()) {
        d->extraHitTargets = nlohmann::json::array();
        return;
    }
    if (!targetsArray.is_array()) return;
    d->extraHitTargets = std::move(targetsArray);
}
void setExtraHitTargets(const Context& ctx, nlohmann::json targetsArray) {
    auto sc = scopedFor(ctx.sessionId());  // T175.2 session overlay
    if (targetsArray.is_null()) {
        sc->extrasSet = false;
        sc->extraHitTargets = nlohmann::json::array();
        return;
    }
    if (!targetsArray.is_array()) return;
    sc->extrasSet = true;
    sc->extraHitTargets = std::move(targetsArray);
}

// ── 🎯T175.1 session addressing (see appchannel_internal.h) ──────────
namespace detail {

uint32_t resolveSessionParam(const nlohmann::json& params) {
    const auto live = ge::liveSessionIds();
    if (params.is_object() && params.contains("session")) {
        if (!params["session"].is_number_unsigned())
            throw Error{-32602, "session: must be an unsigned session id"};
        const uint32_t id = params["session"].get<uint32_t>();
        for (uint32_t l : live)
            if (l == id) return id;
        throw Error{-32602, "session: no live session with id " + std::to_string(id)};
    }
    if (live.size() == 1) return live.front();
    if (live.empty()) throw Error{-32000, "no live session"};
    throw Error{-32602,
                "ambiguous: " + std::to_string(live.size()) +
                    " live sessions — name one with {\"session\": <id>}"};
}

}  // namespace detail

// ── 🎯T175.12 characterization hooks (see appchannel_internal.h) ─────
namespace detail {

nlohmann::json invokeMethodForTest(const std::string& name,
                                   const nlohmann::json& params) {
    ensureHitTargetsSliceRegistered();
    registerBuiltins();
    auto it = handlers().find(name);
    if (it == handlers().end())
        throw std::runtime_error("invokeMethodForTest: no such method: " + name);
    return it->second(params);
}

bool hasMethodForTest(const std::string& name) {
    registerBuiltins();
    return handlers().find(name) != handlers().end();
}

nlohmann::json perfCountersSnapshotForTest(const Context& ctx) {
    auto sc = scopedFor(ctx.sessionId());
    std::lock_guard<std::mutex> lk(sc->perfMu);
    nlohmann::json out = nlohmann::json::object();
    for (const auto& kv : sc->perfCounters) out[kv.first] = kv.second;
    return out;
}

nlohmann::json perfCountersSnapshotForTest() {
    auto sc = scopedFor(lenientCurrentId());
    std::lock_guard<std::mutex> lk(sc->perfMu);
    nlohmann::json out = nlohmann::json::object();
    for (const auto& kv : sc->perfCounters) out[kv.first] = kv.second;
    return out;
}

void resetAppChannelStateForTest() {
    {
        std::lock_guard<std::mutex> lk(g_scopedMu);
        g_scoped.clear();  // every per-session store, defaults included
    }
    g_hitTargetsSliceRegistered = false;
}

}  // namespace detail

#else  // NDEBUG — feature compiled out entirely.

void registerMethod(std::string, Handler, nlohmann::json, std::string) {}
void installFromEnv(const std::string&, const std::string&) {}
void push(std::string, nlohmann::json) {}
bool active() { return false; }
void flush(int) {}
float applyTimeControl(float realDt) { return realDt; }
float applyTimeControl(const Context&, float realDt) { return realDt; }
bool timeControlEngaged() { return false; }
bool timeControlEngaged(const Context&) { return false; }
void perfEmit(const std::string&, double) {}
void perfEmit(const Context&, const std::string&, double) {}
void perfTick(float) {}
bool detail::commentaryTick() { return false; }
bool detail::stepPending(const Context&) { return false; }
void detail::commentaryShutdown() {}
void registerStateSlice(std::string, StateGetter, nlohmann::json) {}
void registerStateSlice(const Context&, std::string, StateGetter, nlohmann::json) {}
void registerStateSerializer(StateGetter, StateRestorer) {}
void registerStateSerializer(const Context&, StateGetter, StateRestorer) {}
void pumpMainThreadTasks() {}
void pumpMainThreadTasks(const Context&) {}
void setHitTargetSurfacePts(float, float) {}
void setExtraHitTargets(nlohmann::json) {}
void setExtraHitTargets(const Context&, nlohmann::json) {}
void detail::recordLayout(const Context&, uint32_t) {}

#endif


} // namespace ge::appchannel
