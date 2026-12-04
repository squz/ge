// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Text input for ge apps (🎯T219.3) — show the on-screen keyboard and get
// typed text as SDL_EVENT_TEXT_INPUT / SDL_EVENT_TEXT_EDITING in onEvent.
//
// ge owns the SDL window, so a game cannot call SDL_StartTextInput itself
// without fishing for it; these calls resolve the host window and drive
// SDL's own text-input API on it. Direct builds behave exactly as SDL does
// natively (the device keyboard appears on iOS / Android, IME on desktop).
//
// Server (stream) builds: the window is the hidden host window, so nothing
// shows on the Mac. Each frame the stream host reads the window's text-input
// state (SDL_TextInputActive / SDL_GetTextInputArea, plus the hints recorded
// here) and forwards changes to the player as SP2J; the player raises its
// own keyboard, and what the user types comes back as SP2j and reaches
// onEvent as ordinary SDL text events. Because the host reads SDL's state,
// a game that calls SDL_StartTextInput / SDL_StopTextInput /
// SDL_SetTextInputArea on the host window directly is forwarded too — it
// just gets the default keyboard hints.
//
// Key events (Backspace, Return, arrows) keep arriving as SDL key events.
// Text event strings are valid for the duration of the onEvent call, as with
// native SDL: copy them if you keep them.
//
// Game thread only, like every SDL video call.
#pragma once

#include <ge/SessionHost.h>  // ge::Context, ge::Rect

#include <SDL3/SDL_keyboard.h>

namespace ge::textinput {

struct Options {
    SDL_TextInputType  type = SDL_TEXTINPUT_TYPE_TEXT;
    SDL_Capitalization capitalization = SDL_CAPITALIZE_SENTENCES;
    bool autocorrect = true;
    bool multiline = false;
};

// Start text input (show the keyboard). Calling it again while active
// updates the hints.
void start(const Context& ctx, const Options& options = {});

// Stop text input (hide the keyboard).
void stop(const Context& ctx);

// True while text input is on for the host window.
bool active(const Context& ctx);

// The field being edited, in Context points (the space of fullRectInPts),
// and the cursor's x offset from areaPts.x. The OS uses it to keep the
// field visible above the keyboard and to place IME candidates.
void setArea(const Context& ctx, const Rect& areaPts, float cursorPts = 0.f);

} // namespace ge::textinput
