// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// The recorder behind "take a video ten seconds" (commentary_clip.h), with an
// encoder that only counts: how long a clip is, what it does with a frame it
// cannot take, that a failure is told, and that one recording is never taken
// for another.

#include <doctest.h>

#ifndef NDEBUG

#include "commentary_clip.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace clip = ge::commentary::clip;
namespace fs = std::filesystem;

namespace {

// A directory this test made, and the only one it removes. The recorder does
// delete files, so no test may give it a path anywhere else.
struct TempDir {
    fs::path at;
    TempDir() {
        std::random_device random;
        do at = fs::temp_directory_path() / ("ge-clip-test-" + std::to_string(random()));
        while (!fs::create_directory(at));
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(at, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    fs::path file(const std::string& name, const std::string& text = "x") const {
        std::ofstream(at / name, std::ios::binary) << text;
        return at / name;
    }
    std::set<std::string> names() const {
        std::set<std::string> out;
        for (const auto& e : fs::directory_iterator(at)) out.insert(e.path().filename().string());
        return out;
    }
};

struct Seen {
    std::string path;
    clip::Size size;
    std::vector<std::int64_t> pts;
    bool ended = false, abandoned = false;
    bool beginFails = false;
    int failAtFrame = -1;
    std::uintmax_t growth = 0;  // bytes the file gets longer by, each frame
};

class Counting final : public clip::Encoder {
public:
    explicit Counting(Seen& s) : s_(s) {}
    bool begin(const std::string& path, clip::Size size, int, int, std::string& why) override {
        s_.path = path;
        s_.size = size;
        std::ofstream(path, std::ios::binary) << "x";  // as a muxer does, before anything can fail
        if (s_.beginFails) why = "the codec said no";
        return !s_.beginFails;
    }
    bool frame(const std::uint8_t*, std::size_t bytes, std::int64_t ptsUs, std::string& why) override {
        CHECK(bytes == std::size_t(s_.size.w) * s_.size.h * 3 / 2);
        if (int(s_.pts.size()) == s_.failAtFrame) {
            why = "the codec broke";
            return false;
        }
        s_.pts.push_back(ptsUs);
        if (s_.growth) fs::resize_file(s_.path, s_.growth * s_.pts.size());  // sparse: no disk is used
        return true;
    }
    bool end(std::string&) override { return s_.ended = true; }
    void abandon() override { s_.abandoned = true; }

private:
    Seen& s_;
};

// A recorder whose encoder thread is this test: jobs run when it says so.
struct Set {
    TempDir dir;
    Seen seen;
    std::vector<std::function<void()>> jobs;
    std::vector<clip::Result> done;
    bool held = false;  // jobs wait for run()
    clip::Recorder rec{[this](std::string&) { return std::make_unique<Counting>(seen); },
                       [this](std::function<void()> j) { held ? jobs.push_back(std::move(j)) : j(); },
                       [this](clip::Result r) { done.push_back(std::move(r)); }};
    std::string why;  // of the last start() refused
    const std::uint8_t px[16] = {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255};

    std::string path(const std::string& name = "clip.mp4") const { return (dir.at / name).string(); }
    bool start(int seconds, std::uint64_t ms, const std::string& name = "clip.mp4") {
        return rec.start({name, path(name), seconds, std::int64_t(ms)}, ms, why);
    }
    void run() {
        auto now = std::move(jobs);
        jobs.clear();
        for (auto& j : now) j();
    }
    // One drawn frame of 200 by 100 at `ms`; whether it was filmed.
    bool draw(std::uint64_t ms, int fw = 200, int fh = 100) {
        clip::Size ask;
        if (!rec.wants(ms, fw, fh, ask)) return false;
        rec.frame(px, 2, 2, ms);
        return true;
    }
};

} // namespace

TEST_CASE("clip: the size is small, even, and the frame's shape") {
    CHECK(clip::fit(2076, 2152) == clip::Size{926, 960});
    CHECK(clip::fit(2400, 1080) == clip::Size{960, 432});
    CHECK(clip::fit(641, 479) == clip::Size{640, 478});
    CHECK(clip::fit(3, 1).w >= 2);
    CHECK(clip::fit(3, 1).h >= 2);
}

TEST_CASE("clip: ten seconds when no number is said, thirty at most, one at least") {
    CHECK(clip::seconds(-1) == clip::kDefaultSeconds);
    CHECK(clip::seconds(0) == 1);
    CHECK(clip::seconds(7) == 7);
    CHECK(clip::seconds(45) == clip::kMaxSeconds);
}

TEST_CASE("clip: white is white in I420, at the size asked") {
    const std::uint8_t px[16] = {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255};
    std::vector<std::uint8_t> out;
    clip::toI420(px, 2, 2, {4, 2}, out);
    REQUIRE(out.size() == 12);
    for (int i = 0; i < 8; ++i) CHECK(out[i] == 235);
    for (int i = 8; i < 12; ++i) CHECK(out[i] == 128);
}

TEST_CASE("clip: as long as was asked by the clock, however few frames were drawn") {
    Set s;
    REQUIRE(s.start(2, 500));
    CHECK(s.rec.secondsLeft(600) == 2);
    // A game that draws on demand: half a second of frames, then nothing.
    int filmed = 0;
    for (std::uint64_t t = 1000; t < 1500; t += 8) filmed += s.draw(t);
    CHECK(filmed >= 14);  // thirty a second, not every frame drawn
    CHECK(filmed <= 16);
    CHECK(s.rec.secondsLeft(1100) == 2);
    CHECK(s.rec.secondsLeft(2500) == 1);
    s.rec.tick(2999);
    CHECK(s.done.empty());
    s.rec.tick(3000);
    REQUIRE(s.done.size() == 1);
    CHECK(s.done[0].ok);
    CHECK(s.done[0].why.empty());
    CHECK(s.done[0].ms == 2000);
    CHECK(s.done[0].frames == filmed + 1);  // the last one held to the end
    CHECK(s.done[0].size == clip::Size{200, 100});
    CHECK(s.seen.ended);
    CHECK(s.seen.pts.front() == 0);
    CHECK_FALSE(s.rec.recording());
    CHECK(s.rec.secondsLeft(3000) == -1);
    CHECK_FALSE(s.draw(3010));
}

TEST_CASE("clip: one at a time, and a second is told how long is left") {
    Set s;
    REQUIRE(s.start(10, 0));
    REQUIRE(s.draw(100));
    CHECK_FALSE(s.start(5, 4100));
    CHECK(s.why == "Already recording: 6 s left");
    // Stopped by voice: what there is, kept.
    CHECK(s.rec.stop(4100));
    REQUIRE(s.done.size() == 1);
    CHECK(s.done[0].ok);
    CHECK(s.done[0].ms == 4000);
    CHECK_FALSE(s.rec.stop(4200));
}

TEST_CASE("clip: a frame the encoder has no room for is dropped, not queued") {
    Set s;
    s.held = true;
    REQUIRE(s.start(1, 0));
    int filmed = 0;
    for (std::uint64_t t = 0; t < 400; t += 40) filmed += s.draw(t);
    CHECK(filmed == clip::kMaxWaiting);
    s.run();
    CHECK(s.draw(400));
    s.rec.tick(1000);
    s.run();
    REQUIRE(s.done.size() == 1);
    CHECK(s.done[0].ok);
    CHECK(s.done[0].dropped == 10 - clip::kMaxWaiting);
}

TEST_CASE("clip: a screen that changes shape ends it there, and says so") {
    Set s;
    REQUIRE(s.start(10, 0));
    REQUIRE(s.draw(0));
    REQUIRE(s.draw(1000));
    CHECK_FALSE(s.draw(1100, 100, 200));
    REQUIRE(s.done.size() == 1);
    CHECK(s.done[0].ok);
    CHECK(s.done[0].why == "the screen changed shape");
    CHECK(s.done[0].ms == 1100);
}

TEST_CASE("clip: an encoder that fails is told, with its reason, and no clip is claimed") {
    SUBCASE("at the start") {
        Set s;
        s.seen.beginFails = true;
        REQUIRE(s.start(10, 0));
        s.draw(0);
        s.rec.tick(50);
        REQUIRE(s.done.size() == 1);
        CHECK_FALSE(s.done[0].ok);
        CHECK(s.done[0].why == "the codec said no");
    }
    SUBCASE("part way") {
        Set s;
        s.seen.failAtFrame = 2;
        REQUIRE(s.start(10, 0));
        for (std::uint64_t t = 0; t < 200; t += 40) s.draw(t);
        s.rec.tick(200);
        REQUIRE(s.done.size() == 1);
        CHECK_FALSE(s.done[0].ok);
        CHECK(s.done[0].why == "the codec broke");
        CHECK_FALSE(s.seen.ended);
        CHECK(s.seen.abandoned);
    }
    SUBCASE("no encoder at all") {
        TempDir dir;
        std::vector<clip::Result> done;
        clip::Recorder rec([](std::string& why) { why = "no video encoder here yet"; return nullptr; },
                           [](std::function<void()> j) { j(); }, [&](clip::Result r) { done.push_back(std::move(r)); });
        std::string why;
        const std::uint8_t px[4] = {};
        REQUIRE(rec.start({"clip.mp4", (dir.at / "clip.mp4").string(), 3, 0}, 0, why));
        clip::Size ask;
        REQUIRE(rec.wants(0, 10, 10, ask));
        rec.frame(px, 1, 1, 0);
        rec.tick(40);
        REQUIRE(done.size() == 1);
        CHECK_FALSE(done[0].ok);
        CHECK(done[0].why == "no video encoder here yet");
    }
}

TEST_CASE("clip: with nothing drawn there is nothing to film, and that is said") {
    Set s;
    REQUIRE(s.start(5, 0));
    s.rec.tick(clip::kFirstFrameMs - 1);
    CHECK(s.done.empty());
    s.rec.tick(clip::kFirstFrameMs);
    REQUIRE(s.done.size() == 1);
    CHECK_FALSE(s.done[0].ok);
    CHECK(s.done[0].why == "no frame was drawn");
}

TEST_CASE("clip: an abandoned clip is dropped without a word") {
    Set s;
    REQUIRE(s.start(5, 0));
    s.draw(0);
    s.rec.abandon();
    s.rec.tick(6000);
    CHECK(s.done.empty());
    CHECK(s.seen.abandoned);
    CHECK_FALSE(s.rec.recording());
    CHECK(s.dir.names().empty());
}

TEST_CASE("clip: a file the recorder did not make is never removed or written over") {
    for (const char* how : {"encoder fails", "abandoned", "nothing drawn"}) {
        CAPTURE(std::string(how));
        Set s;
        const fs::path theirs = s.dir.file("clip.mp4", "somebody's own video");
        s.seen.beginFails = std::string(how) == "encoder fails";
        REQUIRE(s.start(1, 0));
        if (std::string(how) != "nothing drawn") s.draw(0);
        if (std::string(how) == "abandoned") s.rec.abandon();
        s.rec.tick(clip::kFirstFrameMs);
        for (const auto& r : s.done) CHECK_FALSE(r.ok);
        std::string text;
        std::getline(std::ifstream(theirs) >> std::ws, text);
        CHECK(text == "somebody's own video");
    }
    // Its own, half made, does go.
    Set s;
    s.seen.failAtFrame = 1;
    REQUIRE(s.start(1, 0));
    s.draw(0);
    CHECK(s.dir.names().size() == 1);
    s.draw(100);
    s.rec.tick(200);
    REQUIRE(s.done.size() == 1);
    CHECK(s.dir.names().empty());
}

TEST_CASE("clip: until the last one is saved another is refused, and each answer is about its own") {
    // Every way a recording ends.
    for (const char* how : {"time", "stop", "shape", "encoder", "left", "abandoned"}) {
        const std::string end = how;
        CAPTURE(end);
        Set s;
        s.held = true;
        if (end == "encoder") s.seen.failAtFrame = 1;
        REQUIRE(s.start(1, 0, "first.mp4"));
        REQUIRE(s.draw(0));
        REQUIRE(s.draw(100));
        if (end == "encoder") s.run();
        if (end == "time") s.rec.tick(1000);
        else if (end == "stop") s.rec.stop(200);
        else if (end == "shape") s.draw(200, 100, 200);
        else if (end == "encoder") s.rec.tick(200);
        else if (end == "left") s.rec.suspend("the game left the screen");
        else s.rec.abandon();
        // Its file is still being written.
        CHECK_FALSE(s.rec.recording());
        CHECK(s.rec.ending());
        CHECK_FALSE(s.start(7, 1100, "second.mp4"));
        CHECK(s.why == "Still saving the last video: say it again");
        s.run();
        CHECK_FALSE(s.rec.ending());
        REQUIRE(s.done.size() == (end == "abandoned" ? 0 : 1));
        s.seen = {};
        REQUIRE(s.start(7, 1200, "second.mp4"));
        REQUIRE(s.draw(1200));
        s.rec.tick(8200);
        s.run();
        REQUIRE(s.done.size() == (end == "abandoned" ? 1 : 2));
        if (end != "abandoned") {
            CHECK(s.done[0].take->name == "first.mp4");
            CHECK(s.done[0].take->seconds == 1);
            CHECK(s.done[0].ok == (end != "encoder"));
        }
        CHECK(s.done.back().ok);
        CHECK(s.done.back().take->name == "second.mp4");
        CHECK(s.done.back().take->tMs == 1200);
        CHECK(s.done.back().ms == 7000);
    }
}

TEST_CASE("clip: a game that leaves the screen ends it at the last tick, with none of the time away") {
    Set s;
    REQUIRE(s.start(10, 0));
    REQUIRE(s.draw(0));
    REQUIRE(s.draw(900));
    s.rec.tick(1000);
    CHECK(s.rec.suspend("the game left the screen"));
    REQUIRE(s.done.size() == 1);
    CHECK(s.done[0].ok);
    CHECK(s.done[0].why == "the game left the screen");
    CHECK(s.done[0].ms == 1000);
    // Back a minute later: nothing goes on, and a new one may begin.
    CHECK_FALSE(s.draw(61000));
    s.rec.tick(61000);
    CHECK(s.done.size() == 1);
    CHECK_FALSE(s.rec.suspend("the game left the screen"));
    CHECK(s.start(5, 61000, "next.mp4"));
    // Before a frame was drawn there is nothing to keep, for the same reason.
    s.rec.suspend("the game left the screen");
    REQUIRE(s.done.size() == 2);
    CHECK_FALSE(s.done[1].ok);
    CHECK(s.done[1].why == "the game left the screen");
}

TEST_CASE("clip: an encoder that will not hold the last frame leaves a shorter clip, and that is said") {
    Set s;
    s.seen.failAtFrame = 2;
    REQUIRE(s.start(5, 0));
    REQUIRE(s.draw(0));
    REQUIRE(s.draw(1000));
    s.rec.tick(5000);
    REQUIRE(s.done.size() == 1);
    CHECK(s.done[0].ok);
    CHECK(s.done[0].ms == 1033);
    CHECK(s.done[0].why == "the codec broke");
}

TEST_CASE("clip: one that grows as big as can be sent ends there, and says so") {
    Set s;
    s.seen.growth = std::uintmax_t(1) << 20;
    REQUIRE(s.start(30, 0));
    for (std::uint64_t t = 0; t < 30000 && s.done.empty(); t += 40) {
        s.draw(t);
        s.rec.tick(t);
    }
    REQUIRE(s.done.size() == 1);
    CHECK(s.done[0].ok);
    CHECK(s.done[0].why == "it is as big as can be sent");
    CHECK(s.done[0].ms < 1000);
    CHECK(fs::file_size(s.path()) <= clip::kMaxBytes);
}

TEST_CASE("clip: no two have a name in common, and only old clips are cleared away") {
    std::set<std::string> names;
    for (int i = 0; i < 100; ++i) names.insert(clip::clipName());
    CHECK(names.size() == 100);
    for (const auto& n : names) {
        CHECK(n.size() <= 61);  // what the Mac accepts
        CHECK(n.starts_with("playtest-clip-"));
        CHECK(n.ends_with(".mp4"));
        CHECK(clip::isClipName(n));  // what it makes, prune() knows as its own
    }
    TempDir dir;
    const auto now = fs::file_time_type::clock::now();
    std::vector<std::string> clips(names.begin(), std::next(names.begin(), 6));
    clips.push_back("playtest-clip-3.mp4");  // as they were named before
    for (int i = 0; i < int(clips.size()); ++i)
        fs::last_write_time(dir.file(clips[i]), now - std::chrono::hours(i));
    // Not ours, though each looks like it: a name ours() takes is a file
    // prune() may delete, so it takes only what clipName() makes (or made).
    const std::vector<std::string> others = {
        "other.mp4", "playtest-clip-notes.txt", "playtest-clip-my own.mp4", "playtest-clip-.mp4",
        "playtest-clip-deadbeef.mp4", "playtest-clip-12.mp4", "playtest-clip-7.mp4", "playtest-clip---.mp4",
        "playtest-clip-20261228-221442-9F3A01C7.mp4", "playtest-clip-20261228-221442-9f3a01c.mp4",
        "playtest-clip-20261228-221442-9f3a01c7a.mp4", "playtest-clip-2026122-8221442-9f3a01c7.mp4",
        "playtest-clip-20261228-221442-9f3a01c7.mp4.part", "playtest-clip-x0261228-221442-9f3a01c7.mp4"};
    // A numbered one from before, old enough to go: those are still ours.
    fs::last_write_time(dir.file("playtest-clip-0.mp4"), now - std::chrono::hours(50));
    for (const auto& other : others) fs::last_write_time(dir.file(other), now - std::chrono::hours(100));
    // The oldest is the one just made, by a clock set back since.
    clip::prune(dir.at.string(), clips[6], 5);
    std::set<std::string> left(others.begin(), others.end());
    left.insert({clips[0], clips[1], clips[2], clips[3], clips[6]});
    CHECK(dir.names() == left);
}

#endif  // NDEBUG
