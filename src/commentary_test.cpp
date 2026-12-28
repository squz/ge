// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// The commentary microphone as the owner holds it: when it opens, what closes
// it, and the mute that outlives the app. The detectors are tested in
// commentary_detect_test.cpp; who may ask for it, in peer_proof_test.cpp and
// appchannel_dialin_test.cpp.
//
// No test here opens a real device: the listen is a "feed", or SDL's dummy
// audio driver.

#include <ge/appchannel.h>
#include <ge/commentary.h>
#include <ge/hint_input.h>

#include "appchannel_internal.h"
#include "commentary_mark.h"
#include "commentary_testing.h"
#include "TouchSource.h"

#include <SDL3/SDL.h>
#include <doctest.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <string>
#include <thread>
#include <vector>

#include <unistd.h>  // mkdtemp

#ifndef NDEBUG

namespace fs = std::filesystem;
namespace d = ge::appchannel::detail;
using ge::commentary::Mark;
using nlohmann::json;

namespace {

// One run of the app after another, over one data directory.
struct Phone {
    fs::path dir;
    std::vector<std::pair<std::string, json>> pushed;

    Phone() {
        std::string t = (fs::temp_directory_path() / "ge-commentary-XXXXXX").string();
        REQUIRE(::mkdtemp(t.data()) != nullptr);
        dir = t;
        ge::commentary::testing::useEars({[](std::string&) { return true; },
                                          [](int, const std::vector<std::string>&) { return true; },
                                          [](int, const std::int16_t*, std::size_t) {}, [](int) {}, [](int) {}});
        d::setPushHookForTest([this](const std::string& m, const json& p) { pushed.emplace_back(m, p); });
        launch();
    }
    ~Phone() {
        d::commentaryResetForTest();
        d::commentarySetPeerForTest({});
        d::setPushHookForTest({});
        ge::commentary::testing::useEars({});
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    // A new process: memory gone, data directory kept.
    void launch(d::VoicePeer peer = d::VoicePeer::Owner) {
        d::commentaryResetForTest();
        d::commentarySetPeerForTest([peer] { return peer; });
        pushed.clear();
        d::commentaryUseStore(dir.string() + "/");
        frame();
    }
    void frame() { d::commentaryFrame([](const std::string&) { return json(nullptr); }); }
    json call(const char* m, const json& p = json::object()) { return d::invokeMethodForTest(m, p); }
    json status() { return call("commentary_status"); }
    void lease(int ttlMs = 3000) {
        call("commentary_heard", {{"ready", true}, {"ttl_ms", ttlMs}});
        frame();  // asks whether there is a recogniser
        ge::commentary::testing::settled();
        frame();  // and opens
    }
    void feed() { call("commentary_set", {{"on", true}, {"source", "feed"}}); }
    // The events the game sees of `e`.
    std::vector<SDL_Event> touch(Uint32 type, int finger, float x, Uint64 ms, SDL_TouchID source = 7) {
        SDL_Event e{};
        e.type = type;
        e.tfinger.windowID = 1;
        e.tfinger.touchID = source;
        e.tfinger.fingerID = SDL_FingerID(finger);
        e.tfinger.x = x;
        e.tfinger.y = 0.5f;
        e.tfinger.timestamp = SDL_MS_TO_NS(ms);
        std::vector<SDL_Event> game;
        const auto toGame = [&](const SDL_Event& g) { game.push_back(g); };
        if (!d::commentaryEvent(e, toGame)) toGame(e);
        return game;
    }
    void press(Uint64 at, Uint64 heldMs, SDL_TouchID source = 7) {
        for (int f = 1; f <= 3; ++f) touch(SDL_EVENT_FINGER_DOWN, f, 0.1f * float(f), at + Uint64(f), source);
        for (int f = 1; f <= 3; ++f) touch(SDL_EVENT_FINGER_UP, f, 0.1f * float(f), at + heldMs + Uint64(f), source);
    }
};

} // namespace

TEST_CASE("commentary: the microphone opens whatever the device's recogniser says, or does not say") {
    namespace t = ge::commentary::testing;
    const auto ears = [](std::function<bool(std::string&)> available) {
        t::useEars({std::move(available), [](int, const std::vector<std::string>&) { return true; },
                    [](int, const std::int16_t*, std::size_t) {}, [](int) {}, [](int) {}});
    };
    Phone p;
    p.feed();
#if !defined(__ANDROID__)
    t::useEars({});  // this platform's own: it has none
    p.lease();
    CHECK(p.status()["mic"] == "listening");
    CHECK(p.status()["mark"] == "listening");
    CHECK(ge::commentary::status().commandsOff != "");
#endif
    // One that never answers holds the microphone up for a moment only.
    p.launch();
    std::atomic<bool> answer{false};
    ears([&](std::string&) { while (!answer) SDL_Delay(1); return true; });
    p.feed();
    p.call("commentary_heard", {{"ready", true}, {"ttl_ms", 10000}});
    p.frame();
    CHECK(p.status()["mic"] == "off");
    CHECK(p.status()["mark"] != "listening");
    for (int i = 0; i < 300 && p.status()["mic"] != "listening"; ++i) {
        p.frame();
        SDL_Delay(10);
    }
    CHECK(p.status()["mic"] == "listening");
    p.frame();
    CHECK(ge::commentary::status().commandsOff == "speech recogniser not answering");
    // And commands come on when it does.
    answer = true;
    t::settled();
    p.frame();
    CHECK(ge::commentary::status().commandsOff == "");
    CHECK(p.status()["mic"] == "listening");
}

TEST_CASE("commentary: backgrounding releases capture while the old availability probe is blocked") {
    namespace t = ge::commentary::testing;
    SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
    REQUIRE(SDL_InitSubSystem(SDL_INIT_AUDIO));
    REQUIRE(std::string(SDL_GetCurrentAudioDriver()) == "dummy");
    {
        Phone p;
        std::promise<void> probing, reply;
        auto entered = probing.get_future();
        auto ready = reply.get_future().share();
        t::useEars({[&](std::string& why) {
            probing.set_value();
            ready.wait();
            why = "old probe";
            return false;
        }, {}, {}, {}, {}});
        p.call("commentary_heard", {{"ready", true}, {"ttl_ms", 10000}});
        p.frame();
        CHECK(entered.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
        // Let the one-second availability deadline pass while capture starts.
        for (int i = 0; i < 300 && !ge::commentary::listening(); ++i) {
            p.frame();
            SDL_Delay(10);
        }
        CHECK(ge::commentary::listening());
        d::commentaryBackground(true);
        CHECK_FALSE(ge::commentary::listening());
        CHECK(t::captureReleased(250));
        ge::commentary::toast("", 0.f);
        reply.set_value();
        CHECK(t::settled());
        CHECK(p.status()["commands"]["available"].is_null());
        CHECK(d::commentaryToast().empty());
    }
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    SDL_ResetHint(SDL_HINT_AUDIO_DRIVER);
}

TEST_CASE("commentary: the owner's mute survives the app") {
    Phone p;
    p.feed();
    p.lease();
    REQUIRE(p.status()["mic"] == "listening");

    ge::commentary::setMuted(true);
    p.frame();
    CHECK(ge::commentary::status().mark == Mark::Muted);

    // An update reopened the app, or spyder relaunched it: still muted, and a
    // listener's lease opens nothing.
    p.launch();
    CHECK(ge::commentary::muted());
    CHECK(ge::commentary::status().mark == Mark::Muted);
    p.lease();
    CHECK(p.status()["mic"] == "off");
    CHECK_THROWS_AS(p.feed(), ge::appchannel::Error);  // the Mac cannot unmute

    // The owner lifts it, and that is kept too.
    ge::commentary::setMuted(false);
    p.launch();
    CHECK_FALSE(ge::commentary::muted());

    // A mute from the Mac is kept like the owner's own.
    p.call("commentary_set", {{"on", false}});
    p.launch();
    CHECK(ge::commentary::muted());
}

TEST_CASE("commentary: the microphone turned off by voice stays off across launches") {
    Phone p;
    p.feed();
    p.lease();
    REQUIRE(p.status()["mic"] == "listening");
    p.call("commentary_command", {{"say", "microphone off"}});
    p.frame();
    CHECK(p.status()["mic"] == "off");
    p.launch();
    CHECK(ge::commentary::muted());
    // Nothing said over the channel lifts it.
    p.lease();
    CHECK(p.status()["mic"] == "off");
}

TEST_CASE("commentary: closed until it is known whether the owner muted it") {
    Phone p;
    d::commentaryResetForTest();
    d::commentarySetPeerForTest([] { return d::VoicePeer::Owner; });
    p.frame();
    p.feed();
    p.lease();
    CHECK(p.status()["mic"] == "off");
    // Nowhere to keep a mute: it stays closed, and says why.
    d::commentaryUseStore("");
    p.lease();
    CHECK(p.status()["mic"] == "off");
    CHECK(p.status()["reason"] == "nowhere to keep the mute");
    d::commentaryUseStore(p.dir.string() + "/");
    p.lease();
    CHECK(p.status()["mic"] == "listening");
}

TEST_CASE("commentary: a mute that could not be saved says so") {
    Phone p;
    d::commentaryResetForTest();
    d::commentaryUseStore((p.dir / "gone").string() + "/");
    ge::commentary::setMuted(true);
    CHECK(ge::commentary::muted());  // for this run, still
    CHECK(p.status()["error"].get<std::string>().find("could not be saved") != std::string::npos);
}

TEST_CASE("commentary: only the owner's spyder is heard, and the mark says who is there") {
    Phone p;
    CHECK(p.status()["mark"] == "none");  // a moment for the first lease
    p.launch(d::VoicePeer::Unproven);
    CHECK(p.status()["reason"] == "Mac not recognised");
    // Even with a lease somehow in hand, no other peer has the microphone.
    p.call("commentary_heard", {{"ready", true}, {"ttl_ms", 3000}});
    p.frame();
    CHECK(p.status()["mic"] == "off");
    CHECK(p.pushed.empty());  // and is not told the app is here
    p.launch(d::VoicePeer::Local);
    CHECK(p.status()["reason"] == "not on the tailnet");
    p.launch(d::VoicePeer::Launch);
    p.lease();
    CHECK(p.status()["mic"] == "off");
}

TEST_CASE("commentary: a build that cannot be heard says why, never nothing") {
    Phone p;
    // A dev build that came out with no spyder address: no app channel, so
    // nobody will ever hear it. It says so from the first frame, and stays.
    p.launch(d::VoicePeer::None);
    CHECK(p.status()["mark"] == "none");  // a desktop build: nothing to say
    d::commentarySetBuildForTest(true, false, 0);
    p.frame();
    CHECK(p.status()["mark"] == "not_heard");
    CHECK(p.status()["reason"] == "build has no spyder address");
    const auto s = ge::commentary::status();
    CHECK(ge::commentary::dotWord(s) == "NOT HEARD: build has no spyder address");
    CHECK(ge::commentary::dotLook({s.mark, s.reason, 60.f, ""}).diameterPt > 0.f);  // the dot does not go away
    // A build with the address whose spyder has not answered: quiet for a
    // moment, then it says that.
    p.launch(d::VoicePeer::None);
    d::commentarySetBuildForTest(true, true, 3'600'000);
    p.frame();
    CHECK(p.status()["mark"] == "none");
    d::commentarySetBuildForTest(true, true, 0);
    p.frame();
    CHECK(p.status()["reason"] == "spyder not connected");
    // Built without one on purpose and opened by spyder: not the owner's to talk to.
    p.launch(d::VoicePeer::Launch);
    d::commentarySetBuildForTest(true, false, 0);
    p.frame();
    CHECK(p.status()["mark"] == "none");
}

TEST_CASE("commentary: a mute does not hide that the build has no address") {
    Phone p;
    p.call("commentary_set", {{"on", false}});
    REQUIRE(p.status()["mark"] == "muted");
    // The mute is kept; the next build of the app came out with no address,
    // where the three fingers that would unmute do nothing.
    p.launch(d::VoicePeer::None);
    d::commentarySetBuildForTest(true, false, 0);
    p.frame();
    REQUIRE(ge::commentary::muted());
    CHECK(p.status()["mark"] == "not_heard");
    CHECK(p.status()["reason"] == "build has no spyder address");
    CHECK(ge::commentary::status().reason == "build has no spyder address");
    // Opened by spyder, it can no more be unmuted: no "MIC OFF" either.
    p.launch(d::VoicePeer::Launch);
    d::commentarySetBuildForTest(true, false, 0);
    p.frame();
    CHECK(p.status()["mark"] == "none");
    // A build with the address can be unmuted, and says it is muted.
    p.launch(d::VoicePeer::None);
    d::commentarySetBuildForTest(true, true, 0);
    p.frame();
    CHECK(p.status()["mark"] == "muted");
}

TEST_CASE("commentary: the wait for spyder is not over before it has begun") {
    Phone p;
    // Asked before the first frame: no time has been waited yet.
    d::commentaryResetForTest();
    d::commentarySetBuildForTest(true, true, 1);
    SDL_Delay(5);
    CHECK(p.status()["reason"] == "");
    // The first frame at tick 0.
    d::commentaryResetForTest();
    d::commentarySetBuildForTest(true, true, 10'000);
    CHECK(d::commentaryReasonAtForTest(0, true) == "");
    CHECK(d::commentaryReasonAtForTest(9'999, false) == "");
    CHECK(d::commentaryReasonAtForTest(10'000, false) == "spyder not connected");
}

TEST_CASE("commentary: spyder late to answer is shown, and cleared when it does") {
    Phone p;
    p.launch(d::VoicePeer::None);
    d::commentarySetBuildForTest(true, true, 20);
    SDL_Delay(30);
    p.frame();
    const auto late = ge::commentary::status();
    CHECK(late.mark == Mark::NotHeard);
    CHECK(ge::commentary::dotWord(late) == "NOT HEARD: spyder not connected");
    d::commentarySetPeerForTest([] { return d::VoicePeer::Owner; });
    p.frame();
    CHECK(p.status()["mark"] == "none");
    CHECK(p.status()["reason"] == "");
    p.feed();
    p.lease();
    CHECK(p.status()["mark"] == "listening");
    CHECK(ge::commentary::status().reason == "");
}

TEST_CASE("commentary: a build with an address, opened by spyder, says to reopen it") {
    Phone p;
    p.launch(d::VoicePeer::Launch);
    d::commentarySetBuildForTest(true, true, 0);
    p.frame();
    CHECK(p.status()["reason"] == "opened by spyder, reopen to talk");
}

TEST_CASE("commentary: nothing listens in the background") {
    Phone p;
    p.feed();
    p.lease();
    REQUIRE(p.status()["mic"] == "listening");
    d::commentaryBackground(true);
    CHECK(p.status()["mic"] == "off");
    CHECK_FALSE(ge::commentary::listening());
    p.lease();  // Jevons goes on renewing for a moment
    CHECK(p.status()["mic"] == "off");
    d::commentaryBackground(false);
    p.frame();
    p.lease();
    CHECK(p.status()["mic"] == "listening");
}

TEST_CASE("commentary: the audio thread closes the microphone when the lease ends, with the game thread stalled") {
    SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
    REQUIRE(SDL_InitSubSystem(SDL_INIT_AUDIO));
    // Never this Mac's own microphone.
    REQUIRE(std::string(SDL_GetCurrentAudioDriver()) == "dummy");
    {
        Phone p;
        // Long enough for a loaded machine to open the device and be seen to.
        p.lease(1500);
        const auto until = [&](const char* mic) {
            for (int i = 0; i < 500; ++i) {
                if (p.status()["mic"] == mic) return true;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            return false;
        };
        REQUIRE(until("listening"));
        // No commentaryFrame from here on: only the audio callback can act.
        CHECK(until("off"));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));  // the closed stream goes on its own thread
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    SDL_ResetHint(SDL_HINT_AUDIO_DRIVER);
}

TEST_CASE("commentary: the mark says held while the device reads aloud, not listening") {
    Phone p;
    p.feed();
    p.lease();
    CHECK(p.status()["mark"] == "listening");
    const auto s = d::commentaryHearForTest({}, 9, true);
    CHECK(s["mark"] == "held");
    CHECK(s["reason"] == "reading aloud");
    p.frame();  // the tail after the last word
    CHECK(ge::commentary::status().mark == Mark::Held);
}

TEST_CASE("commentary: a refusal's reason is one short line, and a lease is never longer than asked") {
    Phone p;
    p.call("commentary_heard", {{"ready", false}, {"reason", "budget\n" + std::string(79, 'x') + "é and a great deal more"}});
    p.frame();
    const std::string reason = ge::commentary::status().reason;
    CHECK(reason.substr(0, 8) == "budget x");
    CHECK(reason.size() <= 80);
    CHECK_NOTHROW(json(reason).dump());  // not cut inside a character
    p.lease(-1);
    CHECK(p.status()["leased"] == false);
}

TEST_CASE("commentary: three fingers mute, a hold unmutes, and the game sees neither") {
    Phone p;
    using V = std::vector<SDL_Event>;
    // The first two fingers are the game's until the third lands; then they
    // are taken back.
    CHECK(p.touch(SDL_EVENT_FINGER_DOWN, 1, 0.1f, 1000).size() == 1);
    CHECK(p.touch(SDL_EVENT_FINGER_DOWN, 2, 0.2f, 1020).size() == 1);
    const V back = p.touch(SDL_EVENT_FINGER_DOWN, 3, 0.3f, 1040);
    REQUIRE(back.size() == 2);
    CHECK(back[0].type == SDL_EVENT_FINGER_CANCELED);
    CHECK(back[0].tfinger.fingerID == 1);
    CHECK(back[0].tfinger.x == doctest::Approx(0.1f));
    CHECK(back[1].type == SDL_EVENT_FINGER_CANCELED);
    CHECK(back[1].tfinger.fingerID == 2);
    CHECK(p.touch(SDL_EVENT_FINGER_MOTION, 2, 0.21f, 1050).empty());
    CHECK(p.touch(SDL_EVENT_FINGER_UP, 1, 0.1f, 1100).empty());
    CHECK(p.touch(SDL_EVENT_FINGER_UP, 2, 0.2f, 1110).empty());
    CHECK_FALSE(ge::commentary::muted());
    CHECK(p.touch(SDL_EVENT_FINGER_UP, 3, 0.3f, 1120).empty());
    CHECK(ge::commentary::muted());
    // The next touch is the game's again.
    CHECK(p.touch(SDL_EVENT_FINGER_DOWN, 1, 0.1f, 1500).size() == 1);
    CHECK(p.touch(SDL_EVENT_FINGER_UP, 1, 0.1f, 1550).size() == 1);

    p.press(2000, 150);  // the same tap again does not unmute
    CHECK(ge::commentary::muted());
    Uint64 at = 4000;
    for (SDL_TouchID source : {ge::detail::kAppChannelTouchId, ge::hint::kSyntheticTouchId, SDL_TouchID(0)}) {
        CAPTURE(source);
        p.press(at, 1100, source);
        CHECK(ge::commentary::muted());
        at += 2000;
    }
    p.press(at, 1100);
    CHECK_FALSE(ge::commentary::muted());
    p.press(at + 2000, 150, ge::detail::kAppChannelTouchId);
    CHECK(ge::commentary::muted());
}

#endif  // NDEBUG
