// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// ge::tts: the device's own text-to-speech, for development builds.
//
// Android speaks through android.speech.tts.TextToSpeech (ge.GeTts, in the
// debug source set); Apple platforms through AVSpeechSynthesizer. No keys and
// no network on either. Review mode (ge::review, docs/design/review-mode.md) is the
// first user: it reads each step of a game's review checklist aloud.
//
// Compiled out under NDEBUG, like the app channel: a release build has empty
// stubs, no speech code and no ge.GeTts class.

#pragma once

#include <cstdint>
#include <string>

namespace ge::tts {

enum class Phase {
    Idle,      // nothing asked for
    Pending,   // asked for, not yet audible (the engine is starting)
    Speaking,  // being spoken now
    Finished,  // the last utterance was spoken to its end
    Stopped,   // the last utterance was cut short by stop() or a newer say()
    Failed,    // the last utterance could not be spoken; see Status::error
};

struct Status {
    Phase phase = Phase::Idle;
    // The id say() returned for the utterance the phase is about; 0 if none.
    std::uint64_t utterance = 0;
    // Failed: why, in a few words ("no speech engine", "no English voice").
    std::string error;
    // The device can say that its media volume is zero (Android). Apple
    // platforms cannot read the silent switch, so this stays false there.
    bool volumeZero = false;
};

// Speak `text`, replacing whatever was being spoken. Returns the utterance's
// id (never 0 in a debug build; 0 in a release build, which says nothing).
// Call from the game thread.
std::uint64_t say(const std::string& text);

// Stop speaking at once.
void stop();

// True from say() until the utterance finishes, is stopped or fails.
bool speaking();

// The state of the last utterance. Cheap to call every frame: the platform
// is asked at most twenty times a second.
Status status();

} // namespace ge::tts
