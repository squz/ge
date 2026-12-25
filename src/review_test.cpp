// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Review mode's device half (src/review.cpp): what the conductor's two
// methods do, what the `review` slice reports, and which touches the pill
// takes. Speech and the clock are stand-ins: nothing is spoken.

#include "appchannel_internal.h"

#include <doctest.h>

#include <SDL3/SDL_events.h>

#ifndef NDEBUG

namespace {

using namespace ge::appchannel::detail;
using nlohmann::json;

struct Rig {
    std::uint64_t clock = 1000;
    std::uint64_t said = 0;
    int stops = 0;
    std::string lastText;
    ge::tts::Status status;

    Rig() {
        reviewSetHooksForTest(
            [this](const std::string& t) {
                lastText = t;
                status = {ge::tts::Phase::Pending, ++said, {}, status.volumeZero};
                return said;
            },
            [this] { ++stops; status.phase = ge::tts::Phase::Stopped; },
            [this] { return status; }, [this] { return clock; });
    }
    ~Rig() { reviewSetHooksForTest({}, {}, {}, {}); }

    json call(const char* method, json params) { return reviewCallForTest(method, params); }

    // A layout with the pill at (10,100) 120x30 and five 60x40 buttons under it.
    void layout() {
        ge::Rect buttons[5];
        for (int i = 0; i < 5; ++i) buttons[i] = {10.f + 60.f * i, 140.f, 60.f, 40.f};
        reviewLayoutForTest({400.f, 800.f}, {10.f, 100.f, 120.f, 30.f}, buttons);
    }

    bool finger(std::uint32_t type, float x, float y, SDL_FingerID id = 7) {
        SDL_Event e{};
        e.type = type;
        e.tfinger.fingerID = id;
        e.tfinger.x = x / 400.f;
        e.tfinger.y = y / 800.f;
        return reviewEvent(e);
    }
    bool tap(float x, float y) {
        const bool down = finger(SDL_EVENT_FINGER_DOWN, x, y);
        const bool up = finger(SDL_EVENT_FINGER_UP, x, y);
        return down && up;
    }
};

}  // namespace

TEST_CASE("review: no run, no pill, and the game keeps every touch") {
    Rig rig;
    rig.layout();
    CHECK(rig.call("review_state", {{"run", 0}})["run"] == 0);
    CHECK_FALSE(rig.tap(20, 110));
    CHECK(rig.call("review_state", {{"run", 0}})["tap_count"] == 0);
}

TEST_CASE("review: a tap on the idle pill is reported as begin and nothing is spoken") {
    Rig rig;
    const json s = rig.call("review_state", {{"run", 3}, {"pill", "Review · Fold · 96 steps"}, {"active", false}});
    CHECK(s["run"] == 3);
    CHECK(s["active"] == false);
    CHECK(s["pill"] == "Review · Fold · 96 steps");
    CHECK(s["boot"].get<std::string>().size() > 0);
    rig.layout();
    CHECK(rig.tap(20, 110));
    const json after = rig.call("review_state", {{"run", 3}, {"pill", "Review · Fold · 96 steps"}, {"active", false}});
    REQUIRE(after["taps"].size() == 1);
    CHECK(after["taps"][0]["button"] == "begin");
    CHECK(after["taps"][0]["n"] == 1);
    CHECK(rig.said == 0);
}

TEST_CASE("review: a step is spoken and captioned, and the caption goes four seconds after the speech") {
    Rig rig;
    rig.call("review_state", {{"run", 3}, {"pill", "Review"}, {"active", false}});
    json s = rig.call("review_step", {{"run", 3}, {"seq", 5}, {"pill", "1/96"}, {"say", "Step 1. Tap the gear."},
                                      {"caption", "Step 1. Tap the gear. (T110)"}});
    CHECK(rig.lastText == "Step 1. Tap the gear.");
    CHECK(s["active"] == true);
    CHECK(s["seq"] == 5);
    CHECK(s["speech"] == "pending");
    CHECK(s["caption"] == true);

    ge::Context ctx(400, 800, ge::DeviceClass::Phone, "");
    rig.status.phase = ge::tts::Phase::Speaking;
    reviewTick(ctx);
    CHECK(rig.call("review_state", {{"run", 3}, {"pill", "1/96"}, {"active", true}})["speech"] == "speaking");

    rig.status.phase = ge::tts::Phase::Finished;
    rig.clock += 2000;
    reviewTick(ctx);
    s = rig.call("review_state", {{"run", 3}, {"pill", "1/96"}, {"active", true}});
    CHECK(s["speech"] == "finished");
    CHECK(s["caption"] == true);
    rig.clock += 3999;
    CHECK(rig.call("review_state", {{"run", 3}, {"pill", "1/96"}, {"active", true}})["caption"] == true);
    rig.clock += 2;
    CHECK(rig.call("review_state", {{"run", 3}, {"pill", "1/96"}, {"active", true}})["caption"] == false);
}

TEST_CASE("review: with the volume at zero the caption stays and the pill says so") {
    Rig rig;
    rig.status.volumeZero = true;
    rig.call("review_step", {{"run", 3}, {"seq", 1}, {"pill", "1/96"}, {"say", "Step 1."}, {"caption", "Step 1."}});
    ge::Context ctx(400, 800, ge::DeviceClass::Phone, "");
    rig.status.phase = ge::tts::Phase::Finished;
    reviewTick(ctx);
    rig.clock += 60000;
    reviewTick(ctx);
    rig.layout();
    CHECK_FALSE(rig.tap(300, 500));  // a touch of the game does not clear it either
    const json s = reviewCallForTest("review_state", {{"run", 3}, {"pill", "1/96"}, {"active", true}});
    CHECK(s["volume_zero"] == true);
    CHECK(s["caption"] == true);
    CHECK(s["pill"] == "1/96 · Volume is off");
}

TEST_CASE("review: a device that cannot speak says No voice and keeps the caption") {
    Rig rig;
    rig.call("review_step", {{"run", 3}, {"seq", 1}, {"pill", "1/96"}, {"say", "Step 1."}, {"caption", "Step 1."}});
    ge::Context ctx(400, 800, ge::DeviceClass::Phone, "");
    rig.status.phase = ge::tts::Phase::Failed;
    rig.status.error = "no English voice";
    reviewTick(ctx);
    rig.clock += 60000;
    reviewTick(ctx);
    const json s = rig.call("review_state", {{"run", 3}, {"pill", "1/96"}, {"active", true}});
    CHECK(s["speech"] == "failed");
    CHECK(s["speech_error"] == "no English voice");
    CHECK(s["caption"] == true);
    CHECK(s["pill"] == "1/96 · No voice");
}

TEST_CASE("review: the pill opens to its buttons, each is reported once, and it stops the speech") {
    Rig rig;
    rig.call("review_step", {{"run", 3}, {"seq", 9}, {"pill", "4/96"}, {"say", "Step 4."}, {"caption", "Step 4."}});
    rig.layout();
    CHECK(rig.tap(20, 110));  // the pill: opens, and cuts the speech short
    CHECK(rig.stops == 1);
    json s = rig.call("review_state", {{"run", 3}, {"pill", "4/96"}, {"active", true}});
    CHECK(s["open"] == true);
    CHECK(s["tap_count"] == 0);
    const char* names[] = {"back", "repeat", "next", "skip", "end"};
    for (int i = 0; i < 5; ++i) CHECK(rig.tap(40.f + 60.f * i, 160));
    s = rig.call("review_state", {{"run", 3}, {"pill", "4/96"}, {"active", true}});
    REQUIRE(s["taps"].size() == 5);
    for (int i = 0; i < 5; ++i) {
        CHECK(s["taps"][i]["button"] == names[i]);
        CHECK(s["taps"][i]["n"] == i + 1);
        CHECK(s["taps"][i]["seq"] == 9);
    }
    // A finger that slides off a button fires nothing.
    CHECK(rig.finger(SDL_EVENT_FINGER_DOWN, 40, 160));
    CHECK(rig.finger(SDL_EVENT_FINGER_UP, 300, 600));
    CHECK(rig.call("review_state", {{"run", 3}, {"pill", "4/96"}, {"active", true}})["tap_count"] == 5);
}

TEST_CASE("review: the opened pill closes by itself after four seconds") {
    Rig rig;
    rig.call("review_step", {{"run", 3}, {"seq", 1}, {"pill", "1/96"}, {"say", ""}, {"caption", "Step 1."}});
    rig.layout();
    rig.tap(20, 110);
    ge::Context ctx(400, 800, ge::DeviceClass::Phone, "");
    rig.clock += 3999;
    reviewTick(ctx);
    CHECK(rig.call("review_state", {{"run", 3}, {"pill", "1/96"}, {"active", true}})["open"] == true);
    rig.clock += 2;
    reviewTick(ctx);
    CHECK(rig.call("review_state", {{"run", 3}, {"pill", "1/96"}, {"active", true}})["open"] == false);
}

TEST_CASE("review: dragging the pill moves it and reports no tap") {
    Rig rig;
    rig.call("review_state", {{"run", 3}, {"pill", "Review"}, {"active", false}});
    rig.layout();
    CHECK(rig.finger(SDL_EVENT_FINGER_DOWN, 20, 110));
    CHECK(rig.finger(SDL_EVENT_FINGER_MOTION, 80, 300));
    CHECK(rig.finger(SDL_EVENT_FINGER_UP, 80, 300));
    CHECK(rig.call("review_state", {{"run", 3}, {"pill", "Review"}, {"active", false}})["tap_count"] == 0);
}

TEST_CASE("review: a conductor that stops asking is named on the pill, and its taps are not kept") {
    Rig rig;
    rig.call("review_state", {{"run", 3}, {"pill", "Review"}, {"active", false}});
    rig.layout();
    rig.clock += 3001;
    CHECK(rig.tap(20, 110));  // still the pill's touch, never the game's
    const json s = rig.call("review_state", {{"run", 3}, {"pill", "Review"}, {"active", false}});
    CHECK(s["tap_count"] == 0);
}

TEST_CASE("review: ending the run clears the pill and stops the speech") {
    Rig rig;
    rig.call("review_step", {{"run", 3}, {"seq", 1}, {"pill", "1/96"}, {"say", "Step 1."}, {"caption", "Step 1."}});
    const json s = rig.call("review_state", {{"run", 0}});
    CHECK(rig.stops == 1);
    CHECK(s["run"] == 0);
    CHECK(s["active"] == false);
    CHECK(s["caption"] == false);
}

TEST_CASE("review: where the caption was is forgotten with the caption") {
    Rig rig;
    rig.call("review_step", {{"run", 3}, {"seq", 1}, {"pill", "1/96"}, {"say", "Step 1."}, {"caption", "Step 1."}});
    ge::appchannel::detail::reviewLayoutForTest({400, 800}, {10, 100, 60, 30}, nullptr, {20, 700, 360, 60});
    CHECK(ge::appchannel::detail::reviewCaptionTop() == 700.f);
    // The run ends, and nothing draws the review any more.
    rig.call("review_state", {{"run", 0}});
    CHECK(ge::appchannel::detail::reviewCaptionTop() == 0.f);
}

#endif
