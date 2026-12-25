// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T44 One press, one answer: the queue between Android's UI thread and the
// game thread. What Android itself delivers is checked on a device by
// tools/back-cell.py.

#include <doctest.h>

#include <SDL3/SDL.h>

#include <atomic>
#include <functional>
#include <thread>
#include <vector>

#include "render/BackPresses.h"
#include "render/LifecycleInject.h"

using ge::detail::BackPresses;
using ge::detail::drainBackPresses;
using Answer = BackPresses::Answer;

TEST_CASE("Back while the game starts is ignored, not a reason to leave") {
    BackPresses b;
    CHECK(b.press() == Answer::Ignored);
    b.open(true);
    CHECK(b.take() == 0);  // and does not surface later as a stray press
}

TEST_CASE("Back in a game without a handler is the activity's to answer") {
    BackPresses b;
    b.open(false);
    CHECK(b.press() == Answer::Unclaimed);
    CHECK(b.take() == 0);
}

TEST_CASE("Every press reaches the handler once") {
    BackPresses b;
    b.open(true);
    for (int i = 0; i < 3; ++i) CHECK(b.press() == Answer::Queued);
    int handled = 0, left = 0;
    const std::function<bool()> handler = [&] { ++handled; return true; };
    CHECK(drainBackPresses(b, handler, [&] { ++left; }));
    CHECK(handled == 3);
    CHECK(left == 0);
    CHECK_FALSE(drainBackPresses(b, handler, [&] { ++left; }));
    CHECK(handled == 3);
}

TEST_CASE("A handler that returns false leaves the game once") {
    BackPresses b;
    b.open(true);
    for (int i = 0; i < 4; ++i) b.press();
    int depth = 2, left = 0;  // two screens to step back through, then out
    const std::function<bool()> handler = [&] { return depth > 0 ? (--depth, true) : false; };
    CHECK(drainBackPresses(b, handler, [&] { ++left; }));
    CHECK(depth == 0);
    CHECK(left == 1);
    CHECK(b.take() == 0);
}

TEST_CASE("Back during shutdown is ignored and never reaches the next session") {
    BackPresses b;
    b.open(true);
    b.press();
    b.close();
    CHECK(b.press() == Answer::Ignored);
    b.open(true);
    CHECK(b.take() == 0);
}

TEST_CASE("A viewer's Back needs no answer and no handler") {
    BackPresses b;
    b.open(false);
    b.inject();
    int left = 0;
    CHECK_FALSE(drainBackPresses(b, std::function<bool()>{}, [&] { ++left; }));
    CHECK(left == 0);
    CHECK(b.take() == 0);
}

TEST_CASE("Presses from another thread are all counted") {
    BackPresses b;
    b.open(true);
    std::atomic<bool> done{false};
    std::thread ui([&] {
        for (int i = 0; i < 10000; ++i) b.press();
        done = true;
    });
    int seen = 0;
    while (!done) seen += b.take();  // a lost press must fail, not spin here
    ui.join();
    CHECK(seen + b.take() == 10000);
}

TEST_CASE("Back wakes an idle run loop") {
    // A render-on-demand game blocks in SDL_WaitEventTimeout; without this
    // event its menu answers Back up to 250 ms late.
    REQUIRE(SDL_InitSubSystem(SDL_INIT_EVENTS));
    SDL_FlushEvent(SDL_EVENT_USER);
    ge::detail::injectBackPressed();
    SDL_Event e;
    REQUIRE(SDL_PeepEvents(&e, 1, SDL_GETEVENT, SDL_EVENT_USER, SDL_EVENT_USER) == 1);
    CHECK(e.user.code == ge::Context::kRedrawEventCode);
    SDL_QuitSubSystem(SDL_INIT_EVENTS);
}
