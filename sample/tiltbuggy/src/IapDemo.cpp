// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#include "IapDemo.h"

#include <ge/FontLoader.h>
#include <ge/iap.h>
#include <ge/ortho.h>
#include <ge/sprite.h>
#include <ge/svg.h>
#include <ge/text.h>
#include <ge/transform.h>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstdlib>
#include <exception>
#include <optional>
#include <string>

namespace tiltbuggy {

namespace {

constexpr float kButtonW   = 150.f;  // pt
constexpr float kButtonH   = 44.f;   // pt — a comfortable touch target
constexpr float kMargin    = 12.f;   // pt from the playfield's bottom edge
constexpr float kTextPt    = 17.f;
constexpr float kTextPpp   = 2.f;    // raster density (px per pt)
constexpr const char* kProduct = "pro";

constexpr const char* kButtonSvg = R"SVG(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 300 88">
  <rect x="3" y="3" width="294" height="82" rx="20" fill="#1d2433" fill-opacity="0.86"
        stroke="#f5e6c4" stroke-width="5"/></svg>)SVG";

struct Label {
    std::string text;
    ge::Sprite  sprite;
};

} // namespace

struct IapDemo::Impl {
    std::optional<ge::Context> ctx;
    ge::SpriteBatch batch;
    ge::Button  buy, restore;
    ge::Sprite  plate;
    Label       buyLabel, restoreLabel;
    std::string last = "none";
    bool        busy = false;

    void redraw() {
        if (ctx) ctx->requestRedraw();
    }
};

IapDemo::IapDemo() : i_(std::make_shared<Impl>()) {
    std::weak_ptr<Impl> weak = i_;
    i_->buy.id = "iap_buy";
    i_->buy.role = "iap";
    i_->buy.label = "Buy Pro";
    i_->buy.onFire = [weak] {
        auto m = weak.lock();
        if (!m || m->busy) return;
        m->busy = true;
        SPDLOG_INFO("tiltbuggy: Buy Pro tapped — ge::iap::buy(\"{}\")", kProduct);
        ge::iap::buy(kProduct, [weak](ge::iap::Result r) {
            auto m = weak.lock();
            if (!m) return;
            m->busy = false;
            m->last = r.ok ? "purchased" : "buy failed: " + r.error;
            SPDLOG_INFO("tiltbuggy: buy('{}') → ok={} error='{}' owned={}", kProduct, r.ok,
                        r.error, ge::iap::owned(kProduct));
            m->redraw();
        });
    };
    i_->restore.id = "iap_restore";
    i_->restore.role = "iap";
    i_->restore.label = "Restore";
    i_->restore.onFire = ge::UserGesture::bind([weak](const ge::UserGesture& gesture) {
        auto m = weak.lock();
        if (!m || m->busy) return;
        m->busy = true;
        SPDLOG_INFO("tiltbuggy: Restore tapped — ge::iap::restore()");
        ge::iap::restore(gesture, [weak](ge::iap::Result r) {
            auto m = weak.lock();
            if (!m) return;
            m->busy = false;
            m->last = r.ok ? "restored" : "restore failed: " + r.error;
            SPDLOG_INFO("tiltbuggy: restore → ok={} error='{}' owned({})={}", r.ok, r.error,
                        kProduct, ge::iap::owned(kProduct));
            m->redraw();
        });
    });
}

IapDemo::~IapDemo() = default;

bool IapDemo::enabledByEnv() {
    const char* v = std::getenv("TILTBUGGY_IAP");
    return v && *v && std::string(v) != "0";
}

void IapDemo::bind(const ge::Context& ctx) {
    i_->ctx = ctx;
    i_->buy.onRedraw = [ctx] { ctx.requestRedraw(); };
    i_->restore.onRedraw = [ctx] { ctx.requestRedraw(); };
    ge::publishHitTarget(&i_->buy);
    ge::publishHitTarget(&i_->restore);
}

bool IapDemo::handleEvent(const ge::PointerEvent& ev) {
    return i_->buy.handleEvent(ev) || i_->restore.handleEvent(ev);
}

void IapDemo::draw(const ge::Context& c) {
    Impl& m = *i_;
    const ge::Rect full = c.fullRectInPts();
    ge::Rect play = c.drawSafeRectInPts();
    if (play.empty()) play = full;
    if (play.empty()) return;

    const float y = play.y + play.h - kMargin - kButtonH;
    const ge::Rect buyRect{play.x + kMargin, y, kButtonW, kButtonH};
    const ge::Rect restoreRect{play.x + play.w - kMargin - kButtonW, y, kButtonW, kButtonH};
    m.buy.setHitRect(buyRect);
    m.restore.setHitRect(restoreRect);

    const bool owned = ge::iap::owned(kProduct);
    std::string buyText = owned ? "Pro (owned)" : (m.busy ? "Waiting\xe2\x80\xa6" : "Buy Pro");
    for (const auto& p : ge::iap::products()) {
        if (p.id == kProduct && !owned && !m.busy) buyText += " " + p.price;
    }

    if (m.plate.isNull()) {
        m.plate = ge::rasterizeSvg(kButtonSvg, int(kButtonW * kTextPpp), int(kButtonH * kTextPpp));
    }
    auto relabel = [](Label& l, const std::string& text) {
        if (l.text == text && !l.sprite.isNull()) return;
        l.text = text;
        try {
            ge::FontRef font = ge::resolveFont("system:sans-serif-bold");
            l.sprite = ge::rasterizeText(text, font, kTextPt * kTextPpp,
                                         ge::la::float4{0.98f, 0.92f, 0.78f, 1.f});
        } catch (const std::exception& e) {
            SPDLOG_WARN("tiltbuggy: IAP label font unavailable ({})", e.what());
        }
    };
    relabel(m.buyLabel, buyText);
    relabel(m.restoreLabel, "Restore");

    ge::SpriteBatch& batch = m.batch;
    batch.clear();
    auto button = [&](const ge::Rect& r, const ge::Button& b, const Label& l) {
        const std::uint32_t tint = b.highlighted() ? 0xffb0b0b0u : 0xffffffffu;
        if (!m.plate.isNull()) batch.addSprite(ge::frame(r), m.plate, tint);
        if (l.sprite.isNull()) return;
        const float w = std::min(float(l.sprite.width) / kTextPpp, r.w - 12.f);
        const float h = float(l.sprite.height) / kTextPpp;
        batch.addSprite(ge::frame(ge::Rect{r.x + (r.w - w) * 0.5f, r.y + (r.h - h) * 0.5f, w, h}),
                        l.sprite);
    };
    button(buyRect, m.buy, m.buyLabel);
    button(restoreRect, m.restore, m.restoreLabel);
    batch.submit(ge::ortho::pixelOrtho(full.w, full.h));
}

nlohmann::json IapDemo::slice() const {
    return nlohmann::json{{"last", i_->last}, {"busy", i_->busy}};
}

} // namespace tiltbuggy
