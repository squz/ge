// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// ge::haptics + ge::openURL / share / requestReview / clipboard
// (🎯T219.2 / 🎯T219.5).
//
// One routing decision, made at compile time: a server build
// (GE_SERVER_BUILD) forwards every effect to the session's glass and has no
// native path at all, so nothing can fall through to the Mac. A direct
// build performs the effect on this device.

#include "effects_internal.h"

#include <ge/SessionHost.h>
#include <ge/haptics.h>
#include <ge/system_ui.h>

#include <SDL3/SDL.h>
#include <spdlog/spdlog.h>

#include <atomic>
#include <chrono>
#include <map>
#include <mutex>
#include <utility>

namespace ge {

namespace detail {

namespace {

using Clock = std::chrono::steady_clock;

struct PendingRead {
    std::uint32_t sessionId = 0;
    std::function<void(std::optional<std::string>)> done;
    Clock::time_point deadline;
    bool completed = false;
    std::optional<std::string> result;
};

std::mutex g_mu;
std::map<std::uint32_t, GlassEffectSink> g_sinks;      // host session → forwarder
std::map<std::uint32_t, PendingRead> g_reads;          // request id → read
std::map<std::uint32_t, std::string> g_clipboardMirror;  // host session → text
std::atomic<std::uint32_t> g_nextRequestId{1};
// The session the game thread is serving: the run loop binds it every frame
// through drainEffectCallbacks (the same per-frame bind as
// cmdstream::bindActiveCapture). 0 until the first frame.
std::atomic<std::uint32_t> g_activeSession{0};

// The session a Context-less call means: the session the run loop bound,
// while it is still live; else the sole live session; else 0 (unit tests,
// or calls made before the first frame with several sessions live).
std::uint32_t currentSessionId() {
    const auto live = liveSessionIds();
    const std::uint32_t active = g_activeSession.load();
    for (const auto id : live)
        if (id == active) return active;
    return live.size() == 1 ? live.front() : 0u;
}

// Caller holds g_mu. The sink for `sid`, or the only sink when the session
// is ambiguous; empty when there is none.
[[maybe_unused]] GlassEffectSink sinkForLocked(std::uint32_t sid) {
    if (auto it = g_sinks.find(sid); it != g_sinks.end()) return it->second;
    if (g_sinks.size() == 1) return g_sinks.begin()->second;
    return {};
}

std::uint32_t mirrorKeyLocked(std::uint32_t sid) {
    if (g_sinks.count(sid) || g_sinks.size() != 1) return sid;
    return g_sinks.begin()->first;
}

void completeRead(std::uint32_t requestId, std::optional<std::string> text) {
    std::lock_guard<std::mutex> lk(g_mu);
    auto it = g_reads.find(requestId);
    if (it == g_reads.end()) return;  // timed out already, or unknown
    it->second.completed = true;
    if (text) g_clipboardMirror[mirrorKeyLocked(it->second.sessionId)] = *text;
    it->second.result = std::move(text);
}

#ifdef GE_SERVER_BUILD
bool forward(const GlassEffectRequest& r) {
    GlassEffectSink sink;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        sink = sinkForLocked(currentSessionId());
    }
    // The sink takes ServerSession's dispatch locks; never hold g_mu here.
    const bool sent = sink && sink(r);
    if (!sent) {
        SPDLOG_WARN("glass effect {}{}{} dropped: no glass with the "
                    "glass-effects feature is attached (not performed on "
                    "the server host)",
                    glassEffectKindName(r.kind),
                    r.kind == wire::kGlassEffectHaptic ? " " : "",
                    r.kind == wire::kGlassEffectHaptic
                        ? glassHapticStyleName(r.style) : "");
    }
    return sent;
}
#else
bool performNative(const GlassEffectRequest& r) {
    switch (r.kind) {
    case wire::kGlassEffectHaptic:
        return native::haptic(r.style);
    case wire::kGlassEffectOpenUrl:
        if (!SDL_OpenURL(r.url.c_str())) {
            SPDLOG_WARN("ge::openURL({}) failed: {}", r.url, SDL_GetError());
            return false;
        }
        return true;
    case wire::kGlassEffectShare:
        return native::share(r.text, r.url);
    case wire::kGlassEffectClipboardSet:
        if (!SDL_SetClipboardText(r.text.c_str())) {
            SPDLOG_WARN("ge::clipboard::setText failed: {}", SDL_GetError());
            return false;
        }
        return true;
    case wire::kGlassEffectReviewPrompt:
        return native::requestReview();
    default:
        return false;
    }
}
#endif

} // namespace

bool performOrForward(const GlassEffectRequest& r) {
#ifdef GE_SERVER_BUILD
    if (r.kind == wire::kGlassEffectClipboardSet) {
        std::lock_guard<std::mutex> lk(g_mu);
        g_clipboardMirror[mirrorKeyLocked(currentSessionId())] = r.text;
    }
    return forward(r);
#else
    return performNative(r);
#endif
}

std::string serverClipboardMirror() {
    std::lock_guard<std::mutex> lk(g_mu);
    const auto it = g_clipboardMirror.find(mirrorKeyLocked(currentSessionId()));
    return it == g_clipboardMirror.end() ? std::string{} : it->second;
}

void setGlassEffectSink(std::uint32_t sessionId, GlassEffectSink sink) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (sink) g_sinks[sessionId] = std::move(sink);
    else g_sinks.erase(sessionId);
}

void onGlassEffectReply(const std::uint8_t* payload, std::size_t n) {
    GlassEffectReplyView r;
    if (!decodeGlassEffectReply(payload, n, r)) {
        SPDLOG_WARN("glass effect reply: malformed SP2u ({} bytes) — ignored", n);
        return;
    }
    SPDLOG_INFO("glass effect reply: {} request={} status={} text={}B",
                glassEffectKindName(r.kind), r.requestId, r.status, r.text.size());
    if (r.kind != wire::kGlassEffectClipboardGet) return;
    if (r.status == wire::kGlassReplyOk) completeRead(r.requestId, std::move(r.text));
    else completeRead(r.requestId, std::nullopt);
}

void drainEffectCallbacks(std::uint32_t sessionId) {
    g_activeSession.store(sessionId);
    std::vector<std::pair<std::function<void(std::optional<std::string>)>,
                          std::optional<std::string>>> ready;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_reads.empty()) return;
        const auto now = Clock::now();
        for (auto it = g_reads.begin(); it != g_reads.end();) {
            auto& pr = it->second;
            const bool mine = pr.sessionId == sessionId || pr.sessionId == 0;
            if (mine && (pr.completed || now >= pr.deadline)) {
                if (!pr.completed) {
                    SPDLOG_WARN("ge::clipboard::getText request {} timed out "
                                "after {} ms", it->first,
                                clipboard::kGetTextTimeoutMs);
                }
                ready.emplace_back(std::move(pr.done), std::move(pr.result));
                it = g_reads.erase(it);
            } else {
                ++it;
            }
        }
    }
    for (auto& [done, text] : ready) {
        if (done) done(std::move(text));
    }
}

} // namespace detail

// ── Public API ───────────────────────────────────────────────────────

namespace haptics {

namespace {
void play(std::uint8_t style) {
    detail::GlassEffectRequest r;
    r.kind = wire::kGlassEffectHaptic;
    r.style = style;
    detail::performOrForward(r);
}
} // namespace

void impact(Impact style) {
    switch (style) {
    case Impact::Light:  play(wire::kGlassHapticImpactLight); break;
    case Impact::Medium: play(wire::kGlassHapticImpactMedium); break;
    case Impact::Heavy:  play(wire::kGlassHapticImpactHeavy); break;
    case Impact::Soft:   play(wire::kGlassHapticImpactSoft); break;
    case Impact::Rigid:  play(wire::kGlassHapticImpactRigid); break;
    }
}

void notification(Notification kind) {
    switch (kind) {
    case Notification::Success: play(wire::kGlassHapticNotifySuccess); break;
    case Notification::Warning: play(wire::kGlassHapticNotifyWarning); break;
    case Notification::Error:   play(wire::kGlassHapticNotifyError); break;
    }
}

void selection() { play(wire::kGlassHapticSelection); }

} // namespace haptics

bool openURL(const std::string& url) {
    detail::GlassEffectRequest r;
    r.kind = wire::kGlassEffectOpenUrl;
    r.url = url;
    return detail::performOrForward(r);
}

bool share(const std::string& text, const std::string& url) {
    detail::GlassEffectRequest r;
    r.kind = wire::kGlassEffectShare;
    r.text = text;
    r.url = url;
    return detail::performOrForward(r);
}

bool requestReview() {
    detail::GlassEffectRequest r;
    r.kind = wire::kGlassEffectReviewPrompt;
    return detail::performOrForward(r);
}

namespace clipboard {

bool setText(const std::string& text) {
    detail::GlassEffectRequest r;
    r.kind = wire::kGlassEffectClipboardSet;
    r.text = text;
    return detail::performOrForward(r);
}

void getText(std::function<void(std::optional<std::string>)> done) {
    const std::uint32_t id = detail::g_nextRequestId.fetch_add(1);
    const std::uint32_t sid = detail::currentSessionId();
    {
        std::lock_guard<std::mutex> lk(detail::g_mu);
        auto& pr = detail::g_reads[id];
        pr.sessionId = sid;
        pr.done = std::move(done);
        pr.deadline = detail::Clock::now() +
                      std::chrono::milliseconds(kGetTextTimeoutMs);
    }
#ifdef GE_SERVER_BUILD
    detail::GlassEffectRequest r;
    r.kind = wire::kGlassEffectClipboardGet;
    r.requestId = id;
    if (!detail::forward(r)) detail::completeRead(id, std::nullopt);
#else
    std::optional<std::string> text;
    if (SDL_HasClipboardText()) {
        if (char* s = SDL_GetClipboardText()) {
            text = std::string(s);
            SDL_free(s);
        }
    }
    detail::completeRead(id, std::move(text));
#endif
}

} // namespace clipboard

} // namespace ge

// ── Server-build SDL redirect targets (ge/server_sdl_redirect.h) ─────────
#ifdef GE_SERVER_BUILD
extern "C" {

bool ge_server_SDL_OpenURL(const char* url) {
    return ge::openURL(url ? url : "");
}

bool ge_server_SDL_SetClipboardText(const char* text) {
    return ge::clipboard::setText(text ? text : "");
}

char* ge_server_SDL_GetClipboardText(void) {
    return SDL_strdup(ge::detail::serverClipboardMirror().c_str());
}

bool ge_server_SDL_HasClipboardText(void) {
    return !ge::detail::serverClipboardMirror().empty();
}

} // extern "C"
#endif
