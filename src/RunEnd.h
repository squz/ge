// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Engine-internal: what becomes of the process when ge::run returns.
// Platform impls live in RunEnd_ios.mm and RunEnd_stub.cpp.
#pragma once

namespace ge::detail {

// Call on entry to ge::run. Drops a process end that an earlier run asked
// for, so an app may call ge::run again.
void noteRunStarted();

// Call when ge::run is about to return: the game is shut down and its window
// is gone. On macOS, Android and the web the process (or the Activity, or the
// page) ends when the app's main returns, and this does nothing. On iOS SDL
// keeps the process alive after main returns; ge ends it at the moment main
// returns to SDL's launcher, so that it is not left running without a window,
// which the player sees as a black screen. Everything main does after ge::run
// runs first, nested run loops included.
void endProcessAfterRun();

} // namespace ge::detail
