// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// GlassPace — a stream server produces no more frames than its glass
// presents (🎯T224).
//
// A server that streams faster than the glass can present wastes the
// difference: the player applies the surplus without drawing it ("shed"),
// and every shed frame's bytes crossed the network for nothing (2026-12-07,
// YourWorld on a 120 Hz foldable: ~100 fps sent, ~74 presented, a quarter of
// the bandwidth shed). A fixed server rate cannot fit every glass: a 120 Hz
// display that keeps up deserves more than 60 fps, a slow GPU less.
//
// The glass reports, in each SP2z PerfPing v2 (about twice a second), its
// display refresh and what it did with the frames that arrived since the
// previous ping. GlassPace turns those reports into the session's frame
// rate, one controller per glass (seat):
//
//   cap      the display refresh (60 Hz when the glass does not say), within
//            [minFps, maxFps]. The rate never exceeds it.
//   cut      the glass shed ≥ max(shedMinFps, shedFrac × rate) frames/s for
//            two evaluation windows running: the rate drops to what it
//            presented (never below half the rate in one step, so a
//            one-off stall such as a large texture upload cannot floor it).
//   probe    no shed, the glass presented ≥ presentFrac × rate, the rate is
//            below the cap and the hold has expired: raise the rate by
//            probeStep (×1.2, at least +2 fps). A probe that makes the glass
//            shed in the next window is undone at once, to the higher of the
//            old rate and what the glass presented meanwhile, and the hold
//            doubles (up to maxHoldUs); a probe that holds resets the hold.
//   hold     otherwise keep the rate. In particular, a glass that presents
//            less than the rate without shedding is starved by the network
//            or the server, not by its own presenting, so the rate stays.
//
// The session's rate is the highest of its seats' rates, so no glass is
// starved; in the default per-session-child model (🎯T163) each glass is
// its own session and gets its own rate. With no report (an older player,
// or the H.264 rung, which carries no SP2Z) the rate is startFps, the fixed
// 60 fps servers have always used.
//
// GE_STREAM_PACE=0 turns pacing off (the fixed 60 fps, for A/B runs);
// GE_STREAM_MAX_FPS=<n> moves maxFps.
//
// Thread safety: every method locks; report / forget come from input
// threads and targetFps from the render thread.
#pragma once

#include <ge/Protocol.h>

#include <cstdint>
#include <mutex>
#include <vector>

namespace ge {

class GlassPace {
public:
    using Seat = const void*;

    struct Config {
        bool   enabled = true;
        double minFps = 15.0;
        double maxFps = 120.0;
        double startFps = 60.0;          // before any report, and the fixed rate when disabled
        double defaultDisplayHz = 60.0;  // cap when the glass does not report its refresh
        uint64_t evalUs = 1'000'000;     // accumulate reports into windows this long
        double shedFrac = 0.05;          // shed / rate that counts as shedding …
        double shedMinFps = 2.0;         // … but never fewer than this many frames/s
        double presentFrac = 0.9;        // presented / rate that counts as keeping up
        double probeStep = 1.2;          // multiplicative probe (at least +2 fps)
        uint64_t baseHoldUs = 2'000'000; // wait after a change before probing
        uint64_t maxHoldUs = 30'000'000;
    };

    // Config with GE_STREAM_PACE / GE_STREAM_MAX_FPS applied.
    static Config configFromEnv();

    GlassPace();
    explicit GlassPace(Config cfg);

    // One SP2z from `seat` at steady-clock `nowUs`. A ping without a pacing
    // report (v1, or paceWindowUs == 0) is ignored. Returns true when the
    // session's rate changed.
    bool report(Seat seat, uint64_t nowUs, const wire::PerfPing& ping);

    // The seat's wire closed. Returns true when the session's rate changed.
    bool forget(Seat seat);

    // The session's frame rate: the highest seat rate, or startFps.
    double targetFps() const;

    // The same in mHz, for an atomic the render thread reads.
    uint32_t targetMilliHz() const;

    const Config& config() const { return cfg_; }

private:
    struct SeatState {
        Seat seat = nullptr;
        double rate = 0;
        double displayHz = 0;
        // accumulating window
        uint64_t winUs = 0;
        uint32_t presented = 0, shed = 0, arrived = 0;
        int shedRun = 0;           // consecutive shedding windows
        double prevPresentFps = 0; // presented fps of the previous window
        bool probing = false;
        double rateBeforeProbe = 0;
        uint64_t holdUntilUs = 0;
        uint64_t holdUs = 0;
    };

    void evaluate(SeatState& s, uint64_t nowUs);
    double cap(const SeatState& s) const;
    double sessionRateLocked() const;

    Config cfg_;
    mutable std::mutex mu_;
    std::vector<SeatState> seats_;
};

} // namespace ge
