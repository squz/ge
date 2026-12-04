// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// ge::haptics — fire-and-forget haptic feedback (🎯T219.2).
//
// The three calls mirror the platform vocabularies (iOS UIFeedbackGenerator,
// Android VibrationEffect / HapticFeedbackConstants), so a game says what
// the feedback means and each platform picks its own pattern:
//
//   ge::haptics::impact(ge::haptics::Impact::Heavy);   // buggy hits a wall
//   ge::haptics::notification(ge::haptics::Notification::Success);
//   ge::haptics::selection();                          // a picker ticks
//
// Where it plays:
//   * Direct build on iOS / Android: the device's own haptic engine.
//     iPads and Android tablets without an actuator play nothing.
//   * Server build (streamed session): sent to the session's glass as an
//     SP2U request and played on the player's device. A glass that did not
//     advertise kStreamFeatGlassEffects gets nothing, and the server host
//     never vibrates.
//   * Desktop direct build: no-op.
//
// Every call is cheap, thread-safe, and never blocks on the device.
#pragma once

#include <cstdint>

namespace ge::haptics {

enum class Impact : std::uint8_t { Light, Medium, Heavy, Soft, Rigid };
enum class Notification : std::uint8_t { Success, Warning, Error };

// A physical collision or a UI element snapping into place.
void impact(Impact style = Impact::Medium);
// The outcome of a task or action.
void notification(Notification kind);
// A selection changing (a picker detent, a toggle).
void selection();

} // namespace ge::haptics
