// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#include "GlassPace.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace ge {

namespace {

constexpr double kMinProbeStepFps = 2.0;
constexpr double kMaxSessionFps = 1000.0;  // GE_STREAM_MAX_FPS sanity ceiling

} // namespace

GlassPace::Config GlassPace::configFromEnv() {
    Config c;
    if (const char* e = std::getenv("GE_STREAM_PACE"); e && e[0] == '0')
        c.enabled = false;
    if (const char* e = std::getenv("GE_STREAM_MAX_FPS"); e && *e) {
        const double v = std::atof(e);
        if (v >= c.minFps && v <= kMaxSessionFps) c.maxFps = v;
    }
    return c;
}

GlassPace::GlassPace() : GlassPace(Config{}) {}

GlassPace::GlassPace(Config cfg) : cfg_(cfg) {}

double GlassPace::cap(const SeatState& s) const {
    const double display = s.displayHz > 0 ? s.displayHz : cfg_.defaultDisplayHz;
    return std::clamp(display, cfg_.minFps, cfg_.maxFps);
}

bool GlassPace::report(Seat seat, uint64_t nowUs, const wire::PerfPing& ping) {
    if (!cfg_.enabled || ping.version < 2 || ping.paceWindowUs == 0) return false;
    std::lock_guard<std::mutex> lk(mu_);
    const double before = sessionRateLocked();
    auto it = std::find_if(seats_.begin(), seats_.end(),
                           [&](const SeatState& s) { return s.seat == seat; });
    if (it == seats_.end()) {
        SeatState s;
        s.seat = seat;
        s.holdUs = cfg_.baseHoldUs;
        s.holdUntilUs = nowUs + cfg_.baseHoldUs;
        seats_.push_back(s);
        it = seats_.end() - 1;
    }
    SeatState& s = *it;
    s.displayHz = double(ping.displayMilliHz) / 1000.0;
    if (s.rate <= 0) s.rate = std::min(cfg_.startFps, cap(s));
    s.winUs += ping.paceWindowUs;
    s.presented += ping.presented;
    s.shed += ping.shed;
    s.arrived += ping.arrived;
    if (s.winUs >= cfg_.evalUs) evaluate(s, nowUs);
    return sessionRateLocked() != before;
}

void GlassPace::evaluate(SeatState& s, uint64_t nowUs) {
    const double w = double(s.winUs) / 1e6;
    const double presentFps = s.presented / w;
    const double shedFps = s.shed / w;
    const double arrivedFps = s.arrived / w;
    s.winUs = 0;
    s.presented = s.shed = s.arrived = 0;

    const double c = cap(s);
    const double old = s.rate;
    const char* why = nullptr;
    if (s.rate > c) {
        s.rate = c;
        why = "display cap";
    }
    const bool shedding = shedFps >= std::max(cfg_.shedMinFps, cfg_.shedFrac * s.rate);
    if (shedding) {
        ++s.shedRun;
        if (s.probing) {
            // The probe overran the glass: undo it at once and back off.
            s.rate = std::clamp(std::max(s.rateBeforeProbe, presentFps), cfg_.minFps, c);
            s.probing = false;
            s.holdUs = std::min(s.holdUs * 2, cfg_.maxHoldUs);
            s.holdUntilUs = nowUs + s.holdUs;
            s.shedRun = 0;
            why = "probe shed";
        } else if (s.shedRun >= 2) {
            // Sustained: the glass presents less than it is sent.
            const double presented2 = (presentFps + s.prevPresentFps) / 2.0;
            const double next =
                std::clamp(std::max(presented2, s.rate * 0.5), cfg_.minFps, c);
            if (next < s.rate) {
                s.rate = next;
                why = "glass sheds";
            }
            s.holdUntilUs = nowUs + s.holdUs;
            s.shedRun = 0;
        }
    } else {
        s.shedRun = 0;
        if (s.probing) {
            s.probing = false;
            s.holdUs = cfg_.baseHoldUs;  // the probe held
        }
        if (s.rate < c && presentFps >= cfg_.presentFrac * s.rate &&
            nowUs >= s.holdUntilUs) {
            s.rateBeforeProbe = s.rate;
            s.rate = std::min(c, std::max(s.rate + kMinProbeStepFps, s.rate * cfg_.probeStep));
            s.probing = true;
            s.holdUntilUs = nowUs + s.holdUs;
            why = "probe";
        }
    }
    s.prevPresentFps = presentFps;
    if (why && std::fabs(s.rate - old) >= 0.05) {
        SPDLOG_INFO("GlassPace: {:.1f} -> {:.1f} fps ({}): presented {:.1f}, shed {:.1f}, "
                    "arrived {:.1f}, display {:.1f} Hz, hold {:.0f} s",
                    old, s.rate, why, presentFps, shedFps, arrivedFps, s.displayHz,
                    double(s.holdUs) / 1e6);
    }
}

bool GlassPace::forget(Seat seat) {
    std::lock_guard<std::mutex> lk(mu_);
    const double before = sessionRateLocked();
    std::erase_if(seats_, [&](const SeatState& s) { return s.seat == seat; });
    return sessionRateLocked() != before;
}

double GlassPace::sessionRateLocked() const {
    if (!cfg_.enabled) return cfg_.startFps;
    double r = 0;
    for (const auto& s : seats_) r = std::max(r, s.rate);
    return r > 0 ? r : cfg_.startFps;
}

double GlassPace::targetFps() const {
    std::lock_guard<std::mutex> lk(mu_);
    return sessionRateLocked();
}

uint32_t GlassPace::targetMilliHz() const {
    return static_cast<uint32_t>(std::lround(targetFps() * 1000.0));
}

} // namespace ge
