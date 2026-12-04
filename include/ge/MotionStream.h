// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Server side of the stream motion sensors (🎯T219.1): the glass's gyroscope
// and fused attitude, carried by SP2Q MotionSample.
//
// Direct mode reads both from the local device: the gyroscope as an SDL
// sensor (SDL_EVENT_SENSOR_UPDATE, screen frame), the attitude through the
// platform AttitudeProvider into Context::parallax(). A stream server has no
// such device, so the glass samples them and the server feeds them to the
// same two surfaces:
//   * gyro     — an SDL_EVENT_SENSOR_UPDATE pushed into the event queue,
//                rotated to the glass's screen frame, tagged kStreamGyroWhich
//                (see <ge/SensorEvent.h>);
//   * attitude — stored per session in a MotionStore, which the host's
//                parallax filter reads each frame in place of the local
//                AttitudeProvider, framed by the glass's orientation.
//
// Pure logic (no sockets / GPU) so ServerSession and unit tests share it.
#pragma once

#include <ge/AccelScreen.h>
#include <ge/Linalg.h>
#include <ge/Protocol.h>
#include <ge/SensorEvent.h>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_video.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>

namespace ge {

// SDL_DisplayOrientation from a wire byte; anything out of range is UNKNOWN.
inline SDL_DisplayOrientation motionOrientation(std::uint8_t wireValue) {
    return wireValue <= SDL_ORIENTATION_PORTRAIT_FLIPPED
               ? static_cast<SDL_DisplayOrientation>(wireValue)
               : SDL_ORIENTATION_UNKNOWN;
}

// Parse an SP2Q payload (the bytes AFTER wire::MessageHeader). Tolerates a
// short (older) record — a field the payload does not cover reads as absent —
// and a long (newer) one, whose known prefix is read. Rejects a record
// shorter than its 8-byte header, a wrong magic, or version 0. A gyro or
// attitude value that is not finite (or an attitude that is not near unit
// length) clears its flag, so a bad sensor never reaches game physics.
inline bool parseMotionSample(const std::uint8_t* payload, std::size_t len,
                              wire::MotionSample& out) {
    constexpr std::size_t kMinHeaderBytes = 8;  // magic + version + flags + orientation
    if (!payload || len < kMinHeaderBytes) return false;
    wire::MotionSample s{};
    std::memcpy(&s, payload, std::min(len, sizeof(s)));
    if (s.magic != wire::kMotionSampleMagic || s.version == 0) return false;

    constexpr std::size_t kGyroEnd =
        offsetof(wire::MotionSample, gyro) + sizeof(wire::MotionSample::gyro);
    constexpr std::size_t kAttitudeEnd =
        offsetof(wire::MotionSample, attitude) + sizeof(wire::MotionSample::attitude);
    if (len < kGyroEnd) s.flags &= static_cast<std::uint8_t>(~wire::kMotionHasGyro);
    if (len < kAttitudeEnd) s.flags &= static_cast<std::uint8_t>(~wire::kMotionHasAttitude);

    if (s.flags & wire::kMotionHasGyro) {
        for (float v : s.gyro) {
            if (!std::isfinite(v)) {
                s.flags &= static_cast<std::uint8_t>(~wire::kMotionHasGyro);
                break;
            }
        }
    }
    if (s.flags & wire::kMotionHasAttitude) {
        float n2 = 0.f;
        bool finite = true;
        for (float v : s.attitude) {
            finite = finite && std::isfinite(v);
            n2 += v * v;
        }
        // A fused attitude is a unit quaternion; anything far off is a
        // broken source, not a rotation.
        constexpr float kMinNorm2 = 0.25f;
        constexpr float kMaxNorm2 = 4.0f;
        if (!finite || n2 < kMinNorm2 || n2 > kMaxNorm2) {
            s.flags &= static_cast<std::uint8_t>(~wire::kMotionHasAttitude);
        }
    }
    out = s;
    return true;
}

// The SDL event a direct host on the glass would have delivered for this
// gyroscope sample: SENSOR_UPDATE in the glass's screen frame, tagged
// kStreamGyroWhich. False when the sample carries no gyro.
inline bool gyroEventFromSample(const wire::MotionSample& s, SDL_Event& out) {
    if (!(s.flags & wire::kMotionHasGyro)) return false;
    SDL_Event e{};
    e.type = SDL_EVENT_SENSOR_UPDATE;
    e.sensor.which = static_cast<SDL_SensorID>(kStreamGyroWhich);
    e.sensor.data[0] = s.gyro[0];
    e.sensor.data[1] = s.gyro[1];
    e.sensor.data[2] = s.gyro[2];
    e.sensor.sensor_timestamp = s.timestampNs;
    rotateAccelToScreen(motionOrientation(s.orientation), e.sensor.data);
    out = e;
    return true;
}

// Latest glass attitude for one stream session. Written on the wire input
// thread, read by the host's parallax filter on the game thread.
class MotionStore {
public:
    struct Attitude {
        la::float4 q{0.f, 0.f, 0.f, 1.f};  // device frame, x y z w
        SDL_DisplayOrientation orientation = SDL_ORIENTATION_UNKNOWN;
    };

    void storeAttitude(const wire::MotionSample& s) {
        std::lock_guard<std::mutex> lk(mu_);
        attitude_.q = la::float4{s.attitude[0], s.attitude[1], s.attitude[2],
                                 s.attitude[3]};
        attitude_.orientation = motionOrientation(s.orientation);
        hasAttitude_ = true;
        ++attitudeSamples_;
    }

    // False until the glass has sent an attitude since the last reset().
    bool attitude(Attitude& out) const {
        std::lock_guard<std::mutex> lk(mu_);
        if (!hasAttitude_) return false;
        out = attitude_;
        return true;
    }

    std::uint64_t attitudeSamples() const {
        std::lock_guard<std::mutex> lk(mu_);
        return attitudeSamples_;
    }

    // The glass that sent these samples is gone.
    void reset() {
        std::lock_guard<std::mutex> lk(mu_);
        hasAttitude_ = false;
        attitude_ = {};
    }

private:
    mutable std::mutex mu_;
    bool hasAttitude_ = false;
    Attitude attitude_{};
    std::uint64_t attitudeSamples_ = 0;
};

struct MotionApplied {
    bool gyro = false;      // a gyro SENSOR_UPDATE was pushed
    bool attitude = false;  // the store took a new attitude
};

// Feed one parsed sample to the game surfaces, honouring what the game asked
// for in SessionConfig.sensors: a gyro the game did not request is dropped
// (an accelerometer-only game must never see a second SENSOR_UPDATE stream),
// and so is an attitude it did not request. `push` receives the gyro event
// (ServerSession passes SDL_PushEvent).
template <typename Push>
MotionApplied applyMotionSample(const wire::MotionSample& s,
                                std::uint8_t requestedSensors,
                                MotionStore& store, Push&& push) {
    MotionApplied r;
    if (requestedSensors & wire::kSensorGyroscope) {
        SDL_Event e{};
        if (gyroEventFromSample(s, e)) {
            push(e);
            r.gyro = true;
        }
    }
    if ((requestedSensors & wire::kSensorAttitude) &&
        (s.flags & wire::kMotionHasAttitude)) {
        store.storeAttitude(s);
        r.attitude = true;
    }
    return r;
}

// SessionConfig.sensors for a game: what it asked for, plus the attitude when
// it opted into tilt parallax (SessionHostConfig.parallaxFactor > 0) — direct
// mode starts the attitude sensor for parallax alone, so the glass must too.
inline std::uint8_t sessionSensors(std::uint8_t requested, float parallaxFactor) {
    return static_cast<std::uint8_t>(
        requested | (parallaxFactor > 0.f ? wire::kSensorAttitude : 0));
}

} // namespace ge
