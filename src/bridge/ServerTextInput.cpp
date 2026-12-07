// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#include "ServerTextInput.h"

#include "../text_input_props.h"

#include <SDL3/SDL.h>
#include <spdlog/spdlog.h>

#include <cstring>

namespace ge {

namespace {

bool sameControl(const wire::TextInputControl& a, const wire::TextInputControl& b) {
    return a.flags == b.flags && a.inputType == b.inputType &&
           a.capitalization == b.capitalization && a.areaX == b.areaX &&
           a.areaY == b.areaY && a.areaW == b.areaW && a.areaH == b.areaH &&
           a.cursor == b.cursor;
}

// 🎯T128.6 A headless host has no window: read what ge::textinput recorded.
wire::TextInputControl sampleWindowless() {
    wire::TextInputControl c{};
    const detail::WindowlessTextInput t = detail::windowlessTextInput();
    if (!t.active) return c;  // inactive: flags == 0
    c.flags |= wire::kTextInputActive;
    c.inputType = static_cast<uint8_t>(t.type);
    c.capitalization = static_cast<uint8_t>(t.capitalization);
    if (t.autocorrect) c.flags |= wire::kTextInputAutocorrect;
    if (t.multiline) c.flags |= wire::kTextInputMultiline;
    if (t.hasArea) {
        c.flags |= wire::kTextInputHasArea;
        c.areaX = t.areaX;
        c.areaY = t.areaY;
        c.areaW = t.areaW;
        c.areaH = t.areaH;
        c.cursor = t.cursor;
    }
    return c;
}

} // namespace

wire::TextInputControl ServerTextInput::sample() {
    wire::TextInputControl c{};
    SDL_Window* w = detail::hostWindow();
    if (!w) return sampleWindowless();
    if (!SDL_TextInputActive(w)) return c;  // inactive: flags == 0
    c.flags |= wire::kTextInputActive;

    const SDL_PropertiesID props = SDL_GetWindowProperties(w);
    c.inputType = static_cast<uint8_t>(SDL_GetNumberProperty(
        props, detail::kPropTextInputType, SDL_TEXTINPUT_TYPE_TEXT));
    c.capitalization = static_cast<uint8_t>(SDL_GetNumberProperty(
        props, detail::kPropTextInputCapitalization, SDL_CAPITALIZE_SENTENCES));
    if (SDL_GetBooleanProperty(props, detail::kPropTextInputAutocorrect, true))
        c.flags |= wire::kTextInputAutocorrect;
    if (SDL_GetBooleanProperty(props, detail::kPropTextInputMultiline, false))
        c.flags |= wire::kTextInputMultiline;

    SDL_Rect r{};
    int cursor = 0;
    int ww = 0, wh = 0;
    SDL_GetWindowSize(w, &ww, &wh);
    if (SDL_GetTextInputArea(w, &r, &cursor) && r.w > 0 && r.h > 0 && ww > 0 && wh > 0) {
        c.flags |= wire::kTextInputHasArea;
        c.areaX = float(r.x) / float(ww);
        c.areaY = float(r.y) / float(wh);
        c.areaW = float(r.w) / float(ww);
        c.areaH = float(r.h) / float(wh);
        c.cursor = float(cursor) / float(ww);
    }
    return c;
}

bool ServerTextInput::frame(bool resend, wire::TextInputControl& out) {
    const wire::TextInputControl now = sample();
    SDL_Window* w = detail::hostWindow();
    std::lock_guard<std::mutex> lk(mu_);
    windowId_ = w ? SDL_GetWindowID(w) : 0;
    // Strings pushed before the previous frame's end have been through a
    // full pumpEvents drain since; release them. Newer ones wait a frame.
    draining_.clear();
    draining_.swap(fresh_);

    const bool changed = !haveLast_ || !sameControl(now, last_);
    const bool active = (now.flags & wire::kTextInputActive) != 0;
    // The first sample only matters if input is already on; an idle game
    // never sends SP2J at all.
    if (!haveLast_ && !active) {
        haveLast_ = true;
        last_ = now;
        return false;
    }
    if (!changed && !(resend && active)) return false;
    haveLast_ = true;
    last_ = now;
    out = now;
    return true;
}

bool ServerTextInput::deliver(const textwire::TextEvent& ev) {
    if (ev.kind != wire::kTextEventCommit && ev.kind != wire::kTextEventEditing) return false;
    if (ev.kind == wire::kTextEventCommit && ev.text.empty()) return false;

    std::unique_ptr<char[]> storage(new char[ev.text.size() + 1]);
    std::memcpy(storage.get(), ev.text.data(), ev.text.size());
    storage[ev.text.size()] = '\0';

    SDL_Event e{};
    std::lock_guard<std::mutex> lk(mu_);
    if (ev.kind == wire::kTextEventCommit) {
        e.type = SDL_EVENT_TEXT_INPUT;
        e.text.windowID = windowId_;
        e.text.text = storage.get();
    } else {
        e.type = SDL_EVENT_TEXT_EDITING;
        e.edit.windowID = windowId_;
        e.edit.text = storage.get();
        e.edit.start = ev.start;
        e.edit.length = ev.length;
    }
    // Pushed under mu_, so frame() cannot retire this string between the
    // push and its entry into fresh_.
    if (!SDL_PushEvent(&e)) {
        SPDLOG_WARN("ServerTextInput: SDL_PushEvent failed: {}", SDL_GetError());
        return false;
    }
    fresh_.push_back(std::move(storage));
    return true;
}

} // namespace ge
