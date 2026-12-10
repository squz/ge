// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Fine-grained accelerometer authority for app-channel / host scripts.
// Default is passthrough (real device sensors win). Scripts opt into override
// or mute explicitly per sensor — never blanket for the whole session.

#pragma once

#include <cstdint>

namespace ge::detail {

// Per-sensor stream modes. Only "accel" is implemented today; the API is
// shaped so gyro/etc. can join later without a second control plane.
enum class SensorStreamMode : std::uint8_t {
    Passthrough = 0, // real hardware/synth samples flow; inject is one-shot
    Override    = 1, // drop real samples; only script latch / inject applies
    Mute        = 2, // drop real samples; emit neutral (0,0,0) each frame
};

// SDL_SensorEvent.which for samples produced by app-channel inject / latch.
// Real open sensors never use this id, so pumpEvents can tell them apart.
inline constexpr std::uint32_t kSyntheticAccelWhich = 0x53504F56u; // 'SPOV'

// SDL_TouchFingerEvent.touchID for fingers injected over the app channel
// (input_inject). Their coordinates are in the app's frame — the space its
// hit targets and app-channel screenshots are in — so a rotated
// presentation (🎯T231) passes them through unturned.
inline constexpr std::uint64_t kAppChannelTouchId = 0x1ABC;

// T175.7 Session-scoped: the sid forms address one session's sensor
// authority; the sid-less forms mean the sole live session (else the
// process-default store 0 — tests / pre-session).
void setAccelStreamMode(SensorStreamMode mode);
void setAccelStreamMode(std::uint32_t sessionId, SensorStreamMode mode);
SensorStreamMode accelStreamMode();
SensorStreamMode accelStreamMode(std::uint32_t sessionId);

// Latched device-frame sample used while mode == Override.
// Also updated by input_inject type=accel when override is active.
void setAccelLatch(float x, float y, float z);
void setAccelLatch(std::uint32_t sessionId, float x, float y, float z);
bool accelLatch(float& x, float& y, float& z); // false if never set this session
bool accelLatch(std::uint32_t sessionId, float& x, float& y, float& z);

// Reset every session's sensor authority to factory defaults
// (passthrough, clear latch). For tests / detach.
void resetSensorControl();

// 🎯T232 The last real accelerometer sample a direct host framed: what the
// device reported (its sensor frame, Android: relative to the display's
// natural orientation), the display rotation and orientation ge framed it
// by, and the screen-framed result the app received. The app channel's
// engine slice "sensor_frame" publishes it, so a check (or a person with a
// foldable) can compare the device's reading with what the app was told on
// each screen. Written and read on the game thread.
struct SensorFrameSample {
    std::uint64_t samples = 0;     // real accelerometer samples framed so far
    int displayRotation = -1;      // Android Display.getRotation() 0..3; -1 elsewhere/unknown
    int orientation = 0;           // SDL_DisplayOrientation the sample was framed by
    float device[3] = {0, 0, 0};   // as the sensor reported it
    float screen[3] = {0, 0, 0};   // after framing to the screen (the surface)
    int presentRotation = 0;       // 🎯T231 PresentRotation: non-zero means the app
                                   // got `screen` turned once more, into its frame
};
void recordSensorFrame(std::uint32_t sessionId, const SensorFrameSample& s);
SensorFrameSample sensorFrame(std::uint32_t sessionId);
SensorFrameSample sensorFrame();  // the sole live session (else store 0)

} // namespace ge::detail
