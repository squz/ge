// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Spoken play-test commands: what is one and what is talk
// (commentary_commands.h), what reaches the Mac when a burst is a command
// and when it is a note (commentary.cpp, through commentary_testing.h), the
// registration API, and the pictures a command takes.

#include <doctest.h>

#ifndef NDEBUG

#include <ge/appchannel.h>
#include <ge/commentary.h>

#include "engine_overlay.h"
#include "commentary_mark.h"
#include "appchannel_internal.h"
#include "commentary_commands.h"
#include "commentary_ears.h"
#include "commentary_picture.h"
#include "commentary_testing.h"
#include "render/ScreenshotBridge.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <cmath>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace cmd = ge::commentary::spoken;
namespace pic = ge::commentary::picture;
using Verdict = cmd::Judge::Verdict;

namespace {

std::vector<cmd::Phrase> phrases() {
    std::vector<cmd::Phrase> out;
    for (const auto& c : ge::commentary::commands())
        for (const auto& p : c.phrases) out.push_back(cmd::phrase(c.id, p, c.disruptive));
    return out;
}

std::string toast() { return ge::appchannel::detail::commentaryToast(); }

std::string commandIn(const std::string& words) {
    static const auto all = phrases();
    const cmd::Phrase* p = cmd::match(all, words);
    return p ? p->id : "";
}

// A buzz with the pitch and level of a speaking voice, or silence.
std::vector<std::int16_t> sound(int ms, bool voice) {
    std::vector<std::int16_t> out(std::size_t(ms) * 16);
    for (std::size_t i = 0; i < out.size(); ++i) {
        const double t = double(i) / 16000.0;
        double v = 0;
        for (int h = 1; h <= 8; ++h) v += std::sin(2 * 3.14159265 * 130 * h * t) / h;
        out[i] = std::int16_t(voice ? v * 5000 : double(i % 7) - 3);
    }
    return out;
}

// A listen whose Mac and recogniser are this test.
struct Rig {
    struct Push {
        std::string method;
        nlohmann::json p;
    };
    std::vector<Push> sent;
    int burst = 0, ended = 0, cancelled = 0;
    std::size_t fed = 0;
    std::vector<std::string> leaning;
    bool there = true, starts = true;
    std::function<void()> asked = [] {};  // at every call to the recogniser

    explicit Rig(bool ears = true) : there(ears) {
        ge::commentary::testing::listen(
            [this](const std::string& m, nlohmann::json p) { sent.push_back({m, std::move(p)}); },
            {[this](std::string& why) { asked(); if (!there) why = "no recogniser"; return there; },
             [this](int id, const std::vector<std::string>& say) { asked(); burst = id; leaning = say; return starts; },
             [this](int, const std::int16_t*, std::size_t n) { asked(); fed += n; }, [this](int) { asked(); ++ended; },
             [this](int) { asked(); ++cancelled; }});
        hear(1000, false);
        sent.clear();
    }
    ~Rig() { ge::commentary::testing::stop(); }

    void hear(int ms, bool voice) {
        const auto pcm = sound(ms, voice);
        ge::commentary::testing::hear(pcm.data(), pcm.size());
    }
    void words(const std::string& w, bool last = false) {
        ge::commentary::ears::heard(burst, {w}, last);
        ge::commentary::testing::settled();
    }
    // The whole of a spoken command, run.
    void command(const std::string& w) {
        hear(900, true);
        words(w);
        hear(1000, false);
        frame();
    }
    // The run loop's pass; `state` is the game's slice.
    void frame(nlohmann::json state = {{"speed", 12}}) {
        ge::appchannel::detail::commentaryFrame([&](const std::string& n) { return n == "commentary" ? state : nlohmann::json(); });
    }
    std::string order() const {
        std::string out;
        for (const Push& x : sent) {
            const std::string one = x.method == "mic" ? "a" : x.method == "mic_context" ? "c"
                                  : x.method == "mic_speech" ? (x.p["on"].get<bool>() ? "(" : ")") : "?";
            if (out.empty() || one != "a" || out.back() != 'a') out += one;
        }
        return out;
    }
    int frames() const {
        return int(std::count_if(sent.begin(), sent.end(), [](const Push& x) { return x.method == "mic"; }));
    }
};

} // namespace

TEST_CASE("commentary commands: the whole of what was said, however it is dressed") {
    CHECK(commandIn("take a screenshot") == "screenshot");
    CHECK(commandIn("Take a screenshot.") == "screenshot");
    CHECK(commandIn("Okay, take a screen shot please") == "screenshot");
    CHECK(commandIn("um can you take the screenshot now") == "screenshot");
    CHECK(commandIn("Show game stats") == "stats_show");
    CHECK(commandIn("show me the stats") == "stats_show");
    CHECK(commandIn("hide the game stats") == "stats_hide");
    CHECK(commandIn("Pause the game!") == "pause");
    CHECK(commandIn("un-pause the game") == "resume");
    CHECK(commandIn("slow-motion") == "slow");
    CHECK(commandIn("What can I say?") == "help");
}

TEST_CASE("commentary commands: talk that holds a command's words is a note") {
    for (const char* talk : {
             "", "okay", "please", "we could take a screenshot of that", "take a screenshot of the bridge",
             "I took a screenshot", "the stats are wrong", "show game stats in the corner", "pause",
             "the game should pause when I hit the wall", "pause the game when I die", "slow", "it feels like slow motion",
             "the normal speed is too slow", "resume", "that was a normal speed bump", "go", "next", "the next frame is late",
             "mute", "stop", "I can't show game stats", "so pause the game", "and pause the game", "right, pause the game",
             "you can pause the game", "can pause the game", "pause the game again"})
        CHECK_MESSAGE(commandIn(talk) == "", talk);
}

TEST_CASE("commentary commands: numbers compare however they are written") {
    CHECK(cmd::spelt("go to level three") == cmd::spelt("Go to level 3"));
    CHECK(cmd::spelt("go to level three") != cmd::spelt("go to level four"));
}

TEST_CASE("commentary commands: the engine's phrases are distinct and unshared") {
    const auto all = phrases();
    for (const auto& a : all) {
        CHECK_MESSAGE(cmd::distinct(a.text), a.text);
        CHECK_MESSAGE(cmd::match(all, a.text)->id == a.id, a.text);
    }
}

TEST_CASE("commentary commands: a misheard command is taken for the one it is nearest to") {
    const auto all = phrases();
    const auto id = [&](const char* words) {
        const cmd::Phrase* p = cmd::nearest(all, words);
        return p ? p->id : std::string{};
    };
    // As an Android phone wrote it.
    CHECK(id("Hi debug drawing") == "debug_hide");
    CHECK(id("Paused the game") == "pause");
    CHECK(id("Pause again") == "");
    CHECK(id("Pose the game") == "");
    // Short remarks that only sound a little like one.
    for (const char* talk : {"Nice stats", "Low stats", "That game", "Great game", "Next time", "Slow down",
                             "Good speed", "Some picture", "Show me", "The stats are wrong"})
        CHECK_MESSAGE(id(talk) == "", talk);
    // Two letters off in a short phrase, or in the word that says what is
    // wanted, is another remark.
    std::vector<cmd::Phrase> game;
    for (const char* p : {"give me boost", "give me wings", "go to lava", "next stage", "go to the next stage"})
        game.push_back({p, p, cmd::spelt(p)});
    CHECK(cmd::nearest(game, "give me boosts") == &game[0]);
    for (const char* talk : {"Give me a boat", "give me a bolt", "give me things", "go to live", "go to left", "next page",
                             "go to the next page", "go to the next place"})
        CHECK_MESSAGE(cmd::nearest(game, talk) == nullptr, talk);
    // As near to one command as to another: neither.
    const std::vector<cmd::Phrase> two{{"a", "", "gotolevela"}, {"b", "", "gotolevelb"}};
    CHECK(cmd::nearest(two, "go to level c") == nullptr);
    // Only once the recogniser has written its last: "go to la" is half of
    // more than one command.
    for (const auto& [partial, id] : {std::pair{"hide stat", "stats_hide"},
                                      {"paused the game", "pause"}, {"hi debug drawing", "debug_hide"}}) {
        CAPTURE(std::string_view(partial));
        cmd::Judge j;
        j.begin(400);
        j.words({partial}, false);
        for (int i = 0; i < 70; ++i) j.audio(false);
        CHECK(j.verdict(all, 0) == Verdict::Waiting);
        j.ended(10);
        CHECK(j.verdict(all, 11) == Verdict::Waiting);
        j.words({}, true);
        CHECK(j.verdict(all, 12) == Verdict::Command);
        const auto* command = j.command(all);
        CHECK((command ? command->id : "") == id);
    }
}

TEST_CASE("commentary judge: a command waits for quiet, not for the end") {
    const auto all = phrases();
    cmd::Judge j;
    j.begin(400);
    j.words({"take a screenshot"}, false);
    for (int i = 0; i < 29; ++i) j.audio(false);
    CHECK(j.verdict(all, 0) == Verdict::Waiting);
    j.audio(false);
    CHECK(j.verdict(all, 0) == Verdict::Command);
    // More words before the quiet: talk.
    j.begin(400);
    j.words({"take a screenshot"}, false);
    for (int i = 0; i < 20; ++i) j.audio(false);
    j.audio(true);
    j.words({"take a screenshot of the bridge"}, false);
    for (int i = 0; i < 40; ++i) j.audio(false);
    CHECK(j.verdict(all, 0) == Verdict::Waiting);
    j.ended(1000);
    CHECK(j.verdict(all, 1000 + cmd::Judge::kAnswerMs - 1) == Verdict::Waiting);
    CHECK(j.verdict(all, 1000 + cmd::Judge::kAnswerMs) == Verdict::Note);
    CHECK(j.cutShort(all, 1000) == Verdict::Note);
    j.words({}, true);
    CHECK(j.verdict(all, 1001) == Verdict::Note);
}

TEST_CASE("commentary judge: cutting short or waiting longer cannot complete a remark") {
    const auto all = phrases();
    cmd::Judge j;
    j.begin(800);
    j.words({"take a screenshot"}, false);
    CHECK(j.cutShort(all, 0) != Verdict::Command);
    j.begin(cmd::Judge::kMostMs - 10);
    j.words({"take a screenshot"}, false);
    j.audio(true);
    CHECK(j.verdict(all, 0) == Verdict::Note);
    j.ended(1);
    CHECK(j.verdict(all, 2) == Verdict::Note);
}

TEST_CASE("commentary judge: a failed burst cannot confirm an alternate or approximate reading") {
    const auto all = phrases();
    for (const auto& readings : {std::vector<std::string>{"high stats", "take a screenshot"},
                                 std::vector<std::string>{"take a screensho"}}) {
        for (bool failed : {false, true}) {
            CAPTURE(failed);
            cmd::Judge j;
            j.begin(800);
            j.words(readings, false);
            if (failed) j.failed();
            j.ended(10);
            const auto deadline = 10 + cmd::Judge::kAnswerMs;
            CHECK(j.verdict(all, deadline) != Verdict::Command);
            CHECK(j.cutShort(all, deadline) != Verdict::Command);
        }
    }
}

TEST_CASE("commentary judge: speech after the recogniser stops turns a would-be command into a note") {
    const auto all = phrases();
    for (std::string_view terminal : {"failure", "final", "empty final"}) {
        CAPTURE(terminal);
        cmd::Judge j;
        j.begin(800);
        for (int i = 0; i < 60; ++i) j.audio(true);
        j.words({"take a screenshot"}, false);
        if (terminal == "failure") j.failed();
        else if (terminal == "final") j.words({"take a screenshot"}, true);
        else j.words({}, true);
        CHECK(j.verdict(all, 0) == Verdict::Waiting);
        for (int i = 0; i < 60; ++i) j.audio(true);  // "... of the bridge"
        for (int i = 0; i < 30; ++i) j.audio(false);
        CHECK(j.verdict(all, 0) == Verdict::Waiting);
        CHECK(j.command(all) == nullptr);
        CHECK(j.cutShort(all, 0) == Verdict::Note);
        j.ended(1);
        CHECK(j.verdict(all, 1) == Verdict::Note);
    }
}

TEST_CASE("commentary judge: the recogniser's second thoughts count once it has finished") {
    const auto all = phrases();
    cmd::Judge j;
    j.begin(400);
    j.words({"high stats", "hide stats", "hi stats"}, false);
    for (int i = 0; i < 60; ++i) j.audio(false);
    CHECK(j.verdict(all, 0) == Verdict::Waiting);
    j.ended(10);
    CHECK(j.verdict(all, 11) == Verdict::Waiting);
    j.words({"high stats", "hide stats", "hi stats"}, true);
    CHECK(j.verdict(all, 12) == Verdict::Command);
    CHECK(j.command(all)->id == "stats_hide");
    CHECK(j.heard() == "high stats");
    CHECK(j.readings() == "\"high stats\", \"hide stats\", \"hi stats\"");
    // A last answer with nothing in it leaves what was written before.
    j.begin(400);
    j.words({"hide stats"}, false);
    j.ended(10);
    j.words({}, true);
    CHECK(j.command(all)->id == "stats_hide");
}

TEST_CASE("commentary judge: a command that costs the player waits until the speaker has finished") {
    const std::vector<cmd::Phrase> all{{"restart", "restart the game", cmd::spelt("restart the game"), true}};
    cmd::Judge j;
    j.begin(400);
    j.words({"restart the game"}, false);
    for (int i = 0; i < 60; ++i) j.audio(false);
    CHECK(j.verdict(all, 0) == Verdict::Waiting);
    // "... takes too long": the pause was not the end.
    j.audio(true);
    j.words({"restart the game takes too long"}, false);
    j.ended(5);
    j.words({}, true);
    CHECK(j.verdict(all, 6) == Verdict::Note);
    j.begin(400);
    j.words({"restart the game"}, false);
    j.ended(5);
    CHECK(j.verdict(all, 5) == Verdict::Command);
}

TEST_CASE("commentary judge: a command that begins another one waits to hear which it is") {
    const auto all = phrases();
    const auto pause = [](cmd::Judge& j, const char* words) {
        j.begin(400);
        j.words({words}, false);
        for (int i = 0; i < 50; ++i) j.audio(false);
    };
    const auto rest = [](cmd::Judge& j, const char* words) {
        j.audio(true);
        j.words({words}, false);
        j.ended(5);
        j.words({}, true);
    };
    for (const char* begins : {"take a video", "record a video"}) {
        CAPTURE(std::string(begins));
        const std::string so = begins;
        cmd::Judge j;
        pause(j, begins);
        CHECK(j.verdict(all, 0) == Verdict::Waiting);
        rest(j, (so + " five seconds").c_str());
        REQUIRE(j.verdict(all, 6) == Verdict::Command);
        CHECK(j.command(all)->id == "video");
        CHECK(cmd::number(j.heard()) == 5);
        // ... or a remark that only starts that way.
        pause(j, begins);
        rest(j, (so + " of the bridge when it falls").c_str());
        CHECK(j.verdict(all, 6) == Verdict::Note);
        // Nothing more: the command, once the speech has ended.
        pause(j, begins);
        j.ended(5);
        CHECK(j.verdict(all, 5) == Verdict::Command);
    }
    // The rule, over every phrase there is: what goes on to mean something
    // else waits, and only that.
    std::vector<std::string> waits;
    for (const auto& c : ge::commentary::commands()) {
        for (const auto& said : c.phrases) {
            const std::string words = cmd::filled(said, 7);
            cmd::Judge j;
            pause(j, words.c_str());
            if (!c.disruptive && j.verdict(all, 0) == Verdict::Waiting) waits.push_back(words);
        }
    }
    std::sort(waits.begin(), waits.end());
    std::string list;
    for (const auto& w : waits) list += w + "; ";
    CHECK(list == "record a video; record video; slow motion; take a video; ");
    // A number that ends a phrase may have another word to come.
    const std::vector<cmd::Phrase> level{cmd::phrase("level", "go to level {n}", false)};
    cmd::Judge j;
    pause(j, "go to level twenty");
    CHECK(j.verdict(level, 0) == Verdict::Waiting);
    rest(j, "go to level twenty five");
    CHECK(j.verdict(level, 6) == Verdict::Command);
    CHECK(cmd::number(j.heard()) == 25);
}

TEST_CASE("commentary judge: what may have been a command is told from talk") {
    const auto all = phrases();
    const auto after = [&](std::vector<std::string> readings, bool last, bool failed) {
        cmd::Judge j;
        j.begin(500);
        j.words(std::move(readings), last);
        if (failed) j.failed();
        j.ended(0);
        CHECK(j.cutShort(all, cmd::Judge::kAnswerMs) == j.verdict(all, cmd::Judge::kAnswerMs));
        return j.verdict(all, cmd::Judge::kAnswerMs);
    };
    // Nothing written, however it ended.
    CHECK(after({}, false, false) == Verdict::Unheard);
    CHECK(after({}, true, false) == Verdict::Unheard);
    CHECK(after({}, false, true) == Verdict::Unheard);
    // The first words of one.
    CHECK(after({"take a"}, false, false) == Verdict::Unheard);
    CHECK(after({"take a screen"}, false, true) == Verdict::Unheard);
    CHECK(after({"take a screen"}, true, false) == Verdict::Unheard);
    CHECK(after({"okay"}, false, false) == Verdict::Unheard);
    // Its own words say it is something else, or the whole of it was "okay".
    CHECK(after({"the car is slow"}, false, false) == Verdict::Note);
    CHECK(after({"the car is slow"}, false, true) == Verdict::Note);
    CHECK(after({"okay"}, true, false) == Verdict::Note);
    CHECK(after({"take a screenshot"}, false, false) == Verdict::Command);
}

TEST_CASE("commentary judge: long talk is a note, once the recogniser has words for it") {
    const auto all = phrases();
    cmd::Judge j;
    j.begin(500);
    j.words({"the car"}, false);
    for (int i = 0; i < (cmd::Judge::kMostMs - 500) / 10 - 1; ++i) j.audio(true);
    CHECK(j.verdict(all, 0) == Verdict::Waiting);
    j.audio(true);
    CHECK(j.verdict(all, 0) == Verdict::Note);
    // It wrote the command, then broke: the command stands.
    j.begin(500);
    j.words({"pause the game"}, false);
    j.failed();
    j.ended(5);
    CHECK(j.verdict(all, 5) == Verdict::Command);
    // Long, and not a word of it known: it has a little longer to say.
    j.begin(cmd::Judge::kMostMs);
    CHECK(j.verdict(all, 0) == Verdict::Waiting);
    for (int i = 0; i < int(cmd::Judge::kAnswerMs) / 10; ++i) j.audio(true);
    CHECK(j.verdict(all, 0) == Verdict::Unheard);
    j.begin(cmd::Judge::kMostMs);
    j.failed();
    CHECK(j.verdict(all, 0) == Verdict::Unheard);
}

TEST_CASE("commentary: a spoken command runs at once and none of it is sent") {
    int ran = 0;
    REQUIRE(ge::commentary::addCommand({"test_go", {"go to the lava"}, [&] { ++ran; return "At the lava"; }}));
    {
        Rig rig;
        rig.hear(1200, true);
        CHECK(rig.burst > 0);
        CHECK(rig.fed >= 1200 * 16);  // from before the voice was noticed
        CHECK(std::find(rig.leaning.begin(), rig.leaning.end(), "go to the lava") != rig.leaning.end());
        rig.frame();
        rig.words("go to");
        rig.words("Go to lava");
        CHECK(rig.sent.empty());
        rig.hear(290, false);
        rig.frame();
        CHECK(ran == 0);
        rig.hear(60, false);
        rig.frame();
        CHECK(ran == 1);
        CHECK(toast() == "At the lava");
        CHECK(rig.cancelled == 1);
        // Not its tail either, and it runs once.
        rig.words("go to lava", true);
        rig.hear(2000, false);
        rig.frame();
        CHECK(ran == 1);
        CHECK(rig.order() == "");

        // The next note says what was done, dated from when it was said.
        rig.hear(1500, true);
        rig.frame();
        rig.words("the car is too fast here");
        rig.hear(900, false);
        rig.words("", true);
        CHECK(rig.order() == "(ca)");
        const auto& state = rig.sent[1].p["state"];
        CHECK(state["speed"] == 12);
        CHECK(state["Voice commands"].get<std::string>().find("go to the lava") != std::string::npos);
        CHECK(rig.sent[1].p["t_ms"] == rig.sent[0].p["t_ms"]);
        CHECK(rig.frames() >= 15);
        // Told again until the note's picture is asked for, and then not.
        nlohmann::json out;
        CHECK_FALSE(ge::appchannel::detail::commentaryPicture({{"format", "jpeg"}, {"max_side", 480}}, out));
        rig.sent.clear();
        rig.hear(1500, true);
        rig.frame();
        rig.words("too fast again");
        rig.hear(900, false);
        rig.words("", true);
        REQUIRE(rig.order() == "(ca)");
        CHECK_FALSE(rig.sent[1].p["state"].contains("Voice commands"));
    }
    ge::commentary::removeCommand("test_go");
}

TEST_CASE("commentary: a note loses nothing to the wait, and keeps its times") {
    Rig rig;
    // Talk has gaps between words; without any, the detector takes it for the room.
    const auto talk = [&](int words) {
        for (int i = 0; i < words; ++i) {
            rig.hear(400, true);
            rig.hear(100, false);
        }
    };
    talk(2);
    rig.words("the car");
    CHECK(rig.sent.empty());
    talk(7);  // past any command: it goes out as it is said from here
    CHECK(rig.order() == "(a");
    rig.hear(1000, false);
    CHECK(rig.order() == "(a)");
    std::int64_t next = rig.sent.front().p["t_ms"];
    std::uint64_t seq = 0;
    for (const auto& x : rig.sent) {
        if (x.method != "mic") continue;
        CHECK(x.p["t_ms"] == next);
        CHECK(x.p["seq"] == seq++);
        next += 100;
    }
    CHECK(rig.sent.back().p["t_ms"] == next);
    CHECK(rig.frames() >= 45);
}

TEST_CASE("commentary: the device reading a step aloud neither commands the game nor cuts off what was said") {
    Rig rig;
    rig.hear(1000, true);
    rig.words("pause the game");
    // Review mode begins to speak during the player's remark.
    const int before = rig.burst;
    ge::appchannel::detail::commentaryHearForTest(sound(1000, true), 1, true);
    ge::commentary::testing::settled();
    CHECK(rig.burst == before);
    CHECK(rig.cancelled == 1);
    rig.words("pause the game", true);
    rig.frame();
    CHECK_FALSE(ge::appchannel::detail::timeControl().paused);
    ge::appchannel::detail::commentaryHearForTest(sound(10, false), 1, true);
    CHECK(rig.order() == "(a)");
    ge::appchannel::detail::commentaryHearForTest(sound(10, false), 1, false);
}

TEST_CASE("commentary: speaking again before the last burst is settled loses neither remark") {
    Rig rig;
    rig.hear(800, true);
    rig.words("the car is");
    rig.hear(900, false);
    CHECK(rig.ended == 1);
    CHECK(rig.sent.empty());
    rig.hear(800, true);
    CHECK(rig.order() == "(a)");
    rig.hear(900, false);
    rig.words("too slippery", true);
    CHECK(rig.order() == "(a)(a)");
}

TEST_CASE("commentary: with no recogniser every remark is a note, at once, and the screen says commands are off") {
    Rig rig(false);
    CHECK(ge::commentary::listening());
    CHECK(toast() == "Voice commands off: no recogniser\nNotes still go through");
    rig.frame();
    CHECK(ge::commentary::status().mark == ge::commentary::Mark::Listening);
    CHECK(ge::commentary::status().commandsOff == "no recogniser");
    ge::commentary::toast("", 0.f);
    rig.hear(600, true);
    CHECK(rig.order() == "(a");  // as it is said: there is nothing to wait for
    rig.frame();
    rig.hear(1000, false);
    CHECK(rig.order() == "(aca)");
    CHECK(rig.burst == 0);
    CHECK(toast() == "");  // a note goes in silence
    CHECK_FALSE(ge::detail::screenshotFlashing());
}

TEST_CASE("commentary: a command said with no recogniser does nothing here, and the dot says why") {
    Rig rig(false);
    // Nothing on the device can tell it from a remark, so it goes as one.
    rig.hear(900, true);
    rig.frame();
    const auto s = ge::commentary::status();
    CHECK(s.mark == ge::commentary::Mark::Sending);
    CHECK(ge::commentary::dotLook(s).word);
    CHECK(ge::commentary::dotWord(s) == "VOICE COMMANDS OFF: no recogniser");
    rig.hear(1000, false);
    rig.frame();
    CHECK(rig.order() == "(aca)");
    CHECK_FALSE(ge::detail::screenshotFlashing());
    CHECK(ge::commentary::commands().front().id == "screenshot");
    CHECK(ge::appchannel::detail::invokeMethodForTest("commentary_status", nlohmann::json::object())["commands"]["shots"] == 0);
}

TEST_CASE("commentary: a command that was heard is no note, then or with the next remark") {
    Rig rig;
    rig.command("slow motion");
    CHECK(rig.order() == "");
    rig.hear(900, true);
    rig.words("the car is slow", true);
    rig.hear(1000, false);
    CHECK(rig.order() == "(a)");
    CHECK(rig.frames() < 25);  // the remark and the quiet round it: the command would add nine
    CHECK(toast() == "Slow motion: say \"normal speed\"");
}

TEST_CASE("commentary: a phrase the recogniser could not make out is a note, and the speaker is told no command was heard") {
    const std::string told = "No command heard: sent as a note";
    Rig rig;
    rig.hear(600, true);
    ge::commentary::ears::failed(rig.burst, 11);
    rig.hear(1000, false);
    CHECK(rig.order() == "(a)");
    CHECK(toast() == told);
    // So is one cut off after a command's first words.
    ge::commentary::toast("", 0.f);
    rig.sent.clear();
    rig.hear(600, true);
    rig.words("take a");
    rig.hear(900, false);
    rig.hear(600, true);
    CHECK(rig.order() == "(a)");
    CHECK(toast() == told);
    rig.words("the car", true);
    rig.hear(1000, false);
    // Talk too long for a command goes out whole, and nothing is said of it.
    ge::commentary::toast("", 0.f);
    rig.sent.clear();
    for (int i = 0; i < 12; ++i) {
        rig.hear(400, true);
        rig.hear(100, false);
    }
    rig.hear(1000, false);
    CHECK(rig.order() == "(a)");
    CHECK(rig.frames() >= 60);
    CHECK(toast() == "");
}

TEST_CASE("commentary: muting during a command-shaped remark sends the captured audio") {
    Rig rig;
    rig.hear(855, true);
    rig.words("show game stats");
    CHECK(rig.sent.empty());
    ge::commentary::setMuted(true);
    rig.frame();
    CHECK(rig.order() == "(a)?");  // closing also publishes mic_state
    REQUIRE(rig.frames() >= 9);
    const auto frame = std::find_if(rig.sent.rbegin(), rig.sent.rend(),
                                    [](const Rig::Push& x) { return x.method == "mic"; });
    REQUIRE(frame != rig.sent.rend());
    const auto& last = frame->p["pcm"].get_binary();
    const auto voiced = sound(855, true);
    const auto* tail = reinterpret_cast<const std::uint8_t*>(voiced.data() + 800 * 16);
    CHECK(std::equal(tail, tail + 55 * 16 * 2, last.begin()));
    CHECK(toast().find("Game stats") == std::string::npos);
}

TEST_CASE("commentary: a recogniser that keeps failing is rested, and notes go on") {
    Rig rig;
    for (int i = 0; i < 3; ++i) {
        rig.hear(600, true);
        rig.words("take a");
        ge::commentary::ears::failed(rig.burst, 10);
        rig.hear(1000, false);
    }
    CHECK(rig.order() == "(a)(a)(a)");
    CHECK(toast() == "Voice commands off: speech recognition is failing\nNotes still go through");
    CHECK(ge::commentary::listening());
    rig.frame();
    CHECK(ge::commentary::status().mark == ge::commentary::Mark::Listening);
    CHECK(ge::commentary::status().commandsOff == "speech recognition is failing");
    const int burst = rig.burst;
    rig.sent.clear();
    rig.hear(600, true);
    CHECK(rig.burst == burst);  // not asked while it rests
    CHECK(rig.order() == "(a");
}

TEST_CASE("commentary: an unanswered burst also counts toward the recogniser's rest") {
    Rig rig;
    for (int i = 0; i < 2; ++i) {
        rig.hear(600, true);
        rig.words("take a");
        ge::commentary::ears::failed(rig.burst, 10);
        ge::commentary::ears::failed(rig.burst, 10);  // duplicate terminal callback
        rig.hear(1000, false);
    }
    rig.hear(600, true);
    rig.words("take a");
    rig.hear(1000, false);
    REQUIRE(rig.ended == 3);
    rig.frame();
    CHECK(ge::commentary::status().commandsOff.empty());
    // Time is measured from the detector's end, not the injected PCM clock.
    SDL_Delay(cmd::Judge::kAnswerMs);
    rig.frame();
    CHECK(rig.order() == "(a)(a)(ca)");
    CHECK(ge::commentary::status().commandsOff == "speech recognition is failing");
}

TEST_CASE("commentary: the flash says a screenshot command was heard, and nothing else flashes") {
    REQUIRE_FALSE(ge::detail::screenshotFlashing());
    // The picture a note takes, or a tool's: taken in silence.
    std::vector<std::uint8_t> rgba;
    int w = 0, h = 0;
    const std::uint8_t px[4] = {1, 2, 3, 255};
    REQUIRE(ge::detail::captureFrameRGBASync([&] { ge::detail::deliverScreenshot(px, 1, 1); }, rgba, w, h));
    std::atomic<bool> got{false};
    std::thread tool([&] {
        std::vector<std::uint8_t> out;
        int tw = 0, th = 0;
        got = ge::detail::captureFrameRGBA(out, tw, th);
    });
    while (!ge::detail::screenshotArmed()) SDL_Delay(1);
    ge::detail::deliverScreenshot(px, 1, 1);
    tool.join();
    CHECK(got);
    CHECK_FALSE(ge::detail::screenshotFlashing());
    Rig rig;
    rig.command("slow motion");
    CHECK_FALSE(ge::detail::screenshotFlashing());
    // The command: at once, with no picture taken yet.
    rig.command("take a screenshot");
    CHECK(ge::detail::screenshotFlashing());
    CHECK(rig.order() == "");  // and it is no note
    ge::appchannel::detail::commentaryShutdown();
    CHECK_FALSE(ge::detail::screenshotFlashing());
}

TEST_CASE("commands: a number said in a phrase is heard, in digits or in words") {
    static const auto all = phrases();
    const auto heard = [&](const std::string& words) {
        const cmd::Phrase* p = cmd::match(all, words);
        return p ? p->id + ":" + std::to_string(p->numbered ? cmd::number(words) : -1) : std::string();
    };
    // The owner's phrase, and the ways it comes out of a mouth or a recogniser.
    CHECK(heard("take a video 10 seconds") == "video:10");
    CHECK(heard("take a video ten seconds") == "video:10");
    CHECK(heard("Take a video, 1 second.") == "video:1");
    CHECK(heard("take a video one second") == "video:1");
    CHECK(heard("take a 5 second video") == "video:5");
    CHECK(heard("take a five second video") == "video:5");
    CHECK(heard("take a twenty five second video") == "video:25");
    CHECK(heard("okay take a video for 45 seconds please") == "video:45");
    CHECK(heard("record fifteen seconds") == "video:15");
    // No number: the default length, and it is the command all the same.
    CHECK(heard("take a video") == "video:-1");
    CHECK(heard("stop recording") == "stop_video:-1");
    // The whole of what was said, as for every command.
    for (const char* talk : {"take a video ten seconds of the bridge", "we could take a video", "take a video ten",
                             "ten seconds", "the video is ten seconds long",
                             "take a screenshot 10 seconds"})
        CHECK_MESSAGE(heard(talk).empty(), std::string(talk));
    // Two numbers are not one, and neither is taken for what was meant.
    for (const char* two : {"take a video ten twenty seconds", "take a video 10 20 seconds",
                            "take a video 1.5 seconds", "take a 2.5 second video", "take a video five 5 seconds"})
        CHECK_MESSAGE(heard(two).empty(), std::string(two));
    CHECK(heard("take a video twenty five seconds") == "video:25");
    // A number is no part of a phrase without a slot.
    CHECK(heard("take a screenshot") == "screenshot:-1");
    CHECK(cmd::number("take a video ten seconds") == 10);
    CHECK(cmd::number("take a video") == -1);
    CHECK(cmd::number("ten or twenty") == -1);
    CHECK(cmd::slots("take a {n} second video") == 1);
    CHECK(cmd::filled("take a video {n} seconds", 10) == "take a video 10 seconds");
    CHECK(cmd::filled("take a video {n} seconds", -1) == "take a video N seconds");
}

TEST_CASE("commands: a phrase with a number needs a command that takes one") {
    const auto say = [](int) { return std::string("ok"); };
    CHECK(ge::commentary::addCommand({"lap_test", {"skip {n} laps"}, nullptr, false, say}));
    CHECK_FALSE(ge::commentary::addCommand({"lap_test2", {"skip {n} laps"}, [] { return std::string(); }}));
    CHECK_FALSE(ge::commentary::addCommand({"lap_test3", {"skip {n} of {n} laps"}, nullptr, false, say}));
    CHECK_FALSE(ge::commentary::addCommand({"lap_test4", {"skip a lap"}}));
    {
        Rig rig;
        rig.command("skip three laps");
        CHECK(toast() == "ok");
    }
    ge::commentary::removeCommand("lap_test");
}

namespace {

// An encoder that writes what a test can recognise, and counts.
struct Tape {
    std::atomic<int> frames{0};
    std::atomic<bool> stuck{false};  // the end of a clip waits while this is set
    std::string path;
};
class TapeEncoder final : public ge::commentary::clip::Encoder {
public:
    explicit TapeEncoder(Tape& t) : t_(t) {}
    bool begin(const std::string& path, ge::commentary::clip::Size, int, int, std::string&) override {
        t_.path = path;
        return true;
    }
    bool frame(const std::uint8_t*, std::size_t, std::int64_t, std::string&) override { return ++t_.frames > 0; }
    bool end(std::string&) override {
        while (t_.stuck) SDL_Delay(1);
        std::ofstream(t_.path, std::ios::binary) << "not really an mp4";
        return true;
    }
    void abandon() override {}

private:
    Tape& t_;
};

// "Take a video" with that encoder, in a directory of this test's own.
struct Films {
    Tape tape;
    std::filesystem::path dir =
        std::filesystem::temp_directory_path() / ("ge-clip-test-" + std::to_string(SDL_GetTicksNS()));
    Films() {
        REQUIRE(std::filesystem::create_directory(dir));
        ge::commentary::testing::useClips([this](std::string&) { return std::make_unique<TapeEncoder>(tape); },
                                          dir.string());
    }
    ~Films() {
        tape.stuck = false;
        ge::commentary::testing::useClips(nullptr, "");
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
    static nlohmann::json status() {
        return ge::appchannel::detail::invokeMethodForTest("commentary_status", nlohmann::json::object())["clip"];
    }
    static nlohmann::json clip(nlohmann::json params = nlohmann::json::object()) {
        return ge::appchannel::detail::invokeMethodForTest("commentary_clip", std::move(params));
    }
    // The run loop and the render host, for `ms`.
    static void play(Rig& rig, std::uint64_t ms) {
        const std::uint8_t px[16] = {};
        for (const std::uint64_t t0 = SDL_GetTicks(); SDL_GetTicks() - t0 < ms; SDL_Delay(2)) {
            int w = 0, h = 0;
            if (ge::appchannel::detail::commentaryClipWants(2, 2, w, h))
                ge::appchannel::detail::commentaryClipFrame(px, 2, 2);
            rig.frame();
        }
    }
    // The video, whose filming has ended, is on disk or has failed.
    static bool saved() {
        for (int i = 0; i < 5000; ++i, SDL_Delay(2))
            if (const auto s = status(); s["recording"] == false && s["saving"] == false) return true;
        return false;
    }
};

} // namespace

TEST_CASE("commentary: take a video films the game for the seconds said, and the clip goes to the listener") {
    Films films;
    Tape& tape = films.tape;
    const auto status = &Films::status;
    const std::uint8_t px[16] = {};
    // Flashes keep their distance from each other, and an earlier case made one.
    SDL_Delay(ge::detail::ScreenshotFlash::kLeastGapMs);
    {
        Rig rig;
        CHECK_THROWS(ge::appchannel::detail::invokeMethodForTest("commentary_clip", nlohmann::json::object()));
        rig.command("take a video one second");
        CHECK(toast() == "Recording 1 s");
        CHECK(ge::detail::screenshotFlashing());  // heard: the same flash as a screenshot
        CHECK(rig.order() == "");                 // and it is no note
        CHECK(status()["recording"] == true);
        CHECK(ge::appchannel::detail::commentaryClipLeft() == 1);
        // A second one while it runs is refused, and says how long is left.
        rig.command("take a video");
        CHECK(toast() == "Already recording: 1 s left");
        const std::uint64_t t0 = SDL_GetTicks();
        // The render host's part: each frame the recorder wants, small.
        while (status()["last"] == "" && SDL_GetTicks() - t0 < 10000) {
            int w = 0, h = 0;
            if (ge::appchannel::detail::commentaryClipWants(2, 2, w, h))
                ge::appchannel::detail::commentaryClipFrame(px, 2, 2);
            rig.frame();
            SDL_Delay(2);
        }
        const nlohmann::json made = status();
        const std::string name = made["last"];
        REQUIRE(name.starts_with("playtest-clip-"));
        CHECK(made["ms"].get<int>() >= 900);
        CHECK(made["ms"].get<int>() <= 1100);
        CHECK(made["waiting"] == true);
        CHECK(tape.frames > 5);
        CHECK(toast() == "Video 1 s: goes with your next note");
        CHECK(made["recording"] == false);
        CHECK(ge::appchannel::detail::commentaryClipLeft() == -1);
        CHECK(rig.order() == "");  // nothing was sent: it waits, as a screenshot does
        // The next note says a video is waiting, and the listener asks for it.
        const auto note = [&](const char* words) {
            rig.sent.clear();
            rig.hear(1500, true);
            rig.frame();
            rig.words(words);
            rig.hear(900, false);
            rig.words("", true);
            REQUIRE(rig.order() == "(ca)");
            return rig.sent[1].p["state"];
        };
        const nlohmann::json state = note("watch the jump in that one");
        REQUIRE(state.contains("Video clip"));
        CHECK(state["Video clip"].get<std::string>().starts_with(name + ", 1 s, asked for at "));
        // In parts, for a carrier that caps one answer: it waits until the last.
        const auto part = ge::appchannel::detail::invokeMethodForTest(
            "commentary_clip", {{"name", name}, {"offset", 4}, {"limit", 6}});
        CHECK(part["bytes"] == 17);
        CHECK(part["offset"] == 4);
        const auto& some = part["data"].get_binary();
        CHECK(std::string(some.begin(), some.end()) == "really");
        CHECK(status()["waiting"] == true);
        CHECK_THROWS(ge::appchannel::detail::invokeMethodForTest("commentary_clip", {{"name", name}, {"offset", 17}}));
        CHECK_THROWS(ge::appchannel::detail::invokeMethodForTest("commentary_clip", {{"limit", 0}}));
        // Through spyder every number is a double: 4.0 is whole, 4.5 is not.
        const auto dbl = ge::appchannel::detail::invokeMethodForTest(
            "commentary_clip", {{"name", name}, {"offset", 4.0}, {"limit", 6.0}});
        CHECK(dbl["offset"] == 4);
        CHECK(dbl["data"].get_binary().size() == 6);
        CHECK_THROWS(ge::appchannel::detail::invokeMethodForTest("commentary_clip", {{"name", name}, {"offset", 4.5}}));
        CHECK_THROWS(ge::appchannel::detail::invokeMethodForTest("commentary_clip", {{"limit", -1.0}}));
        CHECK_THROWS(ge::appchannel::detail::invokeMethodForTest("commentary_clip", {{"name", "playtest-clip-9.mp4"}}));
        // A later part of a video that is not named could be of any.
        CHECK_THROWS(ge::appchannel::detail::invokeMethodForTest("commentary_clip", {{"offset", 4}}));
        CHECK(status()["waiting"] == true);
        const auto got = ge::appchannel::detail::invokeMethodForTest("commentary_clip", nlohmann::json::object());
        CHECK(got["format"] == "mp4");
        CHECK(got["seconds"] == 1);
        CHECK(got["name"] == name);
        const auto& data = got["data"].get_binary();
        CHECK(std::string(data.begin(), data.end()) == "not really an mp4");
        // Once asked for it has gone with that note, and is not told again.
        CHECK(status()["waiting"] == false);
        CHECK_FALSE(note("and the next thing").contains("Video clip"));
        // More than the most: the most, and it says so.
        rig.command("take a 45 second video");
        CHECK(toast() == "Recording 30 s, the most (45 asked)");
        rig.command("stop recording");
        CHECK(toast() == "Stopping the video");
        rig.command("stop recording");
        CHECK(toast() == "No video is being recorded");
    }
}

TEST_CASE("commentary: a video asked for while the last is being saved is refused, and the last keeps its own facts") {
    Films films;
    Rig rig;
    rig.command("take a video twenty seconds");
    REQUIRE(toast() == "Recording 20 s");
    Films::play(rig, 100);
    films.tape.stuck = true;
    rig.command("stop recording");
    CHECK(Films::status()["recording"] == false);
    CHECK(Films::status()["saving"] == true);
    rig.command("take a video five seconds");
    CHECK(toast() == "Still saving the last video: say it again");
    films.tape.stuck = false;
    REQUIRE(Films::saved());
    const std::string first = Films::status()["last"];
    CHECK(Films::clip()["seconds"] == 20);
    // The next is another video, under a name of its own, and until it is
    // made the last one is still the last.
    rig.command("take a video five seconds");
    CHECK(toast() == "Recording 5 s");
    CHECK(Films::status()["last"] == first);
    Films::play(rig, 100);
    rig.command("stop recording");
    REQUIRE(Films::saved());
    const std::string second = Films::status()["last"];
    CHECK(second != first);
    CHECK(Films::clip()["seconds"] == 5);
    CHECK(std::filesystem::exists(films.dir / first));
    // The first was fetched whole above; neither is lost to the other.
    CHECK(Films::status()["earlier_waiting"] == 0);
}

TEST_CASE("commentary: two videos made before a note both go with it, and either is given by its name") {
    Films films;
    Rig rig;
    std::vector<std::string> names;
    for (const char* ask : {"take a video twenty seconds", "take a video five seconds"}) {
        rig.command(ask);
        Films::play(rig, 100);
        rig.command("stop recording");
        REQUIRE(Films::saved());
        names.push_back(Films::status()["last"]);
    }
    REQUIRE(names[0] != names[1]);
    CHECK(Films::status()["earlier_waiting"] == 1);
    // The note tells of both, the older first.
    rig.sent.clear();
    rig.hear(1500, true);
    rig.frame();
    rig.words("two clips there");
    rig.hear(900, false);
    rig.words("", true);
    REQUIRE(rig.order() == "(ca)");
    const std::string told = rig.sent[1].p["state"]["Video clip"];
    INFO(told);
    const auto first = told.find(names[0] + ", "), second = told.find("; " + names[1] + ", ");
    CHECK(first == 0);
    CHECK(second != std::string::npos);
    // The older is given by its name, part by part, as it was made.
    const auto part = Films::clip({{"name", names[0]}, {"offset", 4}, {"limit", 6}});
    CHECK(part["name"] == names[0]);
    CHECK(part["seconds"] == 20);
    CHECK(Films::clip({{"name", names[0]}})["seconds"] == 20);
    CHECK(Films::status()["earlier_waiting"] == 0);
    CHECK(Films::status()["waiting"] == true);  // the newer is still to go
    CHECK(Films::clip({{"name", names[1]}})["seconds"] == 5);
    CHECK(Films::status()["waiting"] == false);
    // A name never made, or no longer kept, is refused.
    CHECK_THROWS(Films::clip({{"name", "playtest-clip-20000101-000000-00000000.mp4"}}));
}

TEST_CASE("commentary: a part is given only of the file that was made") {
    Films films;
    Rig rig;
    rig.command("take a video");
    Films::play(rig, 60);
    rig.command("stop recording");
    REQUIRE(Films::saved());
    const std::string name = Films::status()["last"];
    REQUIRE(Films::clip({{"name", name}, {"offset", 0}, {"limit", 3}})["data"].get_binary().size() == 3);
    std::ofstream(films.dir / name, std::ios::binary) << "some other video, longer";
    CHECK_THROWS(Films::clip({{"name", name}, {"offset", 3}}));
    CHECK(Films::status()["waiting"] == true);
}

TEST_CASE("commentary: a game that leaves the screen while filming ends the video, keeps it, and says so on return") {
    namespace d = ge::appchannel::detail;
    Films films;
    Rig rig;
    rig.command("take a video twenty seconds");
    Films::play(rig, 300);
    d::commentaryBackground(true);
    REQUIRE(Films::saved());  // with no frame and no tick: the game thread is stopped
    const auto made = Films::status();
    CHECK(made["last"] != "");
    CHECK(made["ended_early"] == "the game left the screen");
    CHECK(made["ms"].get<int>() < 2000);
    CHECK(made["waiting"] == true);
    CHECK_FALSE(toast().starts_with("Video"));  // nobody can see it yet
    d::commentaryBackground(false);
    CHECK(toast().starts_with("Video "));
    CHECK(toast().find("ended early: the game left the screen") != std::string::npos);
    const int frames = films.tape.frames;
    Films::play(rig, 50);
    CHECK(films.tape.frames == frames);
}

TEST_CASE("commentary: time a command changed is given back when nobody is listening") {
    {
        Rig rig;
        rig.hear(800, true);
        rig.words("pause the game");
        rig.hear(400, false);
        rig.frame();
        CHECK(ge::appchannel::detail::timeControl().paused);
        ge::commentary::setMuted(true);
        rig.frame();
        CHECK_FALSE(ge::appchannel::detail::timeControl().paused);
        ge::commentary::setMuted(false);
    }
    CHECK(ge::appchannel::detail::timeControl().speed == 1.f);
}

TEST_CASE("commentary: what addCommand refuses, and replacing one of the engine's") {
    using ge::commentary::addCommand;
    const auto run = [] { return std::string(); };
    const std::size_t before = ge::commentary::commands().size();
    CHECK_FALSE(addCommand({"", {"go to lava"}, run}));
    CHECK_FALSE(addCommand({"x", {"go to lava"}, nullptr}));
    CHECK_FALSE(addCommand({"x", {}, run}));
    CHECK_FALSE(addCommand({"x", {"go to lava", "lava"}, run}));
    CHECK_FALSE(addCommand({"x", {"Pause the game, please"}, run}));
    CHECK(ge::commentary::commands().size() == before);

    const auto all = ge::commentary::commands();
    const auto pause = *std::find_if(all.begin(), all.end(), [](const auto& c) { return c.id == "pause"; });
    CHECK(addCommand({"pause", {"hold everything"}, run}));
    CHECK(ge::commentary::commands().size() == before);
    CHECK(addCommand(pause));
}

TEST_CASE("commentary: the recogniser is asked with no lock held, and not on the thread that brings the audio") {
    Rig rig;
    std::atomic<int> calls{0}, onCaller{0}, blocked{0};
    const auto caller = std::this_thread::get_id();
    rig.asked = [&] {
        ++calls;
        if (std::this_thread::get_id() == caller) ++onCaller;
        // What the game thread and the recogniser's own do meanwhile.
        auto other = std::make_shared<std::promise<void>>();
        auto done = other->get_future();
        std::thread([other] { ge::commentary::status(); other->set_value(); }).detach();
        if (done.wait_for(std::chrono::seconds(2)) != std::future_status::ready) ++blocked;
    };
    rig.hear(300, true);
    rig.words("take a");
    rig.hear(900, false);
    rig.words("", true);
    rig.asked = [] {};
    CHECK(calls > 10);
    CHECK(onCaller == 0);
    CHECK(blocked == 0);
    CHECK(rig.ended == 1);
    CHECK(rig.cancelled == 1);
}

TEST_CASE("commentary: a recogniser that will not start leaves a note") {
    Rig rig;
    rig.starts = false;
    rig.hear(900, true);
    rig.hear(1000, false);
    CHECK(rig.order() == "(a)");
    CHECK(toast() == "No command heard: sent as a note");
}

TEST_CASE("commentary: once a command is removed or replaced its handler is not running and will not") {
    using ge::commentary::addCommand;
    for (const bool replace : {false, true}) {
        auto state = std::make_unique<std::atomic<bool>>(true);
        std::atomic<bool>* alive = state.get();
        std::promise<void> in, out;
        std::atomic<bool> finished{false};
        REQUIRE(addCommand({"test_slow", {"take your time"}, [&, alive] {
            in.set_value();
            out.get_future().wait();
            finished = alive->load();
            return std::string("done");
        }}));
        Rig rig;
        rig.hear(900, true);
        rig.words("take your time");
        rig.hear(400, false);
        std::atomic<bool> gone{false};
        std::thread remover([&] {
            in.get_future().wait();
            if (replace) addCommand({"test_slow", {"take your time"}, [] { return std::string(); }});
            else ge::commentary::removeCommand("test_slow");
            gone = true;
            state->store(false);
        });
        std::thread release([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            CHECK_FALSE(gone);
            out.set_value();
        });
        rig.frame();
        release.join();
        remover.join();
        CHECK(finished);
        ge::commentary::removeCommand("test_slow");
    }
}

TEST_CASE("commentary: a handler may take itself away, and what it held may do the same") {
    struct Screen {
        ~Screen() { ge::commentary::removeCommand("test_other"); }
    };
    using ge::commentary::addCommand;
    const std::size_t before = ge::commentary::commands().size();
    REQUIRE(addCommand({"test_other", {"another one"}, [] { return std::string(); }}));
    REQUIRE(addCommand({"test_self", {"close this screen"}, [s = std::make_shared<Screen>()] {
        ge::commentary::removeCommand("test_self");
        return std::string("closed");
    }}));
    Rig rig;
    rig.command("close this screen");
    CHECK(toast() == "closed");
    CHECK(ge::commentary::commands().size() == before);
    // The same with nothing else holding it.
    for (const bool replace : {false, true}) {
        REQUIRE(addCommand({"test_other", {"another one"}, [] { return std::string(); }}));
        REQUIRE(addCommand({"test_self", {"close this screen"}, [s = std::make_shared<Screen>()] { return std::string(); }}));
        if (replace) CHECK(addCommand({"test_self", {"close this screen"}, [] { return std::string(); }}));
        ge::commentary::removeCommand("test_self");
        CHECK(ge::commentary::commands().size() == before);
    }
}

TEST_CASE("commentary: when the game ends its commands go with it, heard or not") {
    int ran = 0;
    const std::size_t before = ge::commentary::commands().size();
    const auto held = std::make_shared<int>(0);
    REQUIRE(ge::commentary::addCommand({"test_go", {"go to the lava"}, [&ran, held] { ++ran; return std::string(); }}));
    REQUIRE(ge::commentary::addCommand({"pause", {"hold everything"}, [&ran] { ++ran; return std::string(); }}));
    Rig rig;
    rig.command("slow motion");
    CHECK(ge::appchannel::detail::timeControl().speed < 1.f);
    rig.hear(900, true);
    rig.words("go to the lava");
    rig.hear(400, false);
    rig.hear(900, true);
    rig.words("hold everything");
    rig.hear(400, false);  // both heard, and the run loop ends before its next pass
    ge::appchannel::detail::commentaryShutdown();
    CHECK(held.use_count() == 1);
    CHECK(ge::commentary::commands().size() == before);
    CHECK(commandIn("pause the game") == "pause");
    CHECK(ge::appchannel::detail::timeControl().speed == 1.f);
    rig.frame();
    CHECK(ran == 0);
    CHECK_FALSE(ge::appchannel::detail::timeControl().paused);
    CHECK(toast() == "");
    CHECK_FALSE(ge::commentary::listening());
}

TEST_CASE("commentary: what was done is told until a note has really carried it") {
    Rig rig;
    rig.command("normal speed");
    // The next burst takes the game's state while it is judged, and turns out
    // to be a command: that state goes nowhere.
    rig.hear(900, true);
    rig.frame();
    rig.words("take it easy, no: next frame");
    rig.words("next frame");
    rig.hear(1000, false);
    rig.frame();
    CHECK(rig.order() == "");
    nlohmann::json out;
    ge::appchannel::detail::commentaryPicture({{"format", "jpeg"}, {"max_side", 480}}, out);
    rig.hear(900, true);
    rig.frame();
    rig.words("too slippery");
    rig.hear(1000, false);
    rig.words("", true);
    REQUIRE(rig.order() == "(ca)");
    const std::string told = rig.sent[1].p["state"].value("Voice commands", std::string{});
    CHECK(told.find("normal speed") != std::string::npos);
    CHECK(told.find("next frame") != std::string::npos);
    rig.command("normal speed");
}

TEST_CASE("commentary: every command says what it did, whoever registered it") {
    const auto all = ge::commentary::commands();
    const auto engine = [&](const char* id) {
        return *std::find_if(all.begin(), all.end(), [&](const auto& c) { return c.id == id; });
    };
    // Each can be handed back as it was given.
    for (const auto& c : all) {
        REQUIRE_MESSAGE(bool(c.run), c.id);
        CHECK_MESSAGE(ge::commentary::addCommand(c), c.id);
    }
    Rig rig;
    REQUIRE(ge::commentary::addCommand({"help", {"what can I say"}, [] { return std::string("Ask the driver"); }}));
    rig.command("what can I say");
    CHECK(toast() == "Ask the driver");
    REQUIRE(ge::commentary::addCommand(engine("help")));
    // A list is shown five lines at a time, all of them in turn.
    rig.command("what can I say");
    const std::string list = toast();
    CHECK(list.find("take a screenshot") != std::string::npos);
    CHECK(std::count(list.begin(), list.end(), '\n') < 5);
    // Waits for each change, not for a fixed time: a busy machine oversleeps.
    ge::commentary::toast("a\nb\nc\nd\ne\nf", 0.5f);
    const std::string first = toast();
    CHECK(first == "a\nb\nc\nd\ne   (1 of 2)");
    const auto next = [&](const std::string& shown) {
        for (int i = 0; i < 1000 && toast() == shown; ++i) SDL_Delay(5);
        return toast();
    };
    const std::string second = next(first);
    CHECK(second == "f   (2 of 2)");
    CHECK(next(second) == "");

    // Paused by voice, and the microphone turned off: both are said.
    rig.command("pause the game");
    rig.command("microphone off");
    CHECK(toast().find("Microphone off") != std::string::npos);
    CHECK(toast().find("Normal speed") != std::string::npos);
    ge::commentary::setMuted(false);
}

TEST_CASE("commentary: whatever is to be seen or done wakes a game that draws on demand") {
    REQUIRE(SDL_InitSubSystem(SDL_INIT_EVENTS));
    Rig rig;
    const auto woken = [] {
        bool any = false;
        SDL_Event e;
        while (SDL_PollEvent(&e)) any |= e.type == SDL_EVENT_USER && e.user.code == ge::Context::kRedrawEventCode;
        return any;
    };
    woken();
    CHECK_FALSE(woken());
    ge::commentary::toast("Saved");
    CHECK(woken());
    for (int i = 0; i < 3; ++i) {
        rig.hear(600, true);
        CHECK_FALSE(woken());
        ge::commentary::ears::failed(rig.burst, 11);
        rig.hear(1000, false);
        CHECK(woken());  // "No command heard", and then that they are off
    }
    SDL_QuitSubSystem(SDL_INIT_EVENTS);
}

TEST_CASE("commentary: the run loop is told to draw for every command it ran, shown anew or not") {
    Rig rig;
    const auto hearOnly = [&](const std::string& w) {
        rig.hear(900, true);
        rig.words(w);
        rig.hear(1000, false);
    };
    const auto tick = [] { return ge::appchannel::detail::commentaryTick(); };
    hearOnly("next frame");
    CHECK(tick());
    CHECK_FALSE(tick());  // nothing new, nothing to draw
    const std::string shown = toast();
    hearOnly("next frame");
    CHECK(tick());  // the same words on screen, but a frame to step
    CHECK(toast() == shown);
    CHECK_FALSE(tick());
    ge::appchannel::detail::commentaryShutdown();
    CHECK_FALSE(ge::detail::screenshotFlashing());
}

TEST_CASE("commentary: what a command's handler held is let go with no lock held") {
    // A destructor that waits for another thread's command call: held under
    // either lock, that thread never gets in.
    struct Screen {
        std::shared_ptr<std::atomic<int>> blocked;
        ~Screen() {
            auto done = std::make_shared<std::promise<void>>();
            auto in = done->get_future();
            std::thread([done] {
                ge::commentary::removeCommand("test_elsewhere");
                done->set_value();
            }).detach();
            if (in.wait_for(std::chrono::seconds(2)) != std::future_status::ready) ++*blocked;
        }
    };
    const auto blocked = std::make_shared<std::atomic<int>>(0);
    const auto add = [&](const char* id, const char* say) {
        auto screen = std::make_shared<Screen>();
        screen->blocked = blocked;
        return ge::commentary::addCommand({id, {say}, [screen] { return std::string(); }});
    };
    const auto plain = [] { return std::string(); };
    REQUIRE(add("test_held", "close this screen"));
    ge::commentary::removeCommand("test_held");
    CHECK(*blocked == 0);  // removed
    REQUIRE(add("test_held", "close this screen"));
    REQUIRE(ge::commentary::addCommand({"test_held", {"close this screen"}, plain}));
    CHECK(*blocked == 0);  // replaced
    REQUIRE(add("test_held", "close this screen"));
    ge::appchannel::detail::commentaryShutdown();
    CHECK(*blocked == 0);  // at the game's end
    Rig rig;  // a listen of its own: the end of the game closes the microphone
    const std::size_t before = ge::commentary::commands().size();
    auto screen = std::make_shared<Screen>();
    screen->blocked = blocked;
    REQUIRE(ge::commentary::addCommand({"test_self", {"go to the lava"}, [screen] {
        ge::commentary::removeCommand("test_self");
        return std::string();
    }}));
    screen.reset();
    rig.command("go to the lava");
    CHECK(ge::commentary::commands().size() == before);  // it ran
    CHECK(*blocked == 0);  // gone by its own handler
}

TEST_CASE("commentary: a command the game got to too late is not sprung on the player") {
    int ran = 0;
    REQUIRE(ge::commentary::addCommand({"test_go", {"go to the lava"}, [&ran] { ++ran; return std::string(); }}));
    {
        Rig rig;
        const auto hearThenFrame = [&](std::uint64_t ago) {
            rig.hear(900, true);
            rig.words("go to the lava");
            rig.hear(1000, false);
            ge::commentary::testing::ageHeard(ago);
            rig.frame();
        };
        hearThenFrame(4000);  // late, and not too late
        CHECK(ran == 1);
        hearThenFrame(5001);
        CHECK(ran == 1);
        CHECK(toast().find("Too late for \"go to the lava\"") != std::string::npos);
    }
    ge::commentary::removeCommand("test_go");
}

TEST_CASE("commentary: a step stays pending, so a frame is drawn, until a frame has run it") {
    Rig rig;
    ge::Context ctx(64, 64, ge::DeviceClass::Desktop, ":memory:", "");
    CHECK_FALSE(ge::appchannel::detail::stepPending(ctx));
    rig.command("next frame");
    CHECK(ge::appchannel::detail::stepPending(ctx));
    CHECK(ge::appchannel::applyTimeControl(ctx, 0.5f) > 0.f);
    CHECK_FALSE(ge::appchannel::detail::stepPending(ctx));
    ge::appchannel::detail::commentaryShutdown();
    CHECK_FALSE(ge::detail::screenshotFlashing());
}

TEST_CASE("commentary: a capture cancelled as it is armed leaves nothing armed") {
    // A picture an earlier case asked for may still be waiting for a frame.
    ge::appchannel::detail::commentaryShutdown();
    std::atomic<bool> over{false};
    std::thread canceller([&] {
        while (!over) ge::detail::cancelScreenshot();
    });
    std::vector<std::uint8_t> rgba;
    int w = 0, h = 0, stuck = 0;
    for (int i = 0; i < 20000 && !stuck; ++i) {
        if (i % 2) ge::detail::captureFrameRGBA(rgba, w, h);
        else ge::detail::captureFrameRGBASync([] {}, rgba, w, h);
        stuck += ge::detail::screenshotArmed();
    }
    over = true;
    canceller.join();
    CHECK(stuck == 0);
    CHECK_FALSE(ge::detail::screenshotArmed());
}

TEST_CASE("commentary pictures: shrunk whole, captioned, and within the size asked for") {
    const auto noise = [](int w, int h) {
        pic::Image i{std::vector<std::uint8_t>(std::size_t(w) * std::size_t(h) * 4, 255), w, h};
        std::uint32_t r = 1;
        for (std::size_t k = 0; k < i.rgba.size(); ++k)
            if (k % 4 != 3) i.rgba[k] = std::uint8_t((r = r * 1664525 + 1013904223) >> 24);
        return i;
    };
    const pic::Image half = pic::shrink(noise(1340, 800), 700);
    CHECK(half.w == 670);
    CHECK(half.h == 400);
    CHECK(pic::shrink(noise(60, 40), 480).w == 60);

    const pic::Image wide = pic::sheet({{noise(640, 300), "Asked for at 00:42"}, {noise(640, 300), "Asked for at 00:50"}});
    CHECK(wide.w == 640);
    CHECK(wide.h == 2 * (300 + 20));
    CHECK(wide.rgba.size() == std::size_t(wide.w) * std::size_t(wide.h) * 4);
    const pic::Image tall = pic::sheet({{noise(300, 640), "a"}, {noise(300, 640), "b"}});
    CHECK(tall.w == 600);
    CHECK(tall.h == 660);

    int w = 0, h = 0;
    const auto jpeg = pic::sheetJpeg({{noise(1200, 540), "a"}, {noise(1200, 540), "b"}, {noise(1200, 540), "c"}}, 180000, w, h);
    CHECK(jpeg.size() > 1000);
    CHECK(jpeg.size() <= 180000);
    CHECK(w > 0);
}

#endif // NDEBUG
