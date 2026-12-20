// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// A touch that starts in a system-gesture zone is never a game drag toward
// the system gesture, and is the game's for anything else.
// Window: a Pixel 8 in portrait, 412×915 dp, gesture navigation (bottom
// strip 32 dp, back strips 24 dp a side).
//
// Events are fed the way SDL queues them (SDL_touch.c SDL_SendTouch and
// SDL_SendTouchMotion): the first finger's synthetic mouse event comes
// immediately before the finger event it mirrors — motion + button down,
// then FINGER_DOWN; motion, then FINGER_MOTION; button up, then FINGER_UP.

#include <doctest.h>

#include "render/SystemEdgeGuard.h"

#include <vector>

using ge::detail::EdgeZones;
using ge::detail::SystemEdgeGuard;

namespace {

constexpr float kW = 412, kH = 915;

SystemEdgeGuard pixelGuard() {
    SystemEdgeGuard g;
    g.setZones(EdgeZones{24 / kW, 24 / kW, 0, 32 / kH}, kW, kH);
    return g;
}

// A fake SDL touch layer: emits finger events with SDL's synthetic mouse
// events in SDL's order, tracking the first finger the way SDL does.
struct Sdl {
    SystemEdgeGuard& guard;
    std::vector<SDL_Event> got;
    bool mouseTracking = false;
    SDL_FingerID tracked = 0;

    void push(const SDL_Event& e) {
        guard.filter(e, [&](const SDL_Event& d) { got.push_back(d); });
    }
    SDL_Event mouse(SDL_EventType t) {
        SDL_Event m{};
        m.type = t;
        if (t == SDL_EVENT_MOUSE_MOTION) m.motion.which = SDL_TOUCH_MOUSEID;
        else m.button.which = SDL_TOUCH_MOUSEID;
        return m;
    }
    SDL_Event finger(SDL_EventType t, SDL_FingerID id, float xPts, float yPts) {
        SDL_Event e{};
        e.type = t;
        e.tfinger.fingerID = id;
        e.tfinger.x = xPts / kW;
        e.tfinger.y = yPts / kH;
        return e;
    }
    void down(SDL_FingerID id, float x, float y) {
        if (!mouseTracking) {
            mouseTracking = true;
            tracked = id;
            push(mouse(SDL_EVENT_MOUSE_MOTION));
            push(mouse(SDL_EVENT_MOUSE_BUTTON_DOWN));
        }
        push(finger(SDL_EVENT_FINGER_DOWN, id, x, y));
    }
    void move(SDL_FingerID id, float x, float y) {
        if (mouseTracking && tracked == id) push(mouse(SDL_EVENT_MOUSE_MOTION));
        push(finger(SDL_EVENT_FINGER_MOTION, id, x, y));
    }
    void up(SDL_FingerID id, float x, float y, bool cancel = false) {
        if (mouseTracking && tracked == id) {
            push(mouse(SDL_EVENT_MOUSE_BUTTON_UP));
            mouseTracking = false;
        }
        push(finger(cancel ? SDL_EVENT_FINGER_CANCELED : SDL_EVENT_FINGER_UP, id, x, y));
    }
    void pumpEnd() {
        guard.flushMouse([&](const SDL_Event& d) { got.push_back(d); });
    }

    int count(SDL_EventType t) const {
        int n = 0;
        for (const auto& e : got) n += e.type == t;
        return n;
    }
    // Synthetic presses minus releases the app has seen: never left > 0.
    int mouseBalance() const {
        return count(SDL_EVENT_MOUSE_BUTTON_DOWN) - count(SDL_EVENT_MOUSE_BUTTON_UP);
    }
    int fingerBalance() const {
        return count(SDL_EVENT_FINGER_DOWN) - count(SDL_EVENT_FINGER_UP) -
               count(SDL_EVENT_FINGER_CANCELED);
    }
};

} // namespace

TEST_CASE("SystemEdgeGuard: a swipe up from the bottom edge never reaches the game") {
    auto g = pixelGuard();
    Sdl sdl{g};
    sdl.down(1, 200, 905);
    for (float y = 890; y > 500; y -= 30) sdl.move(1, 200, y);
    sdl.up(1, 200, 500, /*cancel=*/true);
    sdl.pumpEnd();
    CHECK(sdl.got.empty());
    CHECK(g.heldCount() == 0);
}

TEST_CASE("SystemEdgeGuard: the same swipe ending in an up is still dropped, mouse and all") {
    // Some OS versions end a stolen gesture with UP instead of CANCELED.
    auto g = pixelGuard();
    Sdl sdl{g};
    sdl.down(1, 200, 905);
    sdl.move(1, 200, 700);
    sdl.up(1, 200, 700);
    sdl.pumpEnd();
    CHECK(sdl.got.empty());
    CHECK(sdl.mouseBalance() == 0);
}

TEST_CASE("SystemEdgeGuard: a back swipe inward from either side never reaches the game") {
    auto g = pixelGuard();
    Sdl sdl{g};
    sdl.down(1, 5, 450);
    sdl.move(1, 60, 452);
    sdl.up(1, 60, 452, true);
    sdl.down(2, 410, 450);
    sdl.move(2, 300, 450);
    sdl.up(2, 300, 450);
    sdl.pumpEnd();
    CHECK(sdl.got.empty());
}

TEST_CASE("SystemEdgeGuard: a sideways drag along the bottom strip is the system's quick switch") {
    // On the lab Pixel Tablet this gesture switched to the previous app; the
    // game must not rotate under it.
    auto g = pixelGuard();
    Sdl sdl{g};
    sdl.down(1, 100, 905);
    sdl.move(1, 130, 904);
    sdl.move(1, 300, 903);
    sdl.up(1, 300, 903, true);
    sdl.pumpEnd();
    CHECK(sdl.got.empty());
}

TEST_CASE("SystemEdgeGuard: a drag along the top strip is the game's") {
    SystemEdgeGuard g;
    g.setZones(EdgeZones{24 / kW, 24 / kW, 40 / kH, 32 / kH}, kW, kH);
    Sdl sdl{g};
    sdl.down(1, 100, 10);
    CHECK(sdl.got.empty());  // still deciding
    sdl.move(1, 140, 12);    // along the edge, past the slop
    REQUIRE(sdl.count(SDL_EVENT_FINGER_DOWN) == 1);
    CHECK(sdl.count(SDL_EVENT_FINGER_MOTION) == 1);
    sdl.move(1, 200, 30);
    sdl.up(1, 200, 30);
    sdl.pumpEnd();
    CHECK(sdl.count(SDL_EVENT_FINGER_MOTION) == 2);
    CHECK(sdl.fingerBalance() == 0);
    CHECK(sdl.mouseBalance() == 0);
    for (const auto& e : sdl.got)
        if (e.type == SDL_EVENT_FINGER_DOWN) CHECK(e.tfinger.y == doctest::Approx(10 / kH));
}

TEST_CASE("SystemEdgeGuard: a drag down the side strip (along the edge) is the game's") {
    auto g = pixelGuard();
    Sdl sdl{g};
    sdl.down(1, 10, 400);
    sdl.move(1, 12, 460);
    sdl.up(1, 12, 460);
    CHECK(sdl.fingerBalance() == 0);
    CHECK(sdl.count(SDL_EVENT_FINGER_MOTION) == 1);
}

TEST_CASE("SystemEdgeGuard: a pinch with one finger in the bottom strip zooms, not rotates") {
    auto g = pixelGuard();
    Sdl sdl{g};
    sdl.down(1, 200, 905);  // held: maybe a home swipe
    CHECK(sdl.count(SDL_EVENT_FINGER_DOWN) == 0);
    sdl.down(2, 200, 600);  // a second finger: it is a pinch
    REQUIRE(sdl.count(SDL_EVENT_FINGER_DOWN) == 2);
    sdl.move(1, 200, 850);  // moving up is now the pinch, not the system's
    sdl.move(2, 200, 650);
    CHECK(sdl.count(SDL_EVENT_FINGER_MOTION) == 2);
    sdl.up(2, 200, 650);
    sdl.up(1, 200, 850);
    sdl.pumpEnd();
    CHECK(sdl.fingerBalance() == 0);
    CHECK(sdl.mouseBalance() == 0);
}

TEST_CASE("SystemEdgeGuard: a pinch whose second finger lands in the strip passes too") {
    auto g = pixelGuard();
    Sdl sdl{g};
    sdl.down(1, 200, 600);
    sdl.down(2, 200, 905);
    CHECK(sdl.count(SDL_EVENT_FINGER_DOWN) == 2);
    sdl.move(2, 200, 800);
    CHECK(sdl.count(SDL_EVENT_FINGER_MOTION) == 1);
    sdl.up(1, 200, 600);
    sdl.up(2, 200, 800);
    CHECK(sdl.fingerBalance() == 0);
}

TEST_CASE("SystemEdgeGuard: a tap in an edge zone arrives whole at lift, mouse paired") {
    auto g = pixelGuard();
    Sdl sdl{g};
    sdl.down(1, 10, 450);
    sdl.move(1, 13, 452);  // jitter < 8 pt
    CHECK(sdl.got.empty());
    sdl.up(1, 13, 452);
    sdl.pumpEnd();
    CHECK(sdl.count(SDL_EVENT_FINGER_DOWN) == 1);
    CHECK(sdl.count(SDL_EVENT_FINGER_UP) == 1);
    CHECK(sdl.mouseBalance() == 0);
    CHECK(sdl.count(SDL_EVENT_MOUSE_BUTTON_DOWN) == 1);
    // Down before up, and each finger event after its mouse mirror.
    int downAt = -1, upAt = -1, mdownAt = -1, mupAt = -1;
    for (int i = 0; i < int(sdl.got.size()); ++i) {
        switch (sdl.got[i].type) {
        case SDL_EVENT_FINGER_DOWN: downAt = i; break;
        case SDL_EVENT_FINGER_UP: upAt = i; break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN: mdownAt = i; break;
        case SDL_EVENT_MOUSE_BUTTON_UP: mupAt = i; break;
        default: break;
        }
    }
    CHECK(mdownAt < downAt);
    CHECK(downAt < mupAt);
    CHECK(mupAt < upAt);
}

TEST_CASE("SystemEdgeGuard: an edge swipe never leaves a synthetic mouse button pressed") {
    // Codex review, 2026-12-13: SDL queues the mouse press before the finger
    // down, so a guard that decides on the finger alone let the press out
    // and swallowed the release.
    auto g = pixelGuard();
    Sdl sdl{g};
    sdl.down(1, 200, 905);
    sdl.move(1, 200, 800);
    sdl.up(1, 200, 800);
    sdl.pumpEnd();
    CHECK(sdl.count(SDL_EVENT_MOUSE_BUTTON_DOWN) == 0);
    CHECK(sdl.mouseBalance() == 0);
}

TEST_CASE("SystemEdgeGuard: touches that start inside the game area pass untouched") {
    auto g = pixelGuard();
    Sdl sdl{g};
    sdl.down(1, 200, 450);
    sdl.move(1, 200, 905);  // ends in the strip
    sdl.up(1, 5, 905);
    sdl.pumpEnd();
    CHECK(sdl.count(SDL_EVENT_FINGER_DOWN) == 1);
    CHECK(sdl.count(SDL_EVENT_FINGER_MOTION) == 1);
    CHECK(sdl.mouseBalance() == 0);
    CHECK(sdl.got.size() == 7);  // 3 finger + 4 mouse, nothing invented
}

TEST_CASE("SystemEdgeGuard: no zones (desktop) passes everything") {
    SystemEdgeGuard g;
    Sdl sdl{g};
    sdl.down(1, 0, 914);
    sdl.move(1, 100, 500);
    sdl.up(1, 100, 500);
    sdl.pumpEnd();
    CHECK(sdl.got.size() == 7);
}
