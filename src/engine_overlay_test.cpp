// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// The engine's private layer: the screenshot flash and the microphone's dot.

#ifndef NDEBUG

#include "engine_overlay.h"

#include <doctest.h>

using ge::Rect;
using ge::commentary::Mark;
using ge::commentary::Status;
using MicDot = ge::SessionHostConfig::MicDot;

TEST_CASE("engine overlay: a screenshot's flash starts white, only fades, and is gone within ten frames") {
    ge::detail::ScreenshotFlash f;
    CHECK_FALSE(f.pending());
    CHECK(f.level() == 0.f);
    f.begin(1000);
    CHECK(f.level() == 1.f);
    CHECK(f.level() == 1.f);  // a frame that never reached the screen is drawn again
    float last = 2.f;
    int white = 0;
    while (f.pending()) {
        const float a = f.level();
        f.shown();
        CHECK(a < last);
        if (white == 0) CHECK(a == 1.f);
        last = a;
        if (a > 0.f) ++white;
        REQUIRE(white <= 10);
    }
    CHECK(white == 10);
    CHECK(last == 0.f);  // a clean frame was asked for, for a game that draws on demand
    CHECK(f.level() == 0.f);
}

TEST_CASE("engine overlay: screenshots in a burst never flash more than three times a second") {
    ge::detail::ScreenshotFlash f;
    int begun = 0;
    for (std::uint64_t ms = 0; ms < 1000; ms += 16) {
        f.begin(ms);  // one every frame
        if (f.level() == 1.f) ++begun;
        f.shown();
    }
    CHECK(begun == 2);
    // One asked for a while later has its own.
    while (f.pending()) f.shown();
    f.begin(5000);
    CHECK(f.level() == 1.f);
}

TEST_CASE("engine overlay: the dot follows the microphone, and its word goes after a moment") {
    namespace c = ge::commentary;
    CHECK(c::dotLook({Mark::None, "", 0.f}).diameterPt == 0.f);
    const auto quiet = c::dotLook({Mark::Listening, "", 1.f}), talk = c::dotLook({Mark::Sending, "", 1.f});
    CHECK(quiet.word);
    CHECK_FALSE(c::dotLook({Mark::Listening, "", 3.f}).word);
    CHECK(talk.diameterPt > quiet.diameterPt);
    CHECK(talk.color.w > quiet.color.w);
    CHECK(c::dotLook({Mark::Held, "reading aloud", 0.f}).ring);
    // Notes heard and commands not: neither the plain red dot nor the amber
    // one of a closed microphone, and the word is there whenever one speaks.
    const Status off{Mark::Listening, "", 60.f, "no recogniser"}, offTalk{Mark::Sending, "", 60.f, "no recogniser"};
    CHECK(c::dotLook(off).ring);
    CHECK_FALSE(c::dotLook(off).word);
    CHECK(c::dotLook(offTalk).ring);
    CHECK(c::dotLook(offTalk).word);
    CHECK(c::dotLook(offTalk).diameterPt == talk.diameterPt);
    CHECK(c::dotLook({Mark::Listening, "", 3.f, "no recogniser"}).word);
    CHECK(c::dotWord(offTalk) == "VOICE COMMANDS OFF: no recogniser");
    CHECK(c::dotWord({Mark::Sending, "", 0.f}) == "");
    CHECK(c::dotWord({Mark::NotHeard, "budget spent", 0.f}) == "NOT HEARD: budget spent");
    CHECK(c::dotLook({Mark::NotHeard, "budget spent", 60.f}).diameterPt > 0.f);
    CHECK(c::dotLook({Mark::NotHeard, "device not set up", 1.f}).word);
    CHECK(c::dotLook({Mark::NotHeard, "device not set up", 5.f}).diameterPt == 0.f);
}

TEST_CASE("engine overlay: the dot and its word stay in the safe area at every corner") {
    namespace c = ge::commentary;
    using Corner = MicDot::Corner;
    const auto inside = [](const Rect& r, const Rect& in) {
        return r.x >= in.x - 0.01f && r.y >= in.y - 0.01f && r.x + r.w <= in.x + in.w + 0.01f &&
               r.y + r.h <= in.y + in.h + 0.01f;
    };
    for (const Rect safe : {Rect{40, 0, 800, 360}, Rect{0, 50, 360, 700}, Rect{0, 0, 160, 120}})
        for (const Corner corner : {Corner::TopLeft, Corner::TopRight, Corner::BottomLeft, Corner::BottomRight})
            for (const float inset : {-50.f, 0.f, 14.f, 80.f, 121.f, 5000.f}) {
                // 710: the longest reason there can be.
                for (const float width : {330.f, 710.f}) {
                    const auto p = c::placeDot({corner, inset, inset}, safe, 13.f, {width, 16.f}, 4.f);
                    CHECK(inside({p.center.x - 7.5f, p.center.y - 7.5f, 15.f, 15.f}, safe));
                    CHECK(inside(p.word, safe));
                    const bool apart = p.word.x >= p.center.x + 6.5f || p.word.x + p.word.w <= p.center.x - 6.5f;
                    CHECK(apart);
                }
            }
    const auto p = c::placeDot({Corner::TopRight, 38.f, 78.f}, {40, 0, 800, 360}, 9.f, {0.f, 0.f}, 4.f);
    CHECK(p.center.x == doctest::Approx(802.f));
    CHECK(p.center.y == doctest::Approx(78.f));
    CHECK(p.word.w == 0.f);
}

#endif
