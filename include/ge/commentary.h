// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// ge::commentary: spoken play-test commentary from a dev build.
//
// While it is on, the app captures the microphone (16 kHz mono PCM) and
// pushes it, raw, over the spyder app channel. Nothing else happens here: no
// transcription, no credentials, no network connection of its own. The Mac
// turns the audio into words and files them with the thread working on the
// game (docs/commentary.md).
//
// Off by default. Turned on from the spyder side (the `commentary_set`
// app-channel method) or by the app (setListening, e.g. from a gesture). It
// turns itself off when the app channel drops, so the microphone is never
// open with nobody on the other end.
//
// The whole feature is compiled out under NDEBUG, like the app channel it
// rides on: a release build has no capture code and never asks for the
// microphone.

#pragma once

namespace ge::commentary {

// True while microphone audio is being sent. An app draws its own small
// mark from this; the engine draws nothing.
bool listening();

// Turn commentary on or off from the app. Opening the microphone can wait on
// the platform's permission prompt, so this returns at once and listening()
// follows. No-op without a live app channel, and in release builds.
void setListening(bool on);

} // namespace ge::commentary
