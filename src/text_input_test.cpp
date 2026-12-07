// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T219.3 streamed text input: SP2J / SP2j framing, and the stream host's
// two halves — reading the host window's SDL text-input state into SP2J, and
// re-creating SP2j as SDL text events whose strings outlive the event drain.

#include <doctest.h>

#include "bridge/ServerTextInput.h"
#include "bridge/text_input_wire.h"
#include "text_input_props.h"

#include <ge/WireSdlEvent.h>
#include <ge/text_input.h>

#include <SDL3/SDL.h>

#include <cstring>
#include <string>
#include <vector>

using namespace ge;

namespace {

// UTF-8 for "héllo 日本".
const std::string kNonAscii = "h\xC3\xA9llo \xE6\x97\xA5\xE6\x9C\xAC";

const uint8_t* payloadOf(const std::vector<uint8_t>& msg) {
    return msg.data() + sizeof(wire::MessageHeader);
}
size_t payloadSize(const std::vector<uint8_t>& msg) {
    return msg.size() - sizeof(wire::MessageHeader);
}

// Drain the SDL queue, keeping text events with copies of their strings
// (the pointers are only valid until the strings are retired).
struct Drained {
    uint32_t type;
    std::string text;
    int32_t start = -1, length = -1;
};
std::vector<Drained> drainText() {
    std::vector<Drained> out;
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_EVENT_TEXT_INPUT) {
            out.push_back({e.type, e.text.text});
        } else if (e.type == SDL_EVENT_TEXT_EDITING) {
            out.push_back({e.type, e.edit.text, e.edit.start, e.edit.length});
        } else if (e.type == SDL_EVENT_KEY_DOWN) {
            out.push_back({e.type, SDL_GetKeyName(e.key.key)});
        }
    }
    return out;
}

} // namespace

TEST_CASE("SP2J control record round-trips and tolerates short / long records") {
    wire::TextInputControl c{};
    c.flags = wire::kTextInputActive | wire::kTextInputHasArea | wire::kTextInputAutocorrect;
    c.inputType = SDL_TEXTINPUT_TYPE_TEXT_EMAIL;
    c.capitalization = SDL_CAPITALIZE_NONE;
    c.areaX = 0.25f;
    c.areaY = 0.1f;
    c.areaW = 0.5f;
    c.areaH = 0.08f;
    c.cursor = 0.125f;
    const auto msg = textwire::encodeControl(c);
    wire::MessageHeader hdr{};
    std::memcpy(&hdr, msg.data(), sizeof(hdr));
    CHECK(hdr.magic == wire::kTextInputControlMagic);
    CHECK(hdr.length == sizeof(wire::TextInputControl));

    wire::TextInputControl back{};
    REQUIRE(textwire::parseControl(payloadOf(msg), payloadSize(msg), back));
    CHECK(back.version == wire::kTextInputControlVersion);
    CHECK(back.flags == c.flags);
    CHECK(back.inputType == SDL_TEXTINPUT_TYPE_TEXT_EMAIL);
    CHECK(back.capitalization == SDL_CAPITALIZE_NONE);
    CHECK(back.areaW == doctest::Approx(0.5f));
    CHECK(back.cursor == doctest::Approx(0.125f));

    // An older peer that only knew magic/version/flags: area defaults.
    wire::TextInputControl shortRec{};
    REQUIRE(textwire::parseControl(payloadOf(msg), 7, shortRec));
    CHECK(shortRec.flags == c.flags);
    CHECK(shortRec.areaW == 0.f);
    CHECK_FALSE(textwire::parseControl(payloadOf(msg), 6, shortRec));

    // A newer, longer record: known fields still parse.
    std::vector<uint8_t> longer(payloadOf(msg), payloadOf(msg) + payloadSize(msg));
    longer.resize(longer.size() + 16, 0xAB);
    REQUIRE(textwire::parseControl(longer.data(), longer.size(), back));
    CHECK(back.areaX == doctest::Approx(0.25f));

    // Wrong magic is not SP2J.
    std::vector<uint8_t> bad(payloadOf(msg), payloadOf(msg) + payloadSize(msg));
    bad[0] ^= 0xFF;
    CHECK_FALSE(textwire::parseControl(bad.data(), bad.size(), back));
}

TEST_CASE("SP2j text event round-trips UTF-8 and rejects inconsistent headers") {
    const auto msg = textwire::encodeEvent(wire::kTextEventEditing, kNonAscii, 3, 2);
    wire::MessageHeader hdr{};
    std::memcpy(&hdr, msg.data(), sizeof(hdr));
    CHECK(hdr.magic == wire::kTextInputEventMagic);
    CHECK(hdr.length == sizeof(wire::TextInputEventHeader) + kNonAscii.size());

    textwire::TextEvent ev;
    REQUIRE(textwire::parseEvent(payloadOf(msg), payloadSize(msg), ev));
    CHECK(ev.kind == wire::kTextEventEditing);
    CHECK(ev.text == kNonAscii);
    CHECK(ev.start == 3);
    CHECK(ev.length == 2);

    // A newer peer with a longer header: text still starts at headerBytes.
    std::vector<uint8_t> grown(payloadOf(msg), payloadOf(msg) + sizeof(wire::TextInputEventHeader));
    const uint16_t bigger = sizeof(wire::TextInputEventHeader) + 8;
    std::memcpy(grown.data() + offsetof(wire::TextInputEventHeader, headerBytes), &bigger, 2);
    grown.resize(bigger, 0);
    grown.insert(grown.end(), kNonAscii.begin(), kNonAscii.end());
    REQUIRE(textwire::parseEvent(grown.data(), grown.size(), ev));
    CHECK(ev.text == kNonAscii);

    // headerBytes past the payload end → rejected.
    std::vector<uint8_t> lying(payloadOf(msg), payloadOf(msg) + payloadSize(msg));
    const uint16_t huge = 0xFFFF;
    std::memcpy(lying.data() + offsetof(wire::TextInputEventHeader, headerBytes), &huge, 2);
    CHECK_FALSE(textwire::parseEvent(lying.data(), lying.size(), ev));

    // Truncated before kind → rejected.
    CHECK_FALSE(textwire::parseEvent(payloadOf(msg), 8, ev));

    // Oversized text is cut at a UTF-8 boundary, never mid-sequence.
    std::string big(wire::kMaxTextInputBytes - 1, 'a');
    big += "\xE6\x97\xA5";  // 3-byte char straddling the cap
    const auto capped = textwire::encodeEvent(wire::kTextEventCommit, big);
    REQUIRE(textwire::parseEvent(payloadOf(capped), payloadSize(capped), ev));
    CHECK(ev.text.size() == wire::kMaxTextInputBytes - 1);
}

TEST_CASE("pointer-carrying SDL events are never replayed from SP2I") {
    CHECK(textwire::sdlEventCarriesPointer(SDL_EVENT_TEXT_INPUT));
    CHECK(textwire::sdlEventCarriesPointer(SDL_EVENT_TEXT_EDITING));
    CHECK(textwire::sdlEventCarriesPointer(SDL_EVENT_DROP_FILE));
    CHECK_FALSE(textwire::sdlEventCarriesPointer(SDL_EVENT_KEY_DOWN));
    CHECK_FALSE(textwire::sdlEventCarriesPointer(SDL_EVENT_FINGER_DOWN));
}

TEST_CASE("ServerTextInput forwards the host window's text-input state as SP2J") {
    REQUIRE(SDL_Init(SDL_INIT_VIDEO));
    SDL_Window* win = SDL_CreateWindow("ge-textinput-test", 400, 200, SDL_WINDOW_HIDDEN);
    REQUIRE(win != nullptr);

    ServerTextInput ti;
    wire::TextInputControl c{};
    // Idle game: nothing to send, ever.
    CHECK_FALSE(ti.frame(false, c));
    CHECK_FALSE(ti.frame(true, c));

    // The game starts text input (raw SDL, as a non-ge-wrapper caller would).
    SDL_PropertiesID winProps = SDL_GetWindowProperties(win);
    SDL_SetNumberProperty(winProps, detail::kPropTextInputType, SDL_TEXTINPUT_TYPE_NUMBER);
    REQUIRE(SDL_StartTextInput(win));
    const SDL_Rect area{100, 20, 200, 40};
    REQUIRE(SDL_SetTextInputArea(win, &area, 50));
    REQUIRE(ti.frame(false, c));
    CHECK((c.flags & wire::kTextInputActive) != 0);
    CHECK((c.flags & wire::kTextInputHasArea) != 0);
    CHECK(c.inputType == SDL_TEXTINPUT_TYPE_NUMBER);
    CHECK(c.areaX == doctest::Approx(0.25f));
    CHECK(c.areaY == doctest::Approx(0.1f));
    CHECK(c.areaW == doctest::Approx(0.5f));
    CHECK(c.areaH == doctest::Approx(0.2f));
    CHECK(c.cursor == doctest::Approx(0.125f));

    // Unchanged: no resend unless a glass (re)took the seat.
    CHECK_FALSE(ti.frame(false, c));
    REQUIRE(ti.frame(true, c));
    CHECK((c.flags & wire::kTextInputActive) != 0);

    // Moving the field is a change.
    const SDL_Rect moved{100, 60, 200, 40};
    REQUIRE(SDL_SetTextInputArea(win, &moved, 0));
    REQUIRE(ti.frame(false, c));
    CHECK(c.areaY == doctest::Approx(0.3f));

    // Stop hides the keyboard.
    REQUIRE(SDL_StopTextInput(win));
    REQUIRE(ti.frame(false, c));
    CHECK(c.flags == 0);
    CHECK_FALSE(ti.frame(true, c));  // inactive: a reseated glass needs nothing

    SDL_DestroyWindow(win);
    SDL_Quit();
}

TEST_CASE("ServerTextInput forwards a windowless (headless) host's text input as SP2J") {
    // 🎯T128.6 A headless stream server has no SDL window: ge::textinput
    // records the state itself and the bridge reads it from there.
    REQUIRE(SDL_Init(SDL_INIT_EVENTS));
    REQUIRE(detail::hostWindow() == nullptr);
    const Context ctx(400, 200, DeviceClass::Desktop, ":memory:", "");
    const Rect full = ctx.fullRectInPts();
    REQUIRE(full.w > 0.f);

    ServerTextInput ti;
    wire::TextInputControl c{};
    CHECK_FALSE(ti.frame(false, c));
    CHECK_FALSE(textinput::active(ctx));

    textinput::Options opts;
    opts.type = SDL_TEXTINPUT_TYPE_TEXT_EMAIL;
    opts.autocorrect = false;
    textinput::start(ctx, opts);
    textinput::setArea(ctx, Rect{full.x + full.w * 0.25f, full.y + full.h * 0.1f,
                                 full.w * 0.5f, full.h * 0.2f},
                       full.w * 0.125f);
    CHECK(textinput::active(ctx));
    REQUIRE(ti.frame(false, c));
    CHECK((c.flags & wire::kTextInputActive) != 0);
    CHECK((c.flags & wire::kTextInputHasArea) != 0);
    CHECK((c.flags & wire::kTextInputAutocorrect) == 0);
    CHECK(c.inputType == SDL_TEXTINPUT_TYPE_TEXT_EMAIL);
    CHECK(c.areaX == doctest::Approx(0.25f));
    CHECK(c.areaY == doctest::Approx(0.1f));
    CHECK(c.areaW == doctest::Approx(0.5f));
    CHECK(c.areaH == doctest::Approx(0.2f));
    CHECK(c.cursor == doctest::Approx(0.125f));
    CHECK_FALSE(ti.frame(false, c));

    textinput::stop(ctx);
    CHECK_FALSE(textinput::active(ctx));
    REQUIRE(ti.frame(false, c));
    CHECK(c.flags == 0);
    SDL_Quit();
}

TEST_CASE("ServerTextInput re-creates SP2j as SDL text events, in wire order with keys") {
    REQUIRE(SDL_Init(SDL_INIT_VIDEO));
    SDL_Window* win = SDL_CreateWindow("ge-textinput-test", 400, 200, SDL_WINDOW_HIDDEN);
    REQUIRE(win != nullptr);
    drainText();

    ServerTextInput ti;
    wire::TextInputControl c{};
    ti.frame(false, c);  // learns the window id

    auto viaWire = [&](uint8_t kind, const std::string& text, int32_t s = -1, int32_t l = -1) {
        const auto msg = textwire::encodeEvent(kind, text, s, l);
        textwire::TextEvent ev;
        REQUIRE(textwire::parseEvent(payloadOf(msg), payloadSize(msg), ev));
        return ti.deliver(ev);
    };
    CHECK(viaWire(wire::kTextEventEditing, "h\xC3\xA9", 2, 0));
    CHECK(viaWire(wire::kTextEventCommit, kNonAscii));
    // A Backspace key event from SP2I lands after the text it follows.
    SDL_Event key{};
    key.type = SDL_EVENT_KEY_DOWN;
    key.key.key = SDLK_BACKSPACE;
    std::vector<uint8_t> sp2i;
    wire::packSdlEvent(key, sp2i);
    SDL_Event unpacked{};
    REQUIRE(wire::unpackSdlEvent(sp2i, unpacked));
    REQUIRE(SDL_PushEvent(&unpacked));
    CHECK(viaWire(wire::kTextEventCommit, "!"));
    // Empty commits and unknown kinds are dropped.
    CHECK_FALSE(viaWire(wire::kTextEventCommit, ""));
    CHECK_FALSE(viaWire(99, "x"));

    const auto got = drainText();
    REQUIRE(got.size() == 4);
    CHECK(got[0].type == SDL_EVENT_TEXT_EDITING);
    CHECK(got[0].text == "h\xC3\xA9");
    CHECK(got[0].start == 2);
    CHECK(got[0].length == 0);
    CHECK(got[1].type == SDL_EVENT_TEXT_INPUT);
    CHECK(got[1].text == kNonAscii);
    CHECK(got[2].type == SDL_EVENT_KEY_DOWN);
    CHECK(got[3].type == SDL_EVENT_TEXT_INPUT);
    CHECK(got[3].text == "!");

    // Strings survive the frame they arrived in (the game reads them during
    // the next frame's drain), then retire.
    CHECK(viaWire(wire::kTextEventCommit, "late"));
    ti.frame(false, c);  // end of the frame the event arrived in
    const auto late = drainText();  // next frame's pumpEvents
    REQUIRE(late.size() == 1);
    CHECK(late[0].text == "late");
    ti.frame(false, c);  // now it may be freed

    SDL_DestroyWindow(win);
    SDL_Quit();
}
