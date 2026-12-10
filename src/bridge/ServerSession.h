// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// ServerSession — the server side of the canonical brokered wire, as a
// sink/pump the direct run loop drives (🎯T92.2.2). It is NOT a RenderHost:
// server mode is a hidden-window variant of DirectRenderHost that streams ge's
// canonical H.264 wire, so the render host stays DirectRenderHost and this
// object only owns the relay sockets, the encoder, and the input pump.
//
// Lifecycle: constructed from the relay's host/port/name + the game's
// wire::SessionConfig, start() spins the sideband thread that waits for a
// player to attach (/ws/server?name=), openWire() dials the per-session wire
// (/ws/server/wire/<id>), and while a player is attached active() is true so
// DirectRenderHost arms per-frame capture. Each captured frame is handed to
// onCapturedFrame() on the game thread, H.264-encoded, and sent as a
// kVideoStreamMagic packet. Relayed SDL events arrive on the input thread and
// are pushed into the SDL event queue (DirectRenderHost's pumpEvents dispatches
// them). Multi-session fan-out encode (🎯T100.2): multiple players may
// attach; video is broadcast to every open wire. LAN/dev only.
#pragma once

#include <ge/Protocol.h>
#include <ge/ViewerMetrics.h>
#include <sqlpipe.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ge {

class MotionStore;

class ServerSession {
public:
    // host:port is the relay (spyder's HTTP addr); name identifies the server
    // in the relay catalogue (/stream/servers). cfg is the game-wide session
    // requirements (sensors, orientation) sent to the player on attach.
    ServerSession(std::string host, int port, std::string name,
                  const wire::SessionConfig& cfg);
    ~ServerSession();

    ServerSession(const ServerSession&) = delete;
    ServerSession& operator=(const ServerSession&) = delete;

    // T175.8 The host session this server serves; injected via
    // ServerHook.bindSession after the Context exists. 0 until bound.
    void setSessionId(std::uint32_t sid);

    // Spawn the relay connection thread (returns immediately).
    void start();
    // Child-session mode (GE_WIRE_SESSION): block briefly until the player's
    // initial DeviceInfo + PlayerCapabilities handshake arrives (or timeout),
    // so factory(ctx) sees the player's real dimensions and DeviceTier before
    // opening GPU textures/tile pyramids. No-op in mother mode.
    void waitForInitialHandshake(int timeoutMs = 3000);
    // 🎯T128.6 After the handshake: decide whether this process can run fully
    // headless (no window, no GPU device). True for the mother process (it
    // never streams; each glass gets its own child) and for a child whose
    // session negotiated the command stream with every shader variant the
    // glass needs. False for an H.264 session, legacy broadcast mode, the
    // parity oracle (GE_PARITY_OUT_DIR, needs real pixels), or
    // GE_SERVER_HEADLESS=0. Call once, before the render host exists; the
    // answer is remembered so a later fallback knows there is no GPU.
    bool decideHeadless();
    // Tear down: stop capture, close sockets, join threads.
    void stop();

    // True while a player is attached — DirectRenderHost gates its per-frame
    // capture arming on this (via activeFlag()).
    bool active() const;

    // The atomic DirectRenderHost polls each frame to decide whether to arm
    // capture. Lives as long as this ServerSession.
    std::atomic<bool>* activeFlag();

    // Game thread: a just-presented frame's pixels (as delivered by
    // SokolContext::captureNextFrame). Encodes + sends when a player is
    // attached; a no-op otherwise. The encode dimensions are the CAPTURED
    // frame's actual w×h — NOT any DeviceInfo the player advertised — so the
    // player receives frames at the server's own render resolution and
    // letterboxes/scales as it sees fit. No-op under transport=cmdstream
    // (sprite LiveCapture path instead).
    void onCapturedFrame(const std::uint8_t* px, int w, int h);

    // 🎯T128 command-stream: arm/flush LiveCapture around onRender.
    // contentW/H = server swapchain pixels (for player aspect-fit letterbox).
    void onFrameBegin(int contentW, int contentH);
    // 🎯T158: SP2A arm-state to the primary seat's glass (transitions only).
    void sendArmState(bool armed);
    void onFrameEnd();

    // When false, DirectRenderHost skips GPU framebuffer readback.
    std::atomic<bool>* capturePixelsFlag();

    // 🎯T204.4: When true (cmdstream rung), DirectRenderHost sizes Context and
    // swapchain to the viewer's exact reported pixel size and pixel ratio.
    std::atomic<bool>* viewerNativeSizeFlag();

    // 🎯T224: the frame rate the glass can present (mHz), from its SP2z
    // pacing reports via GlassPace; 0 = no report yet (keep the default).
    std::atomic<uint32_t>* paceMilliHzFlag();

    // Player DeviceInfo / SafeAreaUpdate snapshot for Context discovery.
    // Owned by this session; outlives the host while start()..stop() is active.
    ViewerMetricsStore* viewerMetrics();

    // 🎯T219.1 The primary glass's attitude (SP2Q) for Context::parallax().
    // Owned by this session, like viewerMetrics().
    MotionStore* motionStore();

    // 🎯T154 SP2T: bind the host Context::db() (:memory: under stream) so
    // player snapshots can seed it and continuous / detach pushes can write
    // durable state back to the player. schemaDdl is re-applied after a
    // player seed so empty or older dumps cannot leave the working set
    // without the game's tables.
    void setWorkingDb(std::shared_ptr<sqlpipe::Database> db,
                      std::string schemaDdl = {});

    // 🎯T154 SP2T: fire-and-forget push of the working set to the player
    // durable store. Rate-limited (~0.5s). Safe to call every frame from
    // the game thread; no-op when no player is attached. Does not block
    // on player ack — dump + wire send only.
    void maybePushSp2t();


    // 🎯T218 game audio (StreamAudio's sink): one SP2O payload, delivered to
    // every wire whose player advertised kStreamFeatAudio. A config record is
    // cached and sent ahead of the first data packet on each such wire.
    void sendAudio(const std::uint8_t* payload, std::size_t n, bool isConfig);
    // True while any attached player advertised kStreamFeatAudio.
    bool audioListening() const;
    // Newest frame seq emitted (0 before the first frame).
    std::uint32_t latestFrameSeq() const;

    // 🎯T219.3 Game thread, once per frame: forward the host window's
    // text-input state (start / stop / area / hints) to the primary glass as
    // SP2J when it changes. See ServerTextInput.h for the mechanism.
    void pumpTextInput();

private:
    struct Impl;
    std::unique_ptr<Impl> i_;
};

} // namespace ge
