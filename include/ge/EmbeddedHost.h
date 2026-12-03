// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// ge::EmbeddedHost — sokol_gfx on a surface the app supplies.
//
// ge::run and DirectRenderHost own the window, the activity and the input
// (through SDL). An app that keeps its own activity, view controller and native
// controls cannot hand those over; it has a surface of its own (an Android
// SurfaceView's ANativeWindow, later a CAMetalLayer) and its own input. This
// host draws into that surface and nothing else: no SDL, no event loop, no
// Context. The app calls it from one thread of its choosing, the render thread.
//
//     ge::EmbeddedHost host({.nativeWindow = window});
//     while (drawing) {
//         host.beginFrame();                 // starts the frame's GPU timer
//         { ge::Pass off = ge::offscreenPass(...); ... }
//         { ge::Pass p = host.swapchainPass(clear); ... }  // ends: commit + present
//         for (auto& t : host.drainTimings()) ...
//     }
//
// Frame timings report GPU time (timer queries) and, where the platform tells,
// when the frame was shown (Android: EGL_ANDROID_get_frame_timestamps). They
// arrive some frames late, once the GPU and the display have answered.
#pragma once

#include <ge/Pass.h>

#include <cstdint>
#include <memory>
#include <vector>

namespace ge {

class EmbeddedHost {
public:
    struct Config {
        // ANativeWindow* on Android. The host takes its own reference.
        void* nativeWindow = nullptr;
        // Swap interval: 1 waits for the display's refresh (the default), 0 does not.
        int swapInterval = 1;
    };

    // One presented frame. Times are CLOCK_MONOTONIC nanoseconds; a time the
    // platform did not give is 0. gpuNs is -1 when the GPU's timer was not
    // available or the measurement was disjoint.
    struct FrameTiming {
        std::uint64_t frame = 0;
        std::int64_t  submitNs = 0;            // swapchain pass ended (CPU)
        std::int64_t  gpuNs = -1;              // GPU time from beginFrame to present
        // The GPU time of each section (gpuSection), in order; their sum is gpuNs.
        // A section's ns is -1 when the measurement was disjoint.
        struct GpuSection {
            const char*  label;
            std::int64_t ns;
        };
        std::vector<GpuSection> sections;
        std::int64_t  renderingCompleteNs = 0; // GPU finished the frame
        std::int64_t  latchNs = 0;             // compositor took it
        std::int64_t  presentNs = 0;           // display showed it
    };

    explicit EmbeddedHost(const Config& config);
    ~EmbeddedHost();
    EmbeddedHost(const EmbeddedHost&) = delete;
    EmbeddedHost& operator=(const EmbeddedHost&) = delete;

    // False when the surface or sokol could not be set up; failure() says why.
    bool ok() const;
    const char* failure() const;
    const char* backendName() const;
    bool gpuTimers() const;
    bool presentTimes() const;

    // The surface's size in pixels, as of the last beginFrame.
    int width() const;
    int height() const;

    // The app's surface went away (Android: surfaceDestroyed). sokol's
    // resources stay; frames are refused until attach.
    void detach();
    // A new surface for the same host (Android: surfaceCreated after a detach).
    bool attach(void* nativeWindow);
    // True when a frame can be drawn.
    bool ready() const;

    // Opens a frame: picks up the surface size and starts its GPU timer.
    // Returns the frame's number, which its FrameTiming carries. GPU time
    // from here is counted under the section "frame" until gpuSection.
    std::uint64_t beginFrame();
    // From here, the frame's GPU time counts under label (a string that
    // outlives the host, such as a literal), until the next section or the
    // end of the swapchain pass.
    void gpuSection(const char* label);
    // The frame's swapchain pass. Ending it ends the pass, commits, stops the
    // GPU timer and presents. One per frame, after beginFrame.
    Pass swapchainPass(const float clearRgba[4]);

    // Frames whose GPU time and presentation are known (or will never be),
    // oldest first. Clears them.
    std::vector<FrameTiming> drainTimings();

    struct M;

private:
    std::unique_ptr<M> m;
};

} // namespace ge
