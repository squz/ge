// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// DirectRenderHost — RenderHost for in-process windowed rendering.
//
// Owns the SDL window, the sokol swap-chain target (via SokolContext), and
// the local input loop (SDL events + ⌥-mouse → synthetic accelerometer).
// Used by distribution / standalone builds; no stream relay, no wire.
#pragma once

#include <ge/RenderHost.h>
#include <ge/SokolContext.h>
#include <ge/UserGesture.h>
#include <ge/ViewerMetrics.h>

#include <atomic>
#include <functional>
#include <memory>

namespace ge {

class MotionStore;

namespace detail {

// Both ge::Button (release) and custom menus (press or release) run inside
// this dispatch. Motion, cancellation and lifecycle events grant no gesture.
struct GestureDispatch {
    using Handler = std::function<void(const SDL_Event&)>;

    static Handler wrap(Handler handler) {
        if (!handler) return {};
        return [handler = std::move(handler)](const SDL_Event& e) {
            const bool finger = e.type == SDL_EVENT_FINGER_DOWN || e.type == SDL_EVENT_FINGER_UP;
            const bool mouse = (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
                                e.type == SDL_EVENT_MOUSE_BUTTON_UP) &&
                               e.button.which != SDL_TOUCH_MOUSEID;
            const UserGesture scope(finger || mouse);
            handler(e);
        };
    }
};

} // namespace detail

class DirectRenderHost : public RenderHost {
public:
    // nullBackend (🎯T128.6, server builds): host a headless stream session —
    // no window, no GPU device; see SokolConfig::nullBackend.
    explicit DirectRenderHost(const SessionHostConfig&, bool nullBackend = false);
    ~DirectRenderHost() override;

    DirectRenderHost(const DirectRenderHost&) = delete;
    DirectRenderHost& operator=(const DirectRenderHost&) = delete;

    int width() const override;
    int height() const override;
    DeviceClass deviceClass() const override;
    bool paused() const override;
    SafeAreaInsets drawSafeInsetsInPts() const override;
    SafeAreaInsets uiSafeInsetsInPts() const override;
    const Context& context() const override;

    void send(const wire::SessionConfig&) override;
    void setEventHandler(std::function<void(const SDL_Event&)>) override;
    void pumpEvents() override;
    void refreshFrame(float dt) override;
    bool shouldQuit() const override;

    // Wire 🎯T44 / 🎯T45 callbacks. Called once after the game's factory
    // returns its RunConfig (in runDirect). Pass the RunConfig fields
    // straight in; the host stores them and dispatches drained events
    // on the game thread inside pumpEvents.
    // setBackPressedHandler also opens the Back queue: until it runs, and after
    // stopBackPresses (the loop is over), a system Back is ignored.
    void setBackPressedHandler(std::function<bool()>);
    void stopBackPresses();
    void setMemoryWarningHandler(std::function<void(MemoryPressureLevel)>);

    // 🎯T92.2.2 Server mode: while `*active` is true, every presented frame is
    // captured and handed to `fn` on the game thread (the ServerSession encodes
    // + streams it). `active` is owned by the ServerSession and must outlive the
    // host; pass a null fn / active to clear. runServer installs this after the
    // ServerSession is built.
    // `capturePixels`: when non-null and false, skip GPU readback (cmdstream
    // sprite path). Null means always capture while active.
    void setServerFrameSink(std::function<void(const std::uint8_t*, int, int)> fn,
                            std::atomic<bool>* active,
                            std::atomic<bool>* capturePixels = nullptr,
                            std::atomic<bool>* viewerNativeSize = nullptr);

    // Wire-mode viewer discovery (DeviceInfo / SafeAreaUpdate). Null = physical
    // host only. Server path installs the ServerSession store.
    void setViewerMetricsStore(ViewerMetricsStore* store);
    // 🎯T219.1: the stream session's glass attitude (SP2Q). While a seat is
    // attached, Context::parallax() follows it instead of the host. Null =
    // direct only.
    void setMotionStore(MotionStore* store);
    // 🎯T158: called with AccelSynth arm transitions while a seat is
    // attached (server mode); the session forwards SP2A to the primary glass.
    void setArmStateSink(std::function<void(bool)> sink);

private:
    // stream = a seat is attached: read the glass's attitude, not the host's.
    la::float2 updateParallax(bool stream);

    struct Impl;
    std::unique_ptr<Impl> i_;
};

} // namespace ge
