// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Internal: where ge::textinput records keyboard hints for the stream host
// (🎯T219.3). SDL keeps the props passed to SDL_StartTextInputWithProperties
// private, so ge mirrors the hints into the window's own property set under
// ge-prefixed names; the server's text-input bridge reads them back when it
// builds SP2J. Absent props mean SDL's defaults.
#pragma once

#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_video.h>

namespace ge::detail {

inline constexpr const char* kPropTextInputType = "ge.textinput.type";
inline constexpr const char* kPropTextInputCapitalization = "ge.textinput.capitalization";
inline constexpr const char* kPropTextInputAutocorrect = "ge.textinput.autocorrect";
inline constexpr const char* kPropTextInputMultiline = "ge.textinput.multiline";

// 🎯T128.6 A headless stream server has no window, so SDL holds no
// text-input state for it. ge::textinput records the state here instead, and
// the server's text-input bridge reads it when hostWindow() is null. The area
// is normalised to the Context's full rect, as SP2J carries it.
struct WindowlessTextInput {
    bool active = false;
    int type = SDL_TEXTINPUT_TYPE_TEXT;
    int capitalization = SDL_CAPITALIZE_SENTENCES;
    bool autocorrect = true;
    bool multiline = false;
    bool hasArea = false;
    float areaX = 0.f, areaY = 0.f, areaW = 0.f, areaH = 0.f;
    float cursor = 0.f;
};

// Snapshot of the windowless state (defined in text_input.cpp).
WindowlessTextInput windowlessTextInput();

// The window ge hosts the game in. ge creates exactly one per process (the
// visible direct window, or a server build's hidden host window); a
// headless server has none.
inline SDL_Window* hostWindow() {
    int count = 0;
    SDL_Window** windows = SDL_GetWindows(&count);
    SDL_Window* w = (windows && count > 0) ? windows[0] : nullptr;
    SDL_free(windows);
    return w;
}

} // namespace ge::detail
