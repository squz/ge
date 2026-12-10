// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Unit tests for frame pacing to the glass (🎯T224).

#include "doctest.h"

#include "bridge/GlassPace.h"
#include "bridge/StreamPerf.h"

#include <ge/Protocol.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <type_traits>

namespace {

constexpr uint64_t kPingUs = 500'000;

wire::PerfPing pacePing(double displayHz, uint32_t windowUs, int presented, int shed,
                        int arrived) {
    wire::PerfPing p{};
    p.displayMilliHz = static_cast<uint32_t>(displayHz * 1000.0);
    p.paceWindowUs = windowUs;
    p.presented = static_cast<uint16_t>(presented);
    p.shed = static_cast<uint16_t>(shed);
    p.arrived = static_cast<uint16_t>(arrived);
    return p;
}

// A glass that presents at most `capacity` new frames a second on a
// `displayHz` display, fed by a network that delivers at most `linkFps`.
// Runs `seconds` of pings against `pace` from `seat`, starting at `t`.
struct SimGlass {
    double displayHz = 60;
    double capacity = 60;
    double linkFps = 1000;
    // Fractional carries so integer per-ping counts average exactly.
    double arrivedCarry = 0, presentedCarry = 0;

    struct Totals {
        double seconds = 0;
        long arrived = 0, presented = 0, shed = 0;
    };

    Totals run(ge::GlassPace& pace, const void* seat, uint64_t& t, double seconds) {
        Totals tot;
        const int pings = static_cast<int>(seconds * 1e6 / kPingUs);
        for (int i = 0; i < pings; ++i) {
            const double rate = pace.targetFps();
            const double w = kPingUs / 1e6;
            arrivedCarry += std::min(rate, linkFps) * w;
            presentedCarry += std::min({rate, linkFps, capacity, displayHz}) * w;
            const int arrived = static_cast<int>(arrivedCarry);
            const int presented = std::min(arrived, static_cast<int>(presentedCarry));
            arrivedCarry -= arrived;
            presentedCarry -= presented;
            const int shed = arrived - presented;
            t += kPingUs;
            pace.report(seat, t, pacePing(displayHz, kPingUs, presented, shed, arrived));
            tot.arrived += arrived;
            tot.presented += presented;
            tot.shed += shed;
        }
        tot.seconds = pings * (kPingUs / 1e6);
        return tot;
    }
};

} // namespace

TEST_CASE("SP2z v2 layout: pacing fields trail the v1 record") {
    static_assert(std::is_trivially_copyable_v<wire::PerfPing>);
    CHECK(sizeof(wire::PerfPing) == 32);
    CHECK(offsetof(wire::PerfPing, displayMilliHz) == 16);
    CHECK(wire::kPerfPingVersion == 2);

    // A v1 ping (16 bytes) parses with the pacing fields zero.
    wire::PerfPing v1{};
    v1.version = 1;
    v1.playerUs = 42;
    v1.displayMilliHz = 120'000;  // beyond the 16 bytes sent
    wire::PerfPing out{};
    REQUIRE(ge::parsePerfPing(reinterpret_cast<const uint8_t*>(&v1), 16, out));
    CHECK(out.playerUs == 42);
    CHECK(out.displayMilliHz == 0);
    CHECK(out.paceWindowUs == 0);
}

TEST_CASE("GlassPace: 60 fps until a glass reports; v1 pings are ignored") {
    ge::GlassPace pace;
    int seat = 0;
    CHECK(pace.targetFps() == doctest::Approx(60.0));
    wire::PerfPing v1{};
    v1.version = 1;
    CHECK_FALSE(pace.report(&seat, 1'000'000, v1));
    // v2 without a pacing window (paceWindowUs == 0) is no report either.
    CHECK_FALSE(pace.report(&seat, 1'000'000, pacePing(120, 0, 0, 0, 0)));
    CHECK(pace.targetFps() == doctest::Approx(60.0));
    CHECK(pace.targetMilliHz() == 60'000u);
}

TEST_CASE("GlassPace: a glass that sheds is sent what it presents (the 2026-12-07 Fold)") {
    // 120 Hz display, but the glass presents at most 74 frames a second.
    ge::GlassPace pace;
    int seat = 0;
    uint64_t t = 10'000'000;
    SimGlass glass{.displayHz = 120, .capacity = 74};
    glass.run(pace, &seat, t, 60);  // settle
    const auto steady = glass.run(pace, &seat, t, 120);
    const double presentedFps = steady.presented / steady.seconds;
    const double shedFps = steady.shed / steady.seconds;
    MESSAGE("rate ", pace.targetFps(), " presented ", presentedFps, " shed/s ", shedFps);
    CHECK(pace.targetFps() >= 72.0);
    CHECK(pace.targetFps() <= 80.0);
    CHECK(presentedFps >= 72.0);  // no drop in presented fps vs the 74 it can do
    CHECK(shedFps < 1.0);         // shed near zero in steady state
    // vs ~100 sent before: arrivals now track presents.
    CHECK(double(steady.arrived) / steady.seconds < 76.0);
}

TEST_CASE("GlassPace: a glass that keeps up rises to its display refresh") {
    ge::GlassPace pace;
    int seat = 0;
    uint64_t t = 0;
    SimGlass glass{.displayHz = 120, .capacity = 1000};
    glass.run(pace, &seat, t, 30);
    CHECK(pace.targetFps() == doctest::Approx(120.0));
    const auto steady = glass.run(pace, &seat, t, 30);
    CHECK(steady.shed == 0);
    CHECK(steady.presented / steady.seconds >= 119.0);
}

TEST_CASE("GlassPace: a 60 Hz glass stays at 60, never above") {
    ge::GlassPace pace;
    int seat = 0;
    uint64_t t = 0;
    SimGlass glass{.displayHz = 60, .capacity = 1000};
    glass.run(pace, &seat, t, 60);
    CHECK(pace.targetFps() == doctest::Approx(60.0));
}

TEST_CASE("GlassPace: the display refresh caps the rate, and the config caps that") {
    ge::GlassPace::Config cfg;
    cfg.maxFps = 90;
    ge::GlassPace pace(cfg);
    int seat = 0;
    uint64_t t = 0;
    SimGlass glass{.displayHz = 144, .capacity = 1000};
    glass.run(pace, &seat, t, 60);
    CHECK(pace.targetFps() == doctest::Approx(90.0));
    // A glass with a 50 Hz display is cut to 50 on its first evaluation.
    ge::GlassPace slow;
    SimGlass pal{.displayHz = 50, .capacity = 1000};
    pal.run(slow, &seat, t, 2);
    CHECK(slow.targetFps() == doctest::Approx(50.0));
}

TEST_CASE("GlassPace: a network-starved glass does not lower the rate") {
    // Only 40 frames/s get through; the glass presents all of them, sheds none.
    ge::GlassPace pace;
    int seat = 0;
    uint64_t t = 0;
    SimGlass glass{.displayHz = 120, .capacity = 1000, .linkFps = 40};
    glass.run(pace, &seat, t, 30);
    CHECK(pace.targetFps() == doctest::Approx(60.0));
}

TEST_CASE("GlassPace: one stalled window (a texture upload) does not cut the rate") {
    ge::GlassPace pace;
    int seat = 0;
    uint64_t t = 0;
    // Two pings = one evaluation window of heavy shedding, then normal.
    pace.report(&seat, t += kPingUs, pacePing(60, kPingUs, 2, 28, 30));
    pace.report(&seat, t += kPingUs, pacePing(60, kPingUs, 1, 29, 30));
    for (int i = 0; i < 20; ++i)
        pace.report(&seat, t += kPingUs, pacePing(60, kPingUs, 30, 0, 30));
    CHECK(pace.targetFps() == doctest::Approx(60.0));
}

TEST_CASE("GlassPace: a sustained cut never goes below half the rate in one step, nor below min") {
    ge::GlassPace pace;
    int seat = 0;
    uint64_t t = 0;
    // The glass presents nothing for two windows (four pings).
    for (int i = 0; i < 4; ++i)
        pace.report(&seat, t += kPingUs, pacePing(60, kPingUs, 0, 30, 30));
    CHECK(pace.targetFps() == doctest::Approx(30.0));
    for (int i = 0; i < 40; ++i)
        pace.report(&seat, t += kPingUs, pacePing(60, kPingUs, 0, 15, 15));
    CHECK(pace.targetFps() == doctest::Approx(pace.config().minFps));
}

TEST_CASE("GlassPace: per session, the rate is the highest seat's, and follows a seat leaving") {
    ge::GlassPace pace;
    int fast = 0, slow = 0;
    uint64_t t = 0;
    SimGlass a{.displayHz = 120, .capacity = 1000};
    SimGlass b{.displayHz = 60, .capacity = 1000};
    uint64_t ta = t, tb = t;
    for (int i = 0; i < 60; ++i) {
        a.run(pace, &fast, ta, 0.5);
        b.run(pace, &slow, tb, 0.5);
    }
    CHECK(pace.targetFps() == doctest::Approx(120.0));
    CHECK(pace.forget(&fast));
    CHECK(pace.targetFps() <= 60.0);
    pace.forget(&slow);
    CHECK(pace.targetFps() == doctest::Approx(60.0));
}

TEST_CASE("GlassPace: two sessions with different glasses each get their own rate") {
    // 🎯T163: each glass gets its own session (its own GlassPace).
    ge::GlassPace fold, tablet;
    int s1 = 0, s2 = 0;
    uint64_t t1 = 0, t2 = 0;
    SimGlass foldGlass{.displayHz = 120, .capacity = 74};
    SimGlass tabletGlass{.displayHz = 60, .capacity = 1000};
    foldGlass.run(fold, &s1, t1, 90);
    tabletGlass.run(tablet, &s2, t2, 90);
    CHECK(fold.targetFps() >= 72.0);
    CHECK(fold.targetFps() <= 80.0);
    CHECK(tablet.targetFps() == doctest::Approx(60.0));
}

TEST_CASE("GlassPace: GE_STREAM_PACE=0 keeps the fixed 60 fps") {
    ge::GlassPace::Config cfg;
    cfg.enabled = false;
    ge::GlassPace pace(cfg);
    int seat = 0;
    uint64_t t = 0;
    SimGlass glass{.displayHz = 120, .capacity = 30};
    glass.run(pace, &seat, t, 30);
    CHECK(pace.targetFps() == doctest::Approx(60.0));
}
