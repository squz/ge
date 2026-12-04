// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Engine-internal plumbing behind <ge/haptics.h> and <ge/system_ui.h>
// (🎯T219.2 / 🎯T219.5).
//
// One request shape (GlassEffectRequest) serves both builds:
//   * direct build → native::perform* on this device;
//   * server build → the session's GlassEffectSink, which ServerSession
//     installs when it learns its host session id and which encodes SP2U
//     to the primary glass.
// Clipboard reads are the only round trip: getText parks the callback,
// the SP2u reply (or the native read) completes it, and the run loop's
// drainEffectCallbacks runs it on the game thread.
#pragma once

#include <ge/Protocol.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace ge::detail {

struct GlassEffectRequest {
    std::uint8_t kind = 0;   // wire::kGlassEffect*
    std::uint8_t style = 0;  // wire::kGlassHaptic* for haptics
    std::uint32_t requestId = 0;
    std::string text;
    std::string url;
};

struct GlassEffectReplyView {
    std::uint8_t kind = 0;
    std::uint8_t status = 0;  // wire::kGlassReply*
    std::uint32_t requestId = 0;
    std::string text;
};

// ── Wire codec (pure; unit-tested in effects_test.cpp) ────────────────
// Encode the SP2U payload (GlassEffect header + strings), without the
// MessageHeader. Strings longer than kMaxGlassEffectTextBytes are cut.
std::vector<std::uint8_t> encodeGlassEffect(const GlassEffectRequest& r);
// Decode an SP2U payload. False on a short / inconsistent record.
bool decodeGlassEffect(const std::uint8_t* p, std::size_t n, GlassEffectRequest& out);
// Encode / decode the SP2u reply payload.
std::vector<std::uint8_t> encodeGlassEffectReply(const GlassEffectReplyView& r);
bool decodeGlassEffectReply(const std::uint8_t* p, std::size_t n,
                            GlassEffectReplyView& out);
// Human-readable kind / haptic style names for logs.
const char* glassEffectKindName(std::uint8_t kind);
const char* glassHapticStyleName(std::uint8_t style);

// ── Server routing ───────────────────────────────────────────────────
// Returns false when the request could not be handed to a glass (no
// player attached, or the glass lacks kStreamFeatGlassEffects).
using GlassEffectSink = std::function<bool(const GlassEffectRequest&)>;
// Install (or, with an empty sink, remove) the forwarder for one host
// session. Never call the sink while holding engine locks: it takes
// ServerSession's dispatch locks.
void setGlassEffectSink(std::uint32_t sessionId, GlassEffectSink sink);
// SP2u arrived (any thread). Completes a parked clipboard read.
void onGlassEffectReply(const std::uint8_t* payload, std::size_t n);
// Every frame on the game thread (SessionHost run loop): bind `sessionId` as
// the target of Context-less effect calls, then run the clipboard callbacks
// that completed or timed out for this session.
void drainEffectCallbacks(std::uint32_t sessionId);

// Shared by the public API and the server-build SDL redirect.
bool performOrForward(const GlassEffectRequest& r);
// What a synchronous clipboard read returns in a server build: the last
// text this session put on, or read from, the glass clipboard.
std::string serverClipboardMirror();

// ── Native implementations (direct builds) ───────────────────────────
// effects_apple.mm (iOS UIKit; macOS logs), effects_android.cpp (JNI to
// ge.GeDeviceEffects), effects_stub.cpp (web / other: log only).
namespace native {
bool haptic(std::uint8_t style);
bool share(const std::string& text, const std::string& url);
bool requestReview();
} // namespace native

} // namespace ge::detail
