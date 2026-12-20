// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Engine-internal: apply the SessionHostConfig.immersive and
// SessionHostConfig.showStatusBar flags.
// Platform impls live in Immersive_android.cpp / Immersive_apple.mm /
// Immersive_stub.cpp.
#pragma once

#include <ge/SessionHost.h>

namespace ge {

// 🎯T162 Whether a direct iOS host hides the status bar: always under
// immersive, otherwise unless the app asked for it (showStatusBar).
inline bool hidesStatusBar(const SessionHostConfig& config) {
    return config.immersive || !config.showStatusBar;
}

// Hide system chrome so direct and stream glass share a deterministic
// pixel surface (status bar clock/battery are non-deterministic).
// Android: WindowInsetsController, from `immersive` (the status bar, and
// the navigation bar only under 3-button navigation: a hidden gesture bar
// costs the player the one-swipe home gesture; `hideStatusBar` is not used). iOS: swizzle prefersStatusBarHidden,
// from `hideStatusBar` (see hidesStatusBar). Desktop: no-op. See
// SessionHostConfig.immersive / showStatusBar.
void applyImmersive(bool immersive, bool hideStatusBar);

// 🎯T162 What the platform says about the status bar right now: 1 hidden,
// 0 shown, -1 unknown (no status bar concept, or no window scene yet). iOS
// reads UIWindowScene.statusBarManager.isStatusBarHidden, so a check can tell
// the bar apart from other top insets (iPadOS 26+ window controls also
// reserve the top 20 pt). Call on the main thread.
int statusBarState();

} // namespace ge
