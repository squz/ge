// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T219.3 proving ground: a one-line text field drawn over the arena.
// Enabled with TEXT_FIELD=1 (tap the field to type) or TEXT_FIELD=auto
// (text input starts on the first frame, for scripted runs). Tap outside
// the field or press Return to stop; Backspace deletes a character.
// TEXT_FIELD_FONT=<ge::resolveFont URI> picks the face — the default
// sans-serif has no CJK glyphs, so non-ASCII checks pass a CJK-capable
// font. Every change is logged ("textfield: …") for server-log evidence.
//
// The field uses only public ge API (ge::textinput + SDL text events), so
// it behaves the same in a direct build (the device keyboard on the device
// itself) and a server build (the player's keyboard, text over SP2j).
#pragma once

#include <ge/FontLoader.h>
#include <ge/SessionHost.h>
#include <ge/sprite.h>

#include <SDL3/SDL_events.h>

#include <string>

namespace tiltbuggy {

class TextFieldDemo {
public:
    TextFieldDemo(std::string fontUri, bool autoStart);

    // Returns true when the event was the field's (the game ignores it).
    bool handleEvent(const SDL_Event& e, const ge::Context& ctx);

    // Draw inside the frame's open pass (Renderer::overlay).
    void draw(const ge::Context& c);

private:
    ge::Rect fieldRect(const ge::Context& c) const;
    void begin(const ge::Context& ctx);
    void end(const ge::Context& ctx, const char* why);
    void changed(const char* what);

    std::string fontUri_;
    ge::FontRef font_{};
    bool fontOk_ = false;
    bool autoStart_ = false;
    std::string value_;
    std::string composition_;
    bool dirty_ = true;
    bool wasActive_ = false;
    ge::Sprite text_;
    ge::Sprite boxIdle_;
    ge::Sprite boxActive_;
    float textPpp_ = 1.f;
};

} // namespace tiltbuggy
