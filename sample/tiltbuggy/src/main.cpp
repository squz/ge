// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// TiltBuggy — a ge sample, an exact-match port of the 2013 Chipmunk/iOS
// TiltBuggy (🎯T137): a tiled-asphalt arena with ice + dirt patches and the
// buggy, driven by device tilt. Tilt the device (or, on desktop/sim/emu, hold
// Shift and drag — AccelSynth) and the buggy drives across the arena; ice and
// dirt rob traction. Title banner is interactive (T109 test case): tap the
// "TiltBuggy" heading to reset the car to spawn.
//
// CORE GAME: tilt→gravity, the vehicle-dynamics model (Scene.cpp), the surface
// traps, the camera, and the original textures (Renderer.cpp).
//
// ge ENGINE SHOWCASES remain wired but INVISIBLE / off-by-default (the visible
// ones — BUY PRO, title, recolour, SVG decals — were stripped for parity;
// reintroduce later, 🎯T137.6): app-channel state slices + perf counters
// (🎯T92/T115), GE_RENDER_ON_DEMAND idle (🎯T131/T132), GE_DEBUG_OVERLAY
// (🎯T97), the headless `render` verb + goldens (🎯T124), presentation-tilt on
// synth platforms (🎯T94), and the dormant ge::iap catalogue (🎯T65.7).

#include "AvPulse.h"
#include "IapDemo.h"
#include "Renderer.h"
#include "GlassFx.h"
#include "Scene.h"
#include "TextFieldDemo.h"  // 🎯T219.3 TEXT_FIELD demo

#include <ge/appchannel.h>
#include <ge/box2d_render.h>  // 🎯T131.2 renderWhileAwake
#include <ge/box2d_slice.h>
#include <ge/button.h>
#include <ge/hint.h>       // 🎯T170 gesture-hint timeline (data-only tier)
#include <ge/hint_hand.h>  // 🎯T170 default SDF hand renderer
#include <ge/hint_input.h>  // 🎯T177 hint-driven synthetic touch
#include <ge/iap.h>
#include <ge/ortho.h>
#include <ge/sprite.h>
#include <ge/svg.h>
#include <ge/transform.h>
#include <ge/Protocol.h>
#include <ge/Resource.h>
#include <ge/SensorEvent.h>  // 🎯T219.1 gyro vs accelerometer
#include <ge/sdl_input.h>
#include <ge/SessionHost.h>
#include <sqlpipe.h>
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>  // required on iOS/Android; no-op on desktop
#include <spdlog/spdlog.h>

#if defined(__APPLE__)
#include <TargetConditionals.h>  // TARGET_OS_IOS — guards the host-only render path
#endif

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>

// 🎯T92.1 GE_FACTORY mode (below) forks game instances via posix_spawn.
#include <spawn.h>
#include <unistd.h>
#include <chrono>
#include <thread>
#include <vector>
extern char** environ;

namespace {

// 🎯T137.1 Restored to the 2013 ~10-unit world (was 1/16-shrunk to 0.625). The
// follow-camera (🎯T137.3) keeps the buggy on screen, so the arena no longer
// has to be tiny, and box2d v3's solver prefers human-scale bodies.
constexpr float kWorldHalfExtent = 10.0f;

// Device acceleration (≈9.8 m/s² per g) scaled into world gravity. The 2013
// game drove gravity at ~100 per g for a snappy arcade feel; this gain is the
// equivalent knob at this world scale (tuned in 🎯T16).
constexpr float kGravityGain = 10.0f;
// A device standing fully upright puts ~1 g on one axis → |gravity| ≈ 98
// world units/s² against a ~20-unit world: the buggy tunnels through the
// walls and escapes (seen live on the A9 tablet). Clamp tilt gravity to a
// playable ceiling, and teleport an escaped buggy back to spawn — the
// latter also self-heals stale SP2T poses seeded from a glass's old db.
constexpr float kMaxTiltGravity = 30.0f;
constexpr float kEscapeBound = kWorldHalfExtent * 8.0f;

// 🎯T154 SP2T pose durability test: single-row pose table written every 0.5s.
// Schema is applied by DirectRenderHost via SessionHostConfig.schemaDdl.
constexpr const char* kPoseSchemaDdl =
    "CREATE TABLE pose ("
    "  id INTEGER PRIMARY KEY CHECK (id = 1),"
    "  x REAL NOT NULL,"
    "  y REAL NOT NULL,"
    "  angle REAL NOT NULL,"
    "  updated_at REAL NOT NULL"
    ");";

constexpr float kPoseWriteIntervalSec = 0.5f;

struct State {
    std::unique_ptr<tiltbuggy::Scene> scene;
    std::unique_ptr<tiltbuggy::Renderer> renderer;
    b2Vec2 gravity{0, 0};
    bool rendererInited = false;
    bool renderOnDemand = false;        // 🎯T131.5 GE_RENDER_ON_DEMAND demo
    // 🎯T219.1 motion-sensor proving ground (GE_PARALLAX / GE_GYRO): the last
    // Context::parallax() and gyroscope sample the game saw, for the "motion"
    // state slice and the periodic log. Identical in direct and stream builds.
    float parallaxFactor = 0.f;
    bool wantGyro = false;
    ge::la::float2 parallax{0.f, 0.f};
    float gyro[3] = {0.f, 0.f, 0.f};
    uint64_t gyroEvents = 0;
    uint64_t motionFrames = 0;
    float arenaAspect = 0.f;            // rebuild scene when content aspect changes
    // 🎯T227 layout passes seen (RunConfig::onLayoutChange) and the last one's
    // change bits, for the "layout" state slice a fold check reads.
    uint64_t layoutPasses = 0;
    uint32_t lastLayoutBits = 0;
    nlohmann::json layoutJson = nlohmann::json::object();
    float poseWriteAccum = 0.f;         // 🎯T154 durable pose write cadence
    std::shared_ptr<sqlpipe::Database> db;  // Context::db() for pose persistence
    // T109: title heading as hit target — tap resets buggy to origin.
    // Metadata + hitBounds feed ge's built-in hit_targets slice.
    ge::Button titleResetBtn;
    ge::Rect   titleBannerPts{};
    ge::Rect   playfieldPts{};
    float      fullW = 0.f, fullH = 0.f;

    // 🎯T170 gesture-hint demo. `hint` is set by a fixture ("hint" key) or
    // the HINT env var. Default tier draws ge's SDF hand; HINT_STYLE=ring
    // is the data-only tier — the app consumes pointers() + tags and draws
    // its own aesthetic (expanding rings on contact) with SpriteBatch.
    std::unique_ptr<ge::hint::Player> hint;
    bool                              hintRing = false;
    struct HintRipple {
        ge::la::float2 posUnit;  // unit gesture space; mapped at draw time
        float          age = 0.f;
    };
    std::vector<HintRipple> ripples;
    ge::Rect                hintAreaPts{};
    // 🎯T177 HINT_DRIVE=1: the hint ALSO drives synthetic touch through
    // the production event path (opt-in — presentation alone is default).
    bool                    hintDrive = false;
    ge::hint::InputDriver   hintDriver;
    ge::Sprite              ringSprite;
    // 🎯T231 TILTBUGGY_EDGE_MARKER=1: red bar on the frame's bottom edge,
    // blue on its top, so a screenshot shows which physical edge is which.
    bool                    edgeMarker = false;
    ge::Sprite              markerBottom;
    ge::Sprite              markerTop;
    ge::SpriteBatch         ringBatch;
    std::unique_ptr<tiltbuggy::AvPulse> avPulse;  // 🎯T218 AV_PULSE probe
    // 🎯T219.2/.5 wall-hit haptics + GLASS_FX_DEMO tap-driven effects.
    tiltbuggy::GlassFx      glassFx;
    // 🎯T219.3 TEXT_FIELD=1|auto: a text field proving streamed text input.
    std::unique_ptr<tiltbuggy::TextFieldDemo> textField;
    // 🎯T219.4 TILTBUGGY_IAP=1: Buy Pro / Restore buttons (ge::iap proving ground).
    std::unique_ptr<tiltbuggy::IapDemo> iapDemo;
    bool foreground = true;
};

ge::hint::Kind hintKindFromName(const std::string& name) {
    using ge::hint::Kind;
    if (name == "double-tap") return Kind::DoubleTap;
    if (name == "long-press") return Kind::LongPress;
    if (name == "swipe") return Kind::Swipe;
    if (name == "drag") return Kind::Drag;
    if (name == "pinch-zoom") return Kind::PinchZoom;
    if (name == "pinch-rotate") return Kind::PinchRotate;
    return Kind::Tap;
}

// 🎯T124 Apply a serialized state to the live game — shared by the app-channel
// restore and the headless render path. The static arena is rebuilt by the
// Scene ctor; only the dynamic buggy pose + gravity + entitlement round-trip.
void applyState(State& state, const nlohmann::json& j) {
    if (j.contains("gravity")) {
        state.gravity.x = j["gravity"].value("x", 0.0f);
        state.gravity.y = j["gravity"].value("y", 0.0f);
    }
    if (j.contains("buggy") && state.scene) {
        const auto& b = j["buggy"];
        state.scene->applyPose({b.value("x", 0.0f), b.value("y", 0.0f),
                                b.value("angle", 0.0f)});
    }
    ge::iap::testing::setOwned("pro", j.value("pro", false));
    // 🎯T170 hint fixture: {"kind": "swipe", "time": 0.65, "from": [x,y],
    // "to": [x,y]} — build a non-looping player and seek it to `time` with
    // one update, so a golden render is a pure function of the fixture.
    // Reset unconditionally: renderBatch shares one State across items, so
    // a hint must never leak from one fixture into the next.
    state.hint.reset();
    state.hintRing = false;
    state.ripples.clear();
    if (j.contains("hint")) {
        const auto&      h = j["hint"];
        ge::hint::Params hp;
        hp.loop = false;
        if (h.contains("from") && h["from"].is_array() && h["from"].size() >= 2)
            hp.from = {h["from"][0].get<float>(), h["from"][1].get<float>()};
        if (h.contains("to") && h["to"].is_array() && h["to"].size() >= 2)
            hp.to = {h["to"][0].get<float>(), h["to"][1].get<float>()};
        state.hint = std::make_unique<ge::hint::Player>(
            hintKindFromName(h.value("kind", "tap")), hp);
        if (h.value("style", "") == "ring") {
            // Data-only tier golden: step deterministically so contact tags
            // spawn ripples at their true times and age to `time`.
            state.hintRing    = true;
            state.hint->onTag = [&state](std::string_view tag) {
                if (tag == ge::hint::tag::contact || tag == ge::hint::tag::pinchStart)
                    for (const auto& p : state.hint->pointers())
                        if (p.contact) state.ripples.push_back({p.pos, 0.f});
            };
            const float target = h.value("time", 0.0f);
            const float step   = 1.0f / 120.0f;
            for (float t = 0; t < target; t += step) {
                state.hint->update(step);
                for (auto& r : state.ripples) r.age += step;
                std::erase_if(state.ripples,
                              [](const State::HintRipple& r) { return r.age > 0.8f; });
            }
        } else {
            state.hint->update(h.value("time", 0.0f));
        }
    }
}

} // namespace

int main(int argc, char* argv[]) {
    const char* lso = std::getenv("TILTBUGGY_LARGE_SCREEN");
    const auto largeScreen =
        lso && std::strcmp(lso, "free") == 0   ? ge::SessionHostConfig::LargeScreenOrientation::Free
        : lso && std::strcmp(lso, "rotate") == 0 ? ge::SessionHostConfig::LargeScreenOrientation::Rotate
                                                 : ge::SessionHostConfig::LargeScreenOrientation::Lock;
    // 🎯T231 TILTBUGGY_ORIENTATION=portrait: a portrait-locked tiltbuggy, the
    // stand-in for a portrait game (MultiMaze) in the fold and rotation
    // checks. TILTBUGGY_ROTATE_MIN_ASPECT overrides rotateMinAspect.
    // 🎯T120 TILTBUGGY_ORIENTATION=free: no lock, so the app follows its
    // Info.plist UISupportedInterfaceOrientations (the iOS no-lock check).
    const char* orient = std::getenv("TILTBUGGY_ORIENTATION");
    const uint8_t lock = orient && std::strcmp(orient, "portrait") == 0 ? wire::kOrientationPortrait
                         : orient && std::strcmp(orient, "free") == 0   ? uint8_t(0)
                                                                        : wire::kOrientationAnyLandscape;
    // 🎯T162 TILTBUGGY_IMMERSIVE=0 drops immersive, to see ge's default
    // status-bar handling; TILTBUGGY_STATUS_BAR=1 asks for the bar (opt-out).
    const char* imm = std::getenv("TILTBUGGY_IMMERSIVE");
    const bool immersive = !(imm && std::strcmp(imm, "0") == 0);
    const bool showStatusBar = std::getenv("TILTBUGGY_STATUS_BAR") != nullptr;
    float rotateMinAspect = 1.25f;
    if (const char* a = std::getenv("TILTBUGGY_ROTATE_MIN_ASPECT")) rotateMinAspect = std::strtof(a, nullptr);
    // spdlog logs flow to platform-native channels via ge::log::install,
    // which ge::run calls automatically below. No per-app sink wiring
    // needed (🎯T66).
    //
    // For dev-time diagnostics that bypass Apple unified logging / logcat
    // entirely (🎯T83), stream logs over TCP — no code change here, just set
    // the LOG_TARGET=host:port convention in the launch env.
    //   Preferred (spyder v0.51.0+): log_collect_start picks a port + reports
    //     your LAN IPs; pass one as LOG_TARGET to launch_app/deploy_app, then
    //     log_collect_get. No port-picking, works on real devices.
    //   No-spyder fallback:
    //     Mac:      nc -l 9999
    //     desktop:  LOG_TARGET=127.0.0.1:9999 bin/tiltbuggy
    //     iOS sim:  SIMCTL_CHILD_LOG_TARGET=127.0.0.1:9999 xcrun simctl launch …
    //     Android:  adb reverse tcp:9999 tcp:9999;
    //               adb shell setprop debug.ge.log_target 127.0.0.1:9999
    // Debug builds only — the sink is compiled out under NDEBUG.

    bool renderMode = false;   // 🎯T124 headless render-to-PNG: `tiltbuggy render ...`
    bool isolate = false;      // --batch --isolate: re-exec a fresh process per fixture
    std::string stateFile, batchFile;
    std::string outFile = "frame.png";
    int renderW = 1024, renderH = 768;
    for (int i = 1; i < argc; i++) {
        if (std::strcmp(argv[i], "render") == 0) renderMode = true;
        else if (std::strcmp(argv[i], "--state") == 0 && i + 1 < argc) stateFile = argv[++i];
        else if (std::strcmp(argv[i], "--out") == 0 && i + 1 < argc) outFile = argv[++i];
        else if (std::strcmp(argv[i], "--batch") == 0 && i + 1 < argc) batchFile = argv[++i];
        else if (std::strcmp(argv[i], "--isolate") == 0) isolate = true;
        else if (std::strcmp(argv[i], "--size") == 0 && i + 1 < argc)
            std::sscanf(argv[++i], "%dx%d", &renderW, &renderH);
    }

    // 🎯T92.1 GE_FACTORY mode — act as a game-server "device factory". Register
    // spawn_instance so spyder can fork game instances on demand; each instance
    // is this same binary re-exec'd (GE_FACTORY stripped) pointed at the given
    // app-channel, so it dials spyder back as its own session with the full
    // monitor surface. No game window in this mode — the app-channel worker
    // threads service requests while main() idles. Dev-only (installFromEnv and
    // the whole channel compile out under NDEBUG).
#if !defined(__ANDROID__)
    // Desktop dev harness only: posix_spawn is API 28+ on bionic, and a
    // phone game has no business forking instances of itself.
    if (std::getenv("GE_FACTORY")) {
        const std::string self = argv[0];
        ge::appchannel::registerMethod(
            "spawn_instance", [self](const nlohmann::json& p) -> nlohmann::json {
                const std::string chan = p.value("app_channel", std::string{});
                if (chan.empty())
                    throw ge::appchannel::Error{-32602, "spawn_instance: app_channel is required"};
                // Child env: inherit ours, drop GE_FACTORY, point at the instance channel.
                std::vector<std::string> envs;
                for (char** e = environ; e && *e; ++e) {
                    std::string s = *e;
                    if (s.rfind("GE_FACTORY=", 0) == 0) continue;
                    if (s.rfind("SPYDER_APP_CHANNEL=", 0) == 0) continue;
                    envs.push_back(std::move(s));
                }
                envs.push_back("SPYDER_APP_CHANNEL=" + chan);
                std::vector<char*> envp;
                for (auto& s : envs) envp.push_back(s.data());
                envp.push_back(nullptr);
                char* argvv[] = {const_cast<char*>(self.c_str()), nullptr};
                pid_t pid = 0;
                int rc = posix_spawn(&pid, self.c_str(), nullptr, nullptr, argvv, envp.data());
                if (rc != 0)
                    throw ge::appchannel::Error{-32000,
                                                std::string("spawn failed: ") + std::strerror(rc)};
                SPDLOG_INFO("tiltbuggy factory: spawned instance pid={} game={}", pid,
                            p.value("game", std::string{}));
                return nlohmann::json{{"ok", true}, {"pid", pid}, {"game", p.value("game", std::string{})}};
            });
        ge::appchannel::installFromEnv("tiltbuggy-factory", "dev");
        SPDLOG_INFO("tiltbuggy GE_FACTORY: spawn_instance registered; idling");
        // pumpMainThreadTasks: registerMethod handlers marshal onto the game
        // thread; without a SessionHost loop the factory must pump itself.
        for (;;) {
            ge::appchannel::pumpMainThreadTasks();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
#endif // !__ANDROID__

    State state;
    state.edgeMarker = std::getenv("TILTBUGGY_EDGE_MARKER") != nullptr;
    // 🎯T44 TILTBUGGY_BACK (tools/back-cell.py): a number gives the game that
    // many screens to step back through before Back leaves; "trap" reads Back
    // as a key instead. Unset, the game has no use for Back.
    const char* back = std::getenv("TILTBUGGY_BACK");
    const bool backTrap = back && std::string_view(back) == "trap";
    int backScreens = back && !backTrap ? std::atoi(back) : -1;
    if (backTrap) SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");

    // Register the IAP catalogue and pre-populate the entitlement cache.
    // The `pro` SKU must also be registered in App Store Connect as
    // com.squz.tiltbuggy.pro and in Play Console with the matching id.
    // T65.7 demo: once registered, sandbox / license-tester accounts
    // can buy() this from the device and `owned("pro")` will flip.
    ge::iap::setCatalogue({
        {.id = "pro",           .type = ge::iap::Type::NonConsumable,
         .title = "TiltBuggy Pro", .price = "$2.99"},
        {.id = "powerboost10",  .type = ge::iap::Type::Consumable,
         .title = "Power boost ×" "10", .price = "$0.99"},
    });
    if (tiltbuggy::IapDemo::enabledByEnv()) state.iapDemo = std::make_unique<tiltbuggy::IapDemo>();

    // 🎯T92.5 App-channel state registry — the copyable proving-ground for
    // ge consumers. Registered BEFORE ge::run so the slice names ride in the
    // hello; the getters/serializer run on the game thread (ge marshals them).
    // Slices are read-only snapshots; the serializer round-trips the bits that
    // are cheaply settable here (gravity + the pro entitlement).
    ge::appchannel::registerStateSlice("scene", [&state] {
        const auto p = state.scene ? state.scene->buggyPose() : tiltbuggy::Pose{};
        const auto g = state.scene ? state.scene->gripState()
                                   : tiltbuggy::GripState{};
        return nlohmann::json{
            {"buggy",   {{"x", p.x}, {"y", p.y}, {"angle", p.angle}}},
            {"gravity", {{"x", state.gravity.x}, {"y", state.gravity.y}}},
            // 🎯T137.2 Per-axle grip — drops when a tread is over ice/dirt, so a
            // state-capture across an input sequence shows the surface effect.
            {"grip",    {{"front", g.front}, {"rear", g.rear}}},
        };
    });
    ge::appchannel::registerStateSlice("motion", [&state] {
        return nlohmann::json{
            {"parallaxFactor", state.parallaxFactor},
            {"parallax", {{"x", state.parallax.x}, {"y", state.parallax.y}}},
            {"gyro", {state.gyro[0], state.gyro[1], state.gyro[2]}},
            {"gyroEvents", state.gyroEvents},
        };
    });
    // 🎯T227 "layout" slice — what the game was last told about its surface,
    // so a fold check (tools/fold-check.star) can compare it with the
    // device's real display after each posture change.
    ge::appchannel::registerStateSlice("layout", [&state] {
        return state.layoutJson;
    });
    ge::appchannel::registerStateSlice("iap", [&state] {
        nlohmann::json j{{"pro", ge::iap::owned("pro")}};
        if (state.iapDemo) j["demo"] = state.iapDemo->slice();  // 🎯T219.4
        return j;
    });
    // 🎯T109 hit_targets is built-in (installFromEnv): published Buttons +
    // setExtraHitTargets. Title button publishes in the session factory.
    // 🎯T115 "geometry" slice — the recommended geometry/physics schema: bodies
    // in world units carrying position + velocity, so spyder renders/compares
    // physics state uniformly across ge games (and an agent can diff it across
    // an input sequence). TiltBuggy has one dynamic body; a richer consumer
    // (multimaze2's marbles + walls) fills in the constraints / sensors arrays.
    ge::appchannel::registerStateSlice("geometry", [&state] {
        // 🎯T117 The whole physics world as data, read out by
        // ge::box2d::worldGeometry — no hand-rolled body formatting. It walks
        // every body/shape (the arena walls, surface patches, and the named
        // "buggy"); the app just adds the unit + bounds context box2d can't know.
        nlohmann::json geo = state.scene
            ? ge::box2d::worldGeometry(state.scene->worldId())
            : nlohmann::json{{"bodies", nlohmann::json::array()}};
        geo["units"] = "metres";
        const float e = state.scene ? state.scene->halfExtent() : 0.0f;
        geo["bounds"] = {{"min", {-e, -e}}, {"max", {e, e}}};
        return geo;
    },
    // 🎯T116 example — the slice's shape, for filter-writing without a
    // state_query round-trip. One representative named body with a shape outline
    // (worldGeometry emits one entry per body, shapes grouped under it).
    nlohmann::json{
        {"units",  "metres"},
        {"bodies", nlohmann::json::array({
            {{"id", "buggy"}, {"pos", {0.0, 0.0}}, {"vel", {0.0, 0.0}}, {"angle", 0.0},
             {"shapes", nlohmann::json::array({
                 {{"type", "polygon"},
                  {"vertices", {{-1.0, -0.5}, {1.0, -0.5}, {1.0, 0.5}, {-1.0, 0.5}}}},
             })}},
        })},
        {"bounds", {{"min", {-10.0, -10.0}}, {"max", {10.0, 10.0}}}},
    });
    ge::appchannel::registerStateSerializer(
        [&state] {
            nlohmann::json j{
                {"pro",     ge::iap::owned("pro")},
                {"gravity", {{"x", state.gravity.x}, {"y", state.gravity.y}}},
            };
            if (state.scene) {
                const auto p = state.scene->buggyPose();
                j["buggy"] = {{"x", p.x}, {"y", p.y}, {"angle", p.angle}};
            }
            return j;
        },
        [&state](const nlohmann::json& j) { applyState(state, j); });

    // App-advertised command (spyder app_methods / app_call): semantic reset
    // without coordinates or full save/restore. Same effect as title-tap.
    ge::appchannel::registerMethod(
        "reset_pose",
        [&state](const nlohmann::json&) -> nlohmann::json {
            if (!state.scene)
                throw ge::appchannel::Error{-32000, "reset_pose: scene not ready"};
            state.scene->applyPose({0.f, 0.f, 0.f});
            state.gravity = {0.f, 0.f};
            if (state.db) {
                try {
                    state.db->exec(
                        "INSERT OR REPLACE INTO pose(id,x,y,angle,updated_at) "
                        "VALUES(1,0,0,0,0)");
                } catch (...) {
                }
            }
            return nlohmann::json{
                {"ok", true},
                {"buggy", {{"x", 0.0}, {"y", 0.0}, {"angle", 0.0}}},
            };
        },
        nlohmann::json::object(),
        "Reset buggy to spawn (same as title-banner tap)");

    auto factory = [&](ge::Context ctx) -> ge::RunConfig {
        // 🎯T131.5 In render-on-demand mode the buggy is allowed to sleep so a
        // settled scene lets the loop idle (onEvent wakes it on a real tilt).
        // 🎯T137.3 Aspect-scale the arena to drawSafe (the playfield edge). Under
        // immersive that is the full surface; dirt/walls reach the short edge
        // without a separate fullRect path. Rebuild if drawSafe aspect changes
        // (stream content retarget, chrome, …).
        const auto play0 = ctx.drawSafeRectInPts();
        const auto full0 = ctx.fullRectInPts();
        const ge::Rect aspectSrc = (play0.h > 0.f) ? play0 : full0;
        state.arenaAspect = (aspectSrc.h > 0.f)
            ? aspectSrc.w / aspectSrc.h : 1.0f;
        state.scene = std::make_unique<tiltbuggy::Scene>(kWorldHalfExtent,
                                                         state.arenaAspect,
                                                         state.renderOnDemand);
        state.renderer = std::make_unique<tiltbuggy::Renderer>();
        state.rendererInited = false;

        // 🎯T170 hint overlay — drawn by Renderer at the end of its pass.
        // Default tier: ge's SDF hand. HINT_STYLE=ring: data-only tier —
        // the app draws pointer dots + contact ripples with its own art
        // (SpriteBatch + a lunasvg ring), consuming only pointers() + tags.
        state.renderer->overlay = [&state](const ge::Context& c) {
            state.hintAreaPts = c.drawSafeRectInPts();
            if (state.hintAreaPts.empty()) state.hintAreaPts = c.fullRectInPts();
            if (!state.hint) return;
            if (!state.hintRing) {
                ge::hint::drawHand(c, *state.hint, state.hintAreaPts);
                return;
            }
            if (state.ringSprite.tex.id == SG_INVALID_ID)
                state.ringSprite = ge::rasterizeSvg(
                    R"SVG(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 128 128">
                            <circle cx="64" cy="64" r="56" fill="none" stroke="#fff" stroke-width="10"/>
                          </svg>)SVG",
                    128, 128);
            const ge::Rect full = c.fullRectInPts();
            const auto     mvp  = ge::ortho::pixelOrtho(full.w, full.h);
            const ge::Rect area = state.hintAreaPts;
            for (const auto& p : state.hint->pointers()) {
                if (p.opacity <= 0.01f) continue;
                const ge::la::float2 pt{area.x + p.pos.x * area.w,
                                        area.y + p.pos.y * area.h};
                const float    d = p.contact ? 22.f : 30.f;
                const uint32_t g = uint32_t(std::lround(p.opacity * 255.f));
                state.ringBatch.addSprite(ge::frameCentered(pt, {d, d}), state.ringSprite,
                                          (g << 24) | (g << 16) | (g << 8) | g);
            }
            for (const auto& r : state.ripples) {
                const float    u = r.age / 0.8f;
                const float    d = 30.f + 150.f * u;
                const uint32_t g = uint32_t(std::lround((1.f - u) * 255.f));
                const ge::la::float2 rp{area.x + r.posUnit.x * area.w,
                                        area.y + r.posUnit.y * area.h};
                state.ringBatch.addSprite(ge::frameCentered(rp, {d, d}),
                                          state.ringSprite,
                                          (g << 24) | (g << 16) | (g << 8) | g);
            }
            state.ringBatch.submit(mvp);
        };

        // 🎯T218 AV_PULSE=1: tone + flash probe for streamed audio sync.
        // Opened here (not before ge::run) so a server build's audio
        // capture owns the device format first.
        if (!state.avPulse) state.avPulse = tiltbuggy::AvPulse::fromEnv();
        if (state.avPulse) {
            auto inner = state.renderer->overlay;
            state.renderer->overlay = [&state, inner](const ge::Context& c) {
                if (inner) inner(c);
                state.avPulse->drawFlash(c);
            };
        }

        // 🎯T231 Edge marker, drawn over everything in the frame's own
        // points: whatever ge does to present the frame, the red bar is the
        // bottom the game drew.
        if (state.edgeMarker) {
            auto inner = state.renderer->overlay;
            state.renderer->overlay = [&state, inner](const ge::Context& c) {
                if (inner) inner(c);
                if (state.markerBottom.isNull()) {
                    const uint8_t red[4] = {255, 0, 0, 255};
                    const uint8_t blue[4] = {0, 0, 255, 255};
                    state.markerBottom = ge::spriteFromRgba(1, 1, red, "tiltbuggy.marker.bottom");
                    state.markerTop = ge::spriteFromRgba(1, 1, blue, "tiltbuggy.marker.top");
                }
                const ge::Rect full = c.fullRectInPts();
                const auto mvp = ge::ortho::pixelOrtho(full.w, full.h);
                constexpr float kBarPt = 24.f;
                state.markerBottom.draw(ge::la::mul(
                    mvp, ge::frame(ge::Rect{0.f, full.h - kBarPt, full.w, kBarPt})));
                state.markerTop.draw(ge::la::mul(mvp, ge::frame(ge::Rect{0.f, 0.f, full.w, kBarPt})));
            };
        }

        // 🎯T219.3 TEXT_FIELD=1 (tap to type) or TEXT_FIELD=auto (keyboard
        // up from the first frame): a text field drawn after the hint
        // overlay. TEXT_FIELD_FONT overrides the face (CJK needs one).
        state.textField.reset();
        if (const char* tf = std::getenv("TEXT_FIELD"); tf && *tf) {
            const char* font = std::getenv("TEXT_FIELD_FONT");
            state.textField = std::make_unique<tiltbuggy::TextFieldDemo>(
                font && *font ? font : "system:sans-serif",
                std::strcmp(tf, "auto") == 0);
            auto hintOverlay = std::move(state.renderer->overlay);
            state.renderer->overlay = [&state, hintOverlay](const ge::Context& c) {
                if (hintOverlay) hintOverlay(c);
                if (state.textField) state.textField->draw(c);
            };
        }

        // 🎯T219.4 IAP demo buttons draw after (over) the hint overlay.
        if (state.iapDemo) {
            state.iapDemo->bind(ctx);
            auto inner = std::move(state.renderer->overlay);
            state.renderer->overlay = [&state, inner](const ge::Context& c) {
                if (inner) inner(c);
                state.iapDemo->draw(c);
            };
        }

        // 🎯T170 live hint demo: HINT=<kind> loops the gesture over the
        // playfield until quit. Contact ripples (ring tier) spawn from the
        // tag callback — the exact moment the finger meets the glass.
        if (const char* hk = std::getenv("HINT")) {
            state.hintDrive = std::getenv("HINT_DRIVE") != nullptr;
            state.hint = std::make_unique<ge::hint::Player>(hintKindFromName(hk));
            const char* hs   = std::getenv("HINT_STYLE");
            state.hintRing   = hs && std::strcmp(hs, "ring") == 0;
            state.hint->onTag = [&state](std::string_view tag) {
                SPDLOG_INFO("tiltbuggy: hint tag '{}'", std::string(tag));
                if (!state.hintRing || !state.hint) return;
                if (tag == ge::hint::tag::contact || tag == ge::hint::tag::pinchStart)
                    for (const auto& p : state.hint->pointers())
                        if (p.contact) state.ripples.push_back({p.pos, 0.f});
            };
            // Render-on-demand: a playing hint is a level trigger.
            ctx.addRenderTrigger([&state] { return state.hint && state.hint->active(); });
        }
        state.db = ctx.db();
        state.poseWriteAccum = 0.f;

        // T109: title banner button — tap "TiltBuggy" heading to respawn.
        // id/role metadata on the Button; setHitRect each frame from banner layout.
        state.titleResetBtn = {};
        state.titleResetBtn.id    = "reset";
        state.titleResetBtn.role  = "reset";
        state.titleResetBtn.label = "TiltBuggy";
        state.titleResetBtn.onFire = [&state] {
            if (!state.scene) return;
            state.scene->applyPose({0.f, 0.f, 0.f});
            state.gravity = {0.f, 0.f};
            if (state.db) {
                try {
                    state.db->exec(
                        "INSERT OR REPLACE INTO pose(id,x,y,angle,updated_at) "
                        "VALUES(1,0,0,0,0)");
                } catch (...) {
                }
            }
            SPDLOG_INFO("tiltbuggy: title tap — reset buggy to spawn");
        };
        state.titleResetBtn.onRedraw = [ctx] { ctx.requestRedraw(); };
        ge::publishHitTarget(&state.titleResetBtn);

        // 🎯T154: restore last durable pose if present (stream reconnect / direct relaunch).
        if (state.db) {
            try {
                auto rows = state.db->query(
                    "SELECT x, y, angle FROM pose WHERE id = 1");
                if (!rows.rows.empty() && rows.rows[0].size() >= 3) {
                    auto asF = [](const sqlpipe::Value& v) -> float {
                        if (const auto* d = std::get_if<double>(&v))
                            return static_cast<float>(*d);
                        if (const auto* i = std::get_if<std::int64_t>(&v))
                            return static_cast<float>(*i);
                        return 0.f;
                    };
                    const float x = asF(rows.rows[0][0]);
                    const float y = asF(rows.rows[0][1]);
                    const float a = asF(rows.rows[0][2]);
                    state.scene->applyPose({x, y, a});
                    SPDLOG_INFO("tiltbuggy: restored pose from db "
                                "[{:.2f},{:.2f},{:.2f}]", x, y, a);
                }
            } catch (const std::exception& e) {
                SPDLOG_WARN("tiltbuggy: pose restore skipped: {}", e.what());
            }
        }

        // 🎯T131.5 Render-on-demand demo (opt-in via GE_RENDER_ON_DEMAND). The
        // buggy is a physics body: render every frame while it's moving (box2d
        // island-awake trigger), idle once the whole world sleeps.
        if (state.renderOnDemand) {
            ctx.setContinuousRendering(false);
            ge::box2d::renderWhileAwake(ctx, state.scene->worldId());
            SPDLOG_INFO("tiltbuggy: render-on-demand ON (box2d-awake trigger)");
        }

        return {
            .onUpdate = [&, ctx](float dt) {  // ctx by value: outlives the factory (T177)
                if (state.iapDemo) state.iapDemo->update(dt, state.foreground);
                // 🎯T170 advance the hint timeline + the ring tier's ripples.
                if (state.hint) {
                    state.hint->update(dt);
                    // 🎯T177 drive tier: same timeline, second sink. With
                    // HINT=tap HINT_DRIVE=1 aim at the title banner and the
                    // synthetic tap presses the real reset Button.
                    if (state.hintDrive && !state.hintAreaPts.empty()) {
                        if (!state.titleBannerPts.empty() &&
                            state.hint->kind() == ge::hint::Kind::Tap &&
                            state.hint->time() < dt * 1.5f) {
                            // Re-aim each loop at the banner's live center
                            // (unit coords of the hint area).
                            const auto c = state.titleBannerPts.center();
                            ge::hint::Params hp;
                            hp.from = {(c.x - state.hintAreaPts.x) / state.hintAreaPts.w,
                                       (c.y - state.hintAreaPts.y) / state.hintAreaPts.h};
                            state.hint = std::make_unique<ge::hint::Player>(
                                ge::hint::Kind::Tap, hp);
                            state.hint->update(dt);
                        }
                        state.hintDriver.update(ctx, *state.hint, state.hintAreaPts);
                    }
                    for (auto& r : state.ripples) r.age += dt;
                    std::erase_if(state.ripples,
                                  [](const State::HintRipple& r) { return r.age > 0.8f; });
                }
                if (state.avPulse) state.avPulse->update(dt);
                state.scene->step(dt, state.gravity);
                state.glassFx.onWallHit(state.scene->takeWallHitSpeed());
                state.glassFx.update();
                auto p = state.scene->buggyPose();
                // 🎯T92.4 Sample app-channel perf counter — the copyable
                // proving-ground pattern for ge consumers. Surfaces in
                // spyder's app_perf_get alongside the engine's frame_ms.
                ge::appchannel::perfEmit("buggy_x", p.x);

                // 🎯T154 SP2T test: durable pose every 0.5s. Under stream the
                // server working set is :memory:; ServerSession pushes SP2T
                // to the player PrefPath file (per-game) on the same cadence.
                state.poseWriteAccum += dt;
                if (state.db && state.poseWriteAccum >= kPoseWriteIntervalSec) {
                    state.poseWriteAccum = 0.f;
                    const double t = SDL_GetTicks() / 1000.0;
                    char sql[256];
                    std::snprintf(sql, sizeof(sql),
                        "INSERT OR REPLACE INTO pose(id,x,y,angle,updated_at) "
                        "VALUES(1,%.9g,%.9g,%.9g,%.9g)",
                        static_cast<double>(p.x), static_cast<double>(p.y),
                        static_cast<double>(p.angle), t);
                    try {
                        state.db->exec(sql);
                        SPDLOG_INFO("tiltbuggy: pose → db "
                                    "[{:.2f},{:.2f},{:.2f}] t={:.1f}",
                                    p.x, p.y, p.angle, t);
                    } catch (const std::exception& e) {
                        SPDLOG_WARN("tiltbuggy: pose write failed: {}", e.what());
                    }
                }

                if (std::fabs(p.x) > kEscapeBound ||
                    std::fabs(p.y) > kEscapeBound) {
                    SPDLOG_WARN("tiltbuggy: buggy escaped world at "
                                "[{:.1f},{:.1f}] — respawning", p.x, p.y);
                    state.scene->applyPose({0.0f, 0.0f, 0.0f});
                }

                static int frame = 0;
                if (++frame % 60 == 0) {
                    const auto gr = state.scene->gripState();
                    SPDLOG_INFO("tick: dt={:.4f} g=[{:.2f},{:.2f}] pose=[{:.2f},{:.2f},{:.2f}] grip=[{:.0f},{:.0f}] pro={}",
                                dt, state.gravity.x, state.gravity.y, p.x, p.y, p.angle,
                                gr.front, gr.rear, ge::iap::owned("pro"));
                }
            },
            .onRender = [&](const ge::Context& c) {
                if (!state.rendererInited) {
                    state.renderer->init(ge::resource(ge::shaderDir()).c_str());
                    state.rendererInited = true;
                }
                // Keep Button hitBounds + optional region export in sync.
                {
                    const auto full = c.fullRectInPts();
                    state.fullW = full.w;
                    state.fullH = full.h;
                    state.titleBannerPts =
                        tiltbuggy::Renderer::titleBannerRectInPts(c);
                    if (!state.titleBannerPts.empty()) {
                        state.titleResetBtn.setHitRect(state.titleBannerPts);
                    }
                    state.playfieldPts = c.drawSafeRectInPts();
                    if (state.playfieldPts.empty()) {
                        state.playfieldPts = full;
                    }
                    // Non-button region (same schema; not a ge::Button).
                    const ge::Rect& play = state.playfieldPts;
                    if (!play.empty()) {
                        ge::appchannel::setExtraHitTargets(nlohmann::json::array({
                            {{"id", "playfield"},
                             {"kind", "region"},
                             {"role", "playfield"},
                             {"label", "Arena"},
                             {"enabled", true},
                             {"bbox", {play.x, play.y, play.w, play.h}}},
                        }));
                    }
                }
                state.renderer->drawFrame(*state.scene, c);
                // 🎯T219.1 Record what the game sees of the device's motion:
                // parallax follows the glass's attitude when streamed.
                if (state.parallaxFactor > 0.f || state.wantGyro) {
                    state.parallax = c.parallax();
                    constexpr uint64_t kMotionLogFrames = 30;
                    if (state.motionFrames++ % kMotionLogFrames == 0) {
                        SPDLOG_INFO("motion: parallax=[{:.5f},{:.5f}] gyro=[{:.4f},{:.4f},{:.4f}] "
                                    "gyroEvents={}",
                                    state.parallax.x, state.parallax.y, state.gyro[0],
                                    state.gyro[1], state.gyro[2], state.gyroEvents);
                    }
                    ge::appchannel::perfEmit("parallax_x", state.parallax.x);
                    ge::appchannel::perfEmit("parallax_y", state.parallax.y);
                }
                // 🎯T131.5 Push the present counter so a spyder matrix cell can
                // assert it goes flat when the buggy settles (idle) and resumes
                // on tilt. Pushed from onRender, so it only advances on a drawn
                // frame — exactly the signal we want — and reads as stale (flat)
                // to app_perf_get while the loop idles.
                ge::appchannel::perfEmit("frames_presented", double(c.framesPresented()));
            },
            .onEvent = [&, ctx](const SDL_Event& e) {
                if (e.type == SDL_EVENT_WILL_ENTER_BACKGROUND) state.foreground = false;
                if (e.type == SDL_EVENT_DID_ENTER_FOREGROUND) state.foreground = true;
                SPDLOG_INFO("onEvent type=0x{:x}", e.type);
                if ((e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_KEY_UP) &&
                    e.key.scancode == SDL_SCANCODE_AC_BACK)
                    SPDLOG_INFO("tiltbuggy: back key {}", e.key.down ? "down" : "up");
                if (state.avPulse) state.avPulse->onEvent(e);  // 🎯T128.11 AV_PULSE=tap
                if (state.textField && state.textField->handleEvent(e, ctx)) {
                    if (state.renderOnDemand) ctx.requestRedraw();
                    return;
                }
                // Title reset button (T109 hit-target test case).
                if (auto pe = ge::input::fromSdl(
                        e, {state.fullW > 0.f ? state.fullW : 1.f,
                            state.fullH > 0.f ? state.fullH : 1.f})) {
                    if (state.iapDemo && state.iapDemo->handleEvent(*pe)) return;  // 🎯T219.4
                    if (state.titleResetBtn.handleEvent(*pe)) {
                        if (state.renderOnDemand) ctx.requestRedraw();
                        return;
                    }
                    if (pe->kind == ge::PointerEvent::Down && state.glassFx.onTap())
                        return;
                }
                if (ge::sensorEventType(e) == SDL_SENSOR_GYRO) {
                    // 🎯T219.1 Rotation rate (GE_GYRO=1): recorded, not gravity.
                    state.gyro[0] = e.sensor.data[0];
                    state.gyro[1] = e.sensor.data[1];
                    state.gyro[2] = e.sensor.data[2];
                    ++state.gyroEvents;
                    return;
                }
                if (e.type == SDL_EVENT_SENSOR_UPDATE) {
                    // Engine delivers device acceleration in screen frame.
                    // The world/board accelerates in that direction, so the
                    // buggy (free on the board) experiences gravity in the
                    // opposite direction — hence the negation.
                    const b2Vec2 oldG = state.gravity;
                    state.gravity.x = -e.sensor.data[0] * kGravityGain;
                    state.gravity.y = -e.sensor.data[1] * kGravityGain;
                    const float gm = std::sqrt(state.gravity.x * state.gravity.x +
                                               state.gravity.y * state.gravity.y);
                    if (gm > kMaxTiltGravity) {
                        state.gravity.x *= kMaxTiltGravity / gm;
                        state.gravity.y *= kMaxTiltGravity / gm;
                    }
                    // 🎯T131.5/T134 The continuous sensor stream doesn't wake the
                    // idle loop on its own, but a *meaningful tilt change* must:
                    // otherwise a tilt while the buggy is asleep would update
                    // gravity and never step it (no frame runs), so the buggy
                    // would never start moving. Threshold filters accelerometer
                    // noise so a still device still idles; the box2d-awake trigger
                    // then keeps rendering until the buggy settles again.
                    if (state.renderOnDemand) {
                        const float dx = state.gravity.x - oldG.x;
                        const float dy = state.gravity.y - oldG.y;
                        if (dx * dx + dy * dy > 0.04f) {
                            state.scene->wakeBuggy();  // re-apply gravity to a settled buggy
                            ctx.requestRedraw();       // and draw the frame that steps it
                        }
                    }
                    SPDLOG_INFO("ACCEL accel=[{:+.2f},{:+.2f},{:+.2f}] gravity=[{:+.2f},{:+.2f}]",
                                e.sensor.data[0], e.sensor.data[1], e.sensor.data[2],
                                state.gravity.x, state.gravity.y);
                    return;
                }
                // (The IAP buy-button is an engine showcase, not part of the
                // 2013 game — reintroduce later, 🎯T137.6. The catalogue stays
                // registered below so ge::iap is exercised, just not drawn.)
            },
            .onShutdown = [&] {
                state.avPulse.reset();  // its SDL audio goes before SDL_Quit
                state.scene.reset();
                state.renderer.reset();
                SPDLOG_INFO("TiltBuggy shutdown");
            },
            .onBackPressed = backScreens < 0 ? std::function<bool()>{} : [&] {
                const bool used = backScreens > 0;
                if (used) --backScreens;
                SPDLOG_INFO("tiltbuggy: back {}, {} left", used ? "used" : "not used", backScreens);
                return used;
            },
            // 🎯T227 Layout pass: everything that depends on the surface's
            // shape is recomputed here, once per change, so onRender only
            // draws. Fires with Initial before the first frame.
            .onLayoutChange = [&](const ge::Context& c, ge::LayoutChange change) {
                ++state.layoutPasses;
                state.lastLayoutBits = change.bits;
                const auto full = c.fullRectInPts();
                const auto f = c.fold();
                SPDLOG_INFO("tiltbuggy: layout #{} bits=0x{:x} full={}x{}pt ppt={:.3f} "
                            "class={} orientation={} fold={} vertical={} "
                            "crease=[{:.0f},{:.0f} {:.0f}x{:.0f}]",
                            state.layoutPasses, change.bits, full.w, full.h,
                            c.pixelsPerPt(), int(c.deviceClass()), int(c.orientation()),
                            int(f.state), f.vertical, f.boundsInPts.x, f.boundsInPts.y,
                            f.boundsInPts.w, f.boundsInPts.h);
                const auto rectJson = [](const ge::Rect& r) {
                    return nlohmann::json::array({r.x, r.y, r.w, r.h});
                };
                state.layoutJson = {
                    {"passes", state.layoutPasses},
                    {"generation", c.layoutGeneration()},
                    {"bits", change.bits},
                    {"fullPts", rectJson(full)},
                    {"drawSafePts", rectJson(c.drawSafeRectInPts())},
                    {"uiSafePts", rectJson(c.uiSafeRectInPts())},
                    {"pixelsPerPt", c.pixelsPerPt()},
                    {"displayPts", {c.displaySizeInPts().x, c.displaySizeInPts().y}},
                    {"surfacePx", {std::lround(full.w * c.pixelsPerPt()),
                                   std::lround(full.h * c.pixelsPerPt())}},
                    {"deviceClass", int(c.deviceClass())},
                    {"orientation", int(c.orientation())},
                    {"presentRotation", int(c.presentRotation())},
                    {"fold", {{"state", int(f.state)},
                              {"vertical", f.vertical},
                              {"separating", f.separating},
                              {"angleDeg", f.angleDeg},
                              {"boundsPts", rectJson(f.boundsInPts)}}},
                };
                // Rebuild walls when the drawSafe aspect changes (fold /
                // unfold, rotation, content retarget under stream, chrome
                // settle, …). Same source as the camera.
                {
                    const auto play = c.drawSafeRectInPts();
                    const auto full = c.fullRectInPts();
                    const ge::Rect src = (play.h > 0.f) ? play : full;
                    if (src.h > 0.f) {
                        const float a = src.w / src.h;
                        if (std::fabs(a - state.arenaAspect) >= 0.005f) {
                            const auto pose = state.scene->buggyPose();
                            state.arenaAspect = a;
                            state.scene = std::make_unique<tiltbuggy::Scene>(
                                kWorldHalfExtent, state.arenaAspect,
                                state.renderOnDemand);
                            state.scene->applyPose(pose);
                            if (state.renderOnDemand)
                                ge::box2d::renderWhileAwake(c, state.scene->worldId());
                            SPDLOG_INFO("tiltbuggy: arena aspect → {:.3f} "
                                        "(drawSafe {}x{})", a, src.w, src.h);
                        }
                    }
                }
            },
        };
    };

    // 🎯T124 Headless render mode: `tiltbuggy render --out <png> [--state <f>] [--size WxH]`.
    // Renders one frame of the given state to a PNG with no window, no stream broker — the
    // hermetic primitive an agent uses to eyeball a state after a code change.
    if (renderMode) {
        // 🎯T124 batch: `render --batch <manifest.json>`, manifest =
        // [{"state": "<file>", "out": "<png>"}, ...]. One process, one host.
        if (!batchFile.empty()) {
            std::ifstream bin(batchFile);
            if (!bin) { SPDLOG_ERROR("render: cannot open batch manifest '{}'", batchFile); return 1; }
            nlohmann::json manifest;
            try { bin >> manifest; }
            catch (const std::exception& e) { SPDLOG_ERROR("render: bad manifest: {}", e.what()); return 1; }

            // --isolate: re-exec a fresh process per fixture (hard-crash safe).
            // Host-only: std::system is unavailable on iOS (sandbox), and the
            // render verb is a desktop golden-generation tool anyway.
            if (isolate) {
#if defined(__APPLE__) && TARGET_OS_IOS
                SPDLOG_ERROR("render --isolate is not available on iOS");
                return 1;
#else
                int fails = 0;
                for (const auto& e : manifest) {
                    const std::string sf = e.value("state", std::string());
                    const std::string of = e.value("out", std::string());
                    std::string cmd = std::string(argv[0]) + " render --out '" + of + "'"
                        + (sf.empty() ? "" : " --state '" + sf + "'")
                        + " --size " + std::to_string(renderW) + "x" + std::to_string(renderH);
                    if (std::system(cmd.c_str()) != 0) { ++fails; SPDLOG_ERROR("isolate: failed {}", of); }
                }
                return fails == 0 ? 0 : 1;
#endif
            }

            // Default: one host, every fixture in-process (amortised startup).
            std::vector<ge::RenderItem> items;
            for (const auto& e : manifest) {
                const std::string of = e.value("out", std::string());
                nlohmann::json sj;
                if (e.contains("state")) {
                    std::ifstream sin(e["state"].get<std::string>());
                    if (sin) { try { sin >> sj; } catch (...) {} }
                }
                items.push_back({[&state, sj] {                    if (!sj.is_null()) applyState(state, sj);
                }, of});
            }
            const int ok = ge::renderBatch(factory,
                {.width = renderW, .height = renderH, .appName = "tiltbuggy", .orientation = lock, .largeScreenOrientation = largeScreen, .rotateMinAspect = rotateMinAspect}, items);
            SPDLOG_INFO("batch: {}/{} rendered", ok, static_cast<int>(items.size()));
            return ok == static_cast<int>(items.size()) ? 0 : 1;
        }

        nlohmann::json stateJson;
        if (!stateFile.empty()) {
            std::ifstream in(stateFile);
            if (!in) { SPDLOG_ERROR("render: cannot open state file '{}'", stateFile); return 1; }
            try { in >> stateJson; }
            catch (const std::exception& e) {
                SPDLOG_ERROR("render: bad state JSON in '{}': {}", stateFile, e.what());
                return 1;
            }
        }
        auto prepare = [&] {            if (!stateJson.is_null()) applyState(state, stateJson);
        };
        const bool ok = ge::renderToPng(factory,
            {.width = renderW, .height = renderH, .appName = "tiltbuggy", .orientation = lock, .largeScreenOrientation = largeScreen, .rotateMinAspect = rotateMinAspect},
            prepare, outFile);
        return ok ? 0 : 1;
    }

    // 🎯T131.5 Opt into the render-on-demand demo for the live run only — the
    // headless render path above must stay continuous/deterministic.
    state.renderOnDemand = std::getenv("GE_RENDER_ON_DEMAND") != nullptr;
    // 🎯T219.1 Opt into tilt parallax (GE_PARALLAX=<factor>) and the
    // gyroscope (GE_GYRO=1) for the live run; tiltbuggy draws neither, it
    // reports them (log + "motion" slice + parallax_x/y perf counters).
    if (const char* p = std::getenv("GE_PARALLAX")) state.parallaxFactor = std::strtof(p, nullptr);
    state.wantGyro = std::getenv("GE_GYRO") != nullptr;
    const uint8_t sensors = static_cast<uint8_t>(
        wire::kSensorAccelerometer | (state.wantGyro ? wire::kSensorGyroscope : 0));


    // 🎯T92.2.2 Mode-agnostic: the app calls ge::run() identically in every
    // build. A server build (GE_SERVER_BUILD) makes ge::run a hidden-window
    // streaming host that dials spyder's relay (address from the GE_SERVER env);
    // a desktop/mobile build makes it windowed. The app neither knows nor cares —
    // no server fields, no env parsing here.
    ge::run(factory, {
        .width = 1024,
        .height = 768,
        .orgName = "squz",
        .appName = "tiltbuggy",
        .schemaDdl = kPoseSchemaDdl,
        .sensors = sensors,
        .orientation = lock,
        // 🎯T227 TILTBUGGY_LARGE_SCREEN=free: landscape on phones, either way
        // on tablets and unfolded foldables. 🎯T231 =rotate: never the other
        // aspect; ge presents the frame rotated where the screen insists.
        .largeScreenOrientation = largeScreen,
        .rotateMinAspect = rotateMinAspect,
        .disableScreenSaver = true,
        .parallaxFactor = state.parallaxFactor,
        .immersive = immersive,
        .showStatusBar = showStatusBar,
    });
    return 0;
}
