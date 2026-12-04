// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// ServerTextInput — the stream host's half of streamed text input
// (🎯T219.3). One per ServerSession, so per session (🎯T163).
//
//   Game → glass. Mechanism: poll, once per frame on the game thread, the
//   host window's SDL text-input state (SDL_TextInputActive,
//   SDL_GetTextInputArea, and the keyboard hints ge::textinput records on
//   the window). Polling SDL's own state, rather than a ge-only call path,
//   means a game that drives SDL_StartTextInput / SDL_StopTextInput /
//   SDL_SetTextInputArea directly is forwarded too, and nothing hooks or
//   wraps SDL. The cost is one property read per frame; a change reaches the
//   glass at most one frame late, which a keyboard animation hides. A state
//   change becomes one SP2J record.
//
//   Glass → game. SP2j text events arrive on a wire input thread and are
//   pushed into the SDL queue in wire order, interleaved correctly with the
//   SP2I key events from the same thread (Backspace after "b" stays after
//   "b"). SDL copies the event struct but not its string, so the strings
//   live in a pool here and are released two frames later: everything
//   pushed before frame N's end has been drained by frame N+1's pumpEvents
//   (DirectRenderHost drains the queue completely each frame), so frame
//   N+1's end may free it.
#pragma once

#include <ge/Protocol.h>

#include "text_input_wire.h"

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace ge {

class ServerTextInput {
public:
    // Game thread, once per frame. Reads the host window and returns true
    // with `out` set when the state differs from what was last handed out
    // (or `resend` is set and input is active — a glass (re)took the seat).
    // Also releases text-event strings the game has finished with.
    bool frame(bool resend, wire::TextInputControl& out);

    // Any thread (a wire input thread). Re-creates one SP2j event as an SDL
    // text event on the host window and pushes it. Unknown kinds are
    // dropped. Returns true when an event was pushed.
    bool deliver(const textwire::TextEvent& ev);

    // Current host window state, without change tracking (tests / logging).
    static wire::TextInputControl sample();

private:
    std::mutex mu_;
    bool haveLast_ = false;
    wire::TextInputControl last_{};
    uint32_t windowId_ = 0;
    // Two-phase retirement (see the file comment).
    std::vector<std::unique_ptr<char[]>> fresh_;
    std::vector<std::unique_ptr<char[]>> draining_;
};

} // namespace ge
