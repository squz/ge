// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Engine-private — 🎯T219.4 GlassStore: ge::iap in a stream-server build.
//
// A server build runs the game on the Mac while spyder's player on a phone is
// the glass. A purchase must be confirmed on the glass, never granted on the
// Mac, so in a server build ge::iap::buy / restore travel to the session's
// primary glass as SP2P (wire::IapRequest) and the glass answers with SP2p
// (wire::IapResult). The glass shows a clearly labelled simulated purchase
// sheet: spyder's generic player is not the game's App Store / Play listing,
// so no real charge happens.
//
// Per session (🎯T163). Each stream session (one ge::Context, one
// ServerSession) binds a GlassLink here under its session id; requests,
// results and the entitlement set are kept per session. The public
// ge::iap free functions take no Context, so — as for the app-channel
// (🎯T175.1) — they act on the sole bound session; with none bound they fail
// (buy / restore) or report not-owned. Under the default process-per-session
// model (🎯T163) a server process has exactly one session.
//
// Ownership lives on the server, in the session's entitlement set (in memory,
// for the session's lifetime). The glass is the account of record: it keeps a
// ledger of what it bought for the game, and restore reconciles the session's
// set to that ledger (clear-then-populate, as 🎯T126 does for StoreKit).
//
// A glass without wire::kStreamFeatIap makes buy / restore fail with a clear
// error. Nothing is ever granted without a Purchased answer from the glass.
#pragma once

#include "iap_internal.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace ge::iap::detail {

// One stream session's path to its primary glass. Provided by ServerSession
// (src/bridge/ServerIap.cpp). Never called with GlassStore's lock held.
struct GlassLink {
    // True while the session's primary glass advertised kStreamFeatIap.
    std::function<bool()> glassSupportsIap;
    // Send one SP2P payload (IapRequest header + strings, no MessageHeader)
    // to the primary glass. False when no glass is attached.
    std::function<bool(const std::vector<std::uint8_t>&)> send;
    // Run fn on the game thread. Results arrive on a wire thread; buy /
    // restore callbacks must fire on the game thread.
    std::function<void(std::function<void()>)> post;
};

// ServerSession lifecycle hooks.
void glassBindSession(std::uint32_t sessionId, GlassLink link);
// Session ending (server stopping): sends Cancel for open requests (best
// effort) and drops their callbacks without firing them — the game is
// shutting down and its callback state may already be gone.
void glassUnbindSession(std::uint32_t sessionId);
// The primary glass went away: open requests fail ("player detached").
void glassOnGlassLost(std::uint32_t sessionId);
// SP2p payload (IapResult header + reason + ids) from the primary glass.
void glassOnResult(std::uint32_t sessionId, const std::uint8_t* payload, std::size_t n);

// The Store a server build's ge::iap dispatches to.
std::unique_ptr<Store> makeGlassStore();

// Unit tests: forget every session, the catalogue and the request counter.
void glassResetForTest();

// ── wire codec (exposed for tests and the player-side mirror) ──────────

std::vector<std::uint8_t> encodeIapRequest(std::uint8_t kind, std::uint8_t productType,
                                           std::uint32_t requestId, std::string_view productId,
                                           std::string_view title, std::string_view price);

struct IapRequestMsg {
    std::uint8_t  kind = 0;
    std::uint8_t  productType = 0;
    std::uint32_t requestId = 0;
    std::string   productId, title, price;
};
bool decodeIapRequest(const std::uint8_t* p, std::size_t n, IapRequestMsg& out);

std::vector<std::uint8_t> encodeIapResult(std::uint8_t kind, std::uint8_t status,
                                          std::uint32_t requestId, std::string_view reason,
                                          const std::vector<std::string>& restored = {});

struct IapResultMsg {
    std::uint8_t  kind = 0;
    std::uint8_t  status = 0;
    std::uint32_t requestId = 0;
    std::string   reason;
    std::vector<std::string> restored;
};
bool decodeIapResult(const std::uint8_t* p, std::size_t n, IapResultMsg& out);

} // namespace ge::iap::detail
