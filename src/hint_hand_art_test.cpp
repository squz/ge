// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Hermetic check for where ge's hint hand is drawn (🎯T230; from yourworld2
// 🎯T115): the
// fingertip pad sits on the pointer whatever the press and swing, and the
// wrist trails the fingertip.

#include <doctest.h>

#include "hint_hand_art.h"

#include <cmath>

using float2 = ge::la::float2;
using ge::hint::art::kTipFrac;
using ge::hint::art::kWristFrac;
using ge::hint::art::pointOf;
using ge::hint::art::pose;

TEST_CASE("hint hand art: the fingertip pad is on the pointer at any press and swing") {
    const float2 rest = {300.f, 400.f};
    for (float2 tip : {float2{300.f, 400.f}, float2{360.f, 380.f}, float2{240.f, 410.f},
                       float2{900.f, 100.f}}) {
        for (float press : {0.f, 0.4f, 1.f}) {
            auto p = pose(tip, rest, press, 100.f);
            float2 at = pointOf(p, kTipFrac);
            CHECK(at.x == doctest::Approx(tip.x).epsilon(1e-4));
            CHECK(at.y == doctest::Approx(tip.y).epsilon(1e-4));
        }
    }
}

TEST_CASE("hint hand art: at rest it is the drawing unturned, at its aspect") {
    auto p = pose({300.f, 400.f}, {300.f, 400.f}, 1.f, 100.f);
    CHECK(p.angle == 0.f);
    CHECK(p.rect.h == doctest::Approx(100.f));
    CHECK(p.rect.w == doctest::Approx(100.f * 150.f / 205.f));
    // The fingertip is in the upper left of the box, the wrist lower right.
    CHECK(p.rect.x < 300.f);
    CHECK(p.rect.y < 400.f);
}

TEST_CASE("hint hand art: the wrist follows half of the fingertip's sideways travel") {
    const float2 rest = {300.f, 400.f};
    float2 wristRest = pointOf(pose(rest, rest, 1.f, 100.f), kWristFrac);
    for (float dx : {20.f, -20.f}) {
        auto p = pose({rest.x + dx, rest.y}, rest, 1.f, 100.f);
        float2 wrist = pointOf(p, kWristFrac);
        // Half, less the little that the turn lifts the wrist sideways.
        CHECK(wrist.x - wristRest.x == doctest::Approx(0.5f * dx).epsilon(0.15));
        // Moving right turns the hand clockwise: the finger leads.
        CHECK((p.angle > 0.f) == (dx > 0.f));
    }
}

TEST_CASE("hint hand art: the swing is capped and a lifted hand is larger") {
    auto far = pose({2000.f, 400.f}, {300.f, 400.f}, 1.f, 100.f);
    CHECK(far.angle == doctest::Approx(ge::hint::art::kMaxSwingRad));
    auto down = pose({300.f, 400.f}, {300.f, 400.f}, 1.f, 100.f);
    auto up   = pose({300.f, 400.f}, {300.f, 400.f}, 0.f, 100.f);
    CHECK(up.rect.h == doctest::Approx(down.rect.h * (1.f + ge::hint::art::kHoverGrow)));
}
