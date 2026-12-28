// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Hermetic macOS test of src/RunEnd_ios.mm: when does ge end the process?
// Stands in for SDL's UIKit launcher with classes of the same names, whose
// -postFinishLaunch calls an app main the way SDL's does. Driven by
// `make run-end-test`, which reads the exit status and the marker file.
//
//   nested <marker> <text>  main cleans up after ge::run through a nested run
//                           loop, as SDL's event pump does, then writes <text>
//                           to <marker>. Expect the marker and exit 0.
//   nologger                main removes spdlog's default logger after
//                           ge::run. Expect exit 0, not a crash.
//   (built with -DRUN_END_NO_DELEGATE)
//   nologger                SDL's delegates are not there, and onShutdown has
//                           removed spdlog's default logger. Expect kSurvived
//                           with the reason logged, not a crash.
//   norun                   main never finishes a ge::run. Expect kSurvived:
//                           ge leaves the process alone.

#include "../src/RunEnd.h"

#import <Foundation/Foundation.h>

#include <spdlog/spdlog.h>

#include <cstdio>
#include <string>

namespace {

constexpr int kSurvived = 7;
constexpr int kUsage = 64;
constexpr CFTimeInterval kRunLoopSlice = 0.2;

std::string g_mode;
std::string g_marker;
std::string g_markerText;

void fakeGeRun() {
    ge::detail::noteRunStarted();
    ge::detail::endProcessAfterRun();
}

void appMain() {
    if (g_mode == "nested") {
        fakeGeRun();
        // Cleanup that waits on the main run loop: this serves the main queue.
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, kRunLoopSlice, false);
        std::FILE* f = std::fopen(g_marker.c_str(), "w");
        if (f) {
            std::fputs(g_markerText.c_str(), f);
            std::fclose(f);
        }
    } else if (g_mode == "nologger") {
#ifdef RUN_END_NO_DELEGATE
        // As in ge::run: the game's onShutdown runs before the process is
        // handed to be ended.
        spdlog::shutdown();
        fakeGeRun();
#else
        fakeGeRun();
        spdlog::shutdown();
#endif
    } else if (g_mode == "norun") {
        ge::detail::noteRunStarted();
    }
}

} // namespace

#ifndef RUN_END_NO_DELEGATE
@interface SDLUIKitSceneDelegate : NSObject
- (void)postFinishLaunch;
@end
@implementation SDLUIKitSceneDelegate
- (void)postFinishLaunch { appMain(); }
@end

@interface SDLUIKitDelegate : NSObject
- (void)postFinishLaunch;
@end
@implementation SDLUIKitDelegate
- (void)postFinishLaunch { appMain(); }
@end
#endif

int main(int argc, char** argv) {
    if (argc < 2) return kUsage;
    g_mode = argv[1];
    if (g_mode == "nested") {
        if (argc < 4) return kUsage;
        g_marker = argv[2];
        g_markerText = argv[3];
#ifndef RUN_END_NO_DELEGATE
        [[SDLUIKitSceneDelegate new] postFinishLaunch];
#endif
    } else if (g_mode == "nologger" || g_mode == "norun") {
#ifdef RUN_END_NO_DELEGATE
        appMain();
#else
        [[SDLUIKitDelegate new] postFinishLaunch];
#endif
    } else {
        return kUsage;
    }
    // Back in the launcher. UIKit's run loop carries on from here.
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, kRunLoopSlice, false);
    std::puts("survived: ge did not end the process");
    return kSurvived;
}
