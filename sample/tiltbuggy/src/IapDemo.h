// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T219.4 proving ground for in-app purchases (opt-in: TILTBUGGY_IAP=1).
// Two buttons along the bottom of the playfield — "Buy Pro" and "Restore" —
// call ge::iap::buy("pro") / restore(). In a stream-server build that sends
// the request to the player, which shows its simulated purchase sheet; in a
// direct build it uses the platform store (or StubStore on desktop). The
// outcome shows above the buttons and in the app-channel "iap" slice.
#pragma once

#include <ge/SessionHost.h>
#include <ge/button.h>
#include <ge/sdl_input.h>

#include <nlohmann/json.hpp>

#include <memory>

namespace tiltbuggy {

class IapDemo {
public:
    IapDemo();
    ~IapDemo();
    IapDemo(const IapDemo&) = delete;
    IapDemo& operator=(const IapDemo&) = delete;

    static bool enabledByEnv();  // TILTBUGGY_IAP=1

    // Per session: wire redraw requests to this Context.
    void bind(const ge::Context& ctx);
    // onEvent: true when a demo button consumed the event.
    bool handleEvent(const ge::PointerEvent& ev);
    // Inside the frame's pass (Renderer overlay): lay out + draw.
    void layout(ge::Rect play);
    void draw(const ge::Context& c);
    void update(float dt, bool foreground = true);
    // App-channel "iap" slice extras: last outcome, request in flight.
    nlohmann::json slice() const;

private:
    struct Impl;
    std::shared_ptr<Impl> i_;  // shared: iap callbacks hold a weak_ptr
};

} // namespace tiltbuggy
