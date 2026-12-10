// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// runServer — the SERVER BUILD entry for ge::run() (🎯T92.2.2 / 🎯T154.1).
//
// Desktop game and stream server are **totally different builds**:
//   make              → bin/<app>         (windowed DirectRenderHost)
//   make GE_SERVER=1  → bin/<app>-server  (-DGE_SERVER_BUILD, this TU linked)
//
// The server is a **console stream host** (stdio + relay), not a Mac game app.
// Product story (🎯T154.1): distinct `make server` binary, no Dock/foreground
// GUI identity (Accessory policy).
//
// 🎯T128.6 A process that serves only command-stream sessions is fully
// headless: no SDL video, no AppKit, no window (hidden or otherwise), no
// CAMetalLayer and no Metal device — sg_* is recorded into sokol's dummy
// backend. That is the mother (it never streams) and every child whose glass
// negotiated the command stream. Only a child serving an H.264 session brings
// up a hidden window + Metal to render and encode, and it exits with its
// session, so the GPU path lives exactly as long as that session.
//
// Kept in a separate TU so mobile distribution (GE_DIRECT_ONLY) omits wire.

#include "../RunDirect.h"
#include "ServerSession.h"
#include "StreamAudio.h"

#include <ge/MotionStream.h>
#include <ge/Protocol.h>
#include <ge/SessionHost.h>
#include <sqlpipe.h>

#include <spdlog/spdlog.h>

#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#if TARGET_OS_OSX
#import <AppKit/AppKit.h>
#endif
#endif

namespace ge {

namespace {

// Console process identity on macOS: no Dock icon, do not steal focus.
// Call after SDL has brought up NSApp (first video init). Safe to call early
// if NSApp already exists; no-op if not yet.
void adoptConsoleProcessIdentity() {
#if defined(__APPLE__) && TARGET_OS_OSX
    @autoreleasepool {
        if (NSApp == nil) {
            // Ensure AppKit is up enough to set policy (SDL may not have yet).
            [NSApplication sharedApplication];
        }
        // Accessory: no Dock tile; not a normal foreground app.
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        // Do not activate / order front anything.
    }
#endif
}

// 🎯T218: select the dummy audio driver at static-initialisation time, so a
// game that touches SDL audio before ge::run still never opens the host's
// output. runServer repeats it (idempotent) for clarity.
const bool kHostAudioPrepared = (StreamAudio::prepareHostAudio(), true);

} // namespace

void runServer(Factory factory, const SessionHostConfig& config) {
    // 🎯T218: before anything can initialise SDL audio — the host's own
    // speakers are never a sink in a server build.
    StreamAudio::prepareHostAudio();
    std::string name =
        config.appName && *config.appName ? config.appName : "server";
    // Optional catalogue override for multi-server proof / factory renames
    // (🎯T100.5): GE_SERVER_NAME=multimaze2 bin/tiltbuggy-server.
    if (const char* n = std::getenv("GE_SERVER_NAME"); n && *n) {
        name = n;
    }

    // The relay address is a RUNTIME parameter of a server build (an address,
    // not a mode): GE_SERVER=<host:port>, set by whatever spawns the instance
    // (spyder's factory). Defaults to the daemon's conventional local address.
    std::string host = "127.0.0.1";
    int port = 3030;
    if (const char* s = std::getenv("GE_SERVER")) {
        const std::string addr = s;
        const auto colon = addr.rfind(':');
        if (colon != std::string::npos) {
            host = addr.substr(0, colon);
            port = std::atoi(addr.c_str() + colon + 1);
        } else if (!addr.empty()) {
            host = addr;
        }
    }

    // The wire::SessionConfig the player receives on attach — same session
    // policy the direct host would apply locally (sensors, orientation,
    // immersive chrome, screen-saver). 🎯T154: viewer glass applies these.
    wire::SessionConfig sc{};
    // 🎯T219.1: parallax opts the glass's attitude sensor in, as it does the
    // local one in direct mode; gyro / attitude arrive as SP2Q at motionHz.
    sc.sensors = sessionSensors(config.sensors, config.parallaxFactor);
    sc.motionHz = config.motionHz;
    sc.orientation = config.orientation;
    if (config.immersive) sc.flags |= wire::kSessionFlagImmersive;
    if (config.disableScreenSaver) sc.flags |= wire::kSessionFlagNoScreenSaver;

    auto server = std::make_shared<ServerSession>(host, port, name, sc);
    server->start();
    // In per-session child mode (GE_WIRE_SESSION), wait briefly for the
    // player's initial DeviceInfo + PlayerCapabilities so factory(ctx) sees
    // the glass's real dimensions and DeviceTier (ASTC/ETC2/mobile RAM) before
    // opening GPU textures or tile pyramids.
    server->waitForInitialHandshake(3000);
    // 🎯T128.6 Headless unless this process must render pixels (H.264).
    const bool headless = server->decideHeadless();
    if (!headless) adoptConsoleProcessIdentity();
    SPDLOG_INFO("runServer: '{}' streaming to relay {}:{}", name, host, port);

    // 🎯T218: capture the game's audio for the player. Started before the
    // factory runs so the capture fixes the (dummy) device format first.
    // GE_STREAM_AUDIO=0 keeps the capture (the host stays silent) but sends
    // nothing — the A/B switch for measuring the stream's transport cost.
    const char* streamEnv = std::getenv("GE_STREAM_AUDIO");
    const bool streamAudio = !(streamEnv && std::strcmp(streamEnv, "0") == 0);
    if (!streamAudio) SPDLOG_INFO("runServer: GE_STREAM_AUDIO=0 — game audio is not streamed");
    auto audio = std::make_shared<StreamAudio>(
        [server](const std::uint8_t* p, std::size_t n, bool isConfig) {
            server->sendAudio(p, n, isConfig);
        },
        [server, streamAudio] { return streamAudio && server->audioListening(); },
        [server] { return server->latestFrameSeq(); });
    audio->start();

    // Offscreen drawable only — player is the glass. Not a user-facing window.
    // A headless host has no drawable at all.
    SessionHostConfig cfg = config;
    cfg.hidden = true;

    ServerHook hook;
    hook.nullBackend = headless;
    hook.active = server->activeFlag();
    hook.capturePixels = server->capturePixelsFlag();
    hook.viewerNativeSize = server->viewerNativeSizeFlag();
    hook.paceMilliHz = server->paceMilliHzFlag();  // 🎯T224
    hook.viewer = server->viewerMetrics();
    hook.motion = server->motionStore();  // 🎯T219.1
    hook.sink = [server](const std::uint8_t* px, int w, int h) {
        server->onCapturedFrame(px, w, h);
    };
    hook.beforeRender = [server](int w, int h) { server->onFrameBegin(w, h); };
    hook.afterRender = [server] {
        server->onFrameEnd();
        // 🎯T154 SP2T: continuous fire-and-forget durable push (~0.5s).
        server->maybePushSp2t();
        server->pumpTextInput();  // 🎯T219.3 keyboard follows the game
    };
    hook.onStop = [server, audio] {
        audio->stop();
        server->stop();
    };
    // 🎯T158: AccelSynth arm transitions → SP2A to the primary glass.
    hook.armSink = [server](bool armed) { server->sendArmState(armed); };
    hook.bindSession = [server](std::uint32_t sid) { server->setSessionId(sid); };  // T175.8
    // Capture schema so setWorkingDb can retain it for post-seed re-apply.
    const std::string schema = config.schemaDdl;
    hook.bindDb = [server, schema](std::shared_ptr<sqlpipe::Database> db) {
        server->setWorkingDb(std::move(db), schema);
    };

    SPDLOG_INFO("runServer: console stream host (not a desktop game window)");
    // runDirectHosted constructs DirectRenderHost (SDL_Init / NSApp); console
    // policy is re-applied at the end of host construction via ServerHook path.
    runDirectHosted(std::move(factory), std::move(cfg), &hook);
}

} // namespace ge
