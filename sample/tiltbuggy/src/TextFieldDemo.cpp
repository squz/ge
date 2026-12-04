// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#include "TextFieldDemo.h"

#include "Renderer.h"

#include <ge/ortho.h>
#include <ge/sdl_input.h>
#include <ge/svg.h>
#include <ge/text.h>
#include <ge/text_input.h>
#include <ge/transform.h>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <exception>
#include <utility>

namespace tiltbuggy {

namespace {

constexpr float kFieldMaxWPts = 520.f;
constexpr float kFieldWFrac   = 0.6f;
constexpr float kFieldHPts    = 44.f;
constexpr float kFieldGapPts  = 8.f;   // below the title banner
constexpr float kTextPt       = 22.f;
constexpr float kTextInsetPts = 12.f;
// Box art raster size (stretched to the field; corners stay round enough).
constexpr int kBoxPxW = 1040;
constexpr int kBoxPxH = 88;

const char* kBoxIdleSvg =
    R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="1040" height="88">
            <rect x="3" y="3" width="1034" height="82" rx="16"
                  fill="#000000" fill-opacity="0.6" stroke="#9e9e9e" stroke-width="4"/>
          </svg>)SVG";
const char* kBoxActiveSvg =
    R"SVG(<svg xmlns="http://www.w3.org/2000/svg" width="1040" height="88">
            <rect x="3" y="3" width="1034" height="82" rx="16"
                  fill="#000000" fill-opacity="0.75" stroke="#ffb300" stroke-width="6"/>
          </svg>)SVG";

void popCodepoint(std::string& s) {
    while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80) s.pop_back();
    if (!s.empty()) s.pop_back();
}

} // namespace

TextFieldDemo::TextFieldDemo(std::string fontUri, bool autoStart)
    : fontUri_(std::move(fontUri)), autoStart_(autoStart) {
    try {
        font_ = ge::resolveFont(fontUri_);
        fontOk_ = true;
    } catch (const std::exception& e) {
        SPDLOG_ERROR("textfield: font '{}' unavailable: {}", fontUri_, e.what());
    }
    SPDLOG_INFO("textfield: enabled (font '{}', autostart={})", fontUri_, autoStart_);
}

ge::Rect TextFieldDemo::fieldRect(const ge::Context& c) const {
    ge::Rect draw = c.drawSafeRectInPts();
    if (draw.empty()) draw = c.fullRectInPts();
    const float w = std::min(draw.w * kFieldWFrac, kFieldMaxWPts);
    const ge::Rect banner = Renderer::titleBannerRectInPts(c);
    const float y = banner.empty() ? draw.y + kFieldGapPts : banner.y + banner.h + kFieldGapPts;
    return ge::Rect{draw.x + (draw.w - w) * 0.5f, y, w, kFieldHPts};
}

void TextFieldDemo::changed(const char* what) {
    dirty_ = true;
    SPDLOG_INFO("textfield: {} → value='{}' composition='{}'", what, value_, composition_);
}

void TextFieldDemo::begin(const ge::Context& ctx) {
    ge::textinput::start(ctx);
    ge::textinput::setArea(ctx, fieldRect(ctx));
    SPDLOG_INFO("textfield: text input started");
}

void TextFieldDemo::end(const ge::Context& ctx, const char* why) {
    ge::textinput::stop(ctx);
    composition_.clear();
    dirty_ = true;
    SPDLOG_INFO("textfield: text input stopped ({}) value='{}'", why, value_);
}

bool TextFieldDemo::handleEvent(const SDL_Event& e, const ge::Context& ctx) {
    const bool active = ge::textinput::active(ctx);
    switch (e.type) {
    case SDL_EVENT_TEXT_INPUT:
        value_ += e.text.text;
        composition_.clear();
        changed("commit");
        return true;
    case SDL_EVENT_TEXT_EDITING:
        composition_ = e.edit.text ? e.edit.text : "";
        changed("editing");
        return true;
    case SDL_EVENT_KEY_DOWN:
        if (!active) return false;
        if (e.key.key == SDLK_BACKSPACE) {
            if (composition_.empty()) {
                popCodepoint(value_);
                changed("backspace");
            }
            return true;
        }
        if (e.key.key == SDLK_RETURN || e.key.key == SDLK_KP_ENTER) {
            end(ctx, "return");
            return true;
        }
        return true;  // other keys belong to the field while it has focus
    case SDL_EVENT_KEY_UP:
        return active;
    default:
        break;
    }
    const auto pe = ge::input::fromSdl(e, ctx.fullRectInPts().size());
    if (!pe || pe->kind != ge::PointerEvent::Down) return false;
    if (fieldRect(ctx).contains(pe->pos)) {
        if (!active) begin(ctx);
        return true;
    }
    if (active) end(ctx, "tap outside");
    return false;
}

void TextFieldDemo::draw(const ge::Context& c) {
    if (autoStart_) {
        autoStart_ = false;
        begin(c);
    }
    const bool active = ge::textinput::active(c);
    if (active != wasActive_) {
        wasActive_ = active;
        dirty_ = true;
    }
    if (boxIdle_.tex.id == SG_INVALID_ID) {
        boxIdle_ = ge::rasterizeSvg(kBoxIdleSvg, kBoxPxW, kBoxPxH);
        boxActive_ = ge::rasterizeSvg(kBoxActiveSvg, kBoxPxW, kBoxPxH);
    }
    const float ppp = c.pixelsPerPt() > 0.f ? c.pixelsPerPt() : 1.f;
    if ((dirty_ || ppp != textPpp_) && fontOk_) {
        dirty_ = false;
        textPpp_ = ppp;
        const bool placeholder = value_.empty() && composition_.empty() && !active;
        std::string shown = placeholder ? std::string("tap to type")
                                        : value_ + composition_ + (active ? "|" : "");
        const ge::la::float4 color = placeholder ? ge::la::float4{0.7f, 0.7f, 0.7f, 1.f}
                                                 : ge::la::float4{1.f, 1.f, 1.f, 1.f};
        text_ = shown.empty() ? ge::Sprite{} : ge::rasterizeText(shown, font_, kTextPt * ppp, color);
    }

    const ge::Rect full = c.fullRectInPts();
    const auto ortho = ge::ortho::pixelOrtho(full.w, full.h);
    const ge::Rect box = fieldRect(c);
    const ge::Sprite& art = active ? boxActive_ : boxIdle_;
    if (art.tex.id != SG_INVALID_ID) art.draw(ge::la::mul(ortho, ge::frame(box)));
    if (text_.tex.id != SG_INVALID_ID) {
        const float tw = float(text_.width) / textPpp_;
        const float th = float(text_.height) / textPpp_;
        const ge::Rect at{box.x + kTextInsetPts, box.y + (box.h - th) * 0.5f, tw, th};
        text_.draw(ge::la::mul(ortho, ge::frame(at)));
    }
}

} // namespace tiltbuggy
