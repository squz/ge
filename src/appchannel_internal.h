// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Engine-internal app-channel helpers, split out so the hello slice-descriptor
// encoding (🎯T116) can be unit-tested without a live socket. NOT a public
// header: lives in src/, included only by appchannel.cpp and appchannel_test.cpp.
#pragma once

#include <functional>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include <cstdint>

#include <ge/SessionHost.h>  // ge::Rect, la::float2
#include <ge/tts.h>

union SDL_Event;

namespace ge {
class Context;  // T175 session-scoped test hooks
}

namespace ge::appchannel::detail {

// 🎯T254 App → spyder request over the live channel (dev builds only; the
// release build has no channel). Blocks the calling thread up to timeoutMs;
// never call it from the channel's receiver thread. Returns false with *error
// set when there is no live channel, the channel drops, spyder answers an
// error, or no reply arrives in time. A nil result is a success.
bool call(const std::string& method, nlohmann::json params, nlohmann::json* result,
          std::string* error, int timeoutMs);

// Who the channel's live peer is to spoken commentary (peer_proof.h).
enum class VoicePeer {
    None,      // no live channel
    Owner,     // the baked dial-in, proved to be the owner's spyder: may listen
    Local,     // the same, but it does not know this device by its tailnet identity
    Unproven,  // the baked dial-in, and the peer could not prove it is that spyder
    Launch,    // a launch's own channel, which never may
};
VoicePeer voicePeer();
// Whether this build dials a spyder by itself (SPYDER_DIAL).
bool dialsIn();

// Build the `hello` message's `slices` array from registered (name, example)
// pairs, in the mixed form spyder T81+ decodes (SliceDescriptor.DecodeMsgpack):
//
//   - example is null  → a bare JSON string  (msgpack str)   — name-only,
//                        kept compact; pre-T81 spyder builds still see the name.
//   - example non-null → a JSON object {name, example}       — gives a
//                        connected agent an inline filter-writing template.
//
// nlohmann's to_msgpack encodes each element by its JSON type, so one array can
// carry both forms — exactly what spyder accepts. Map key order is irrelevant
// (spyder decodes by key), so this stays wire-compatible regardless of how the
// JSON object orders `name` / `example`.
nlohmann::json buildSliceDescriptors(
    const std::vector<std::pair<std::string, nlohmann::json>>& slices);

// Build hello.methods mixed array (spyder MethodDescriptor):
//   - no example and empty doc → bare string name
//   - else → {name, example_params?, doc?}
struct MethodAdvert {
    std::string name;
    nlohmann::json example_params = nullptr;  // null = omit
    std::string doc;
};
nlohmann::json buildMethodDescriptors(const std::vector<MethodAdvert>& methods);

// 🎯T109 One exportable hit target (pure DTO for tests + encoder).
struct HitTargetExport {
    std::string id;
    std::string kind = "button";
    std::string role;
    std::string label;
    float       x = 0, y = 0, w = 0, h = 0;  // pts, y-down
    bool        enabled = true;
};

// Build {"targets":[...]} with bbox / bbox_norm / center_norm when surface > 0.
nlohmann::json buildHitTargetsPayload(
    float surfaceW, float surfaceH,
    const std::vector<HitTargetExport>& items,
    const nlohmann::json& extras = nlohmann::json::array());

// ── 🎯T175.12 characterization hooks ────────────────────────────────
// Drive registered app-channel handlers without a socket, so the surfaces
// the T175 session-scoping graph rescopes are locked by tests first.
// Debug builds only (like the rest of the app-channel).

// Ensure builtins are registered, look up `name`, and invoke it. Handlers
// that marshal via runOnGameThread BLOCK until pumpMainThreadTasks() runs —
// invoke those from a worker thread and pump from the test's main thread
// (that blocking is itself characterized behaviour). Throws on unknown name;
// handler Errors propagate.
nlohmann::json invokeMethodForTest(const std::string& name,
                                   const nlohmann::json& params);
bool hasMethodForTest(const std::string& name);

// The perf-window arithmetic behind perfTick, channel-independent:
// accumulate one frame; returns the samples object (frame_ms + counters)
// when the window elapsed and resets it, else null. Production perfTick
// calls this after its active() gate, so tests lock the shipped math.
nlohmann::json perfAccumulate(float frameMs);
nlohmann::json perfCountersSnapshotForTest();
nlohmann::json perfCountersSnapshotForTest(const Context& ctx);  // T175.4

// 🎯T207 Intercept ge::appchannel::push. While a hook is installed, every push
// is delivered to it (method, params) and NOT queued to the channel — so a test
// sees exactly what production code (e.g. the AppChannelLogSink) puts on the
// wire, with no socket. Pass an empty function to remove the hook. Debug
// builds only.
using PushHook = std::function<void(const std::string& method,
                                    const nlohmann::json& params)>;
void setPushHookForTest(PushHook hook);
// Pause a queued push on the sender thread before its real socket write.
void setBeforePushWriteForTest(std::function<void(const nlohmann::json&)> hook);
int launchConnectAttemptsForTest();

// Reset every session-varying app-channel global (slices, serializers, hit
// surface/extras, time control, perf window, task queue) to construction
// state. Test isolation only.
void resetAppChannelStateForTest();

// ── 🎯T175.1 session addressing ─────────────────────────────────────
// Resolve an RPC's optional {"session": <id>} param to a live session id.
// Absent param: the sole live session (the overwhelmingly common case —
// direct mode, and stream mode under T163 process-per-session). Throws a
// JSON-RPC Error when the named id isn't live, when no session exists, or
// when several exist and none was named. The one resolver every
// session-addressed dev RPC shares (T175.2/3/4/9/10).
uint32_t resolveSessionParam(const nlohmann::json& params);

// 🎯T205.1 Engine "layout" slice: what the session was last told about its
// surface at a layout pass (size, safe rects, density, class, orientation,
// fold, presentation), in the shape sample/tiltbuggy's own slice set, so a
// fold / rotation check (tools/fold-soak.star) runs against any ge app.
// `passes` counts the session's layout passes.
nlohmann::json layoutSnapshot(const ge::Context& ctx, uint32_t bits, uint64_t passes);
// Called by the run loop after each layout pass; records the snapshot for the
// context's session. A no-op in NDEBUG builds.
void recordLayout(const ge::Context& ctx, uint32_t bits);

// ── Spoken commentary (src/commentary.cpp; debug builds only) ───────
// Registers commentary_heard / _set / _status / _command / _feed / _clip through
// registerBuiltins' own `reg`.
void registerCommentaryMethods(
    const std::function<void(const char*, std::function<nlohmann::json(const nlohmann::json&)>)>& reg);
// Every pass of the run loop on the game thread (commentaryTick calls it):
// keeps the lease, opens and closes the microphone, ducks the game while the
// owner speaks, and pushes the named state slice (`slice` returns it, or
// null) as mic_context once a second while speech goes out.
// True when it acted on the game (ran a spoken command, or gave time control
// back): what that changed needs a frame, whatever the screen already says.
bool commentaryFrame(const std::function<nlohmann::json(const std::string&)>& slice);
// commentaryFrame with the app's own slices; true when it acted on the game or
// what the game shows changed (the caller asks for a redraw). A no-op in NDEBUG
// builds.
bool commentaryTick();
// Whether frames asked for by a step (app_step, "next frame") are still to be
// run: the run loop draws them even in a game that draws only on demand.
// False in NDEBUG builds.
bool stepPending(const ge::Context& ctx);
// The run loop has ended and the game is about to go (game thread): closes the
// microphone, forgets the game's commands and what was heard but not run, and
// waits, briefly, for work still under way. A no-op in NDEBUG builds.
void commentaryShutdown();
// What the engine shows on screen for a spoken command right now, or "".
std::string commentaryToast();
// screenshot_app, asked for a note's picture: the pictures asked for by voice
// since the last note, if there are any. False: take one now.
bool commentaryPicture(const nlohmann::json& params, nlohmann::json& out);

// "Take a video" (src/commentary_clip.h), for the render host. Debug builds
// only: the host's calls are compiled out with them.
// Whole seconds of the clip still to film, or -1: the recording mark.
int commentaryClipLeft();
// Whether the frame about to be shown, fw by fh, is one to film; w by h is
// the size to hand it over at (any other is fitted).
bool commentaryClipWants(int fw, int fh, int& w, int& h);
void commentaryClipFrame(const std::uint8_t* rgba, int w, int h);

// Time control (app_pause / app_speed / app_step) for the live session, as
// spoken commands set it.
struct TimeControl {
    bool paused = false;
    float speed = 1.f;
};
TimeControl timeControl();
void setTimeControl(bool paused, float speed);
void stepFrames(int frames);  // advance this many, then hold; paused already

// The channel dropped: close the microphone.
void commentaryChannelDown();
// Where the owner's mute is kept across runs: the app's own data directory,
// ending in a separator. The host calls it once, before the first
// commentaryTick; until it has, and when `dir` is "" (nowhere to keep it),
// the microphone stays closed.
void commentaryUseStore(const std::string& dir);
// The app went to the background (true) or came back. In the background the
// microphone is closed, whatever lease is held.
void commentaryBackground(bool on);
// Every input event on the game thread: the mute gesture (three fingers).
// True when the event is part of one and the game must not see it. The
// fingers the game had already seen go down are taken back through `deliver`,
// as SDL_EVENT_FINGER_CANCELED.
bool commentaryEvent(const SDL_Event& e, const std::function<void(const SDL_Event&)>& deliver);
#ifndef NDEBUG
// Tests: the peer and whether the build dials in, in place of the channel's
// (empty functions restore it), and commentary's state back to a new run's.
void commentarySetPeerForTest(std::function<VoicePeer()> peer);
void commentaryResetForTest();
// Tests: what kind of build this is to the mark, until the next reset: one
// meant to dial the owner's spyder (an Android debug build), whether it does,
// and how long it may take to get through before the mark says it has not.
void commentarySetBuildForTest(bool meantToDial, bool dials, std::uint64_t connectGraceMs);
// Tests: the mark's reason as of `now`, on SDL's clock, which a test cannot
// set; `frame`: the run's first pass is at `now` too.
std::string commentaryReasonAtForTest(std::uint64_t now, bool frame);
// Tests: audio through the listen as a "feed" with no channel, while the
// device's own voice (ge::tts) is or is not speaking `utterance`. Returns what
// commentary_status would. commentaryChannelDown ends the listen.
nlohmann::json commentaryHearForTest(const std::vector<std::int16_t>& pcm, std::uint64_t utterance, bool speaking);
#endif

// ── Review mode (src/review.cpp, docs/design/review-mode.md; debug builds only) ──
// Registers review_state, review_step and the `review` state slice. Called by
// installFromEnv before the hello, so both methods are advertised.
void registerReview();
// Every pass of the run loop on the game thread: follows the speech and the
// overlay's timers. True when what the overlay shows changed (the caller asks
// for a redraw). A no-op in NDEBUG builds.
bool reviewTick(const ge::Context& ctx);
// Draws the pill and the caption into the app's open pass, `pxW` by `pxH`
// pixels. The render host skips it for a frame a screenshot captures.
void reviewDraw(const ge::Context& ctx, int pxW, int pxH);
// Where the caption reviewDraw last drew begins, in points from the top; 0
// when none is showing. What else goes at the bottom of the screen stays above.
float reviewCaptionTop();
// Every input event on its way to the app, in the frame the app draws. True
// when the pill took it: the app must not see it.
bool reviewEvent(const SDL_Event& e);
#ifndef NDEBUG
// Tests: reset review mode and stand in for speech and the clock (empty
// functions keep the real ones), and say where the pill and its buttons are
// without drawing.
void reviewSetHooksForTest(std::function<std::uint64_t(const std::string&)> say, std::function<void()> stop,
                           std::function<ge::tts::Status()> status, std::function<std::uint64_t()> now);
// The two methods as the game thread runs them, without the channel's
// marshalling (which would wait for a run loop the test does not have).
nlohmann::json reviewCallForTest(const std::string& method, const nlohmann::json& params);
void reviewLayoutForTest(la::float2 surface, const ge::Rect& pill, const ge::Rect buttons[5],
                         const ge::Rect& caption = {});
#endif

} // namespace ge::appchannel::detail
