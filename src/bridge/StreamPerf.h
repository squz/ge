// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// StreamPerf — the server half of stream performance attribution (🎯T220).
//
// The glass can only say whether the network, its own rendering or the
// server limited a streamed session's frame rate if it knows the server's
// own production rate. StreamPerf measures that on the render thread, one
// window (about a second) at a time, and builds the SP2Z wire::PerfReport
// records ServerSession sends:
//
//   frameBegin       — start of a cmdstream frame (ServerSession::onFrameBegin)
//   frameSerialised  — payload ready, before any wire send
//   frameSent        — every packet of the frame handed to the wire
//
// produce = begin → serialised (the game's onRender, capture, serialise);
// send = serialised → sent (time blocked writing to the wire, which grows
// when the relay or the network pushes back). The window's frame count over
// its length is the server's own rate.
//
// It also tracks which wires (seats) advertised kStreamFeatPerfReport, so
// SP2Z only ever reaches a player that asked for it. Each ServerSession owns
// one StreamPerf: per session in the default per-session-child model
// (🎯T163), and shared production in GE_BROADCAST fan-out, where every glass
// watches the same frames.
//
// Thread safety: frame* / rollWindow run on the render thread; noteCaps,
// forget, subscribers and lastReport may be called from input threads.
#pragma once

#include <ge/Protocol.h>

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

namespace ge {

class StreamPerf {
public:
    using Seat = const void*;

    static constexpr uint64_t kDefaultWindowUs = 1'000'000;

    explicit StreamPerf(uint64_t windowUs = kDefaultWindowUs);

    // A wire's SP2K advertised these stream features. Records the seat as a
    // subscriber iff kStreamFeatPerfReport is set (a later record without it
    // unsubscribes).
    void noteCaps(Seat seat, uint32_t streamFeatures);
    void forget(Seat seat);
    bool wants(Seat seat) const;
    std::vector<Seat> subscribers() const;

    // Render-thread frame accounting; times are steady-clock microseconds.
    void frameBegin(uint64_t nowUs);
    void frameSerialised(uint64_t nowUs);
    void frameSent(uint64_t nowUs, uint64_t bytes, uint32_t seq);

    // Closes the window when it has run for windowUs. Returns true and fills
    // `out` (no echo) when it closed; the result is also kept as lastReport().
    bool rollWindow(uint64_t nowUs, wire::PerfReport& out);

    // The last completed window's report (zero counts before the first).
    wire::PerfReport lastReport() const;

    // The deliberate per-frame delay this server applies (GE_PERF_THROTTLE_MS),
    // reported so the glass can show why a server is slow.
    void setThrottleUs(uint32_t us);

private:
    mutable std::mutex mu_;
    std::vector<Seat> seats_;
    wire::PerfReport last_{};

    // Render-thread window state (no lock: single writer, published via mu_).
    uint64_t windowUs_;
    uint64_t windowStartUs_ = 0;
    uint64_t prevBeginUs_ = 0;
    uint64_t beginUs_ = 0;
    uint64_t serialisedUs_ = 0;
    uint32_t frames_ = 0;
    uint64_t produceSum_ = 0, produceMax_ = 0;
    uint64_t sendSum_ = 0, sendMax_ = 0;
    uint64_t intervalMax_ = 0;
    uint64_t bytes_ = 0;
    uint32_t lastSeq_ = 0;
    uint32_t throttleUs_ = 0;
};

// Parse an SP2z payload (after wire::MessageHeader). Tolerates short or
// longer records; rejects a wrong magic or version 0.
bool parsePerfPing(const uint8_t* payload, size_t len, wire::PerfPing& out);

// Parse an SP2Z payload (after wire::MessageHeader), same tolerance rules.
bool parsePerfReport(const uint8_t* payload, size_t len, wire::PerfReport& out);

// Steady-clock microseconds (frame accounting) and unix-epoch microseconds
// (wire timestamps, the FrameMeta.serverUs clock).
uint64_t perfNowUs();
uint64_t perfUnixUs();

// Server-bound test knob: GE_PERF_THROTTLE_MS=<ms> sleeps that long in every
// streamed frame (read once). Records the delay in `perf` so SP2Z reports it.
// No-op when unset.
void perfThrottle(StreamPerf& perf);

// `base` with the clock-sync echo filled in for a ping read at serverRecvUs
// and answered at serverSendUs (both unix-epoch µs).
wire::PerfReport perfEcho(wire::PerfReport base, uint64_t echoPlayerUs,
                          uint64_t serverRecvUs, uint64_t serverSendUs);

} // namespace ge
