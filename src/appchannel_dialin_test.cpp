// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Dial-in: with a baked SPYDER_DIAL and no launch-injected
// SPYDER_APP_CHANNEL, the app opens the ordinary app channel itself, names
// its bundle and device in hello, and dials again after the link drops.
// A fake spyder stands in for the daemon; the frames are the real wire.

#include <ge/appchannel.h>

#include "appchannel_internal.h"

#include <doctest.h>

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <future>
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

} // namespace

TEST_CASE("dial-in: a baked SPYDER_DIAL opens the app channel and redials after a drop") {
    int port = 0;
    const int lfd = listenLoopback(&port);
    // A stale launch address rides along (Android relaunches a task with its
    // original intent, long after the spyder that launched it went away): a
    // port nothing listens on. The launch leg must give up in about a second
    // and let the dial-in leg connect, not hold it off for the full retry
    // ladder (~9 s).
    int deadPort = 0;
    ::close(listenLoopback(&deadPort));
    ::setenv("SPYDER_APP_CHANNEL", ("127.0.0.1:" + std::to_string(deadPort)).c_str(), 1);
    const auto started = std::chrono::steady_clock::now();
    ::setenv("SPYDER_DIAL", ("127.0.0.1:" + std::to_string(port)).c_str(), 1);
    ::setenv("GE_BUNDLE_ID", "com.example.dialin", 1);
    ::setenv("GE_DEVICE_MODEL", "Test Phone", 1);

    ge::appchannel::installFromEnv("dialin-test", "7");

    // First connection: the ordinary hello, plus the dial-in identity.
    int c1 = acceptWithin(lfd, 5000);
    REQUIRE(c1 >= 0);
    CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(4));
    auto hello = readFrame(c1);
    CHECK(hello["method"] == "hello");
    CHECK(hello["params"]["app_name"] == "dialin-test");
    CHECK(hello["params"]["bundle_id"] == "com.example.dialin");
    CHECK(hello["params"]["device"]["model"] == "Test Phone");
    writeFrame(c1, {{"id", hello["id"]}, {"result", {{"spyder_version", "fake"}, {"accepted_methods", nlohmann::json::array()}}}});

    // The same RPC surface as a launched channel: ping answers.
    writeFrame(c1, {{"id", 42}, {"method", "ping"}, {"params", nlohmann::json::object()}});
    auto pong = readFrame(c1);
    while (!pong.contains("id") || pong["id"] != 42) pong = readFrame(c1);  // skip pushes
    CHECK(pong.contains("result"));

    // spyder restarts: the app comes back on its own.
    ::close(c1);
    int c2 = acceptWithin(lfd, 10000);
    REQUIRE(c2 >= 0);
    auto again = readFrame(c2);
    CHECK(again["method"] == "hello");
    CHECK(again["params"]["bundle_id"] == "com.example.dialin");
    writeFrame(c2, {{"id", again["id"]}, {"result", {{"spyder_version", "fake"}, {"accepted_methods", nlohmann::json::array()}}}});
    // The receiver handles frames in order: once a ping is answered, the hello
    // ack before it has opened the channel for calls.
    writeFrame(c2, {{"id", 44}, {"method", "ping"}, {"params", nlohmann::json::object()}});
    for (auto f = readFrame(c2); !f.contains("id") || f["id"] != 44;) f = readFrame(c2);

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
        const auto t0 = std::chrono::steady_clock::now();
        CHECK_FALSE(ge::appchannel::detail::call("build_offer", nlohmann::json::object(), &result, &err, 5000));
        CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(1));
        CHECK(err == "channel not live");
    }

    // Frames of the wrong shape are refused or ignored; none ends the
    // process or the session.
    int c3 = acceptWithin(lfd, 10000);
    REQUIRE(c3 >= 0);
    auto third = readFrame(c3);
    REQUIRE(third["method"] == "hello");
    writeFrame(c3, {{"id", third["id"]}, {"result", {{"spyder_version", 3}, {"accepted_methods", nlohmann::json::array()}}}});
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
    ::close(lfd);
    ::unsetenv("SPYDER_DIAL");
    ::unsetenv("SPYDER_APP_CHANNEL");
}

#endif  // NDEBUG
