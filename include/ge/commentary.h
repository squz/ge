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
// the engine's mark says the owner is not being heard. One signal covers every
// way the path can fail.
//
// The mark (a small dot, red while the owner is heard) is the engine's own: it
// is drawn over the game's finished frame, and a game can neither show, hide
// nor ask about it, or about the microphone. A game may only say where it goes:
// SessionHostConfig::micDot. "Take a screenshot" and "take a video ten seconds"
// flash the screen white the moment they are heard, the same way, and a video
// again when it ends; no other picture flashes.
//
// The lease is taken only from the owner's spyder: the one this build dials
// by itself, once it has proved it holds the key the build was made with
// (src/peer_proof.h). Whoever else answers there opens nothing.
//
// The game's own sound is ducked while the owner speaks. A three-finger tap
// mutes the microphone; holding three fingers down for a second unmutes it.
// The mute outlives the app: it is kept until the owner lifts it.
//
// A few short phrases are not notes but commands: "take a screenshot", "show
// game stats", "pause the game". The device's own recogniser hears them, with
// no network, and they act at once; the words are not sent as a note, and the
// next note says what was done. A game adds its own with addCommand. That
// recogniser is the only one that hears commands: while the device has none, or
// it keeps failing, commands are off and the mark says so. Notes go out all the
// same, on every platform; one that may have been a command it could not make
// out says "No command heard: sent as a note".
//
// Compiled out under NDEBUG, like the app channel it rides on: a release
// build has no capture code and never asks for the microphone.

#pragma once

#include <functional>
#include <string>
#include <vector>

namespace ge::commentary {

// ── Spoken commands ────────────────────────────────────────────────────

struct Command {
    // Names the command in logs and in the line under the next note. A game
    // that registers one of the engine's ids replaces it (docs/commentary.md
    // lists them).
    std::string id;
    // What may be said for it. A phrase is heard only when it is the whole of
    // what was said, so ordinary talk that contains it stays a note. Case,
    // punctuation, articles and a leading "okay" or trailing "please" do not
    // matter, and a letter or two misheard is allowed for. Two words or more,
    // or one of at least seven letters.
    std::vector<std::string> phrases;
    // Runs on the game thread, between frames. What it returns is shown on
    // screen for a moment (a long list a screenful at a time); "" shows the
    // first phrase.
    std::function<std::string()> run;
    // It ends or moves the run, so a false alarm costs the player: it acts
    // once the speaker has plainly finished, 0.7 s after the last word, where
    // the others take 0.3. (A phrase that begins another, or ends in a
    // number, waits the same 0.7 s: there may be more to come.)
    bool disruptive = false;
    // For a phrase that takes a number: "{n}" in a phrase stands for a whole
    // number said in its place, in digits or in words ("jump to level {n}" is
    // heard for "jump to level twelve"), one to a phrase. Such a phrase runs
    // this, with the number; a phrase without one runs `run`, or this with -1
    // when there is no `run`.
    std::function<std::string(int number)> runWith;
};

// Register a command, or replace the one with the same id. Any thread; before
// ge::run is usual. False, with the reason in the log and on screen, and
// nothing changed: no id, no handler, no phrases, a phrase too short to be
// told from chatter, a phrase another command already has, a phrase with two
// numbers, or one with a number and no runWith. Always false in
// a release build.
//
// A handler is kept until its command is removed or replaced, or ge::run ends:
// the game's commands go then, before onShutdown, and must be registered again
// for another run. What a handler captures must live that long, and a handler
// that uses what the factory makes must allow for a game that is not there
// yet. Once removeCommand, or an addCommand that replaced it, has returned,
// the old handler is not running and will not run again (unless the call came
// from inside it), so what it captured may go. Both therefore wait for a
// handler that is running: hold no lock it takes.
//
//     ge::commentary::addCommand({
//         .id = "go_to_lava",
//         .phrases = {"go to lava", "take me to the lava"},
//         .run = [&] { game.warpToLava(); return "At the lava"; },
//     });
bool addCommand(Command c);
void removeCommand(const std::string& id);

// Every command there is now, the engine's first.
std::vector<Command> commands();

// Show text on screen for `seconds`, over the game, without stopping it. More
// than five lines are shown five at a time, `seconds` each. The
// engine draws it at the end of the game's swapchain pass. It is left out of
// screenshots. No-op in a release build.
void toast(std::string text, float seconds = 2.f);

} // namespace ge::commentary
