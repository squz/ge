// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// A touch that starts in a system-gesture zone is never a game drag.
// Window: a Pixel 8 in portrait, 412×915 dp, gesture navigation (bottom
// strip 32 dp, back strips 24 dp a side).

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

SDL_Event finger(SDL_EventType t, SDL_FingerID id, float xPts, float yPts) {
    SDL_Event e{};
    e.type = t;
    e.tfinger.fingerID = id;
    e.tfinger.x = xPts / kW;
    e.tfinger.y = yPts / kH;
    return e;
}

struct Sink {
    std::vector<SDL_Event> got;
    void operator()(const SDL_Event& e) { got.push_back(e); }
};

void feed(SystemEdgeGuard& g, Sink& s, const SDL_Event& e) {
    g.filter(e, [&](const SDL_Event& d) { s(d); });
}

} // namespace

TEST_CASE("SystemEdgeGuard: a swipe up from the bottom edge never reaches the game") {
    auto g = pixelGuard();
    Sink s;
    feed(g, s, finger(SDL_EVENT_FINGER_DOWN, 1, 200, 905));
    for (float y = 890; y > 500; y -= 30)
        feed(g, s, finger(SDL_EVENT_FINGER_MOTION, 1, 200, y));
    feed(g, s, finger(SDL_EVENT_FINGER_CANCELED, 1, 200, 500));
    CHECK(s.got.empty());
    CHECK(g.heldCount() == 0);
}

TEST_CASE("SystemEdgeGuard: the same swipe ending in an up is still dropped") {
    // Some OS versions end a stolen gesture with UP instead of CANCELED.
    auto g = pixelGuard();
    Sink s;
    feed(g, s, finger(SDL_EVENT_FINGER_DOWN, 1, 200, 905));
    feed(g, s, finger(SDL_EVENT_FINGER_MOTION, 1, 200, 700));
    feed(g, s, finger(SDL_EVENT_FINGER_UP, 1, 200, 700));
    CHECK(s.got.empty());
}

TEST_CASE("SystemEdgeGuard: a back swipe from a side edge never reaches the game") {
    auto g = pixelGuard();
    Sink s;
    feed(g, s, finger(SDL_EVENT_FINGER_DOWN, 1, 5, 450));
    feed(g, s, finger(SDL_EVENT_FINGER_MOTION, 1, 60, 452));
    feed(g, s, finger(SDL_EVENT_FINGER_CANCELED, 1, 60, 452));
    CHECK(s.got.empty());
    feed(g, s, finger(SDL_EVENT_FINGER_DOWN, 2, 410, 450));
    feed(g, s, finger(SDL_EVENT_FINGER_MOTION, 2, 300, 450));
    feed(g, s, finger(SDL_EVENT_FINGER_UP, 2, 300, 450));
    CHECK(s.got.empty());
}

TEST_CASE("SystemEdgeGuard: a tap in an edge zone arrives whole at lift") {
    auto g = pixelGuard();
    Sink s;
    feed(g, s, finger(SDL_EVENT_FINGER_DOWN, 1, 10, 450));
    CHECK(s.got.empty());
    feed(g, s, finger(SDL_EVENT_FINGER_MOTION, 1, 13, 452));  // jitter < 8 pt
    CHECK(s.got.empty());
    feed(g, s, finger(SDL_EVENT_FINGER_UP, 1, 13, 452));
    REQUIRE(s.got.size() == 2);
    CHECK(s.got[0].type == SDL_EVENT_FINGER_DOWN);
    CHECK(s.got[0].tfinger.x == doctest::Approx(10 / kW));
    CHECK(s.got[1].type == SDL_EVENT_FINGER_UP);
}

TEST_CASE("SystemEdgeGuard: touches that start inside the game area pass untouched") {
    auto g = pixelGuard();
    Sink s;
    feed(g, s, finger(SDL_EVENT_FINGER_DOWN, 1, 200, 450));
    feed(g, s, finger(SDL_EVENT_FINGER_MOTION, 1, 200, 905));  // ends in the strip
    feed(g, s, finger(SDL_EVENT_FINGER_UP, 1, 5, 905));
    REQUIRE(s.got.size() == 3);
    CHECK(s.got[1].type == SDL_EVENT_FINGER_MOTION);
}

TEST_CASE("SystemEdgeGuard: a second finger in the game area is unaffected by a held edge touch") {
    auto g = pixelGuard();
    Sink s;
    feed(g, s, finger(SDL_EVENT_FINGER_DOWN, 1, 200, 905));
    feed(g, s, finger(SDL_EVENT_FINGER_DOWN, 2, 200, 400));
    feed(g, s, finger(SDL_EVENT_FINGER_MOTION, 2, 220, 380));
    feed(g, s, finger(SDL_EVENT_FINGER_MOTION, 1, 200, 600));
    feed(g, s, finger(SDL_EVENT_FINGER_UP, 2, 220, 380));
    feed(g, s, finger(SDL_EVENT_FINGER_UP, 1, 200, 600));
    REQUIRE(s.got.size() == 3);
    for (const auto& e : s.got) CHECK(e.tfinger.fingerID == 2);
}

TEST_CASE("SystemEdgeGuard: touch-synthesised mouse is held with its finger") {
    auto g = pixelGuard();
    Sink s;
    feed(g, s, finger(SDL_EVENT_FINGER_DOWN, 1, 200, 905));
    SDL_Event m{};
    m.type = SDL_EVENT_MOUSE_MOTION;
    m.motion.which = SDL_TOUCH_MOUSEID;
    feed(g, s, m);
    CHECK(s.got.empty());
    m.motion.which = 1;  // a real mouse
    feed(g, s, m);
    CHECK(s.got.size() == 1);
}

TEST_CASE("SystemEdgeGuard: no zones (desktop) passes everything") {
    SystemEdgeGuard g;
    Sink s;
    feed(g, s, finger(SDL_EVENT_FINGER_DOWN, 1, 0, 914));
    feed(g, s, finger(SDL_EVENT_FINGER_MOTION, 1, 100, 500));
    feed(g, s, finger(SDL_EVENT_FINGER_UP, 1, 100, 500));
    CHECK(s.got.size() == 3);
}
