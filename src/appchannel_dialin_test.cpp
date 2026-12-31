// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Dial-in: with a baked SPYDER_DIAL and no launch-injected
// SPYDER_APP_CHANNEL, the app opens the ordinary app channel itself, names
// its bundle and device in hello, and dials again after the link drops.
// A fake spyder stands in for the daemon; the frames are the real wire.

#include <ge/appchannel.h>

#include "appchannel_internal.h"
#include "commentary_testing.h"
#include "peer_proof.h"

#include <doctest.h>

#include <nlohmann/json.hpp>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <future>
#include <memory>
#include <string>
#include <vector>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#ifndef NDEBUG

namespace {

int listenLoopback(int* port) {
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = 0;
    REQUIRE(::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0);
    REQUIRE(::listen(fd, 4) == 0);
    socklen_t len = sizeof a;
    ::getsockname(fd, reinterpret_cast<sockaddr*>(&a), &len);
    *port = ntohs(a.sin_port);
    return fd;
}

// Accept within timeoutMs, or -1.
int acceptWithin(int lfd, int timeoutMs) {
    pollfd p{lfd, POLLIN, 0};
    if (::poll(&p, 1, timeoutMs) <= 0) return -1;
    return ::accept(lfd, nullptr, nullptr);
}

bool readAll(int fd, uint8_t* p, size_t n) {
    while (n) {
        ssize_t r = ::recv(fd, p, n, 0);
        if (r <= 0) return false;
        p += r;
        n -= size_t(r);
    }
    return true;
}

nlohmann::json readFrame(int fd) {
    uint8_t h[4];
    REQUIRE(readAll(fd, h, 4));
    const uint32_t len = h[0] | (h[1] << 8) | (h[2] << 16) | (uint32_t(h[3]) << 24);
    std::vector<uint8_t> body(len);
    REQUIRE(readAll(fd, body.data(), len));
    return nlohmann::json::from_msgpack(body);
}

void writeFrame(int fd, const nlohmann::json& j) {
    const auto body = nlohmann::json::to_msgpack(j);
    const uint32_t len = uint32_t(body.size());
    const uint8_t h[4] = {uint8_t(len), uint8_t(len >> 8), uint8_t(len >> 16), uint8_t(len >> 24)};
    REQUIRE(::send(fd, h, 4, 0) == 4);
    REQUIRE(::send(fd, body.data(), body.size(), 0) == ssize_t(body.size()));
}

const unsigned char* kSpyderSeed = reinterpret_cast<const unsigned char*>("this Mac's spyder, private half");  // 31 + NUL
const unsigned char* kOtherSeed = reinterpret_cast<const unsigned char*>("somebody else's spyder, not ours");

// A spyder's answer to `hello`; `proof` null sends none.
void ack(int fd, const nlohmann::json& hello, const nlohmann::json& proof = nullptr) {
    nlohmann::json result{{"spyder_version", "fake"}, {"accepted_methods", nlohmann::json::array()}};
    if (!proof.is_null()) result["proof"] = proof;
    writeFrame(fd, {{"id", hello["id"]}, {"result", result}});
}

nlohmann::json proofFor(const unsigned char* seed, std::string_view role, const nlohmann::json& hello) {
    namespace peer = ge::appchannel::peer;
    return {{"role", role},
            {"sig", peer::signForTest(seed, peer::statement(role, hello["params"]["bundle_id"].get<std::string>(),
                                                            hello["params"]["nonce"].get<std::string>()))}};
}

nlohmann::json request(int fd, int id, const char* method, const nlohmann::json& params = nlohmann::json::object()) {
    writeFrame(fd, {{"id", id}, {"method", method}, {"params", params}});
    for (;;) {
        auto f = readFrame(fd);  // skip pushes
        if (f.contains("id") && f["id"] == id && !f.contains("method")) return f;
    }
}

// Every power is refused on fd, and none of it happened.
void checkServedNothing(int fd) {
    int id = 900;
    CHECK(request(fd, id++, "ping").contains("result"));
    for (const char* m : {"commentary_heard", "commentary_set", "commentary_feed", "commentary_status", "screenshot_app",
                          "input_inject", "state_query", "save_state", "tweak_list", "review_step", "game_own"}) {
        CAPTURE(m);
        const auto f = request(fd, id++, m, {{"ready", true}, {"ttl_ms", 5000}, {"on", true}, {"slice", "layout"}});
        REQUIRE(f.contains("error"));
        CHECK(f["error"]["code"] == -32005);
    }
    CHECK(ge::appchannel::detail::invokeMethodForTest("commentary_status", nlohmann::json::object())["leased"] == false);
    CHECK(ge::appchannel::detail::voicePeer() == ge::appchannel::detail::VoicePeer::Unproven);
}

void checkCommentaryShutdown(int fd) {
    namespace d = ge::appchannel::detail;
    namespace ct = ge::commentary::testing;
    using namespace std::chrono_literals;

    // Substitute the recogniser only. Commentary's pushes use the real
    // sender, including the note held while the recogniser is still working.
    ct::listen({}, {[](std::string&) { return true; }, [](int, const auto&) { return true; },
                    [](int, const std::int16_t*, std::size_t) {}, [](int) {}, [](int) {}});
    std::vector<std::int16_t> pcm(16000);
    ct::hear(pcm.data(), pcm.size());
    for (std::size_t i = 0; i < pcm.size(); ++i) {
        const double phase = 2 * 3.14159265 * 130 * double(i) / 16000;
        double sample = 0;
        for (int h = 1; h <= 8; ++h) sample += std::sin(h * phase) / h;
        pcm[i] = std::int16_t(5000 * sample);
    }
    ct::hear(pcm.data(), pcm.size());

    // Hold the last frame after it has left the queue. Returning at that
    // point would lose it if the process exited as soon as shutdown returned.
    auto writing = std::make_shared<std::promise<void>>();
    auto lastWrite = writing->get_future();
    std::promise<void> release;
    d::setBeforePushWriteForTest([writing, allowed = release.get_future().share()](const nlohmann::json& f) {
        if (f["method"] == "mic_state" && f["params"]["state"] == "off") {
            writing->set_value();
            allowed.wait();
        }
    });
    auto shutdown = std::async(std::launch::async, d::commentaryShutdown);
    const auto reachedLastWrite = lastWrite.wait_for(2s);
    const auto shutdownWhileWriting = shutdown.wait_for(25ms);
    release.set_value();
    shutdown.get();
    d::setBeforePushWriteForTest({});
    ct::stop();
    REQUIRE(reachedLastWrite == std::future_status::ready);
    CHECK(shutdownWhileWriting == std::future_status::timeout);

    timeval readTimeout{2, 0};
    REQUIRE(::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &readTimeout, sizeof readTimeout) == 0);
    bool speechOpen = false, sentSpeech = false, speechClosed = false;
    for (;;) {
        const auto f = readFrame(fd);
        if (f["method"] == "mic_speech") {
            if (f["params"]["on"] == true) speechOpen = true;
            else speechClosed = true;
        } else if (f["method"] == "mic") {
            CHECK(speechOpen);
            CHECK_FALSE(speechClosed);
            sentSpeech = sentSpeech || !f["params"]["pcm"].get_binary().empty();
        } else if (f["method"] == "mic_state" && f["params"]["state"] == "off") {
            break;
        }
    }
    CHECK(sentSpeech);
    CHECK(speechClosed);
}

} // namespace

TEST_CASE("dial-in: a baked SPYDER_DIAL opens the app channel and redials after a drop") {
    int port = 0;
    const int lfd = listenLoopback(&port);
    // A stale launch address rides along (Android relaunches a task with its
    // original intent, long after the spyder that launched it went away): a
    // port nothing listens on. The launch leg gets three attempts before
    // the standing dial-in takes over.
    int deadPort = 0;
    ::close(listenLoopback(&deadPort));
    ::setenv("SPYDER_APP_CHANNEL", ("127.0.0.1:" + std::to_string(deadPort)).c_str(), 1);
    ::setenv("SPYDER_APP_CHANNEL_TOKEN", "0123456789abcdef0123456789abcdef", 1);
    ::setenv("SPYDER_DIAL", ("127.0.0.1:" + std::to_string(port)).c_str(), 1);
    ::setenv("GE_BUNDLE_ID", "com.example.dialin", 1);
    ::setenv("GE_DEVICE_MODEL", "Test Phone", 1);
    ::setenv("SPYDER_KEY", ge::appchannel::peer::publicKeyForTest(kSpyderSeed).c_str(), 1);
    ge::appchannel::registerMethod("game_own", [](const nlohmann::json&) { return nlohmann::json{{"cheat", true}}; });

    ge::appchannel::installFromEnv("dialin-test", "7");

    // First connection: the ordinary hello, plus the dial-in identity.
    int c1 = acceptWithin(lfd, 30000);
    REQUIRE(c1 >= 0);
    CHECK(ge::appchannel::detail::launchConnectAttemptsForTest() == 3);
    auto hello = readFrame(c1);
    CHECK(hello["method"] == "hello");
    CHECK_FALSE(hello["params"].contains("launch_proof"));
    CHECK(hello.dump().find("0123456789abcdef0123456789abcdef") == std::string::npos);
    CHECK(hello["params"]["app_name"] == "dialin-test");
    CHECK(hello["params"]["bundle_id"] == "com.example.dialin");
    CHECK(hello["params"]["device"]["model"] == "Test Phone");
    CHECK(hello["params"]["nonce"].get<std::string>().size() == 64);
    // Whoever answers the address can say it is spyder. Saying so opens
    // nothing: not the microphone, not input, not the screen, not the game.
    ack(c1, hello);
    checkServedNothing(c1);

    // spyder restarts: the app comes back on its own.
    ::close(c1);
    int c2 = acceptWithin(lfd, 10000);
    REQUIRE(c2 >= 0);
    auto again = readFrame(c2);
    CHECK(again["method"] == "hello");
    CHECK(again["params"]["bundle_id"] == "com.example.dialin");
    CHECK(again["params"]["nonce"] != hello["params"]["nonce"]);
    // A proof by another key opens nothing either.
    ack(c2, again, proofFor(kOtherSeed, "dial-in:tailnet", again));
    checkServedNothing(c2);
    // The receiver handles frames in order: once a ping is answered, the hello
    // ack before it has opened the channel for calls.
    writeFrame(c2, {{"id", 44}, {"method", "ping"}, {"params", nlohmann::json::object()}});
    for (auto f = readFrame(c2); !f.contains("id") || f["id"] != 44;) f = readFrame(c2);

    // The self-updater still talks to it: an update carries its own proof, the
    // APK's signer (ge.GeDevUpdate), and is how a build with an old key is
    // replaced.
    // 🎯T254 App → spyder calls: the reply (or error) reaches the caller, and a
    // caller still waiting when the link drops is released, not left hanging.
    auto callOn = [](const char* method, nlohmann::json* result, std::string* err) {
        return std::async(std::launch::async, [=] {
            return ge::appchannel::detail::call(method, nlohmann::json::object(), result, err, 5000);
        });
    };
    auto nextRequest = [&](int fd) {
        for (;;) {
            auto f = readFrame(fd);
            if (f.contains("id") && f.contains("method")) return f;
        }
    };
    {
        nlohmann::json result;
        std::string err;
        auto pending = callOn("build_offer", &result, &err);
        auto req = nextRequest(c2);
        CHECK(req["method"] == "build_offer");
        writeFrame(c2, {{"id", req["id"]}, {"result", {{"version", 9}}}});
        CHECK(pending.get());
        CHECK(result["version"] == 9);
    }
    {
        nlohmann::json result;
        std::string err;
        auto pending = callOn("build_chunk", &result, &err);
        auto req = nextRequest(c2);
        writeFrame(c2, {{"id", req["id"]}, {"error", {{"code", -32600}, {"message", "build superseded"}}}});
        CHECK_FALSE(pending.get());
        CHECK(err == "build superseded");
    }
    {
        nlohmann::json result;
        std::string err;
        auto pending = callOn("build_chunk", &result, &err);
        (void)nextRequest(c2);
        ::close(c2);  // drop with the call outstanding
        CHECK_FALSE(pending.get());
        CHECK(err == "channel closed");
    }
    {
        // A call while the link is down fails at once instead of waiting out
        // its timeout (calls open and close under the call lock).
        nlohmann::json result;
        std::string err;
        CHECK_FALSE(ge::appchannel::detail::call("build_offer", nlohmann::json::object(), &result, &err, 5000));
        CHECK(err == "channel not live");
    }

    // Frames of the wrong shape are refused or ignored; none ends the
    // process or the session.
    int c3 = acceptWithin(lfd, 10000);
    REQUIRE(c3 >= 0);
    auto third = readFrame(c3);
    REQUIRE(third["method"] == "hello");
    // spyder's real signature, seen on an earlier connection: its nonce is
    // spent, and it opens nothing.
    writeFrame(c3, {{"id", third["id"]}, {"result", {{"spyder_version", 3}, {"accepted_methods", nlohmann::json::array()},
                                                     {"proof", proofFor(kSpyderSeed, "dial-in:tailnet", hello)}}}});
    checkServedNothing(c3);
    // Nor does a second answer, a good one, on a connection already judged.
    ack(c3, third, proofFor(kSpyderSeed, "dial-in:tailnet", third));
    checkServedNothing(c3);
    writeFrame(c3, 5);                                          // not a map
    writeFrame(c3, nlohmann::json::array({1, 2}));               // not a map
    writeFrame(c3, {{"method", 12}});                            // push, method not a string
    writeFrame(c3, {{"method", "build_offered"}, {"params", "x"}});
    writeFrame(c3, {{"id", 77}, {"method", nlohmann::json::array()}});
    auto refusal = readFrame(c3);
    while (!refusal.contains("id") || refusal["id"] != 77) refusal = readFrame(c3);
    CHECK(refusal.contains("error"));
    {
        nlohmann::json result;
        std::string err;
        auto pending = callOn("build_chunk", &result, &err);
        auto req = nextRequest(c3);
        writeFrame(c3, {{"id", req["id"]}, {"error", {{"message", 5}}}});  // message not a string
        CHECK_FALSE(pending.get());
        CHECK(err == "spyder error");
    }
    writeFrame(c3, {{"id", 43}, {"method", "ping"}, {"params", nlohmann::json::object()}});
    auto pong3 = readFrame(c3);
    while (!pong3.contains("id") || pong3["id"] != 43) pong3 = readFrame(c3);
    CHECK(pong3.contains("result"));
    ::close(c3);

    // A launch listener's proof, relayed to the dial-in.
    int c4 = acceptWithin(lfd, 10000);
    REQUIRE(c4 >= 0);
    auto fourth = readFrame(c4);
    ack(c4, fourth, proofFor(kSpyderSeed, "launch", fourth));
    checkServedNothing(c4);
    ::close(c4);

    // The owner's spyder: served, and its lease counts.
    int c5 = acceptWithin(lfd, 10000);
    REQUIRE(c5 >= 0);
    auto fifth = readFrame(c5);
    ack(c5, fifth, proofFor(kSpyderSeed, "dial-in:tailnet", fifth));
    CHECK(request(c5, 60, "tweak_list").contains("result"));
    const auto leased = request(c5, 61, "commentary_heard", {{"ready", true}, {"ttl_ms", 5000}});
    REQUIRE(leased.contains("result"));
    CHECK(leased["result"]["leased"] == true);
    CHECK(ge::appchannel::detail::voicePeer() == ge::appchannel::detail::VoicePeer::Owner);
    checkCommentaryShutdown(c5);
    // The receiver closes its end only after commentaryChannelDown has run.
    // Wait for that before another test can open a listen of its own.
    REQUIRE(::shutdown(c5, SHUT_WR) == 0);
    char leftover[256];
    ssize_t n;
    do {
        n = ::recv(c5, leftover, sizeof leftover, 0);
    } while (n > 0);
    CHECK(n == 0);
    ::close(c5);
    ::close(lfd);
    ge::appchannel::detail::commentaryResetForTest();
    ::unsetenv("SPYDER_KEY");
    ::unsetenv("SPYDER_DIAL");
    ::unsetenv("SPYDER_APP_CHANNEL");
    ::unsetenv("SPYDER_APP_CHANNEL_TOKEN");
}

#endif  // NDEBUG
