// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#include "IapDemo.h"

#include <ge/FontLoader.h>
#include <ge/iap.h>
#include <ge/iap_feedback.h>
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
#include <utility>
#include <vector>

namespace tiltbuggy {

namespace feedback = ge::iap::feedback;
using feedback::Kind;
using feedback::StoreOutcome;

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
    Label       buyLabel, restoreLabel, statusLabel;
    feedback::Banner banner;
    std::vector<ge::iap::Result> replies;

    const char* status() const {
        const auto last = banner.outcome();
        if (!last) return "none";
        switch (*last) {
        case StoreOutcome::Purchased: return "Pro unlocked";
        case StoreOutcome::AlreadyOwned: return "Pro already owned";
        case StoreOutcome::ItemUnavailable: return "Pro unavailable";
        default: return feedback::message(*last).banner();
        }
    }

    void redraw() {
        if (ctx) ctx->requestRedraw();
    }
};

IapDemo::IapDemo() : i_(std::make_shared<Impl>()) {
    std::weak_ptr<Impl> weak = i_;
    // A desktop store may reply before buy/restore returns its operation id.
    auto reply = [weak](ge::iap::Result r) {
        if (auto m = weak.lock()) {
            m->replies.push_back(std::move(r));
            m->redraw();
        }
    };
    i_->buy.id = "iap_buy";
    i_->buy.role = "iap";
    i_->buy.label = "Buy Pro";
    i_->buy.onFire = [weak, reply] {
        auto m = weak.lock();
        if (!m || m->banner.busy()) return;
        SPDLOG_INFO("tiltbuggy: Buy Pro tapped — ge::iap::buy(\"{}\")", kProduct);
        const bool owned = ge::iap::owned(kProduct);
        m->banner.begin(Kind::Buy, ge::iap::buy(kProduct, reply), owned);
        m->redraw();
    };
    i_->restore.id = "iap_restore";
    i_->restore.role = "iap";
    i_->restore.label = "Restore";
    i_->restore.onFire = ge::UserGesture::bind([weak, reply](const ge::UserGesture& gesture) {
        auto m = weak.lock();
        if (!m || m->banner.busy()) return;
        SPDLOG_INFO("tiltbuggy: Restore tapped — ge::iap::restore()");
        const bool owned = ge::iap::owned(kProduct);
        m->banner.begin(Kind::Restore, ge::iap::restore(gesture, reply), owned);
        m->redraw();
    });
}

IapDemo::~IapDemo() {
    if (i_->ctx) {
        ge::unpublishHitTarget(&i_->buy);
        ge::unpublishHitTarget(&i_->restore);
    }
}

bool IapDemo::enabledByEnv() {
    const char* v = std::getenv("TILTBUGGY_IAP");
    return v && *v && std::string(v) != "0";
}

void IapDemo::bind(const ge::Context& ctx) {
    i_->ctx = ctx;
    std::weak_ptr<Impl> weak = i_;
    ge::iap::onStoreChanged([weak] {
        if (auto m = weak.lock()) m->redraw();
    });
    ctx.addRenderTrigger([weak] {
        auto m = weak.lock();
        return m && m->banner.needsTime();
    });
    i_->buy.onRedraw = [ctx] { ctx.requestRedraw(); };
    i_->restore.onRedraw = [ctx] { ctx.requestRedraw(); };
    ge::publishHitTarget(&i_->buy);
    ge::publishHitTarget(&i_->restore);
}

bool IapDemo::handleEvent(const ge::PointerEvent& ev) {
    return i_->buy.handleEvent(ev) || i_->restore.handleEvent(ev);
}

void IapDemo::update(float dt, bool foreground) {
    Impl& m = *i_;
    const bool owned = ge::iap::owned(kProduct);
    if (m.replies.empty()) m.banner.tick(dt, foreground, owned);
    for (const auto& r : m.replies) {
        SPDLOG_INFO("tiltbuggy: store reply op={} ok={} alreadyOwned={} code={}",
                    r.op, r.ok, r.alreadyOwned, r.error);
        m.banner.reply(r.op, r.ok, r.error, r.alreadyOwned, owned);
    }
    m.replies.clear();
}

void IapDemo::layout(ge::Rect play) {
    const float y = play.y + play.h - kMargin - kButtonH;
    i_->buy.setHitRect({play.x + kMargin, y, kButtonW, kButtonH});
    i_->restore.setHitRect({play.x + play.w - kMargin - kButtonW, y, kButtonW, kButtonH});
}

void IapDemo::draw(const ge::Context& c) {
    Impl& m = *i_;
    const ge::Rect full = c.fullRectInPts();
    ge::Rect play = c.drawSafeRectInPts();
    if (play.empty()) play = full;
    if (play.empty()) return;

    layout(play);
    const auto buyRect = m.buy.hitBounds;
    const auto restoreRect = m.restore.hitBounds;

    const bool owned = ge::iap::owned(kProduct);
    std::string buyText = owned ? "Pro (owned)" : "Buy Pro";
    for (const auto& p : ge::iap::products()) {
        if (p.id == kProduct && !owned && !m.banner.busy()) buyText += " " + p.price;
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
    auto drawLabel = [&](const ge::Rect& r, const Label& l, bool highlighted) {
        const std::uint32_t tint = highlighted ? 0xffb0b0b0u : 0xffffffffu;
        if (!m.plate.isNull()) batch.addSprite(ge::frame(r), m.plate, tint);
        if (l.sprite.isNull()) return;
        const float w = std::min(float(l.sprite.width) / kTextPpp, r.w - 12.f);
        const float h = float(l.sprite.height) / kTextPpp;
        batch.addSprite(ge::frame(ge::Rect{r.x + (r.w - w) * 0.5f, r.y + (r.h - h) * 0.5f, w, h}),
                        l.sprite);
    };
    drawLabel(buyRect, m.buyLabel, m.buy.highlighted());
    drawLabel(restoreRect, m.restoreLabel, m.restore.highlighted());
    if (m.banner.outcome()) {
        relabel(m.statusLabel, m.status());
        const float width = std::min(play.w - 2 * kMargin, 2 * kButtonW);
        drawLabel({play.x + (play.w - width) / 2, buyRect.y - kButtonH - kMargin, width, kButtonH},
                  m.statusLabel, false);
    }
    batch.submit(ge::ortho::pixelOrtho(full.w, full.h));
}

nlohmann::json IapDemo::slice() const {
    return nlohmann::json{{"last", i_->status()}, {"busy", i_->banner.busy()}};
}

} // namespace tiltbuggy
