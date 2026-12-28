// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// iOS impl of ge::detail::endProcessAfterRun: end the process when the app's
// main returns.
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
#import <objc/runtime.h>
#include <os/log.h>

#include <spdlog/spdlog.h>

#include <cstdio>
#include <cstdlib>

// Where "the app's main has returned" is observed. SDL calls main from
// -postFinishLaunch of its launch delegate (SDL_uikitappdelegate.m: the scene
// delegate or the app delegate, whichever the build uses), and that method
// returns when main does. ge wraps the method, so the wrapper regains control
// at exactly that point.
//
// It cannot be a block on the main queue instead. SDL pumps events with a
// nested CFRunLoopRunInMode (SDL_uikitevents.m, UIKit_PumpEvents), and a
// nested run loop serves the main queue: an app that pumps events or runs a
// run loop while it cleans up after ge::run would be ended in the middle.

namespace {

const char* const kLaunchDelegateClasses[] = {"SDLUIKitSceneDelegate", "SDLUIKitDelegate"};
const char* const kLaunchSelector = "postFinishLaunch";

// True from the end of one ge::run until the next begins. Main thread only:
// ge::run runs there, and so does SDL's launch delegate.
bool g_runEnded = false;

// Number of launch delegate classes wrapped. Written before main starts.
int g_wrappedClasses = 0;

void endProcessIfRunEnded() {
    if (!g_runEnded) return;  // main returned without a finished ge::run
    // os_log, not spdlog: main has returned, and the app may have shut its
    // logging down there (spdlog::shutdown() leaves no default logger).
    os_log(OS_LOG_DEFAULT, "ge: ge::run has returned and so has the app's main; ending the process");
    std::fflush(nullptr);
    // _Exit, not exit: iOS ends apps with SIGKILL, so no ge app's static
    // destructors or atexit handlers have ever run there, and the engine's
    // worker threads are still alive to trip over them. The game's own
    // shutdown (RunConfig::onShutdown) and the rest of main have already run.
    // The status is always success: SDL keeps main's return value private.
    std::_Exit(EXIT_SUCCESS);
}

// Runs before main, and so before SDL calls -postFinishLaunch. Replacing the
// method while it is on the stack would be too late to see it return.
__attribute__((constructor)) void wrapLaunchDelegates() {
    SEL sel = sel_registerName(kLaunchSelector);
    for (const char* name : kLaunchDelegateClasses) {
        Class cls = objc_getClass(name);
        if (!cls) continue;
        Method method = class_getInstanceMethod(cls, sel);
        if (!method) continue;
        IMP original = method_getImplementation(method);
        IMP wrapper = imp_implementationWithBlock(^(id self) {
            ((void (*)(id, SEL))original)(self, sel);
            endProcessIfRunEnded();
        });
        // class_replaceMethod adds the method to cls itself when it was
        // inherited, so a superclass is never changed.
        class_replaceMethod(cls, sel, wrapper, method_getTypeEncoding(method));
        ++g_wrappedClasses;
    }
}

} // namespace

namespace ge::detail {

void noteRunStarted() { g_runEnded = false; }

void endProcessAfterRun() {
    g_runEnded = true;
    // The engine's last chance to flush its own log lines: ge::run is still
    // running, so logging is still the engine's to use.
    if (g_wrappedClasses == 0) {
        // SDL renamed its launch delegate or the method. Nothing will end the
        // process: say so rather than guess at when main has returned.
        // os_log: the game's onShutdown has run by now, and may have shut
        // logging down.
        os_log_error(OS_LOG_DEFAULT,
                     "ge: SDL's launch delegate was not found (%{public}s / %{public}s -%{public}s); "
                     "the process will outlive main with no window (a black screen)",
                     kLaunchDelegateClasses[0], kLaunchDelegateClasses[1], kLaunchSelector);
    }
    if (auto logger = spdlog::default_logger()) logger->flush();
}

} // namespace ge::detail
