// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// T38 spike: sokol_gfx replacement for BgfxContext.
// macOS Metal only. iOS / Android come later if the spike continues.
//
// Owns the SDL window, the CAMetalLayer, the MTLDevice, and sg_setup (none of
// the first three in a server build's null-backend mode, 🎯T128.6).
// Per frame: caller acquires a drawable via beginFrame(), submits draws
// between beginFrame() and endFrame(), and endFrame() commits + presents.
#pragma once

#include <ge/Linalg.h>

#include <cstdint>
#include <functional>
#include <memory>

struct SDL_Window;

namespace ge {

struct SokolConfig {
    int         width  = 820;
    int         height = 1180;
    const char* title  = nullptr;
    bool        hidden = false;  // 🎯T124 create the SDL window unmapped (headless render)
    // 🎯T128.6 Server builds only: no window, no CAMetalLayer, no GPU device.
    // sg_* calls are recorded for the command stream and land in sokol's dummy
    // backend, which mints handles and answers queries as the host's Metal
    // backend would. Frames are never rendered, so captureNextFrame never
    // delivers pixels. Ignored outside GE_SERVER_BUILD.
    bool        nullBackend = false;
};

class SokolContext {
public:
    explicit SokolContext(const SokolConfig& config);
    ~SokolContext();

    int         width() const;
    int         height() const;
    // 🎯T204.4 / 🎯T204.7: Override drawable pixel dimensions in hidden/server
    // mode so viewer-sized sessions (e.g. 1170×2532 iPhone or 2560×1600 tablet)
    // are never clamped to the Mac host display's physical size. Pass (0,0) to
    // clear. No-op on mobile/web.
    void        setVirtualSize(int pxW, int pxH);
    bool        shouldQuit() const;
    SDL_Window* window() const;

    // Per-frame swap-chain pass setup. beginFrame() acquires the next
    // Metal drawable and opens a sokol pass against it; the caller's
    // draws go between begin/end; endFrame() submits + presents.
    //
    // clearColor is RGBA in [0,1]. Pass nullptr for the default
    // (opaque black). To use don't-care / load instead of clear, call
    // beginFramePassAction() with an explicit pass-action setup.
    void beginFrame(const float clearColor[4] = nullptr);
    // Returns true iff this call submitted and presented a frame. False when
    // beginFrame opened no pass (nil Metal drawable, Vulkan OUT_OF_DATE or
    // SURFACE_LOST, paused) or the present itself was refused. The host
    // advances Context::framesPresented() only on true (🎯T182.8).
    bool endFrame();

    // 🎯T92.6 One-shot framebuffer readback for the app-channel screenshot
    // path. Arms a capture of the frame about to be presented; the next
    // endFrame() — after the GPU has rendered it — invokes `sink` with the
    // pixels as RGBA8, top-down, tightly packed (w*h*4 bytes), then disarms.
    // Both this call and the sink run on the game thread. Capturing the
    // swapchain requires a readable framebuffer, so this only does real work
    // in dev builds (the layer is framebufferOnly in release).
    using FrameCaptureSink = std::function<void(const std::uint8_t* rgba, int w, int h)>;
    void captureNextFrame(FrameCaptureSink sink);
    // The same, for a caller that takes many frames and wants them small (a
    // clip): the frame scaled to w by h by the GPU where the backend can do
    // that, and otherwise the whole frame, as captureNextFrame gives it. The
    // sink is told which by the size it is handed.
    void captureNextFrameScaled(FrameCaptureSink sink, int w, int h);

    // App-lifecycle hooks. On Apple these are no-ops — the CAMetalLayer
    // survives backgrounding and rendering resumes without a swap-chain
    // rebuild. On Android the window is destroyed on background and a new
    // one is made on foreground: onBackground pauses frame submission, and
    // onForeground re-binds the GL context or, on Vulkan, makes a new
    // surface and swapchain on the new window. Wire onForeground from
    // SDL_EVENT_WINDOW_RESTORED on Android, never earlier: until then SDL
    // has no native window to make a surface from. (SDL hands
    // SDL_EVENT_DID_ENTER_{BACKGROUND,FOREGROUND} to event watchers only on
    // Android; they never reach a poll loop.)
    void onBackground();
    void onForeground();

    // True when beginFrame can open a frame. False on Android between
    // onBackground and onForeground, and while the Vulkan surface is lost.
    // The host must not run the game's render while this is false, since its
    // draws would have no pass. Always true on Apple.
    bool ready();

    // 🎯T107: opaque pImpl, defined per platform in the matching .cpp/.mm. Public
    // only so the Android backend implementations (GlesM / VkM) can derive from
    // it as an abstract base; it stays an incomplete type to consumers.
    struct M;

private:
    void initNullBackend();  // 🎯T128.6 server builds only (SokolContext.mm)

    std::unique_ptr<M> m;
};

} // namespace ge
