// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Unit tests for the server half of stream performance attribution (🎯T220).

#include "doctest.h"

#include "bridge/StreamPerf.h"

#include <ge/Protocol.h>

#include <cstddef>
#include <cstring>
#include <type_traits>

TEST_CASE("SP2Z / SP2z layout and feature bit") {
    static_assert(std::is_trivially_copyable_v<wire::PerfReport>);
    static_assert(std::is_trivially_copyable_v<wire::PerfPing>);
    CHECK(sizeof(wire::PerfReport) == 72);
    CHECK(sizeof(wire::PerfPing) == 32);  // v2 (🎯T224); v1 is its first 16 bytes
    CHECK(wire::kPerfReportMagic == 0x5350325Au);
    CHECK(wire::kPerfPingMagic == 0x5350327Au);
    CHECK(wire::kStreamFeatPerfReport == (1u << 8));
}

TEST_CASE("StreamPerf subscribes only seats that advertised the feature") {
    ge::StreamPerf perf;
    int a = 0, b = 0;
    perf.noteCaps(&a, wire::kStreamFeatPerfReport | wire::kStreamFeatBlobResend);
    perf.noteCaps(&b, wire::kStreamFeatBlobResend);
    CHECK(perf.wants(&a));
    CHECK_FALSE(perf.wants(&b));
    CHECK(perf.subscribers().size() == 1);
    // A later SP2K without the bit unsubscribes; repeats do not duplicate.
    perf.noteCaps(&a, wire::kStreamFeatPerfReport);
    CHECK(perf.subscribers().size() == 1);
    perf.noteCaps(&a, 0);
    CHECK(perf.subscribers().empty());
    perf.noteCaps(&b, wire::kStreamFeatPerfReport);
    perf.forget(&b);
    CHECK(perf.subscribers().empty());
}

TEST_CASE("StreamPerf window reports rate, produce, send and bytes") {
    ge::StreamPerf perf(1'000'000);
    wire::PerfReport r{};
    uint64_t t = 5'000'000;
    // 30 frames, one every 33 ms: 20 ms producing, 2 ms sending, 1000 bytes.
    for (uint32_t i = 0; i < 30; ++i) {
        perf.frameBegin(t);
        perf.frameSerialised(t + 20'000);
        perf.frameSent(t + 22'000, 1000, i);
        CHECK_FALSE(perf.rollWindow(t + 22'000, r));
        t += 33'333;
    }
    // Window closes once a second has passed since the first frame.
    REQUIRE(perf.rollWindow(5'000'000 + 1'000'001, r));
    CHECK(r.framesProduced == 30);
    CHECK(r.windowUs == 1'000'001);
    CHECK(r.produceUsAvg == 20'000);
    CHECK(r.produceUsMax == 20'000);
    CHECK(r.sendUsAvg == 2'000);
    CHECK(r.bytesAvg == 1000);
    CHECK(r.intervalUsMax == 33'333);
    CHECK(r.lastSeq == 29);
    CHECK(r.flags == 0);
    CHECK(perf.lastReport().framesProduced == 30);
    // The next window starts empty.
    REQUIRE(perf.rollWindow(5'000'000 + 2'000'002, r));
    CHECK(r.framesProduced == 0);
    CHECK(r.produceUsAvg == 0);
}

TEST_CASE("StreamPerf carries the deliberate throttle") {
    ge::StreamPerf perf(1000);
    perf.setThrottleUs(40'000);
    perf.frameBegin(10);
    perf.frameSent(50'010, 10, 1);
    wire::PerfReport r{};
    REQUIRE(perf.rollWindow(60'000, r));
    CHECK(r.throttleUs == 40'000);
    CHECK(r.produceUsAvg == 50'000);  // no serialised stamp: all produce
    CHECK(r.sendUsAvg == 0);
}

TEST_CASE("SP2z / SP2Z parse tolerates short and rejects bad records") {
    wire::PerfPing p{};
    p.playerUs = 123456789;
    wire::PerfPing out{};
    REQUIRE(ge::parsePerfPing(reinterpret_cast<const uint8_t*>(&p), sizeof(p), out));
    CHECK(out.playerUs == 123456789);
    // Short (header only): fields default to zero.
    REQUIRE(ge::parsePerfPing(reinterpret_cast<const uint8_t*>(&p), 8, out));
    CHECK(out.playerUs == 0);
    CHECK_FALSE(ge::parsePerfPing(reinterpret_cast<const uint8_t*>(&p), 7, out));
    wire::PerfPing bad = p;
    bad.magic = wire::kPerfReportMagic;
    CHECK_FALSE(ge::parsePerfPing(reinterpret_cast<const uint8_t*>(&bad), sizeof(bad), out));
    bad = p;
    bad.version = 0;
    CHECK_FALSE(ge::parsePerfPing(reinterpret_cast<const uint8_t*>(&bad), sizeof(bad), out));

    wire::PerfReport r{};
    r.framesProduced = 60;
    r.lastSeq = 7;
    wire::PerfReport ro{};
    // A record cut after framesProduced keeps the prefix, zeroes the rest.
    const size_t cut = offsetof(wire::PerfReport, produceUsAvg);
    REQUIRE(ge::parsePerfReport(reinterpret_cast<const uint8_t*>(&r), cut, ro));
    CHECK(ro.framesProduced == 60);
    CHECK(ro.lastSeq == 0);
}

TEST_CASE("perfEcho fills the clock-sync fields and flag") {
    wire::PerfReport base{};
    base.framesProduced = 59;
    const auto e = ge::perfEcho(base, 1000, 5000, 5100);
    CHECK((e.flags & wire::kPerfReportEcho) != 0);
    CHECK(e.echoPlayerUs == 1000);
    CHECK(e.serverRecvUs == 5000);
    CHECK(e.serverSendUs == 5100);
    CHECK(e.framesProduced == 59);
}
