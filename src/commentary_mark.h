// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// What the engine knows about its commentary microphone, and the dot it draws
// from that. Private to ge: a game sees neither (<ge/commentary.h>), and only
// says where the dot goes (SessionHostConfig::micDot).

#pragma once

#include <ge/SessionHost.h>

#include <string>

namespace ge::commentary {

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
    // one): a word shows for a moment and then only the dot.
    float age = 0.f;
    // Listening and Sending: what is said goes out as notes, and this is why no
    // spoken command is heard in it. "" while commands are heard.
    std::string commandsOff{};
};

Status status();

// True while the microphone is open (Listening or Sending).
bool listening();

// Mute or unmute, kept across launches. Muting closes the microphone at once.
// Unmute only from something the owner touched.
void setMuted(bool muted);
bool muted();

// ── The dot ────────────────────────────────────────────────────────────

struct DotLook {
    float diameterPt = 0.f;  // 0: no dot
    Color color{};
    bool  ring = false;      // `color` is only its rim, round `middle`
    Color middle{};
    bool  word = false;      // the word is beside it
};
// Dim red: heard, quiet. Bright and larger: speech going out. Grey: muted.
// Amber: nobody is listening. An amber ring: the device is reading aloud and
// drops what is said over it. Red in an amber ring: notes are heard and spoken
// commands are not; its word is there whenever speech goes out, for whoever
// says a command.
DotLook dotLook(const Status& s);
// The word beside it for the first seconds after a change; "" for none.
std::string dotWord(const Status& s);

// The thin dark rim around it.
inline constexpr float kDotRimPt = 1.f;

struct DotPlace {
    la::float2 center{};  // points
    Rect  word{};         // the word's box; empty without one
    float wordScale = 1.f;
};
// Where it goes in `safe`, a diameter `d` dot and its rim never over its edge, and the
// word on the side with the room, drawn smaller when there is too little.
DotPlace placeDot(const SessionHostConfig::MicDot& at, const Rect& safe, float d, la::float2 wordPt, float padPt);

} // namespace ge::commentary
