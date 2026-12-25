// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// ge::commentary: spoken play-test commentary from a dev build.
//
// In a debug build connected to spyder, the owner just talks while playing.
// The app listens on the microphone and runs a voice activity detector on
// the device; only speech (with a moment before it, so the first word is
// whole) is pushed, raw, over the spyder app channel. Silence sends nothing.
// The Mac turns the speech into words and files them with the thread working
// on the game (docs/commentary.md). No transcription, credentials or network
// connection of its own here.
//
// The microphone opens only while the Mac says someone is listening: the
// Jevons service renews a short "heard" lease through spyder. When the lease
// lapses for any reason (Jevons down, no thread for this game, the month's
// budget spent, transcription failing, spyder gone) the microphone closes and
// status() says the owner is not being heard. One signal covers every way the
// path can fail.
//
// The lease is taken only from the owner's spyder: the one this build dials
// by itself, once it has proved it holds the key the build was made with
// (src/peer_proof.h). Whoever else answers there opens nothing.
//
// The game's own sound is ducked while the owner speaks. A three-finger tap
// mutes the microphone; holding three fingers down for a second unmutes it.
// The mute outlives the app: it is kept until the owner lifts it.
//
// Compiled out under NDEBUG, like the app channel it rides on: a release
// build has no capture code and never asks for the microphone.

#pragma once

#include <string>

namespace ge::commentary {

// What the owner needs to see, and nothing more. The engine draws nothing;
// the game draws a small mark from this.
enum class Mark {
    None,       // no commentary path (release build, or never connected)
    Muted,      // the owner muted it (three-finger tap)
    Listening,  // heard, nothing being sent: the owner is quiet
    Sending,    // heard, speech going out now
    NotHeard,   // the microphone is closed because nobody is listening
    Held,       // the device is reading aloud: what the owner says now is dropped
};

struct Status {
    Mark mark = Mark::None;
    // NotHeard and Held: why, in a few words ("budget spent", "Jevons not
    // answering", "reading aloud").
    std::string reason;
    // Seconds since the mark last changed (Listening and Sending count as
    // one), so a game can show a word for a moment and then only the mark.
    float age = 0.f;
};

Status status();

// True while the microphone is open (Listening or Sending).
bool listening();

// Mute or unmute from the app, kept across launches. Muting closes the
// microphone at once. Unmute only from a control the owner touched.
void setMuted(bool muted);
bool muted();

} // namespace ge::commentary
