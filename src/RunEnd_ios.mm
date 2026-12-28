// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// iOS impl of ge::detail::endProcessAfterRun: end the process once the app's
// main has returned.
//
// SDL's UIKit launcher calls the app's main from the app delegate and, when it
// returns, deliberately leaves the process running (SDL_uikitappdelegate.m,
// postFinishLaunch: "We don't actually exit to support applications that do
// setup in their main function and then allow the Cocoa event loop to run").
// A ge app is not one of those: when ge::run returns, the game is shut down
// and its window destroyed. Left alive, the process is still the foreground
// app with nothing to show: a black screen until the player swipes it away.
// Any SDL_EVENT_QUIT gets there; SDL raises one for SIGTERM, which is how
// devicectl and spyder ask an app to stop.
//
// SDL's own callbacks entry point for iOS ends the process the same way when
// the app finishes (SDL/src/main/ios/SDL_sysmain_callbacks.m).

#include "RunEnd.h"

#import <Foundation/Foundation.h>

#include <spdlog/spdlog.h>

#include <cstdio>
#include <cstdlib>

namespace {

// Number of ge::run calls so far. Main thread only: ge::run runs there, and
// so does the block below.
unsigned g_runCount = 0;

} // namespace

namespace ge::detail {

void noteRunStarted() { ++g_runCount; }

void endProcessAfterRun() {
    const unsigned endedRun = g_runCount;
    // ge::run is still on the stack, under the app's main, under SDL's
    // launcher. The main queue is served again once those have returned to
    // UIKit's run loop, so whatever the app does after ge::run comes first.
    dispatch_async(dispatch_get_main_queue(), ^{
        if (g_runCount != endedRun) return;  // the app called ge::run again
        SPDLOG_INFO("ge::run has returned and so has the app's main; ending the process");
        spdlog::default_logger()->flush();
        std::fflush(nullptr);
        // _Exit, not exit: iOS ends apps with SIGKILL, so no ge app's static
        // destructors or atexit handlers have ever run there, and the engine's
        // worker threads are still alive to trip over them. The game's own
        // shutdown (RunConfig::onShutdown) has already run.
        std::_Exit(EXIT_SUCCESS);
    });
}

} // namespace ge::detail
