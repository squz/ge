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
// Android: WindowInsetsController, from `immersive` (status + navigation
// bars; `hideStatusBar` is not used). iOS: swizzle prefersStatusBarHidden,
// from `hideStatusBar` (see hidesStatusBar). Desktop: no-op. See
// SessionHostConfig.immersive / showStatusBar.
void applyImmersive(bool immersive, bool hideStatusBar);

} // namespace ge
