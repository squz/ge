// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#include "ServerSession.h"
#include "GlassPace.h"
#include "StreamPerf.h"
#include "ServerTextInput.h"
#include "ServerIap.h"

#include "../effects_internal.h"
#include "../iap_glass.h"
#include "../render/LifecycleInject.h"

#include <ge/CmdStream.h>
#include <ge/DeviceTier.h>
#include <ge/MotionStream.h>
#include <ge/PlayerCaps.h>
#include <ge/Protocol.h>
#include <ge/SeatPolicy.h>
#include <ge/SokolRecord.h>
#include <ge/StreamHostPolicy.h>
#include <ge/VideoEncoder.h>
#include <ge/ViewerMetrics.h>
#include <ge/WebSocketClient.h>
#include <ge/WireSdlEvent.h>
#include <ge/png.h>

#include <ge/audio.h>

#include <SDL3/SDL.h>
#include <spdlog/spdlog.h>

#include <filesystem>

#include <unistd.h>  // getpid

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <map>

#include <mach-o/dyld.h>
#include <signal.h>
#include <spawn.h>

extern char** environ;
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <span>
#include <thread>
#include <vector>

namespace ge {

namespace {

// DeviceTier RAM assumed for a phone or tablet stream player, which reports
// no RAM figure of its own.
constexpr uint64_t kStreamPlayerAssumedRamBytes = 4ull * 1024 * 1024 * 1024;

// Minimal JSON string-field extractor (moved from StreamClient).
std::string jsonStr(const std::string& json, const std::string& key) {
    const std::string k = "\"" + key + "\"";
    auto p = json.find(k);
    if (p == std::string::npos) return "";
    p = json.find(':', p + k.size());
    if (p == std::string::npos) return "";
    p = json.find('"', p);
    if (p == std::string::npos) return "";
    auto e = json.find('"', p + 1);
    if (e == std::string::npos) return "";
    return json.substr(p + 1, e - (p + 1));
}

// 🎯T204.9 A/B knob (see ge::kBlobSavingStreamFeatures): serve the pre-v11
// blob wire — raw bodies, no durable-cache handshake — to any glass.
bool cmdstreamBaseline() {
    static const bool on = [] {
        const char* v = std::getenv("GE_CMDSTREAM_BASELINE");
        return v && v[0] == '1';
    }();
    return on;
}

// Lightweight write buffer for building wire messages (from ServerWireBridge).
struct WireWriter {
    std::vector<uint8_t> buf;
    explicit WireWriter(size_t cap = 0) { buf.reserve(cap); }
    template <typename T> void put(const T& v) {
        auto p = reinterpret_cast<const uint8_t*>(&v);
        buf.insert(buf.end(), p, p + sizeof(T));
    }
    void append(const void* d, size_t n) {
        auto p = static_cast<const uint8_t*>(d);
        buf.insert(buf.end(), p, p + n);
    }
    const uint8_t* data() const { return buf.data(); }
    size_t size() const { return buf.size(); }
};

} // namespace

struct ServerSession::Impl {
    std::uint32_t hostSessionId = 0;  // T175.8 bound via setSessionId
    std::string host;
    int port = 0;
    std::string name;
    wire::SessionConfig sessionConfig{};

    std::shared_ptr<WsConnection> sideband;
    // Multi-session (🎯T100.2 / T154): one wire per attached player.
    // `wire` remains the most recently opened connection for code paths that
    // still assume a single peer (sqlpipe push, input loop primary).
    std::shared_ptr<WsConnection> wire;
    std::vector<std::shared_ptr<WsConnection>> wires;
    std::mutex wireSendMu;

    std::unique_ptr<VideoEncoder> encoder;
    int encW = 0, encH = 0;
    std::atomic<uint32_t> seq{0};

    std::atomic<bool> running{false};
    std::atomic<bool> hasPlayer{false};
    std::thread sidebandThread;
    // One input reader per player wire (blocking recv).
    std::vector<std::thread> inputThreads;
    std::mutex inputDispatchMu; // DeviceInfo / SP2T / negotiate shared state
    // 🎯T156.3: primary seat = first attach; spectators get content only.
    SeatPolicy seats;
    // 🎯T159: seq allocated at onFrameBegin, stamped into SP2F at onFrameEnd.
    uint32_t lastFrameSeq = 0;
    // 🎯T156.3 per-session detach: relay names the detached session; close
    // only that wire (guarded by wireSendMu).
    std::map<std::string, std::weak_ptr<WsConnection>> wireBySession;
    void closeWireForSession(const std::string& sessionId);
    // 🎯T156.3 late joiners: a wire attaching mid-stream has an empty blob
    // cache, so warm frames reference textures it never received (bytes
    // flow, glass stays black). Each attach forces one cold frame — the
    // cache clear happens on the RENDER thread at the next onFrameBegin.
    std::atomic<bool> forceColdStart{false};
    // 🎯T163 per-session instances: default multi-session model. The
    // registered process is a MOTHER (catalogue presence + supervisor);
    // each player_attached spawns a CHILD process (GE_WIRE_SESSION env)
    // that opens that one session's wire and runs its own complete game —
    // world, Context, SP2T seeded from its own glass, capture, transport.
    // GE_BROADCAST=1 opts in to the legacy shared-world fan-out for
    // genuinely shared-world titles.
    bool childMode = false;
    std::string childSession;
    bool broadcastMode = false;
    void spawnChild(const std::string& sessionId);

    // Player surface discovery (DeviceInfo / SafeAreaUpdate). Applied to game
    // Context by DirectRenderHost when streaming. Encode/cmdstream size remains
    // the server surface — never resized from DeviceInfo.
    ViewerMetricsStore viewer{};
    // 🎯T219.1 SP2Q: the primary glass's attitude for Context::parallax().
    // The gyro goes straight into the SDL queue; only the attitude is held.
    MotionStore motion;
    uint64_t motionSamples = 0;  // guarded by inputDispatchMu (log cadence)

    // 🎯T154 SP2T: host Context::db() working set (:memory: under stream).
    // Player dumps seed on attach; continuous maybePushSp2t + detach push
    // keep the player durable file current.
    std::shared_ptr<sqlpipe::Database> workingDb;
    std::mutex workingDbMu;
    // 🎯T154 / 🎯T128.6: the player's SP2T seed, held until setWorkingDb
    // applies it on the game thread before the factory runs. Guarded by
    // workingDbMu. A seed replaces the main db (sqlite3_deserialize), which
    // is only safe while the game holds no prepared statements: applying it
    // under a running game crashed yourworld and multimaze (SIGSEGV in
    // sqlite3_reset on a cached statement, 2026-12-07). A seed that arrives
    // after the db is bound is therefore dropped.
    std::vector<uint8_t> pendingSp2t;
    std::string schemaDdl;  // re-applied after player seed (sqlift-safe tables)
    std::chrono::steady_clock::time_point lastSp2tPush{};
    static constexpr auto kSp2tPushInterval =
        std::chrono::milliseconds(500);

    // 🎯T128.9 / 🎯T128.9.1 — negotiated transport & player capability record.
    // Server offers H.264 + cmdstream; pick the highest rung in the
    // intersection with player PlayerCapabilities (SP2K). A player that sends
    // no SP2K record is treated as H.264-only. TRANSPORT=h264 forces baseline
    // for debugging. SessionConfig is re-sent only when the rung changes.
    std::atomic<uint8_t> transport{wire::kTransportH264};
    bool hasPlayerCaps = false;
    wire::PlayerCapabilities playerCaps{};
    bool forcedFallbackH264 = false; // 🎯T128.2.4 missing shader variant fallback
    // 🎯T204.8 Presses (finger / mouse-button down) accepted from the glass and
    // pushed to the game. Each one is logged so a device matrix can prove that
    // a tap on the device reached the server, whatever the game does with it.
    std::atomic<uint32_t> glassPresses{0};
    // 🎯T128.6 This process has no GPU: no H.264 encode is possible.
    std::atomic<bool> headless{false};
    std::atomic<int64_t> firstDeviceInfoUs{0}; // grace window for SP2K after DeviceInfo
    std::mutex handshakeMu;
    std::condition_variable handshakeCv;
    bool handshakeDeviceInfo = false;
    bool handshakePlayerCaps = false;
    bool handshakeClosed = false;
    // 🎯T204.9: player advertised kStreamFeatBlobInventory → hold the first
    // frame until its final SP2H arrives (or the handshake deadline).
    bool handshakeWantsInventory = false;
    bool handshakeInventory = false;
    bool handshakeSeed = false;  // 🎯T154 SP2T seed received
    cmdstream::Cache cmdCache; // server-side "already sent" memo for SP2S
    // 🎯T204.9 durable player cache. Guarded by inputDispatchMu.
    //   peerInventory — hashes the primary glass said it holds (SP2H), minus
    //                   any it later reported lost (SP2R). Re-seeds cmdCache
    //                   whenever cmdCache is cleared (cold start).
    //   inventoryAccum — SP2H records not yet terminated by the final flag.
    //   inventoryDirty — peerInventory changed; merge into cmdCache on the
    //                    render thread at the next frame.
    std::vector<cmdstream::Hash> peerInventory;
    std::vector<cmdstream::Hash> inventoryAccum;
    bool inventoryDirty = false;
    cmdstream::LiveCapture live; // legacy sprite-run capture (kept for tests)
    // false when cmdstream is selected — skip multi-MB GPU readback (except
    // one-shot parity oracle frames when GE_PARITY_OUT_DIR is set).
    std::atomic<bool> capturePixels{true};
    // 🎯T204.4: true when cmdstream is selected (viewer-native Context & pass size).
    std::atomic<bool> viewerNativeSize{false};
    // 🎯T204.7 parity oracle: optional local Metal PNG dump for chosen seq.
    bool parityCaptureArmed = false;
    uint32_t parityCaptureSeq = 0;
    // Steady-state bandwidth window (🎯T204.2).
    std::chrono::steady_clock::time_point bwWindowStart{};
    size_t bwWindowBytes = 0;
    size_t bwWindowFrames = 0;
    // 🎯T204.9 measurement: SP2S bytes since the last cold frame (inclusive),
    // so "bytes in the first N seconds" reads straight off one log line.
    std::chrono::steady_clock::time_point coldAt{};
    size_t bytesSinceCold = 0;
    // Legacy Present path (not used for 60 fps goal).
    // 🎯T220 production stats + SP2Z/SP2z (StreamPerfHooks below).
    StreamPerf perf;
    // 🎯T224 frame rate paced to the glass (SP2z v2 reports). paceMilliHz
    // is what the render loop reads; 0 until the first report changes it.
    GlassPace pace{GlassPace::configFromEnv()};
    std::atomic<uint32_t> paceMilliHz{0};
    void updatePace(bool changed) {
        if (changed) paceMilliHz.store(pace.targetMilliHz());
    }
    bool handlePerfMessage(uint32_t magic, const std::vector<char>& data, SeatId from);
    void perfFrameSent(size_t bytes);

    // 🎯T218: wires whose player advertised kStreamFeatAudio (any seat — a
    // spectator hears the game too), mapped to "has had the stream config".
    // Guarded by wireSendMu; audioConfig is the latest config payload.
    std::map<const void*, bool> audioWires;
    std::vector<uint8_t> audioConfig;
    void noteAudioCaps(const std::vector<char>& data, SeatId from);
    // 🎯T219.3 streamed text input (SP2J out, SP2j in). textResend: the
    // primary glass changed or re-advertised caps — resend active state.
    ServerTextInput textInput;
    std::atomic<bool> textResend{false};

    // 🎯T219.4 primary glass advertised kStreamFeatIap (ge::iap glass store).
    std::atomic<bool> iapCapable{false};
    bool sendIapToPrimary(const std::vector<uint8_t>& payload);
    void iapGlassLost();

    void applyPendingSp2tLocked();  // caller holds workingDbMu
    void sidebandLoop();
    void openWire(const std::string& sessionId);
    void closeWire();
    void wireInputLoop(std::shared_ptr<WsConnection> w);
    void dispatchPlayerMessage(const std::vector<char>& data, SeatId from);
    void onEncoded(VideoEncoder::Frame f);  // VideoToolbox thread
    void negotiateTransport();
    void fallbackToH264(const std::string& reason);
    bool sendGlassEffect(const detail::GlassEffectRequest& r);  // 🎯T219.2/.5

    void sendWire(uint32_t magic, const void* payload, uint32_t payloadLen) {
        wire::MessageHeader hdr{magic, payloadLen};
        std::vector<uint8_t> msg(sizeof(hdr) + payloadLen);
        std::memcpy(msg.data(), &hdr, sizeof(hdr));
        if (payloadLen) std::memcpy(msg.data() + sizeof(hdr), payload, payloadLen);
        std::lock_guard<std::mutex> lk(wireSendMu);
        // Fan-out to every open player wire (multi-session).
        for (auto& w : wires) {
            if (w && w->isOpen()) w->sendBinary(msg.data(), msg.size());
        }
        if (wires.empty() && wire && wire->isOpen()) {
            wire->sendBinary(msg.data(), msg.size());
        }
    }

    // Dump working set and send SP2T. Caller holds no workingDbMu.
    // Returns true if a non-empty snapshot was sent.
    bool pushSp2tSnapshot(const char* reason) {
        std::vector<uint8_t> dump;
        {
            std::lock_guard<std::mutex> lk(workingDbMu);
            if (!workingDb || !wire || !wire->isOpen()) return false;
            if (!dumpSqliteMain(workingDb->handle(), dump) || dump.empty())
                return false;
        }
        sendWire(wire::kSqlpipeMsgMagic, dump.data(),
                 static_cast<uint32_t>(dump.size()));
        SPDLOG_INFO("ServerSession: SP2T snapshot pushed ({} bytes, {})",
                    dump.size(), reason);
        return true;
    }
};

void ServerSession::Impl::onEncoded(VideoEncoder::Frame f) {
    if (!f.data || f.size == 0) return;
    if (transport.load() == wire::kTransportCommandStream) return;
    uint32_t s = seq.fetch_add(1);
    // 🎯T128.11 The H.264 rung carries the same per-frame emit metadata as
    // the command stream (🎯T159), ahead of its frame on the same wire, so
    // the player can time each decoded frame against the server's clock.
    if (f.captureUs) {
        wire::FrameMeta fm{};
        fm.seq = s;
        fm.serverUs = f.captureUs;
        sendWire(wire::kFrameMetaMagic, &fm, static_cast<uint32_t>(sizeof(fm)));
    }
    // 🎯T128.10 GE_H264_DUMP=<file>: append each encoded frame exactly as it
    // goes on the wire (AVCC, 4-byte NAL lengths, SPS/PPS on keyframes), so
    // a hardware decoder can be timed on ge's own stream. Dev diagnostic.
    if (static const char* dump = std::getenv("GE_H264_DUMP"); dump && *dump) {
        static FILE* fh = std::fopen(dump, "wb");
        if (fh) std::fwrite(f.data, 1, f.size, fh), std::fflush(fh);
    }
    uint8_t flags = f.isKeyframe ? 1 : 0;
    uint32_t payloadSize = uint32_t(sizeof(flags) + sizeof(s) + f.size);
    WireWriter wr(sizeof(wire::MessageHeader) + payloadSize);
    wr.put(wire::MessageHeader{wire::kVideoStreamMagic, payloadSize});
    wr.put(flags);
    wr.put(s);
    wr.append(f.data, f.size);
    std::lock_guard<std::mutex> lk(wireSendMu);
    bool any = false;
    for (auto& w : wires) {
        if (w && w->isOpen()) {
            w->sendBinary(wr.data(), wr.size());
            any = true;
        }
    }
    if (!any && wire && wire->isOpen()) wire->sendBinary(wr.data(), wr.size());
}

void ServerSession::Impl::openWire(const std::string& sessionId) {
    auto w = connectWebSocket(host, port, "/ws/server/wire/" + sessionId, 2000);
    if (!w || !w->isOpen()) {
        SPDLOG_ERROR("ServerSession: wire open failed for session {}", sessionId);
        return;
    }
    const bool first = !hasPlayer.load();
    {
        std::lock_guard<std::mutex> lk(wireSendMu);
        wires.push_back(w);
        wireBySession[sessionId] = w;
        wire = w; // latest peer for single-wire helpers
    }
    hasPlayer.store(true);

    // Advertise session requirements BEFORE the player creates its window —
    // the player blocks on this in PlayerWireBridge::connect (handshake step 1).
    // Send SessionConfig only on this new wire (not fan-out to existing players).
    {
        wire::MessageHeader hdr{wire::kSessionConfigMagic,
                                static_cast<uint32_t>(sizeof(sessionConfig))};
        std::vector<uint8_t> msg(sizeof(hdr) + sizeof(sessionConfig));
        std::memcpy(msg.data(), &hdr, sizeof(hdr));
        std::memcpy(msg.data() + sizeof(hdr), &sessionConfig, sizeof(sessionConfig));
        std::lock_guard<std::mutex> lk(wireSendMu);
        w->sendBinary(msg.data(), msg.size());
    }
    SPDLOG_INFO("ServerSession: SessionConfig sensors={:#x} orientation={} "
                "transport={} flags={:#x} (immersive={} noSaver={}) session={}",
                sessionConfig.sensors, sessionConfig.orientation,
                sessionConfig.transport, sessionConfig.flags,
                (sessionConfig.flags & wire::kSessionFlagImmersive) ? 1 : 0,
                (sessionConfig.flags & wire::kSessionFlagNoScreenSaver) ? 1 : 0,
                sessionId);

    // Primary seat = first attach (🎯T156.3). Spectators still get content
    // fan-out; only primary may drive DeviceInfo and game input/sensors.
    {
        std::lock_guard<std::mutex> lk(inputDispatchMu);
        seats.onAttach(w.get());
    }
    (void)first;
    if (!first) {
        // 🎯T204.9: a held-set seeded from one glass's inventory is wrong for
        // a fan-out of several; fall back to "sent this session" only.
        std::lock_guard<std::mutex> lk(inputDispatchMu);
        peerInventory.clear();
        inventoryAccum.clear();
    }
    forceColdStart.store(true); // late joiner → next frame is cold for all
    inputThreads.emplace_back([this, w] { wireInputLoop(w); });
    SPDLOG_INFO("ServerSession: player attached (session {}), wires={} primary={}",
                sessionId, wires.size(), seats.isPrimary(w.get()) ? 1 : 0);
}

void ServerSession::Impl::closeWire() {
    if (!hasPlayer.exchange(false)) return;
    // 🎯T154 SP2T: final push of working set to player durable store.
    pushSp2tSnapshot("detach");
    if (encoder) {
        encoder->flush();
        encoder.reset();
    }
    encW = encH = 0;
    transport.store(wire::kTransportH264);
    hasPlayerCaps = false;
    playerCaps = {};
    forcedFallbackH264 = false;
    peerInventory.clear();
    inventoryAccum.clear();
    inventoryDirty = false;
    capturePixels.store(true);
    viewerNativeSize.store(false);
    iapGlassLost();  // 🎯T219.4
    // Disarm + destroy Writer under LiveCapture's mutex so the render
    // thread cannot UAF emitBlob mid-frame (was SIGSEGV on attach).
    cmdstream::setLiveCapture(hostSessionId, nullptr);  // T175.6
    live.resetSession();
    cmdstream::sokol::resetSession();
    cmdCache.clear();
    {
        std::lock_guard<std::mutex> lk(wireSendMu);
        for (auto& w : wires) {
            if (w) w->close();
        }
        wires.clear();
        audioWires.clear();
        if (wire) wire->close();
        wire.reset();
    }
    for (auto& t : inputThreads) {
        if (t.joinable()) t.join();
    }
    inputThreads.clear();
    seats.onDetachAll();
    motion.reset();
    SPDLOG_INFO("ServerSession: player detached (all sessions)");
}

// 🎯T158: SP2A to the primary seat only — spectators must not toggle
// relative mouse. Lock order matches dispatch: inputDispatchMu, wireSendMu.
void ServerSession::sendArmState(bool armed) {
    wire::ArmState as{};
    as.armed = armed ? 1 : 0;
    wire::MessageHeader hdr{wire::kArmStateMagic,
                            static_cast<uint32_t>(sizeof(as))};
    std::vector<uint8_t> msg(sizeof(hdr) + sizeof(as));
    std::memcpy(msg.data(), &hdr, sizeof(hdr));
    std::memcpy(msg.data() + sizeof(hdr), &as, sizeof(as));
    std::lock_guard<std::mutex> lk(i_->inputDispatchMu);
    const SeatId prim = i_->seats.primary();
    if (prim == nullptr) return;
    std::lock_guard<std::mutex> slk(i_->wireSendMu);
    for (auto& w : i_->wires) {
        if (w && w.get() == prim && w->isOpen()) {
            w->sendBinary(msg.data(), msg.size());
            SPDLOG_INFO("ServerSession: SP2A arm={} → primary seat", as.armed);
            break;
        }
    }
}

// 🎯T219.3: game thread, once per frame — forward text-input state changes
// to the primary glass as SP2J, if it speaks SP2J (kStreamFeatTextInput).
void ServerSession::pumpTextInput() {
    wire::TextInputControl c{};
    if (!i_->textInput.frame(i_->textResend.exchange(false), c)) return;
    const auto msg = textwire::encodeControl(c);
    std::lock_guard<std::mutex> lk(i_->inputDispatchMu);
    const SeatId prim = i_->seats.primary();
    const bool speaks = i_->hasPlayerCaps &&
                        (i_->playerCaps.streamFeatures & wire::kStreamFeatTextInput) != 0;
    if (prim == nullptr || !speaks) {
        SPDLOG_INFO("ServerSession: text input {} — glass {}; not forwarded",
                    (c.flags & wire::kTextInputActive) ? "started" : "stopped",
                    prim ? "lacks kStreamFeatTextInput" : "absent");
        return;
    }
    std::lock_guard<std::mutex> slk(i_->wireSendMu);
    for (auto& w : i_->wires) {
        if (w && w.get() == prim && w->isOpen()) {
            w->sendBinary(msg.data(), msg.size());
            SPDLOG_INFO("ServerSession: SP2J text input {} type={} flags={:#x} "
                        "area=({:.3f},{:.3f} {:.3f}x{:.3f}) → primary seat",
                        (c.flags & wire::kTextInputActive) ? "start" : "stop",
                        c.inputType, c.flags, c.areaX, c.areaY, c.areaW, c.areaH);
            break;
        }
    }
}

void ServerSession::Impl::spawnChild(const std::string& sessionId) {
    char exe[4096];
    uint32_t sz = sizeof(exe);
    if (_NSGetExecutablePath(exe, &sz) != 0) {
        SPDLOG_ERROR("ServerSession: executable path too long — cannot "
                     "spawn child for session {}", sessionId);
        return;
    }
    std::vector<std::string> envStrings;
    for (char** e = environ; *e; ++e) {
        // Child gets a fresh trace target; drop the mother's, if any.
        if (std::strncmp(*e, "GE_SENSOR_TRACE=", 16) == 0) continue;
        envStrings.emplace_back(*e);
    }
    envStrings.push_back("GE_WIRE_SESSION=" + sessionId);
    if (const char* dir = std::getenv("GE_CHILD_TRACE_DIR")) {
        envStrings.push_back(std::string("GE_SENSOR_TRACE=") + dir + "/" +
                             sessionId + ".trace");
    }
    std::vector<char*> envp;
    envp.reserve(envStrings.size() + 1);
    for (auto& e : envStrings) envp.push_back(e.data());
    envp.push_back(nullptr);
    char* argv[] = {exe, nullptr};
    pid_t pid = 0;
    const int rc = posix_spawn(&pid, exe, nullptr, nullptr, argv, envp.data());
    if (rc != 0) {
        SPDLOG_ERROR("ServerSession: child spawn failed for session {}: {}",
                     sessionId, rc);
        return;
    }
    SPDLOG_INFO("ServerSession: spawned child pid {} for session {} "
                "(own world/state)", pid, sessionId);
}

void ServerSession::Impl::closeWireForSession(const std::string& sessionId) {
    std::shared_ptr<WsConnection> victim;
    {
        std::lock_guard<std::mutex> lk(wireSendMu);
        auto it = wireBySession.find(sessionId);
        if (it != wireBySession.end()) {
            victim = it->second.lock();
            wireBySession.erase(it);
        }
    }
    if (victim) {
        SPDLOG_INFO("ServerSession: closing wire for detached session {}",
                    sessionId);
        victim->close(); // recv loop exits → cull + seat promotion
    } else {
        // Already gone: the wire's own death usually beats the relay's
        // sideband notification here (the wire thread culls + promotes
        // first). This MUST be a no-op — falling back to full teardown
        // nuked every attached glass whenever one detached (observed
        // 2026-07-19: seven sessions killed in 25 ms by one terminate).
        SPDLOG_INFO("ServerSession: detach for already-culled session {} — "
                    "no-op", sessionId);
    }
}

void ServerSession::Impl::wireInputLoop(std::shared_ptr<WsConnection> w) {
    const SeatId from = w.get();
    while (running.load() && w && w->isOpen()) {
        std::vector<char> data;
        if (!w->recvBinary(data)) break;
        std::lock_guard<std::mutex> lk(inputDispatchMu);
        dispatchPlayerMessage(data, from);
    }
    perf.forget(from);  // 🎯T220
    updatePace(pace.forget(from));  // 🎯T224
    if (!running.load()) return; // session teardown handles the rest

    // Per-wire death (🎯T156.3): cull this wire; if it held the primary
    // seat, promote the eldest survivor and re-establish its authority.
    // Lock order matches dispatch: inputDispatchMu, then wireSendMu.
    std::shared_ptr<WsConnection> promoted;
    {
        std::lock_guard<std::mutex> lk(inputDispatchMu);
        const bool primaryLost = seats.onDetach(from);
        std::shared_ptr<WsConnection> survivor;
        bool lastWireGone = false;
        {
            std::lock_guard<std::mutex> sendLk(wireSendMu);
            wires.erase(std::remove_if(wires.begin(), wires.end(),
                                       [&](const std::shared_ptr<WsConnection>& x) {
                                           return x.get() == w.get();
                                       }),
                        wires.end());
            audioWires.erase(w.get());
            for (auto it = wireBySession.begin(); it != wireBySession.end();) {
                auto sp = it->second.lock();
                if (!sp || sp.get() == w.get()) it = wireBySession.erase(it);
                else ++it;
            }
            if (primaryLost && !wires.empty()) survivor = wires.front();
            lastWireGone = wires.empty();
        }
        if (lastWireGone && childMode) {
            SPDLOG_INFO("ServerSession: session {} wire closed — child "
                        "exiting", childSession);
            if (auto log = spdlog::default_logger()) log->flush();
            _exit(0);
        }
        if (lastWireGone) {
            // Last glass gone: reset stream state. Mirrors closeWire minus
            // socket/thread handling — this IS an input thread, so joining
            // inputThreads here would deadlock; stop()/closeWire still reap.
            hasPlayer.store(false);
            if (encoder) {
                encoder->flush();
                encoder.reset();
            }
            encW = encH = 0;
            transport.store(wire::kTransportH264);
            forcedFallbackH264 = false;
            firstDeviceInfoUs.store(0);
            capturePixels.store(true);
            viewerNativeSize.store(false);
            peerInventory.clear();
            inventoryAccum.clear();
            inventoryDirty = false;
            cmdstream::setLiveCapture(hostSessionId, nullptr);  // T175.6
            live.resetSession();
            cmdstream::sokol::resetSession();
            cmdCache.clear();
            motion.reset();
            SPDLOG_INFO("ServerSession: last wire gone — stream state reset");
        }
        if (primaryLost) {
            // The stored viewer surface/authority belonged to the departed
            // seat. Invalidate; the promoted seat's DeviceInfo + PlayerCaps
            // (sent in response to SessionConfig below) re-establish them.
            viewer.valid.store(false, std::memory_order_release);
            viewer.hasAccel.store(false, std::memory_order_relaxed);
            motion.reset();  // 🎯T219.1: that attitude was the departed glass's
            hasPlayerCaps = false;
            playerCaps = {};
            iapGlassLost();  // 🎯T219.4: its open purchase requests fail
            peerInventory.clear();  // 🎯T204.9: it described the departed glass
            inventoryAccum.clear();
            if (survivor) {
                seats.promote(survivor.get());
                promoted = survivor;
                textResend.store(true);  // 🎯T219.3: keyboard follows the seat
            }
            SPDLOG_INFO("ServerSession: primary seat detached; {}",
                        promoted ? "promoted eldest survivor" : "no seats left");
        }
    }
    if (promoted) {
        wire::MessageHeader hdr{wire::kSessionConfigMagic,
                                static_cast<uint32_t>(sizeof(sessionConfig))};
        std::vector<uint8_t> msg(sizeof(hdr) + sizeof(sessionConfig));
        std::memcpy(msg.data(), &hdr, sizeof(hdr));
        std::memcpy(msg.data() + sizeof(hdr), &sessionConfig,
                    sizeof(sessionConfig));
        std::lock_guard<std::mutex> lk(wireSendMu);
        promoted->sendBinary(msg.data(), msg.size());
    }
}

void ServerSession::Impl::dispatchPlayerMessage(const std::vector<char>& data,
                                                SeatId from) {
    if (data.size() < sizeof(wire::MessageHeader)) return;
    uint32_t magic = 0;
    std::memcpy(&magic, data.data(), 4);
    if (handlePerfMessage(magic, data, from)) return;  // 🎯T220
    if (magic == wire::kSdlEventMagic) {
        SDL_Event ev{};
        // Shipped unpack (same as loopback inject oracle).
        if (!wire::unpackSdlEvent(
                reinterpret_cast<const uint8_t*>(data.data()), data.size(), ev))
            return;
        if (!seats.acceptSdlEvent(from, ev)) return; // spectator
        // 🎯T219.3: a text/drop event's string pointer is the glass's
        // memory — meaningless here. Text arrives as SP2j instead.
        if (textwire::sdlEventCarriesPointer(ev.type)) return;
        SDL_PushEvent(&ev);
        if (ev.type == SDL_EVENT_FINGER_DOWN || ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
            SPDLOG_INFO("ServerSession: glass press #{} reached server ({})",
                        ++glassPresses,
                        ev.type == SDL_EVENT_FINGER_DOWN ? "finger" : "mouse");
        }
    } else if (magic == wire::kTextInputEventMagic) {
        // 🎯T219.3 SP2j: committed / composition text from the primary glass.
        if (!seats.isPrimary(from)) return;  // spectators do not type
        textwire::TextEvent te;
        if (!textwire::parseEvent(reinterpret_cast<const uint8_t*>(data.data()) +
                                      sizeof(wire::MessageHeader),
                                  data.size() - sizeof(wire::MessageHeader), te)) {
            SPDLOG_WARN("ServerSession: malformed SP2j ({} bytes) — ignoring", data.size());
            return;
        }
        const bool pushed = textInput.deliver(te);
        SPDLOG_INFO("ServerSession: SP2j {} '{}' start={} length={}{}",
                    te.kind == wire::kTextEventCommit ? "commit" : "editing",
                    te.text, te.start, te.length, pushed ? "" : " (dropped)");
    } else if (magic == wire::kDeviceInfoMagic &&
               data.size() >= sizeof(wire::MessageHeader) + 14) {
        if (!seats.acceptDeviceInfo(from)) {
            SPDLOG_INFO("ServerSession: ignoring DeviceInfo from non-primary seat");
            return;
        }
        // DeviceInfo: at least pre-v7 fields (through orientation). v7 adds
        // capabilities; short payloads default capabilities=0.
        wire::DeviceInfo info{};
        const size_t avail = data.size() - sizeof(wire::MessageHeader);
        std::memcpy(&info, data.data() + sizeof(wire::MessageHeader),
                    std::min(avail, sizeof(info)));
        // v7 payload ends before drawSafe*; short copies leave drawW=0.
        viewer.applyDeviceInfo(info.width, info.height, info.pixelRatio,
                               info.deviceClass, info.safeX, info.safeY,
                               info.safeW, info.safeH,
                               info.drawSafeX, info.drawSafeY,
                               info.drawSafeW, info.drawSafeH,
                               (info.capabilities & wire::kCapHasAccelerometer) != 0);
        SPDLOG_INFO("ServerSession: player DeviceInfo {}x{} @{}x class={} "
                    "ui=({},{} {}x{}) draw=({},{} {}x{}) caps={:#x}",
                    info.width, info.height, info.pixelRatio, info.deviceClass,
                    info.safeX, info.safeY, info.safeW, info.safeH,
                    info.drawSafeX, info.drawSafeY, info.drawSafeW, info.drawSafeH,
                    info.capabilities);
        if (firstDeviceInfoUs.load() == 0) {
            const auto nowUs = std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
            firstDeviceInfoUs.store(nowUs);
        }
        negotiateTransport();
        if (transport.load() == wire::kTransportCommandStream) {
            const bool pAstc = (playerCaps.textureFormats & wire::kTexFmtAstc) != 0;
            const bool pEtc2 = (playerCaps.textureFormats & wire::kTexFmtEtc2) != 0;
            const auto vw = viewer.snapshot();
            // The player reports no RAM figure, so a phone or tablet glass is
            // assumed to have kStreamPlayerAssumedRamBytes for DeviceTier.
            const uint64_t ramOverride =
                (vw.deviceClass == DeviceClass::Phone || vw.deviceClass == DeviceClass::Tablet)
                    ? kStreamPlayerAssumedRamBytes
                    : 0ull;
            detail::setStreamPlayerTierOverride(true, pAstc, pEtc2, ramOverride);
            cmdstream::sokol::setSessionPlayerCaps(true, playerCaps);  // 🎯T204.3
        }
        {
            std::lock_guard<std::mutex> hlk(handshakeMu);
            handshakeDeviceInfo = true;
        }
        handshakeCv.notify_all();
    } else if (magic == wire::kPlayerCapsMagic) {
        noteAudioCaps(data, from);  // 🎯T218: every seat may hear the game
        if (!seats.acceptDeviceInfo(from)) {
            SPDLOG_INFO("ServerSession: ignoring PlayerCapabilities from non-primary seat");
            return;
        }
        const auto* payload = reinterpret_cast<const uint8_t*>(
            data.data() + sizeof(wire::MessageHeader));
        const size_t avail = data.size() - sizeof(wire::MessageHeader);
        wire::PlayerCapabilities parsed{};
        if (!parsePlayerCapabilities(payload, avail, parsed)) {
            SPDLOG_WARN("ServerSession: malformed PlayerCapabilities ({} bytes) — treating as H.264-only",
                        avail);
            hasPlayerCaps = false;
            playerCaps = {};
            iapCapable.store(false);
        } else {
            if (cmdstreamBaseline()) {
                parsed.streamFeatures = baselineStreamFeatures(parsed.streamFeatures);
                SPDLOG_INFO("ServerSession: GE_CMDSTREAM_BASELINE=1 — raw blob bodies, "
                            "no SP2H inventory");
            }
            playerCaps = parsed;
            hasPlayerCaps = true;
            textResend.store(true);  // 🎯T219.3: (re)tell this glass the text-input state
            iapCapable.store((parsed.streamFeatures & wire::kStreamFeatIap) != 0);  // 🎯T219.4
            if (parsed.streamFeatures & wire::kStreamFeatBlobInventory) {
                std::lock_guard<std::mutex> hlk(handshakeMu);
                handshakeWantsInventory = true;
            }
            SPDLOG_INFO("ServerSession: player PlayerCapabilities v={} backend={}({}) "
                        "transports={:#x} shaders={:#x} textures={:#x} stream={:#x}",
                        parsed.version, parsed.sokolBackend,
                        sokolBackendName(parsed.sokolBackend),
                        parsed.transports, parsed.shaderFormats,
                        parsed.textureFormats, parsed.streamFeatures);
        }
        negotiateTransport();
        {
            std::lock_guard<std::mutex> hlk(handshakeMu);
            handshakePlayerCaps = true;
        }
        handshakeCv.notify_all();
    } else if (magic == wire::kBlobInventoryMagic) {
        // 🎯T204.9 SP2H: hashes the glass's durable cache holds.
        if (!seats.acceptDeviceInfo(from)) return;  // primary seat only
        if (cmdstreamBaseline()) return;  // the baseline wire has no inventory
        const auto* payload = reinterpret_cast<const uint8_t*>(
            data.data() + sizeof(wire::MessageHeader));
        const size_t avail = data.size() - sizeof(wire::MessageHeader);
        bool isFinal = false;
        const size_t before = inventoryAccum.size();
        if (!cmdstream::parseBlobInventory(payload, avail, inventoryAccum, isFinal)) {
            SPDLOG_WARN("ServerSession: malformed SP2H ({} bytes) — ignoring", avail);
            inventoryAccum.resize(before);
            isFinal = true;  // do not hold the handshake for a broken record
        } else if (isFinal) {
            size_t fanout = 0;
            {
                std::lock_guard<std::mutex> lk(wireSendMu);
                fanout = wires.size();
            }
            if (fanout <= 1) {
                peerInventory.insert(peerInventory.end(), inventoryAccum.begin(),
                                     inventoryAccum.end());
                inventoryDirty = true;
            }
            SPDLOG_INFO("ServerSession: SP2H blob inventory: {} hashes{}",
                        inventoryAccum.size(),
                        fanout <= 1 ? "" : " (ignored: fan-out to several glasses)");
            inventoryAccum.clear();
        }
        if (isFinal) {
            {
                std::lock_guard<std::mutex> hlk(handshakeMu);
                handshakeInventory = true;
            }
            handshakeCv.notify_all();
        }
    } else if (magic == wire::kBlobResendMagic) {
        // 🎯T204.9 SP2R: the glass could not supply these BlobRefs. The packet
        // that missed was only partly applied, so anything sent in it (or in
        // packets the glass skipped while waiting) may be gone too. Restart
        // cold with the held-set = inventory minus the lost hashes: inventory
        // assets go out as refs, everything else as bodies.
        const auto* payload = reinterpret_cast<const uint8_t*>(
            data.data() + sizeof(wire::MessageHeader));
        const size_t avail = data.size() - sizeof(wire::MessageHeader);
        std::vector<cmdstream::Hash> lost;
        if (!cmdstream::parseBlobResend(payload, avail, lost)) {
            SPDLOG_WARN("ServerSession: malformed SP2R ({} bytes) — ignoring", avail);
            return;
        }
        std::erase_if(peerInventory, [&](const cmdstream::Hash& h) {
            return std::find(lost.begin(), lost.end(), h) != lost.end();
        });
        forceColdStart.store(true);
        SPDLOG_WARN("ServerSession: SP2R resend request for {} blob(s) (first {}) — resyncing",
                    lost.size(), lost.empty() ? std::string("-") : cmdstream::hashHex(lost[0]));
    } else if (magic == wire::kMotionSampleMagic) {
        // 🎯T219.1 SP2Q: gyroscope / attitude from the primary glass, only
        // from a player that advertised kStreamFeatMotion.
        if (!seats.isPrimary(from)) return;
        if (!hasPlayerCaps || !(playerCaps.streamFeatures & wire::kStreamFeatMotion)) return;
        wire::MotionSample ms{};
        if (!parseMotionSample(reinterpret_cast<const uint8_t*>(data.data()) +
                                   sizeof(wire::MessageHeader),
                               data.size() - sizeof(wire::MessageHeader), ms)) {
            return;
        }
        const MotionApplied applied = applyMotionSample(
            ms, sessionConfig.sensors, motion,
            [](const SDL_Event& e) {
                SDL_Event copy = e;
                SDL_PushEvent(&copy);
            });
        // First sample, then every ~5 s at the default rate: the evidence
        // that real glass samples arrive (values, not just a count).
        constexpr uint64_t kMotionLogEvery = 300;
        if (motionSamples++ % kMotionLogEvery == 0) {
            SPDLOG_INFO("ServerSession: SP2Q #{} flags={:#x} orient={} "
                        "gyro=({:.4f},{:.4f},{:.4f}) att=({:.4f},{:.4f},{:.4f},{:.4f}) "
                        "→ gyroEvent={} attitude={}",
                        motionSamples, ms.flags, ms.orientation,
                        ms.gyro[0], ms.gyro[1], ms.gyro[2],
                        ms.attitude[0], ms.attitude[1], ms.attitude[2], ms.attitude[3],
                        applied.gyro ? 1 : 0, applied.attitude ? 1 : 0);
        }
    } else if (magic == wire::kSafeAreaMagic &&
               data.size() >= sizeof(wire::MessageHeader) + 12) {
        if (!seats.acceptSafeArea(from)) return;
        // Min: magic+ui rect (4+8). v8 adds drawSafe*.
        wire::SafeAreaUpdate sa{};
        const size_t avail = data.size() - sizeof(wire::MessageHeader);
        std::memcpy(&sa, data.data() + sizeof(wire::MessageHeader),
                    std::min(avail, sizeof(sa)));
        viewer.applySafeArea(sa.safeX, sa.safeY, sa.safeW, sa.safeH,
                             sa.drawSafeX, sa.drawSafeY, sa.drawSafeW, sa.drawSafeH);
        SPDLOG_INFO("ServerSession: player SafeAreaUpdate ui=({},{} {}x{}) "
                    "draw=({},{} {}x{})",
                    sa.safeX, sa.safeY, sa.safeW, sa.safeH,
                    sa.drawSafeX, sa.drawSafeY, sa.drawSafeW, sa.drawSafeH);
    } else if (magic == wire::kLifecycleMagic &&
               data.size() >= sizeof(wire::MessageHeader) + 2) {
        wire::ViewerLifecycle life{};
        const size_t avail = data.size() - sizeof(wire::MessageHeader);
        std::memcpy(&life, data.data() + sizeof(wire::MessageHeader),
                    std::min(avail, sizeof(life)));
        switch (life.kind) {
        case wire::kLifeForeground:
            detail::injectViewerBackgrounded(hostSessionId, false);  // T175.8
            ge::audio::onForeground();
            break;
        case wire::kLifeBackground:
            detail::injectViewerBackgrounded(hostSessionId, true);  // T175.8
            ge::audio::onBackground();
            break;
        case wire::kLifeBackPressed:
            detail::injectBackPressed();
            break;
        case wire::kLifeMemory:
            detail::injectMemoryWarning(
                static_cast<MemoryPressureLevel>(life.memoryLevel));
            break;
        case wire::kLifeAudioLost:
            detail::injectAudioFocus(false);
            ge::audio::onAudioFocusLost();
            break;
        case wire::kLifeAudioGained:
            detail::injectAudioFocus(true);
            ge::audio::onAudioFocusGained();
            break;
        default:
            break;
        }
        SPDLOG_INFO("ServerSession: viewer lifecycle kind={}", life.kind);
    } else if (magic == wire::kGlassEffectReplyMagic) {
        // 🎯T219.5 SP2u: the glass answered a clipboard read.
        if (!seats.acceptDeviceInfo(from)) return;  // primary seat only
        detail::onGlassEffectReply(
            reinterpret_cast<const uint8_t*>(data.data() + sizeof(wire::MessageHeader)),
            data.size() - sizeof(wire::MessageHeader));
    } else if (magic == wire::kIapResultMagic) {
        // 🎯T219.4 SP2p: the primary glass answered a purchase / restore.
        if (!seats.isPrimary(from)) return;
        iap::detail::glassOnResult(
            hostSessionId,
            reinterpret_cast<const uint8_t*>(data.data() + sizeof(wire::MessageHeader)),
            data.size() - sizeof(wire::MessageHeader));
    } else if (magic == wire::kSqlpipeMsgMagic &&
               data.size() > sizeof(wire::MessageHeader)) {
        // 🎯T154 SP2T: player → server durable seed into :memory: working set.
        // Queued, not applied: setWorkingDb applies it on the game thread
        // before the game's factory runs (see pendingSp2t).
        const auto* payload = reinterpret_cast<const uint8_t*>(
            data.data() + sizeof(wire::MessageHeader));
        const size_t n = data.size() - sizeof(wire::MessageHeader);
        {
            std::lock_guard<std::mutex> lk(workingDbMu);
            if (workingDb) {
                SPDLOG_WARN("ServerSession: SP2T snapshot ({} bytes) arrived "
                            "after the game started — dropped (replacing the "
                            "db under a running game is unsafe)", n);
            } else {
                pendingSp2t.assign(payload, payload + n);
                SPDLOG_INFO("ServerSession: SP2T snapshot received ({} bytes) — "
                            "applied when the game's db is bound", n);
            }
        }
        {
            std::lock_guard<std::mutex> hlk(handshakeMu);
            handshakeSeed = true;
        }
        handshakeCv.notify_all();
    }
}

void ServerSession::Impl::noteAudioCaps(const std::vector<char>& data, SeatId from) {
    wire::PlayerCapabilities caps{};
    if (!parsePlayerCapabilities(reinterpret_cast<const uint8_t*>(data.data()) +
                                     sizeof(wire::MessageHeader),
                                 data.size() - sizeof(wire::MessageHeader), caps))
        return;
    const bool wants = (caps.streamFeatures & wire::kStreamFeatAudio) != 0;
    std::lock_guard<std::mutex> lk(wireSendMu);
    if (!wants) {
        audioWires.erase(from);
    } else if (!audioWires.count(from)) {
        audioWires[from] = false;
        SPDLOG_INFO("ServerSession: player plays SP2O game audio (audio wires={})",
                    audioWires.size());
    }
}

void ServerSession::Impl::negotiateTransport() {
    // 🎯T128.9.1: select transport from the versioned PlayerCapabilities
    // record (SP2K). A player that sends no SP2K record is treated as
    // H.264-only. TRANSPORT=h264 forces baseline for debugging.
    const char* pref = std::getenv("TRANSPORT");
    const bool forceH264 =
        pref && (std::strcmp(pref, "h264") == 0 || std::strcmp(pref, "H264") == 0);

    const uint8_t next = selectTransportFromCaps(
        hasPlayerCaps, playerCaps, forceH264 || forcedFallbackH264,
        /*serverSupportsCmdstream=*/true);

    // Idempotent: broadcast the update only when the rung actually changes.
    // The player answers any SessionConfig with DeviceInfo (connect contract,
    // also used for seat promotion), so an unconditional send here livelocks
    // the handshake: DeviceInfo → SessionConfig → DeviceInfo → … (observed
    // 6k+ rounds — black glass).
    const uint8_t prev = transport.load();
    transport.store(next);
    sessionConfig.transport = next;
    if (next == prev) return;
    sendWire(wire::kSessionConfigMagic, &sessionConfig, sizeof(sessionConfig));
    SPDLOG_INFO("ServerSession: transport={} (has_caps={} backend={} "
                "transports={:#x} shaders={:#x} textures={:#x} force_h264={})",
                next == wire::kTransportCommandStream ? "cmdstream" : "h264",
                hasPlayerCaps,
                sokolBackendName(playerCaps.sokolBackend),
                playerCaps.transports, playerCaps.shaderFormats,
                playerCaps.textureFormats, forceH264 || forcedFallbackH264);

    // Pixel GPU readback only needed for H.264 / legacy Present.
    const bool isCmd = (next == wire::kTransportCommandStream);
    capturePixels.store(!isCmd);
    viewerNativeSize.store(isCmd);
    if (isCmd) {
        const bool pAstc = (playerCaps.textureFormats & wire::kTexFmtAstc) != 0;
        const bool pEtc2 = (playerCaps.textureFormats & wire::kTexFmtEtc2) != 0;
        const auto vw = viewer.snapshot();
        // Mobile glasses (phone/tablet) cap tile-pyramid leaf depth so 4-6 GB
        // devices never OOM receiving desktop-sized 2.7 GB tile pyramids.
        const uint64_t ramOverride =
            (vw.deviceClass == DeviceClass::Phone || vw.deviceClass == DeviceClass::Tablet)
                ? (4ull * 1024 * 1024 * 1024)
                : 0ull;
        detail::setStreamPlayerTierOverride(true, pAstc, pEtc2, ramOverride);
        cmdstream::sokol::setSessionPlayerCaps(true, playerCaps);  // 🎯T204.3
        cmdstream::sokol::resetSession();
        SPDLOG_INFO("ServerSession: full sokol dispatch cmdstream armed (backend={})",
                    sokolBackendName(playerCaps.sokolBackend));
    } else {
        detail::setStreamPlayerTierOverride(false, false, false, 0);
        cmdstream::sokol::setSessionPlayerCaps(false, {});
    }
}

// 🎯T219.2/.5 SP2U to the primary seat's glass, only when it advertised
// kStreamFeatGlassEffects. False ⇒ dropped (never performed on this host).
// Game thread; lock order matches dispatch: inputDispatchMu, wireSendMu.
bool ServerSession::Impl::sendGlassEffect(const detail::GlassEffectRequest& r) {
    const auto payload = detail::encodeGlassEffect(r);
    wire::MessageHeader hdr{wire::kGlassEffectMagic,
                            static_cast<uint32_t>(payload.size())};
    std::vector<uint8_t> msg(sizeof(hdr) + payload.size());
    std::memcpy(msg.data(), &hdr, sizeof(hdr));
    std::memcpy(msg.data() + sizeof(hdr), payload.data(), payload.size());
    std::lock_guard<std::mutex> lk(inputDispatchMu);
    if (!hasPlayerCaps || !(playerCaps.streamFeatures & wire::kStreamFeatGlassEffects))
        return false;
    const SeatId prim = seats.primary();
    if (prim == nullptr) return false;
    std::lock_guard<std::mutex> slk(wireSendMu);
    for (auto& w : wires) {
        if (w && w.get() == prim && w->isOpen()) {
            w->sendBinary(msg.data(), msg.size());
            SPDLOG_INFO("ServerSession: SP2U {}{}{} request={} → primary glass",
                        detail::glassEffectKindName(r.kind),
                        r.kind == wire::kGlassEffectHaptic ? " " : "",
                        r.kind == wire::kGlassEffectHaptic
                            ? detail::glassHapticStyleName(r.style) : "",
                        r.requestId);
            return true;
        }
    }
    return false;
}

void ServerSession::Impl::fallbackToH264(const std::string& reason) {
    if (headless.load()) {
        // 🎯T128.6 A headless child has no GPU to render or encode H.264
        // with. decideHeadless() preflights every registered shader against
        // the glass, so this means a shader no provider knows about. End the
        // session cleanly rather than stream a black glass: closing the wire
        // makes the child exit (wireInputLoop) and the player sees SessionEnd.
        SPDLOG_ERROR("ServerSession: headless session cannot fall back to "
                     "H.264 ({}) — ending session {}", reason, childSession);
        std::lock_guard<std::mutex> slk(wireSendMu);
        for (auto& w : wires) {
            if (w) w->close();
        }
        return;
    }
    std::lock_guard<std::mutex> lk(inputDispatchMu);
    if (forcedFallbackH264) return;
    forcedFallbackH264 = true;
    SPDLOG_WARN("ServerSession: falling back from cmdstream to H.264 — {}", reason);
    transport.store(wire::kTransportH264);
    sessionConfig.transport = wire::kTransportH264;
    capturePixels.store(true);
    viewerNativeSize.store(false);
    detail::setStreamPlayerTierOverride(false, false, false, 0);
    cmdstream::sokol::setSessionPlayerCaps(false, {});
    cmdstream::sokol::resetSession();
    sendWire(wire::kSessionConfigMagic, &sessionConfig, sizeof(sessionConfig));
}

void ServerSession::Impl::sidebandLoop() {
    sideband = connectWebSocket(host, port, "/ws/server?name=" + name, 2000);
    if (!sideband || !sideband->isOpen()) {
        SPDLOG_WARN("ServerSession: relay connect {}:{} failed — not streaming", host, port);
        return;
    }
    // 🎯T100.4 Advertise the game's orientation class so spyder's
    // launch_player installs the player whose Info.plist matches it
    // (PlayerLand / PlayerPort). Plist orientations are packaging: an iPad
    // that refuses runtime rotation keeps the "any" player portrait and
    // letterboxes a landscape-locked game.
    const uint8_t o = sessionConfig.orientation;
    const char* orientation =
        (o == wire::kOrientationLandscape || o == wire::kOrientationLandscapeFlipped ||
         o == wire::kOrientationAnyLandscape) ? "landscape"
        : (o == wire::kOrientationPortrait || o == wire::kOrientationPortraitFlipped) ? "portrait"
        : "any";
    const std::string hello =
        "{\"type\":\"hello\",\"name\":\"" + name + "\",\"pid\":" +
        std::to_string(getpid()) + ",\"version\":" +
        std::to_string(wire::kProtocolVersion) + ",\"orientation\":\"" + orientation + "\"}";
    sideband->sendText(hello);
    SPDLOG_INFO("ServerSession: connected to relay {}:{} as '{}'", host, port, name);

    while (running.load() && sideband->isOpen()) {
        std::vector<char> data;
        if (!sideband->recvBinary(data) || data.empty()) break;
        if (data[0] != '{') continue;
        const std::string msg(data.begin(), data.end());
        const std::string type = jsonStr(msg, "type");
        const std::string sessionId = jsonStr(msg, "session_id");
        // Multi-session (🎯T100.2): every player_attached opens a wire.
        // Detach currently tears down all sessions (fan-out encode model).
        if (type == "player_attached" && !sessionId.empty()) {
            if (broadcastMode) {
                openWire(sessionId); // explicit opt-in: shared-world fan-out
            } else {
                spawnChild(sessionId); // 🎯T163: per-session game instance
            }
        } else if (type == "player_detached") {
            // 🎯T156.3: the relay names the session (relay.go sends
            // session_id); close only that wire so surviving seats keep
            // their sessions and promotion can actually run. No id →
            // legacy full teardown. In per-session-instance mode the
            // children own their lifecycle (their wire dies → they exit).
            if (!broadcastMode) {
                SPDLOG_INFO("ServerSession: detach {} — child owns teardown",
                            sessionId);
            } else if (!sessionId.empty()) {
                closeWireForSession(sessionId);
            } else {
                closeWire();
            }
        }
    }
    closeWire();
    // 🎯T100.1 replace, process side: the relay closes this sideband when a
    // newer same-name server registers (or the relay itself goes away). A
    // superseded console host must EXIT, not linger — orphans keep ticking
    // physics and rendering headless at 60 fps; ten of them accumulated in
    // one dev day and starved the live server (visible as frame stutter on
    // the glass). closeWire() above already pushed the final SP2T snapshot.
    if (running.load()) {
        SPDLOG_INFO("ServerSession: sideband closed (replaced or relay gone) "
                    "— exiting superseded server process");
        if (auto log = spdlog::default_logger()) log->flush();
        _exit(0);
    }
}

ServerSession::ServerSession(std::string host, int port, std::string name,
                             const wire::SessionConfig& cfg)
    : i_(std::make_unique<Impl>()) {
    i_->host = std::move(host);
    i_->port = port;
    i_->name = std::move(name);
    i_->sessionConfig = cfg;
    i_->sessionConfig.magic = wire::kSessionConfigMagic;
}

ServerSession::~ServerSession() { stop(); }

void ServerSession::setSessionId(std::uint32_t sid) {
    i_->hostSessionId = sid;
    // 🎯T219.2/.5: this session's device effects go to its glass.
    detail::setGlassEffectSink(sid, [impl = i_.get()](const detail::GlassEffectRequest& r) {
        return impl->sendGlassEffect(r);
    });
    // 🎯T219.4 ge::iap in a server build routes buy / restore to this
    // session's primary glass.
    bindServerIap(sid, [impl = i_.get()](const std::vector<uint8_t>& p) {
        return impl->sendIapToPrimary(p);
    }, &i_->iapCapable);
}

bool ServerSession::Impl::sendIapToPrimary(const std::vector<uint8_t>& payload) {
    wire::MessageHeader hdr{wire::kIapRequestMagic, static_cast<uint32_t>(payload.size())};
    std::vector<uint8_t> msg(sizeof(hdr) + payload.size());
    std::memcpy(msg.data(), &hdr, sizeof(hdr));
    std::memcpy(msg.data() + sizeof(hdr), payload.data(), payload.size());
    // Lock order matches dispatch: inputDispatchMu, then wireSendMu.
    std::lock_guard<std::mutex> lk(inputDispatchMu);
    const SeatId prim = seats.primary();
    if (prim == nullptr) return false;
    std::lock_guard<std::mutex> slk(wireSendMu);
    for (auto& w : wires) {
        if (w && w.get() == prim && w->isOpen()) {
            w->sendBinary(msg.data(), msg.size());
            return true;
        }
    }
    return false;
}

void ServerSession::Impl::iapGlassLost() {
    iapCapable.store(false);
    if (hostSessionId != 0) iap::detail::glassOnGlassLost(hostSessionId);
}

void ServerSession::start() {
    i_->running.store(true);
    if (const char* cs = std::getenv("GE_WIRE_SESSION"); cs && cs[0]) {
        // 🎯T163 child: no catalogue registration, no sideband — open this
        // one session's wire and run a complete independent game for it.
        i_->childMode = true;
        i_->childSession = cs;
        i_->sidebandThread = std::thread([this] {
            i_->openWire(i_->childSession);
            if (!i_->hasPlayer.load()) {
                SPDLOG_ERROR("ServerSession: child wire open failed for "
                             "session {} — exiting", i_->childSession);
                std::exit(1);
            }
        });
        return;
    }
    if (const char* b = std::getenv("GE_BROADCAST"); b && b[0] == '1') {
        i_->broadcastMode = true;
        SPDLOG_INFO("ServerSession: BROADCAST mode (opt-in shared world)");
    }
    // Mother: auto-reap spawned children.
    signal(SIGCHLD, SIG_IGN);
    i_->sidebandThread = std::thread([this] { i_->sidebandLoop(); });
}

namespace {
// After DeviceInfo, how long to wait for a PlayerCapabilities record that a
// legacy player may never send.
constexpr int kPlayerCapsGraceMs = 250;
// After the handshake, how long to wait for a glass's SP2T seed (🎯T154).
// Observed arrival: ~40 ms after the inventory on a LAN path.
constexpr int kSp2tSeedGraceMs = 300;
} // namespace

void ServerSession::waitForInitialHandshake(int timeoutMs) {
    if (!i_->childMode) return;
    const auto start = std::chrono::steady_clock::now();
    const auto deadline = start + std::chrono::milliseconds(timeoutMs);
    std::unique_lock<std::mutex> lk(i_->handshakeMu);
    // Wait until DeviceInfo + PlayerCapabilities arrive (or session closes).
    // If DeviceInfo arrives first from a legacy player that never sends SP2K,
    // wait at most 250ms more for PlayerCapabilities before proceeding.
    i_->handshakeCv.wait_until(lk, deadline, [&] {
        return i_->handshakeClosed ||
               (i_->handshakeDeviceInfo && i_->handshakePlayerCaps) ||
               i_->handshakeDeviceInfo;
    });
    if (!i_->handshakeClosed && i_->handshakeDeviceInfo && !i_->handshakePlayerCaps) {
        const auto capsDeadline = std::min(
            deadline,
            std::chrono::steady_clock::now() + std::chrono::milliseconds(kPlayerCapsGraceMs));
        i_->handshakeCv.wait_until(lk, capsDeadline, [&] {
            return i_->handshakeClosed || i_->handshakePlayerCaps;
        });
    }
    // 🎯T204.9: a glass with a durable cache sends SP2H right after SP2K;
    // the first frame must know what it holds or it re-sends every asset.
    if (!i_->handshakeClosed && i_->handshakeWantsInventory) {
        i_->handshakeCv.wait_until(lk, deadline, [&] {
            return i_->handshakeClosed || i_->handshakeInventory;
        });
    }
    // 🎯T154: a glass with saved state seeds it (SP2T) around the end of the
    // handshake. It must land before the game's factory opens statements on
    // the db, so give it a short grace; a glass with no saved state sends
    // nothing and costs this wait once per session.
    if (!i_->handshakeClosed && !i_->handshakeSeed && i_->handshakeDeviceInfo) {
        const auto seedDeadline = std::min(
            deadline,
            std::chrono::steady_clock::now() + std::chrono::milliseconds(kSp2tSeedGraceMs));
        i_->handshakeCv.wait_until(lk, seedDeadline, [&] {
            return i_->handshakeClosed || i_->handshakeSeed;
        });
    }
    const auto waitedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start).count();
    SPDLOG_INFO("ServerSession: initial handshake ready in {}ms "
                "(deviceInfo={} playerCaps={} seed={} inventory={} transport={})",
                waitedMs, i_->handshakeDeviceInfo, i_->handshakePlayerCaps,
                i_->handshakeSeed,
                i_->handshakeWantsInventory ? (i_->handshakeInventory ? "yes" : "timeout") : "n/a",
                i_->transport.load() == wire::kTransportCommandStream ? "cmdstream" : "h264");
}

bool ServerSession::decideHeadless() {
    const char* why = nullptr;
    bool headless = false;
    const char* env = std::getenv("GE_SERVER_HEADLESS");
    const char* parity = std::getenv("GE_PARITY_OUT_DIR");
    if (env && env[0] == '0') {
        why = "GE_SERVER_HEADLESS=0";
    } else if (parity && parity[0]) {
        why = "parity oracle (GE_PARITY_OUT_DIR) needs real pixels";
    } else if (i_->broadcastMode) {
        why = "broadcast mode (one shared world, any transport)";
    } else if (!i_->childMode) {
        headless = true;
        why = "mother process (each glass gets its own child)";
    } else if (i_->transport.load() != wire::kTransportCommandStream) {
        why = "session negotiated H.264";
    } else {
        wire::PlayerCapabilities caps{};
        {
            std::lock_guard<std::mutex> lk(i_->inputDispatchMu);
            caps = i_->playerCaps;
        }
        const sg_backend target = cmdstream::sokol::sgBackendFromWire(caps.sokolBackend);
        const size_t lacking = cmdstream::sokol::shaderProvidersLacking(target);
        if (lacking != 0) {
            SPDLOG_WARN("ServerSession: {} shader provider(s) have no {} variant — "
                        "keeping the GPU for the H.264 fallback",
                        lacking, sokolBackendName(caps.sokolBackend));
            why = "a shader lacks the glass's backend";
        } else {
            headless = true;
            why = "command-stream session";
        }
    }
    i_->headless.store(headless);
    SPDLOG_INFO("ServerSession: {} — {} (🎯T128.6)",
                headless ? "headless: no window, no GPU device"
                         : "GPU host: hidden window + Metal",
                why);
    return headless;
}

void ServerSession::stop() {
    if (!i_->running.exchange(false)) return;
    if (i_->hostSessionId != 0) detail::setGlassEffectSink(i_->hostSessionId, {});
    // 🎯T219.4 cancel open purchase sheets while the wire is still up.
    if (i_->hostSessionId != 0) unbindServerIap(i_->hostSessionId);
    {
        std::lock_guard<std::mutex> hlk(i_->handshakeMu);
        i_->handshakeClosed = true;
    }
    i_->handshakeCv.notify_all();
    if (i_->sideband) i_->sideband->close();
    {
        std::lock_guard<std::mutex> lk(i_->wireSendMu);
        for (auto& w : i_->wires) {
            if (w) w->close();
        }
        if (i_->wire) i_->wire->close();
    }
    if (i_->sidebandThread.joinable()) i_->sidebandThread.join();
    for (auto& t : i_->inputThreads) {
        if (t.joinable()) t.join();
    }
    i_->inputThreads.clear();
}

bool ServerSession::active() const { return i_->hasPlayer.load(); }

std::atomic<bool>* ServerSession::activeFlag() { return &i_->hasPlayer; }

ViewerMetricsStore* ServerSession::viewerMetrics() { return &i_->viewer; }
MotionStore* ServerSession::motionStore() { return &i_->motion; }

void ServerSession::setWorkingDb(std::shared_ptr<sqlpipe::Database> db,
                                 std::string schemaDdl) {
    std::lock_guard<std::mutex> lk(i_->workingDbMu);
    i_->workingDb = std::move(db);
    i_->schemaDdl = std::move(schemaDdl);
    SPDLOG_INFO("ServerSession: SP2T working db bound ({}, schema={} bytes)",
                i_->workingDb ? "ok" : "null", i_->schemaDdl.size());
    // 🎯T154: the game thread, before the factory — nothing holds a prepared
    // statement yet, so the player's seed can replace the db safely.
    i_->applyPendingSp2tLocked();
}

void ServerSession::Impl::applyPendingSp2tLocked() {
    if (pendingSp2t.empty() || !workingDb) return;
    std::vector<uint8_t> seed;
    seed.swap(pendingSp2t);
    if (loadSqliteMain(workingDb->handle(),
                       std::span<const uint8_t>(seed.data(), seed.size()))) {
        // Player only seeds when it has user tables, so schema travels
        // with the dump. schemaDdl was applied at Database open before
        // this replace; notify watchers of the new contents.
        workingDb->notify();
        SPDLOG_INFO("ServerSession: SP2T snapshot applied ({} bytes, "
                    "schemaDdl={}B retained for bind)",
                    seed.size(), schemaDdl.size());
    } else {
        SPDLOG_WARN("ServerSession: SP2T snapshot apply failed ({} bytes)",
                    seed.size());
    }
}

void ServerSession::maybePushSp2t() {
    if (!i_->hasPlayer.load()) return;
    const auto now = std::chrono::steady_clock::now();
    if (i_->lastSp2tPush.time_since_epoch().count() != 0 &&
        now - i_->lastSp2tPush < Impl::kSp2tPushInterval) {
        return;
    }
    // Mark interval even if dump is empty so we do not spin dump every frame
    // when the working set is missing.
    i_->lastSp2tPush = now;
    i_->pushSp2tSnapshot("stream");
}

void ServerSession::onCapturedFrame(const std::uint8_t* px, int w, int h) {
    if (!i_->hasPlayer.load() || !px || w <= 0 || h <= 0) return;

    // 🎯T204.7 Parity oracle: when cmdstream requested a local Metal reference
    // capture for this sequence number, save server_<seq>.png and disarm.
    if (i_->transport.load() == wire::kTransportCommandStream) {
        if (i_->parityCaptureArmed) {
            i_->parityCaptureArmed = false;
            i_->capturePixels.store(false);
            if (const char* outDir = std::getenv("GE_PARITY_OUT_DIR"); outDir && *outDir) {
                std::error_code ec;
                std::filesystem::create_directories(outDir, ec);
                const std::string path =
                    std::string(outDir) + "/server_" +
                    std::to_string(i_->parityCaptureSeq) + ".png";
                if (ge::writePng(path, px, w, h)) {
                    SPDLOG_INFO("ParityOracle: saved server frame seq={} ({}x{}) -> {}",
                                i_->parityCaptureSeq, w, h, path);
                } else {
                    SPDLOG_ERROR("ParityOracle: failed writing {}", path);
                }
            }
        }
        return;
    }

    // Wait briefly for the player's DeviceInfo + PlayerCapabilities (SP2K)
    // handshake before spinning up VideoToolbox H.264. Modern players send
    // SP2K immediately after DeviceInfo and negotiate cmdstream within ~5ms,
    // so skipping pre-handshake H.264 avoids 200ms of wasted VT init and
    // stray H.264 AUs arriving on a cmdstream player. Legacy players that
    // never send SP2K start H.264 after the 150ms grace window.
    if (!i_->encoder) {
        const int64_t diUs = i_->firstDeviceInfoUs.load();
        if (diUs == 0) return;
        const bool capsKnown = [&] {
            std::lock_guard<std::mutex> lk(i_->inputDispatchMu);
            return i_->hasPlayerCaps || i_->forcedFallbackH264;
        }();
        if (!capsKnown) {
            const int64_t nowUs = std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
            if (nowUs - diUs < 150000) return;
        }
        if (i_->transport.load() == wire::kTransportCommandStream) return;
    }

    // Encode at the CAPTURED frame's actual dimensions (StreamClient's original
    // behaviour): the frame we hand VideoToolbox is exactly what the swapchain
    // presented. DeviceInfo is a hint, not a resize trigger.
    if (!i_->encoder || i_->encW != w || i_->encH != h) {
        i_->encW = w;
        i_->encH = h;
        i_->encoder = std::make_unique<VideoEncoder>(
            w, h, 60, [this](VideoEncoder::Frame f) { i_->onEncoded(f); });
    }
    i_->encoder->encode(px, static_cast<size_t>(w) * 4);
}

void ServerSession::sendAudio(const std::uint8_t* payload, std::size_t n,
                              bool isConfig) {
    auto frame = [](uint32_t len) {
        std::vector<uint8_t> m(sizeof(wire::MessageHeader) + len);
        const wire::MessageHeader hdr{wire::kAudioMagic, len};
        std::memcpy(m.data(), &hdr, sizeof(hdr));
        return m;
    };
    std::vector<uint8_t> msg = frame(static_cast<uint32_t>(n));
    std::memcpy(msg.data() + sizeof(wire::MessageHeader), payload, n);
    std::lock_guard<std::mutex> lk(i_->wireSendMu);
    if (isConfig) {
        i_->audioConfig = msg;
        for (auto& [seat, configured] : i_->audioWires) configured = false;
    }
    for (auto& w : i_->wires) {
        if (!w || !w->isOpen()) continue;
        auto it = i_->audioWires.find(w.get());
        if (it == i_->audioWires.end()) continue;
        if (!it->second) {
            if (i_->audioConfig.empty()) continue;  // no config yet: hold data
            w->sendBinary(i_->audioConfig.data(), i_->audioConfig.size());
            it->second = true;
            if (isConfig) continue;  // the config was this message
        }
        w->sendBinary(msg.data(), msg.size());
    }
}

bool ServerSession::audioListening() const {
    std::lock_guard<std::mutex> lk(i_->wireSendMu);
    return !i_->audioWires.empty();
}

std::uint32_t ServerSession::latestFrameSeq() const {
    const uint32_t s = i_->seq.load();
    return s == 0 ? 0 : s - 1;
}

std::atomic<bool>* ServerSession::capturePixelsFlag() { return &i_->capturePixels; }
std::atomic<bool>* ServerSession::viewerNativeSizeFlag() { return &i_->viewerNativeSize; }
std::atomic<uint32_t>* ServerSession::paceMilliHzFlag() { return &i_->paceMilliHz; }

void ServerSession::onFrameBegin(int contentW, int contentH) {
    if (!i_->hasPlayer.load()) return;
    if (i_->transport.load() != wire::kTransportCommandStream) return;
    const uint32_t s = i_->seq.fetch_add(1);
    i_->lastFrameSeq = s;
    i_->perf.frameBegin(perfNowUs());  // 🎯T220 (applies GE_PERF_THROTTLE_MS)
    perfThrottle(i_->perf);
    const bool coldForced = i_->forceColdStart.exchange(false);
    if (coldForced) {
        // Render thread: safe to reset cmdstream state. Existing glasses
        // tolerate the re-sent full blobs; the newcomer needs them.
        i_->cmdCache.clear();
        i_->live.resetSession();
        cmdstream::sokol::resetSession();
        SPDLOG_INFO("ServerSession: cold frame forced (late joiner or SP2R)");
    }
    // 🎯T204.9: seed the held-set from the glass's durable-cache inventory
    // (after any clear above).
    {
        std::lock_guard<std::mutex> lk(i_->inputDispatchMu);
        if (coldForced || i_->inventoryDirty) {
            for (const auto& h : i_->peerInventory) i_->cmdCache.markHeld(h);
            if (i_->inventoryDirty && !i_->peerInventory.empty())
                SPDLOG_INFO("ServerSession: held-set seeded from inventory ({} hashes)",
                            i_->peerInventory.size());
            i_->inventoryDirty = false;
        }
    }

    // 🎯T204.7 Parity oracle: arm local Metal readback on the requested seq.
    static const int parityTargetSeq = [] {
        if (const char* e = std::getenv("GE_PARITY_FRAME_SEQ"); e && *e) {
            return std::atoi(e);
        }
        return -1;
    }();
    static const bool hasParityDir = [] {
        const char* e = std::getenv("GE_PARITY_OUT_DIR");
        return e && *e;
    }();
    if (hasParityDir && parityTargetSeq >= 0 && static_cast<int>(s) == parityTargetSeq) {
        i_->parityCaptureArmed = true;
        i_->parityCaptureSeq = s;
        i_->capturePixels.store(true);
    }

    wire::PlayerCapabilities capsSnapshot{};
    {
        std::lock_guard<std::mutex> lk(i_->inputDispatchMu);
        capsSnapshot = i_->playerCaps;
    }
    const uint16_t cw = contentW > 0 ? static_cast<uint16_t>(
        std::min(contentW, 65535)) : 0;
    const uint16_t ch = contentH > 0 ? static_cast<uint16_t>(
        std::min(contentH, 65535)) : 0;
    // Full sokol dispatch capture (🎯T128.2.2): do not arm legacy SpriteBatch
    // LiveCapture so SpriteBatch draws flow through sg_* once without duplication.
    cmdstream::sokol::beginFrame(s, cw, ch, &i_->cmdCache, capsSnapshot);
}

void ServerSession::onFrameEnd() {
    if (!cmdstream::sokol::active()) return;
    auto res = cmdstream::sokol::endFrame();
    if (!res.missingShaderReason.empty()) {
        // 🎯T128.2.4: player's shader format cannot be supplied → fall back to H.264.
        i_->fallbackToH264(res.missingShaderReason);
        return;
    }
    if (!res.missingTextureReason.empty()) {
        // 🎯T204.3: an image the player cannot sample and the server cannot decode.
        i_->fallbackToH264(res.missingTextureReason);
        return;
    }
    if (res.payload.empty() && res.prePackets.empty()) return;

    for (const auto& pre : res.prePackets) {
        if (!pre.empty()) {
            i_->sendWire(wire::kCommandStreamMagic, pre.data(),
                         static_cast<uint32_t>(pre.size()));
        }
    }

    i_->perf.frameSerialised(perfNowUs());  // 🎯T220
    // 🎯T159: emit metadata precedes its frame on the same ordered stream.
    {
        using namespace std::chrono;
        wire::FrameMeta fm{};
        fm.seq = i_->lastFrameSeq;
        fm.serverUs = static_cast<uint64_t>(duration_cast<microseconds>(
            system_clock::now().time_since_epoch()).count());
        i_->sendWire(wire::kFrameMetaMagic, &fm,
                     static_cast<uint32_t>(sizeof(fm)));
    }
    i_->sendWire(wire::kCommandStreamMagic, res.payload.data(),
                 static_cast<uint32_t>(res.payload.size()));

    // Bandwidth & capture telemetry (🎯T128.2.2 / 🎯T204.2).
    const size_t totalBytes = res.totalWireBytes ? res.totalWireBytes : res.payload.size();
    i_->perfFrameSent(totalBytes + sizeof(wire::MessageHeader) + sizeof(wire::FrameMeta));  // 🎯T220
    const auto now = std::chrono::steady_clock::now();
    if (res.coldFrame) {
        SPDLOG_INFO("ServerSession: SP2S COLD frame seq={} wire={}B chunks={} ops={} "
                    "passes={} draws={} full_blobs={} refs={} full_blob_bytes={} "
                    "blob_wire_bytes={} lz4_blobs={} unsupported={}",
                    i_->lastFrameSeq, totalBytes, res.prePackets.size() + 1, res.stats.opCount,
                    res.passCount, res.drawCalls, res.stats.fullBlobCount,
                    res.stats.refBlobCount, res.stats.fullBlobBytes,
                    res.stats.wireBlobBytes, res.stats.compressedBlobCount,
                    res.unsupportedCalls);
        i_->bwWindowStart = now;
        i_->bwWindowBytes = 0;
        i_->bwWindowFrames = 0;
        i_->coldAt = now;
        i_->bytesSinceCold = totalBytes;
    } else {
        i_->bytesSinceCold += totalBytes;
        i_->bwWindowBytes += totalBytes;
        ++i_->bwWindowFrames;
        const double dt = std::chrono::duration<double>(now - i_->bwWindowStart).count();
        if (dt >= 2.0) {
            const double bps = dt > 0.0 ? double(i_->bwWindowBytes) / dt : 0.0;
            SPDLOG_INFO("ServerSession: SP2S steady seq={} frames={} rate={:.1f}KB/s "
                        "avg={}B/frame ops={} passes={} draws={} unsupported={} "
                        "since_cold={}B/{:.1f}s",
                        i_->lastFrameSeq, i_->bwWindowFrames, bps / 1024.0,
                        i_->bwWindowFrames ? (i_->bwWindowBytes / i_->bwWindowFrames) : 0,
                        res.stats.opCount, res.passCount, res.drawCalls,
                        cmdstream::sokol::totalUnsupportedCalls(), i_->bytesSinceCold,
                        std::chrono::duration<double>(now - i_->coldAt).count());
            i_->bwWindowStart = now;
            i_->bwWindowBytes = 0;
            i_->bwWindowFrames = 0;
        }
    }
}

// ── 🎯T220 stream performance attribution ───────────────────────────
// SP2K: subscribe the wire to SP2Z when it advertised kStreamFeatPerfReport
// (any seat, so spectators get their own records). SP2z: answer at once,
// to that wire only, with the last window's report plus the clock echo.
bool ServerSession::Impl::handlePerfMessage(uint32_t magic,
                                            const std::vector<char>& data,
                                            SeatId from) {
    const auto* payload = reinterpret_cast<const uint8_t*>(
        data.data() + sizeof(wire::MessageHeader));
    const size_t avail = data.size() - sizeof(wire::MessageHeader);
    if (magic == wire::kPlayerCapsMagic) {
        wire::PlayerCapabilities caps{};
        if (parsePlayerCapabilities(payload, avail, caps))
            perf.noteCaps(from, caps.streamFeatures);
        return false;  // normal SP2K handling continues
    }
    if (magic != wire::kPerfPingMagic) return false;
    const uint64_t recvUs = perfUnixUs();
    wire::PerfPing ping{};
    if (!perf.wants(from) || !parsePerfPing(payload, avail, ping)) return true;
    updatePace(pace.report(from, perfNowUs(), ping));  // 🎯T224
    const wire::MessageHeader hdr{wire::kPerfReportMagic,
                                  static_cast<uint32_t>(sizeof(wire::PerfReport))};
    std::vector<uint8_t> msg(sizeof(hdr) + sizeof(wire::PerfReport));
    std::lock_guard<std::mutex> lk(wireSendMu);
    for (auto& w : wires) {
        if (w.get() != from || !w->isOpen()) continue;
        const auto rep = perfEcho(perf.lastReport(), ping.playerUs, recvUs, perfUnixUs());
        std::memcpy(msg.data(), &hdr, sizeof(hdr));
        std::memcpy(msg.data() + sizeof(hdr), &rep, sizeof(rep));
        w->sendBinary(msg.data(), msg.size());
    }
    return true;
}

// Render thread, after a frame's packets went out: account it and, when a
// window closes, send its SP2Z to every subscribed wire.
void ServerSession::Impl::perfFrameSent(size_t bytes) {
    const uint64_t now = perfNowUs();
    perf.frameSent(now, bytes, lastFrameSeq);
    wire::PerfReport rep{};
    if (!perf.rollWindow(now, rep)) return;
    const auto subs = perf.subscribers();
    if (subs.empty()) return;
    const wire::MessageHeader hdr{wire::kPerfReportMagic,
                                  static_cast<uint32_t>(sizeof(rep))};
    std::vector<uint8_t> msg(sizeof(hdr) + sizeof(rep));
    std::memcpy(msg.data(), &hdr, sizeof(hdr));
    std::memcpy(msg.data() + sizeof(hdr), &rep, sizeof(rep));
    std::lock_guard<std::mutex> lk(wireSendMu);
    for (auto& w : wires) {
        if (w && w->isOpen() &&
            std::find(subs.begin(), subs.end(), w.get()) != subs.end())
            w->sendBinary(msg.data(), msg.size());
    }
}

} // namespace ge
