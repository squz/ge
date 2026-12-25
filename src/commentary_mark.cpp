// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#include "commentary_mark.h"

#ifndef NDEBUG

#include <algorithm>

namespace ge::commentary {

namespace {
constexpr float kWordSeconds = 4.f, kHeardWordSeconds = 2.5f;
constexpr float kWordGapPt = 6.f;  // from the dot to the word's box
}

DotLook dotLook(const Status& s) {
    DotLook out;
    if (s.mark == Mark::None) return out;
    // A device Jevons is not set up to hear, and a run spyder launched, which
    // is never listened to, say so once and then show nothing.
    if (s.mark == Mark::NotHeard && s.age >= kWordSeconds &&
        (s.reason == "device not set up" || s.reason == "opened by spyder, reopen to talk")) return out;
    out.diameterPt = 9.f;
    float words = kWordSeconds;
    switch (s.mark) {
    case Mark::Sending:   out.diameterPt = 13.f; out.color = {1.f, 0.12f, 0.1f, 1.f}; words = 0.f; break;
    case Mark::Muted:     out.color = {0.6f, 0.6f, 0.6f, 0.85f}; break;
    case Mark::NotHeard:  out.color = {1.f, 0.65f, 0.1f, 0.95f}; break;
    case Mark::Held:      out.color = {1.f, 0.65f, 0.1f, 0.95f}; out.ring = true; out.middle = {0.05f, 0.08f, 0.1f, 1.f}; break;
    case Mark::Listening:
    case Mark::None:      out.color = {1.f, 0.15f, 0.12f, 0.55f}; words = kHeardWordSeconds; break;
    }
    if (!s.commandsOff.empty()) {
        const bool talk = s.mark == Mark::Sending;
        out.middle = talk ? out.color : Color{0.7f, 0.12f, 0.1f, 1.f};
        out.color = {1.f, 0.65f, 0.1f, 0.95f};
        out.ring = true;
        out.word = talk || s.age < kWordSeconds;
        return out;
    }
    out.word = s.age < words;
    return out;
}

std::string dotWord(const Status& s) {
    if (!s.commandsOff.empty()) return "VOICE COMMANDS OFF: " + s.commandsOff;
    switch (s.mark) {
    case Mark::Muted:     return "MIC OFF";
    case Mark::NotHeard:  return "NOT HEARD: " + s.reason;
    case Mark::Held:      return "MIC WAITS: " + s.reason;
    case Mark::Listening: return "MIC ON";
    case Mark::Sending:
    case Mark::None:      break;
    }
    return {};
}

DotPlace placeDot(const SessionHostConfig::MicDot& at, const Rect& safe, float d, la::float2 wordPt, float padPt) {
    using Corner = SessionHostConfig::MicDot::Corner;
    const bool right = at.corner == Corner::TopRight || at.corner == Corner::BottomRight;
    const bool bottom = at.corner == Corner::BottomLeft || at.corner == Corner::BottomRight;
    const float r = d * 0.5f + kDotRimPt;
    // Wholly inside, whatever the inset: a dot off the screen would read as a
    // closed microphone.
    const auto within = [r](float v, float lo, float size) {
        return std::clamp(v, lo + r, std::max(lo + r, lo + size - r));
    };
    DotPlace out;
    out.center = {within(right ? safe.x + safe.w - at.insetX : safe.x + at.insetX, safe.x, safe.w),
                  within(bottom ? safe.y + safe.h - at.insetY : safe.y + at.insetY, safe.y, safe.h)};
    if (wordPt.x <= 0.f || wordPt.y <= 0.f) return out;
    const float leftRoom = out.center.x - r - kWordGapPt - safe.x;
    const float rightRoom = safe.x + safe.w - (out.center.x + r + kWordGapPt);
    const float room = std::max(leftRoom, rightRoom) - 2.f * padPt;
    if (room <= 0.f) return out;  // the dot still says it
    out.wordScale = std::min(room / wordPt.x, 1.f);
    const la::float2 box = wordPt * out.wordScale + la::float2{2.f * padPt, 2.f * padPt};
    const float x = leftRoom > rightRoom ? out.center.x - r - kWordGapPt - box.x : out.center.x + r + kWordGapPt;
    const float y = std::clamp(out.center.y - box.y * 0.5f, safe.y, std::max(safe.y, safe.y + safe.h - box.y));
    out.word = {x, y, box.x, box.y};
    return out;
}

} // namespace ge::commentary

#endif
