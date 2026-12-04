// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// SP2U / SP2u codec for glass effects (🎯T219.2 / 🎯T219.5). Pure byte
// packing; the spyder player carries its own copy of the same layout
// (protocol-only coupling, see include/ge/Protocol.h).

#include "effects_internal.h"

#include <algorithm>
#include <cstring>

namespace ge::detail {

namespace {

std::uint32_t clampLen(std::size_t n) {
    return static_cast<std::uint32_t>(
        std::min<std::size_t>(n, wire::kMaxGlassEffectTextBytes));
}

} // namespace

std::vector<std::uint8_t> encodeGlassEffect(const GlassEffectRequest& r) {
    wire::GlassEffect h{};
    h.headerBytes = static_cast<std::uint16_t>(sizeof(h));
    h.kind = r.kind;
    h.style = r.style;
    h.requestId = r.requestId;
    h.textLen = clampLen(r.text.size());
    h.urlLen = clampLen(r.url.size());
    std::vector<std::uint8_t> out(sizeof(h) + h.textLen + h.urlLen);
    std::memcpy(out.data(), &h, sizeof(h));
    std::memcpy(out.data() + sizeof(h), r.text.data(), h.textLen);
    std::memcpy(out.data() + sizeof(h) + h.textLen, r.url.data(), h.urlLen);
    return out;
}

bool decodeGlassEffect(const std::uint8_t* p, std::size_t n, GlassEffectRequest& out) {
    wire::GlassEffect h{};
    if (!p || n < sizeof(h)) return false;
    std::memcpy(&h, p, sizeof(h));
    if (h.magic != wire::kGlassEffectMagic) return false;
    if (h.headerBytes < sizeof(h) || h.headerBytes > n) return false;
    if (h.textLen > wire::kMaxGlassEffectTextBytes ||
        h.urlLen > wire::kMaxGlassEffectTextBytes)
        return false;
    const std::size_t need = std::size_t(h.headerBytes) + h.textLen + h.urlLen;
    if (need > n) return false;
    const char* s = reinterpret_cast<const char*>(p + h.headerBytes);
    out.kind = h.kind;
    out.style = h.style;
    out.requestId = h.requestId;
    out.text.assign(s, h.textLen);
    out.url.assign(s + h.textLen, h.urlLen);
    return true;
}

std::vector<std::uint8_t> encodeGlassEffectReply(const GlassEffectReplyView& r) {
    wire::GlassEffectReply h{};
    h.headerBytes = static_cast<std::uint16_t>(sizeof(h));
    h.kind = r.kind;
    h.status = r.status;
    h.requestId = r.requestId;
    h.textLen = clampLen(r.text.size());
    std::vector<std::uint8_t> out(sizeof(h) + h.textLen);
    std::memcpy(out.data(), &h, sizeof(h));
    std::memcpy(out.data() + sizeof(h), r.text.data(), h.textLen);
    return out;
}

bool decodeGlassEffectReply(const std::uint8_t* p, std::size_t n,
                            GlassEffectReplyView& out) {
    wire::GlassEffectReply h{};
    if (!p || n < sizeof(h)) return false;
    std::memcpy(&h, p, sizeof(h));
    if (h.magic != wire::kGlassEffectReplyMagic) return false;
    if (h.headerBytes < sizeof(h) || h.headerBytes > n) return false;
    if (h.textLen > wire::kMaxGlassEffectTextBytes) return false;
    if (std::size_t(h.headerBytes) + h.textLen > n) return false;
    out.kind = h.kind;
    out.status = h.status;
    out.requestId = h.requestId;
    out.text.assign(reinterpret_cast<const char*>(p + h.headerBytes), h.textLen);
    return true;
}

const char* glassEffectKindName(std::uint8_t kind) {
    switch (kind) {
    case wire::kGlassEffectHaptic:       return "haptic";
    case wire::kGlassEffectOpenUrl:      return "open-url";
    case wire::kGlassEffectShare:        return "share";
    case wire::kGlassEffectClipboardSet: return "clipboard-set";
    case wire::kGlassEffectClipboardGet: return "clipboard-get";
    case wire::kGlassEffectReviewPrompt: return "review-prompt";
    default:                             return "unknown";
    }
}

const char* glassHapticStyleName(std::uint8_t style) {
    switch (style) {
    case wire::kGlassHapticImpactLight:   return "impact-light";
    case wire::kGlassHapticImpactMedium:  return "impact-medium";
    case wire::kGlassHapticImpactHeavy:   return "impact-heavy";
    case wire::kGlassHapticImpactSoft:    return "impact-soft";
    case wire::kGlassHapticImpactRigid:   return "impact-rigid";
    case wire::kGlassHapticNotifySuccess: return "notify-success";
    case wire::kGlassHapticNotifyWarning: return "notify-warning";
    case wire::kGlassHapticNotifyError:   return "notify-error";
    case wire::kGlassHapticSelection:     return "selection";
    default:                              return "unknown";
    }
}

} // namespace ge::detail
