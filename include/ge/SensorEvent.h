// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Which motion sensor an SDL_EVENT_SENSOR_UPDATE came from (🎯T219.1).
//
// ge delivers motion sensors to the game as SDL_EVENT_SENSOR_UPDATE, in the
// screen frame, in direct and stream mode alike. A game that asks for more
// than the accelerometer (SessionHostConfig.sensors with
// wire::kSensorGyroscope) tells the two apart with sensorEventType() — not
// with SDL_GetSensorTypeForID, because a streamed sample's `which` names a
// sensor on the player's device, not one the server host can look up.
//
// Every sensor stream ge delivered before 🎯T219.1 was the accelerometer
// (real, synthesized by AccelSynth, or forwarded from a glass), so any
// sample that is not recognisably a gyroscope reads as the accelerometer.
#pragma once

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_sensor.h>

#include <cstdint>

namespace ge {

// SDL_SensorID ge stamps on gyroscope samples that arrived from a stream
// glass (SP2Q). Outside SDL's own small sequential id range.
inline constexpr std::uint32_t kStreamGyroWhich = 0x53504759u; // 'SPGY'

// SDL_SENSOR_GYRO or SDL_SENSOR_ACCEL for a SENSOR_UPDATE event;
// SDL_SENSOR_INVALID for any other event type.
inline SDL_SensorType sensorEventType(const SDL_Event& e) {
    if (e.type != SDL_EVENT_SENSOR_UPDATE) return SDL_SENSOR_INVALID;
    if (static_cast<std::uint32_t>(e.sensor.which) == kStreamGyroWhich) {
        return SDL_SENSOR_GYRO;
    }
    if (e.sensor.which != 0 &&
        SDL_GetSensorTypeForID(e.sensor.which) == SDL_SENSOR_GYRO) {
        return SDL_SENSOR_GYRO;  // direct mode: a real gyroscope ge opened
    }
    return SDL_SENSOR_ACCEL;
}

} // namespace ge
