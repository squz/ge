// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#include "StreamPerf.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <thread>
#include <cstring>
#include <limits>

namespace ge {

namespace {

uint32_t clampU32(uint64_t v) {
    return static_cast<uint32_t>(
        std::min<uint64_t>(v, std::numeric_limits<uint32_t>::max()));
}

// Copy a versioned, trivially copyable wire record from a possibly short or
// longer payload; omitted trailing fields stay zero.
template <typename T>
bool parseRecord(const uint8_t* payload, size_t len, uint32_t magic, T& out) {
    constexpr size_t kMinHeaderBytes = 8;  // magic(4) + version(2) + 2
    if (!payload || len < kMinHeaderBytes) return false;
    T parsed{};
    std::memset(&parsed, 0, sizeof(parsed));
    std::memcpy(&parsed, payload, std::min(len, sizeof(parsed)));
    if (parsed.magic != magic || parsed.version == 0) return false;
    out = parsed;
    return true;
}

} // namespace

StreamPerf::StreamPerf(uint64_t windowUs) : windowUs_(windowUs) {}

void StreamPerf::noteCaps(Seat seat, uint32_t streamFeatures) {
    std::lock_guard<std::mutex> lk(mu_);
    std::erase(seats_, seat);
    if (streamFeatures & wire::kStreamFeatPerfReport) seats_.push_back(seat);
}

void StreamPerf::forget(Seat seat) {
    std::lock_guard<std::mutex> lk(mu_);
    std::erase(seats_, seat);
}

bool StreamPerf::wants(Seat seat) const {
    std::lock_guard<std::mutex> lk(mu_);
    return std::find(seats_.begin(), seats_.end(), seat) != seats_.end();
}

std::vector<StreamPerf::Seat> StreamPerf::subscribers() const {
    std::lock_guard<std::mutex> lk(mu_);
    return seats_;
}

void StreamPerf::frameBegin(uint64_t nowUs) {
    if (windowStartUs_ == 0) windowStartUs_ = nowUs;
    if (prevBeginUs_ != 0 && nowUs > prevBeginUs_)
        intervalMax_ = std::max(intervalMax_, nowUs - prevBeginUs_);
    prevBeginUs_ = nowUs;
    beginUs_ = nowUs;
    serialisedUs_ = 0;
}

void StreamPerf::frameSerialised(uint64_t nowUs) {
    serialisedUs_ = nowUs;
}

void StreamPerf::frameSent(uint64_t nowUs, uint64_t bytes, uint32_t seq) {
    if (beginUs_ == 0) return;  // no frameBegin for this frame
    const uint64_t ser = serialisedUs_ ? serialisedUs_ : nowUs;
    const uint64_t produce = ser > beginUs_ ? ser - beginUs_ : 0;
    const uint64_t send = nowUs > ser ? nowUs - ser : 0;
    ++frames_;
    produceSum_ += produce;
    produceMax_ = std::max(produceMax_, produce);
    sendSum_ += send;
    sendMax_ = std::max(sendMax_, send);
    bytes_ += bytes;
    lastSeq_ = seq;
    beginUs_ = 0;
}

bool StreamPerf::rollWindow(uint64_t nowUs, wire::PerfReport& out) {
    if (windowStartUs_ == 0 || nowUs < windowStartUs_ + windowUs_) return false;
    wire::PerfReport r{};
    r.windowUs = clampU32(nowUs - windowStartUs_);
    r.framesProduced = frames_;
    if (frames_) {
        r.produceUsAvg = clampU32(produceSum_ / frames_);
        r.sendUsAvg = clampU32(sendSum_ / frames_);
        r.bytesAvg = clampU32(bytes_ / frames_);
    }
    r.produceUsMax = clampU32(produceMax_);
    r.sendUsMax = clampU32(sendMax_);
    r.intervalUsMax = clampU32(intervalMax_);
    r.lastSeq = lastSeq_;
    r.throttleUs = throttleUs_;

    windowStartUs_ = nowUs;
    frames_ = 0;
    produceSum_ = produceMax_ = 0;
    sendSum_ = sendMax_ = 0;
    intervalMax_ = 0;
    bytes_ = 0;
    {
        std::lock_guard<std::mutex> lk(mu_);
        last_ = r;
    }
    out = r;
    return true;
}

wire::PerfReport StreamPerf::lastReport() const {
    std::lock_guard<std::mutex> lk(mu_);
    return last_;
}

void StreamPerf::setThrottleUs(uint32_t us) { throttleUs_ = us; }

bool parsePerfPing(const uint8_t* payload, size_t len, wire::PerfPing& out) {
    return parseRecord(payload, len, wire::kPerfPingMagic, out);
}

bool parsePerfReport(const uint8_t* payload, size_t len, wire::PerfReport& out) {
    return parseRecord(payload, len, wire::kPerfReportMagic, out);
}

uint64_t perfNowUs() {
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count());
}

uint64_t perfUnixUs() {
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<microseconds>(system_clock::now().time_since_epoch()).count());
}

void perfThrottle(StreamPerf& perf) {
    static const uint32_t throttleUs = [] {
        const char* e = std::getenv("GE_PERF_THROTTLE_MS");
        const int ms = (e && *e) ? std::atoi(e) : 0;
        if (ms > 0) SPDLOG_WARN("StreamPerf: GE_PERF_THROTTLE_MS={} — every streamed frame sleeps", ms);
        return ms > 0 ? static_cast<uint32_t>(ms) * 1000u : 0u;
    }();
    if (throttleUs == 0) return;
    perf.setThrottleUs(throttleUs);
    std::this_thread::sleep_for(std::chrono::microseconds(throttleUs));
}

wire::PerfReport perfEcho(wire::PerfReport base, uint64_t echoPlayerUs,
                          uint64_t serverRecvUs, uint64_t serverSendUs) {
    base.flags = static_cast<uint16_t>(base.flags | wire::kPerfReportEcho);
    base.echoPlayerUs = echoPlayerUs;
    base.serverRecvUs = serverRecvUs;
    base.serverSendUs = serverSendUs;
    return base;
}

} // namespace ge
