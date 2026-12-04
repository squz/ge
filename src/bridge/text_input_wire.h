// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// SP2J / SP2j framing for streamed text input (🎯T219.3). Header-only and
// pure so the encode / parse rules are unit-testable without a socket
// (src/text_input_test.cpp). The player keeps its own copy of these rules in
// spyder (protocol-only coupling); the byte layout is wire::TextInputControl
// and wire::TextInputEventHeader in <ge/Protocol.h>.
#pragma once

#include <ge/Protocol.h>

#include <SDL3/SDL_events.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace ge {
namespace textwire {

// Whole SP2J message (MessageHeader + TextInputControl).
inline std::vector<uint8_t> encodeControl(const wire::TextInputControl& c) {
    wire::TextInputControl rec = c;
    rec.magic = wire::kTextInputControlMagic;
    rec.version = wire::kTextInputControlVersion;
    const wire::MessageHeader hdr{wire::kTextInputControlMagic,
                                  static_cast<uint32_t>(sizeof(rec))};
    std::vector<uint8_t> out(sizeof(hdr) + sizeof(rec));
    std::memcpy(out.data(), &hdr, sizeof(hdr));
    std::memcpy(out.data() + sizeof(hdr), &rec, sizeof(rec));
    return out;
}

// Parse an SP2J payload (bytes after the MessageHeader). A short (older)
// record leaves the missing trailing fields at their defaults; a longer
// (newer) one is truncated to the fields this build knows. The minimum is
// magic + version + flags (7 bytes) — without flags there is no state.
inline bool parseControl(const uint8_t* payload, size_t n,
                         wire::TextInputControl& out) {
    constexpr size_t kMin = offsetof(wire::TextInputControl, flags) + 1;
    if (!payload || n < kMin) return false;
    wire::TextInputControl rec{};
    std::memcpy(&rec, payload, std::min(n, sizeof(rec)));
    if (rec.magic != wire::kTextInputControlMagic) return false;
    out = rec;
    return true;
}

// Whole SP2j message (MessageHeader + TextInputEventHeader + UTF-8 text).
// Text longer than kMaxTextInputBytes is truncated at a UTF-8 boundary.
inline std::vector<uint8_t> encodeEvent(uint8_t kind, const std::string& text,
                                        int32_t start = -1, int32_t length = -1) {
    size_t n = std::min<size_t>(text.size(), wire::kMaxTextInputBytes);
    while (n > 0 && n < text.size() &&
           (static_cast<uint8_t>(text[n]) & 0xC0) == 0x80) {
        --n;  // never split a multi-byte sequence
    }
    wire::TextInputEventHeader eh{};
    eh.kind = kind;
    eh.start = start;
    eh.length = length;
    eh.headerBytes = static_cast<uint16_t>(sizeof(eh));
    const uint32_t payloadLen = static_cast<uint32_t>(sizeof(eh) + n);
    const wire::MessageHeader hdr{wire::kTextInputEventMagic, payloadLen};
    std::vector<uint8_t> out(sizeof(hdr) + payloadLen);
    std::memcpy(out.data(), &hdr, sizeof(hdr));
    std::memcpy(out.data() + sizeof(hdr), &eh, sizeof(eh));
    if (n) std::memcpy(out.data() + sizeof(hdr) + sizeof(eh), text.data(), n);
    return out;
}

struct TextEvent {
    uint8_t kind = 0;
    int32_t start = -1;
    int32_t length = -1;
    std::string text;
};

// Parse an SP2j payload (bytes after the MessageHeader). The text runs from
// headerBytes to the end of the payload. Rejects a header that claims to end
// before the v1 fields this build reads, or past the payload, and text over
// kMaxTextInputBytes. Does not judge `kind`: callers ignore unknown kinds.
inline bool parseEvent(const uint8_t* payload, size_t n, TextEvent& out) {
    constexpr size_t kV1 = sizeof(wire::TextInputEventHeader);
    if (!payload || n < offsetof(wire::TextInputEventHeader, kind) + 1) return false;
    wire::TextInputEventHeader eh{};
    std::memcpy(&eh, payload, std::min(n, kV1));
    if (eh.magic != wire::kTextInputEventMagic) return false;
    if (eh.headerBytes < offsetof(wire::TextInputEventHeader, kind) + 1) return false;
    if (eh.headerBytes > n) return false;
    if (eh.headerBytes < kV1) {
        // An older, shorter header: fields past it were never sent.
        if (eh.headerBytes <= offsetof(wire::TextInputEventHeader, start)) eh.start = -1;
        if (eh.headerBytes <= offsetof(wire::TextInputEventHeader, length)) eh.length = -1;
    }
    const size_t textBytes = n - eh.headerBytes;
    if (textBytes > wire::kMaxTextInputBytes) return false;
    out.kind = eh.kind;
    out.start = eh.start;
    out.length = eh.length;
    out.text.assign(reinterpret_cast<const char*>(payload) + eh.headerBytes, textBytes);
    return true;
}

// SDL events whose payload is a pointer into the sender's memory. They mean
// nothing after crossing the wire as raw SP2I bytes, so the server drops
// them (text arrives as SP2j instead).
inline bool sdlEventCarriesPointer(uint32_t type) {
    switch (type) {
    case SDL_EVENT_TEXT_EDITING:
    case SDL_EVENT_TEXT_INPUT:
    case SDL_EVENT_TEXT_EDITING_CANDIDATES:
    case SDL_EVENT_CLIPBOARD_UPDATE:
    case SDL_EVENT_DROP_FILE:
    case SDL_EVENT_DROP_TEXT:
    case SDL_EVENT_DROP_BEGIN:
    case SDL_EVENT_DROP_COMPLETE:
    case SDL_EVENT_DROP_POSITION:
        return true;
    default:
        return false;
    }
}

}  // namespace textwire
}  // namespace ge
