// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Links, share sheet, clipboard and store review prompt (🎯T219.5).
//
// These act on the device the player is holding:
//   * Direct build: natively (SDL_OpenURL / SDL clipboard; UIKit share sheet
//     and SKStoreReviewController on iOS; the ACTION_SEND chooser on
//     Android).
//   * Server build (streamed session): forwarded to the session's glass as
//     SP2U requests and performed there. The server host's browser and
//     clipboard are never touched. A glass without kStreamFeatGlassEffects
//     gets nothing; the call logs a warning and reports failure.
//
// Raw SDL calls are covered too: a server build compiles every engine and
// app translation unit with `-include ge/server_sdl_redirect.h`, which
// routes SDL_OpenURL / SDL_SetClipboardText / SDL_GetClipboardText /
// SDL_HasClipboardText through the same forwarding path. See that header
// for what a synchronous clipboard read can and cannot return.
#pragma once

#include <functional>
#include <optional>
#include <string>

namespace ge {

// Open `url` in the device's browser (or the app that handles its scheme).
// Returns false when the request could not be made (no glass, glass lacks
// the feature, or the native opener failed). A true return means the
// request was handed to the device, not that a page loaded.
bool openURL(const std::string& url);

// Present the platform share sheet with `text` and/or `url`. Fire-and-
// forget: the user may cancel and the game is not told.
bool share(const std::string& text, const std::string& url = {});

// Ask the store to show its review prompt. The store decides whether the
// sheet actually appears (iOS rate-limits it; on Android a direct build
// needs Play In-App Review, which ge does not bundle, so it only logs).
// The streamed glass shows the store sheet on iOS and a clearly labelled
// stand-in dialog on Android.
bool requestReview();

namespace clipboard {

// Put `text` on the device clipboard. Returns false when it could not be
// handed to the device.
bool setText(const std::string& text);

// Read the device clipboard. Asynchronous by design: a streamed session
// has to ask the glass and wait for its answer. `done` always runs exactly
// once, on the game thread, during a later frame's event pump — never
// inside getText(). It receives std::nullopt when the clipboard holds no
// text, the glass could not read it, or the glass did not answer within
// kGetTextTimeoutMs.
void getText(std::function<void(std::optional<std::string>)> done);

constexpr int kGetTextTimeoutMs = 5000;

} // namespace clipboard

} // namespace ge
