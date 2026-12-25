// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// ge::review: the device half of review mode (docs/design/review-mode.md).
//
// A development build walks its reviewer through the game's review checklist
// by voice. The place in the checklist is held on the Mac by a conductor
// (Jevons), which reaches this code through spyder's app channel:
//
//   review_state {run, pill, active, word?}   the pill: shown, and what it says
//   review_step  {run, seq, pill, say, caption, word?}   speak and caption a step
//   state slice "review"                      taps on the pill, the speech state
//
// This file keeps nothing between launches and decides nothing about the
// checklist: it speaks what it is told (ge::tts), draws one small pill and a
// caption over the app's frame, and reports the taps. A conductor that stops
// asking is shown on the pill within three seconds.
//
// The overlay is left out of any frame an app-channel screenshot captures,
// so a finding's picture shows the game only.
//
// Compiled out entirely under NDEBUG: a release build has no review code.

#include "appchannel_internal.h"

#ifndef NDEBUG

#include <ge/SessionHost.h>
#include <ge/appchannel.h>
#include <ge/button.h>
#include <ge/ortho.h>
#include <ge/sdl_input.h>
#include <ge/sprite.h>
#include <ge/text.h>
#include <ge/tts.h>

#include <SDL3/SDL.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <deque>
#include <mutex>
#include <optional>
#include <random>
#include <sstream>

namespace ge::appchannel::detail {

namespace {

// ── what the conductor and the reviewer have said ──────────────────

constexpr const char* kButtons[] = {"back", "repeat", "next", "skip", "end"};
constexpr const char* kButtonLabels[] = {"Back", "Repeat", "Next", "Skip", "End"};
constexpr int kButtonCount = 5;

constexpr std::uint64_t kCaptionLingerMs = 4000;  // after the speech ends
constexpr std::uint64_t kOpenMs = 4000;           // the opened pill closes by itself
constexpr std::uint64_t kWordMs = 3000;           // a word from the conductor
constexpr std::uint64_t kStaleMs = 3000;          // the conductor stopped asking
constexpr std::size_t kTapsKept = 16;

struct Tap {
    std::uint64_t n = 0;
    std::string button;
    std::uint64_t seq = 0;
};

enum class Target { None, Pill, Button };

struct Speech {
    std::function<std::uint64_t(const std::string&)> say = [](const std::string& t) { return ge::tts::say(t); };
    std::function<void()> stop = [] { ge::tts::stop(); };
    std::function<ge::tts::Status()> status = [] { return ge::tts::status(); };
};

struct State {
    std::mutex mu;
    std::string boot;  // new every launch, so the conductor sees a restart
    Speech speech;
    std::function<std::uint64_t()> now = [] { return std::uint64_t(SDL_GetTicks()); };

    // From the conductor.
    std::int64_t run = 0;  // 0: no review for this device, no pill
    bool active = false;   // walking the checklist
    std::string pill;
    std::uint64_t seq = 0;
    std::string caption;
    std::string word;
    std::uint64_t wordUntil = 0;
    std::uint64_t askedAt = 0;  // the conductor last read the slice or called

    // The speech for step `seq`.
    std::uint64_t utterance = 0;
    ge::tts::Phase phase = ge::tts::Phase::Idle;
    std::string speechError;
    bool volumeZero = false;
    std::uint64_t speechEndedAt = 0;
    bool captionDismissed = false;

    // The pill.
    bool open = false;
    std::uint64_t openUntil = 0;
    std::deque<Tap> taps;
    std::uint64_t tapCount = 0;

    // Layout, in points; written on the game thread.
    bool placed = false;
    float pillX = 0, pillY = 0;
    ge::Rect pillRect{}, rowRect{}, captionRect{};
    ge::Rect buttonRects[kButtonCount]{};
    la::float2 surface{0, 0};

    // The pointer that owns the pill.
    Target captured = Target::None;
    int capturedButton = -1;
    SDL_FingerID capturedId = 0;
    la::float2 downAt{0, 0}, lastAt{0, 0};
    bool dragging = false;

    std::optional<ge::Context> ctx;
    bool triggerInstalled = false;
    std::string drawnKey;  // what the last tick saw, to know when to redraw
};

State& st() {
    static State s;
    return s;
}

std::string newBoot() {
    std::random_device rd;
    std::ostringstream o;
    o << std::hex << rd() << rd();
    return o.str();
}

bool speaking(const State& s) {
    return s.utterance != 0 && (s.phase == ge::tts::Phase::Pending || s.phase == ge::tts::Phase::Speaking);
}

bool stale(const State& s, std::uint64_t now) { return s.run != 0 && now - s.askedAt > kStaleMs; }

// The caption stays for as long as the reviewer cannot have heard the step.
bool captionSticky(const State& s) {
    return s.phase == ge::tts::Phase::Failed || s.volumeZero;
}

bool captionVisible(const State& s, std::uint64_t now) {
    if (s.run == 0 || !s.active || s.caption.empty()) return false;
    if (speaking(s) || captionSticky(s)) return true;
    if (s.captionDismissed) return false;
    return now < s.speechEndedAt + kCaptionLingerMs;
}

// The one word the pill adds, and why the review stopped if it did.
std::string wordOf(const State& s, std::uint64_t now) {
    if (stale(s, now)) return "Jevons not answering";
    if (s.active && s.utterance != 0 && s.phase == ge::tts::Phase::Failed) return "No voice";
    if (s.active && s.volumeZero) return "Volume is off";
    if (now < s.wordUntil) return s.word;
    return {};
}

std::string pillText(const State& s, std::uint64_t now) {
    const std::string w = wordOf(s, now);
    if (w.empty()) return s.pill;
    return s.pill.empty() ? w : s.pill + " \xC2\xB7 " + w;
}

const char* phaseName(const State& s) {
    if (s.utterance == 0) return "idle";
    switch (s.phase) {
    case ge::tts::Phase::Pending: return "pending";
    case ge::tts::Phase::Speaking: return "speaking";
    case ge::tts::Phase::Finished: return "finished";
    case ge::tts::Phase::Stopped: return "stopped";
    case ge::tts::Phase::Failed: return "failed";
    default: return "idle";
    }
}

nlohmann::json snapshot(State& s) {
    const std::uint64_t now = s.now();
    nlohmann::json taps = nlohmann::json::array();
    for (const Tap& t : s.taps) taps.push_back({{"n", t.n}, {"button", t.button}, {"seq", t.seq}});
    return {
        {"boot", s.boot},
        {"run", s.run},
        {"active", s.active},
        {"seq", s.seq},
        {"speech", phaseName(s)},
        {"speech_error", s.speechError},
        {"volume_zero", s.volumeZero},
        {"caption", captionVisible(s, now)},
        {"open", s.open},
        {"pill", pillText(s, now)},
        {"tap_count", s.tapCount},
        {"taps", std::move(taps)},
    };
}

void wake(State& s) {
    if (s.ctx) s.ctx->requestRedraw();
}

void quiet(State& s) {
    if (speaking(s)) s.speech.stop();
    s.utterance = 0;
    s.phase = ge::tts::Phase::Idle;
    s.speechError.clear();
    s.caption.clear();
    s.captionDismissed = false;
    s.open = false;
}

std::string str(const nlohmann::json& p, const char* key) {
    const auto it = p.find(key);
    return it != p.end() && it->is_string() ? it->get<std::string>() : std::string();
}

void takeWord(State& s, const nlohmann::json& p, std::uint64_t now) {
    s.word = str(p, "word");
    s.wordUntil = s.word.empty() ? 0 : now + kWordMs;
}

nlohmann::json onState(const nlohmann::json& p) {
    State& s = st();
    std::lock_guard lk(s.mu);
    const std::uint64_t now = s.now();
    s.askedAt = now;
    const std::int64_t run = p.is_object() ? p.value("run", std::int64_t(0)) : 0;
    if (run == 0) {
        quiet(s);
        s.run = 0;
        s.active = false;
        s.pill.clear();
        s.seq = 0;
        s.word.clear();
        s.wordUntil = 0;
    } else {
        s.run = run;
        s.pill = str(p, "pill");
        const bool active = p.value("active", false);
        if (!active) quiet(s);
        s.active = active;
        takeWord(s, p, now);
    }
    wake(s);
    return snapshot(s);
}

nlohmann::json onStep(const nlohmann::json& p) {
    if (!p.is_object() || p.value("run", std::int64_t(0)) == 0)
        throw Error{-32602, "review_step: run is required"};
    State& s = st();
    std::lock_guard lk(s.mu);
    const std::uint64_t now = s.now();
    s.askedAt = now;
    s.run = p.value("run", std::int64_t(0));
    s.active = true;
    s.seq = p.value("seq", std::uint64_t(0));
    s.pill = str(p, "pill");
    s.caption = str(p, "caption");
    s.captionDismissed = false;
    s.speechEndedAt = now;
    s.speechError.clear();
    takeWord(s, p, now);
    const std::string say = str(p, "say");
    if (say.empty()) {
        if (speaking(s)) s.speech.stop();
        s.utterance = 0;
        s.phase = ge::tts::Phase::Idle;
    } else {
        s.utterance = s.speech.say(say);
        s.phase = ge::tts::Phase::Pending;
        if (s.utterance == 0) {
            s.utterance = 1;
            s.phase = ge::tts::Phase::Failed;
            s.speechError = "no speech in this build";
        }
    }
    wake(s);
    return snapshot(s);
}

void addTap(State& s, const char* button) {
    s.taps.push_back({++s.tapCount, button, s.seq});
    while (s.taps.size() > kTapsKept) s.taps.pop_front();
    SPDLOG_INFO("review: tap {} (step seq {})", button, s.seq);
}

// ── drawing ────────────────────────────────────────────────────────

struct Image {
    int w = 0, h = 0;
    std::vector<std::uint8_t> rgba;  // premultiplied
};

// A filled rounded rectangle, antialiased at its edge.
Image panel(int w, int h, float radius, la::float4 color) {
    Image img{w, h, std::vector<std::uint8_t>(std::size_t(w) * std::size_t(h) * 4, 0)};
    radius = std::min(radius, std::min(w, h) * 0.5f);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const float px = x + 0.5f, py = y + 0.5f;
            const float dx = std::max({radius - px, px - (w - radius), 0.f});
            const float dy = std::max({radius - py, py - (h - radius), 0.f});
            const float cover = std::clamp(radius - std::sqrt(dx * dx + dy * dy) + 0.5f, 0.f, 1.f);
            const float a = color.w * cover;
            std::uint8_t* o = &img.rgba[(std::size_t(y) * w + x) * 4];
            o[0] = std::uint8_t(color.x * a * 255.f + 0.5f);
            o[1] = std::uint8_t(color.y * a * 255.f + 0.5f);
            o[2] = std::uint8_t(color.z * a * 255.f + 0.5f);
            o[3] = std::uint8_t(a * 255.f + 0.5f);
        }
    }
    return img;
}

// Premultiplied source over destination, `cols` columns of `src` from x0.
void blit(Image& dst, const ge::TextPixels& src, int cols, int x0, int y0) {
    cols = std::min(cols, src.width);
    for (int y = 0; y < src.height; ++y) {
        const int dy = y0 + y;
        if (dy < 0 || dy >= dst.h) continue;
        for (int x = 0; x < cols; ++x) {
            const int dx = x0 + x;
            if (dx < 0 || dx >= dst.w) continue;
            const std::uint8_t* s = &src.rgba[(std::size_t(y) * src.width + x) * 4];
            std::uint8_t* d = &dst.rgba[(std::size_t(dy) * dst.w + dx) * 4];
            const int inv = 255 - s[3];
            for (int c = 0; c < 4; ++c) d[c] = std::uint8_t(std::min(255, s[c] + d[c] * inv / 255));
        }
    }
}

// Text for the overlay. ge's rasteriser sizes each string's canvas to its
// own tallest glyphs, so two strings do not share a baseline. Every line is
// rasterised with the same two glyphs after it (a tall one and a deep one)
// and those columns are cut off: every line then has one height and one
// baseline.
struct Type {
    ge::FontRef font;
    bool ok = false;
    float px = 0;
    int strutW = 0, lineH = 0, spaceW = 0;

    static constexpr const char* kStrut = "\xC3\x89g";  // Ég

    void open(float sizePx) {
        px = sizePx;
        try {
            font = ge::resolveFont("system:sans-serif-bold");
        } catch (const std::exception& e) {
            try {
                font = ge::resolveFont("system:sans-serif");
            } catch (const std::exception& e2) {
                SPDLOG_WARN("review: no font for the overlay: {}", e2.what());
                return;
            }
        }
        const ge::TextPixels strut = ge::rasterizeTextToPixels(kStrut, font, px, {1, 1, 1, 1});
        if (strut.isNull()) return;
        strutW = strut.width;
        lineH = strut.height;
        spaceW = std::max(1, width("a a") - 2 * width("a"));
        ok = true;
    }

    int width(const std::string& s) const {
        if (s.empty()) return 0;
        const ge::TextPixels p = ge::rasterizeTextToPixels(s + kStrut, font, px, {1, 1, 1, 1});
        return p.isNull() ? 0 : std::max(0, p.width - strutW);
    }

    // Draw `s` with its top-left at (x, y); returns its width.
    int draw(Image& dst, const std::string& s, int x, int y, la::float4 color) const {
        if (s.empty()) return 0;
        const ge::TextPixels p = ge::rasterizeTextToPixels(s + kStrut, font, px, color);
        if (p.isNull()) return 0;
        const int w = std::max(0, p.width - strutW);
        blit(dst, p, w, x, y + (lineH - p.height));
        return w;
    }
};

std::vector<std::string> wrap(const Type& type, const std::string& text, int maxW, std::size_t maxLines) {
    std::vector<std::string> lines;
    std::istringstream in(text);
    std::string word, line;
    int lineW = 0;
    while (in >> word) {
        const int w = type.width(word);
        if (!line.empty() && lineW + type.spaceW + w > maxW) {
            lines.push_back(line);
            line.clear();
            lineW = 0;
        }
        if (!line.empty()) {
            line += ' ';
            lineW += type.spaceW;
        }
        line += word;
        lineW += w;
    }
    if (!line.empty()) lines.push_back(line);
    if (lines.size() > maxLines) {
        lines.resize(maxLines);
        lines.back() += " \xE2\x80\xA6";
    }
    return lines;
}

// The game thread's sprites. Rebuilt only when what they show changes.
struct Art {
    float ppt = 0;
    Type small, body;
    std::string pillKey, captionKey;
    ge::Sprite pill, row, caption;
    la::float2 pillSize{0, 0}, rowSize{0, 0}, captionSize{0, 0};  // points
};

Art& art() {
    static Art a;
    return a;
}

constexpr float kPillH = 30.f, kPillPad = 12.f, kButtonW = 62.f, kButtonH = 40.f, kMargin = 8.f;
constexpr float kCaptionPad = 12.f, kCaptionMaxW = 520.f;
const la::float4 kInk{1, 1, 1, 1};
const la::float4 kPanel{0.07f, 0.08f, 0.10f, 0.84f};
const la::float4 kPanelGrey{0.30f, 0.30f, 0.32f, 0.84f};

ge::Sprite upload(const Image& img, const char* label) {
    return ge::spriteFromRgba(img.w, img.h, img.rgba.data(), label);
}

void buildPill(Art& a, const std::string& text, bool grey) {
    const std::string key = text + (grey ? "|g" : "|n");
    if (key == a.pillKey && !a.pill.isNull()) return;
    a.pillKey = key;
    const int h = int(kPillH * a.ppt + 0.5f);
    const int textW = a.small.ok ? a.small.width(text) : 0;
    const int w = std::max(h, textW + int(2 * kPillPad * a.ppt));
    Image img = panel(w, h, h * 0.5f, grey ? kPanelGrey : kPanel);
    if (a.small.ok) a.small.draw(img, text, int(kPillPad * a.ppt), (h - a.small.lineH) / 2, kInk);
    a.pill = upload(img, "ge.review.pill");
    a.pillSize = {w / a.ppt, h / a.ppt};
}

void buildRow(Art& a) {
    if (!a.row.isNull()) return;
    const int bw = int(kButtonW * a.ppt + 0.5f), h = int(kButtonH * a.ppt + 0.5f);
    Image img = panel(bw * kButtonCount, h, 10.f * a.ppt, kPanel);
    for (int i = 0; i < kButtonCount; ++i) {
        if (!a.small.ok) break;
        const int tw = a.small.width(kButtonLabels[i]);
        a.small.draw(img, kButtonLabels[i], i * bw + (bw - tw) / 2, (h - a.small.lineH) / 2, kInk);
    }
    a.row = upload(img, "ge.review.row");
    a.rowSize = {kButtonW * kButtonCount, kButtonH};
}

void buildCaption(Art& a, const std::string& text, float widthPts) {
    const std::string key = text + "|" + std::to_string(int(widthPts));
    if (key == a.captionKey && !a.caption.isNull()) return;
    a.captionKey = key;
    a.caption = {};
    a.captionSize = {0, 0};
    if (!a.body.ok || text.empty()) return;
    const int w = int(widthPts * a.ppt), pad = int(kCaptionPad * a.ppt);
    const std::vector<std::string> lines = wrap(a.body, text, w - 2 * pad, 14);
    if (lines.empty()) return;
    const int lineStep = int(a.body.lineH * 1.18f);
    const int h = 2 * pad + lineStep * int(lines.size());
    Image img = panel(w, h, 12.f * a.ppt, kPanel);
    for (std::size_t i = 0; i < lines.size(); ++i) a.body.draw(img, lines[i], pad, pad + lineStep * int(i), kInk);
    a.caption = upload(img, "ge.review.caption");
    a.captionSize = {w / a.ppt, h / a.ppt};
}

void drawAt(const ge::Sprite& sprite, const la::float4x4& proj, float x, float y, float w, float h) {
    if (sprite.isNull()) return;
    const la::float4x4 model{{w, 0, 0, 0}, {0, h, 0, 0}, {0, 0, 1, 0}, {x, y, 0, 1}};
    sprite.draw(la::mul(proj, model));
}

bool inside(const ge::Rect& r, la::float2 p) {
    return r.w > 0 && p.x >= r.x && p.x < r.x + r.w && p.y >= r.y && p.y < r.y + r.h;
}

} // namespace

// ── the engine's hooks ─────────────────────────────────────────────

void registerReview() {
    {
        State& s = st();
        std::lock_guard lk(s.mu);
        if (s.boot.empty()) s.boot = newBoot();
    }
    ge::appchannel::registerMethod(
        "review_state", onState, {{"run", 1}, {"pill", "Review \xC2\xB7 Fold \xC2\xB7 96 steps"}, {"active", false}},
        "Review mode: show or hide the pill (run 0 hides it). Returns the review slice.");
    ge::appchannel::registerMethod(
        "review_step", onStep,
        {{"run", 1}, {"seq", 1}, {"pill", "1/96"}, {"say", "Step 1. Tap the gear."}, {"caption", "Step 1. Tap the gear."}},
        "Review mode: speak and caption one step. Returns the review slice.");
    ge::appchannel::registerStateSlice("review", [] {
        State& s = st();
        std::lock_guard lk(s.mu);
        s.askedAt = s.now();
        return snapshot(s);
    });
}

bool reviewTick(const ge::Context& ctx) {
    State& s = st();
    std::lock_guard lk(s.mu);
    if (!s.ctx) s.ctx = ctx;
    if (!s.triggerInstalled) {
        s.triggerInstalled = true;
        // While a review is attached the frame keeps drawing, so the timers
        // below (the caption, the opened pill, a conductor gone quiet) are
        // seen without an input event. Off again once the pill is gone or
        // greyed.
        ctx.addRenderTrigger([] {
            State& t = st();
            std::lock_guard l(t.mu);
            return t.run != 0 && !stale(t, t.now());
        });
    }
    if (s.run == 0) {
        const bool changed = !s.drawnKey.empty();
        s.drawnKey.clear();
        return changed;
    }
    const std::uint64_t now = s.now();
    const ge::tts::Status sp = s.speech.status();
    s.volumeZero = sp.volumeZero;
    if (s.utterance != 0 && sp.utterance == s.utterance && sp.phase != s.phase) {
        const bool was = speaking(s);
        s.phase = sp.phase;
        s.speechError = sp.error;
        if (was && !speaking(s)) s.speechEndedAt = now;
    }
    if (s.open && now >= s.openUntil) s.open = false;
    std::string key = pillText(s, now);
    key += s.open ? "|o" : "|c";
    key += stale(s, now) ? "|s" : "|l";
    key += captionVisible(s, now) ? "|" + s.caption : "|";
    const bool changed = key != s.drawnKey;
    s.drawnKey = std::move(key);
    return changed;
}

void reviewDraw(const ge::Context& ctx, int pxW, int pxH) {
    State& s = st();
    std::lock_guard lk(s.mu);
    if (s.run == 0 || pxW <= 0 || pxH <= 0 || !sg_isvalid()) return;
    const std::uint64_t now = s.now();
    const ge::Rect full = ctx.fullRectInPts();
    const ge::Rect safe = ctx.uiSafeRectInPts();
    if (full.w <= 0 || full.h <= 0) return;
    s.surface = full.size();

    Art& a = art();
    const float ppt = float(pxW) / full.w;
    if (ppt != a.ppt) {
        a = Art{};
        a.ppt = ppt;
        a.small.open(13.f * ppt);
        a.body.open(15.f * ppt);
    }
    buildPill(a, pillText(s, now), stale(s, now));
    if (!s.placed) {
        s.placed = true;
        s.pillX = safe.x + kMargin;
        s.pillY = safe.y + safe.h * 0.30f;
    }
    s.pillX = std::clamp(s.pillX, 0.f, std::max(0.f, full.w - a.pillSize.x));
    s.pillY = std::clamp(s.pillY, 0.f, std::max(0.f, full.h - a.pillSize.y));
    s.pillRect = {s.pillX, s.pillY, a.pillSize.x, a.pillSize.y};

    sg_apply_viewport(0, 0, pxW, pxH, true);
    sg_apply_scissor_rect(0, 0, pxW, pxH, true);
    const la::float4x4 proj = ge::ortho::pixelOrtho(full.w, full.h);

    s.captionRect = {};
    if (captionVisible(s, now)) {
        const float w = std::min(kCaptionMaxW, safe.w - 2 * kMargin);
        buildCaption(a, s.caption, w);
        if (!a.caption.isNull()) {
            s.captionRect = {safe.x + (safe.w - a.captionSize.x) * 0.5f,
                             safe.y + safe.h - a.captionSize.y - kMargin, a.captionSize.x, a.captionSize.y};
            drawAt(a.caption, proj, s.captionRect.x, s.captionRect.y, s.captionRect.w, s.captionRect.h);
        }
    }

    s.rowRect = {};
    for (auto& r : s.buttonRects) r = {};
    if (s.open && s.active && !stale(s, now)) {
        buildRow(a);
        float x = std::clamp(s.pillX, kMargin, std::max(kMargin, full.w - a.rowSize.x - kMargin));
        float y = s.pillY + a.pillSize.y + 6.f;
        if (y + a.rowSize.y > full.h - kMargin) y = s.pillY - 6.f - a.rowSize.y;
        s.rowRect = {x, y, a.rowSize.x, a.rowSize.y};
        for (int i = 0; i < kButtonCount; ++i) s.buttonRects[i] = {x + i * kButtonW, y, kButtonW, kButtonH};
        drawAt(a.row, proj, x, y, a.rowSize.x, a.rowSize.y);
    }

    drawAt(a.pill, proj, s.pillRect.x, s.pillRect.y, s.pillRect.w, s.pillRect.h);
}

float reviewCaptionTop() {
    State& s = st();
    std::lock_guard lk(s.mu);
    // Its place outlives it: nothing is drawn, and so nothing is cleared, once
    // the run has ended.
    const bool showing = captionVisible(s, s.now()) && s.captionRect.h > 0.f;
    return showing ? s.captionRect.y : 0.f;
}

bool reviewEvent(const SDL_Event& e) {
    State& s = st();
    std::lock_guard lk(s.mu);
    if (s.run == 0 || s.surface.x <= 0) return false;
    // The finger that owns the pill owns its mouse twin too.
    const bool synthetic =
        ((e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_BUTTON_UP) &&
         e.button.which == SDL_TOUCH_MOUSEID) ||
        (e.type == SDL_EVENT_MOUSE_MOTION && e.motion.which == SDL_TOUCH_MOUSEID);
    if (synthetic) return s.captured != Target::None;
    if (e.type == SDL_EVENT_FINGER_CANCELED) {
        const bool mine = s.captured != Target::None && e.tfinger.fingerID == s.capturedId;
        if (mine) s.captured = Target::None;
        return mine;
    }
    const std::optional<ge::PointerEvent> pe = ge::input::fromSdl(e, s.surface);
    if (!pe) return false;
    const std::uint64_t now = s.now();

    if (pe->kind == ge::PointerEvent::Down) {
        if (s.captured != Target::None) return false;
        Target t = Target::None;
        int button = -1;
        for (int i = 0; i < kButtonCount; ++i) {
            if (inside(s.buttonRects[i], pe->pos)) {
                t = Target::Button;
                button = i;
            }
        }
        if (t == Target::None && inside(s.pillRect, pe->pos)) t = Target::Pill;
        if (t == Target::None) {
            // The first touch of the game clears a caption that has been
            // heard. It is the game's touch: not consumed.
            if (!speaking(s) && !captionSticky(s) && !s.captionDismissed) {
                s.captionDismissed = true;
                wake(s);
            }
            return false;
        }
        s.captured = t;
        s.capturedButton = button;
        s.capturedId = pe->id;
        s.downAt = s.lastAt = pe->pos;
        s.dragging = false;
        return true;
    }

    if (s.captured == Target::None || pe->id != s.capturedId) return false;

    if (pe->kind == ge::PointerEvent::Move) {
        if (s.captured == Target::Pill) {
            if (!s.dragging && la::length(pe->pos - s.downAt) > 10.f) s.dragging = true;
            if (s.dragging) {
                s.pillX += pe->pos.x - s.lastAt.x;
                s.pillY += pe->pos.y - s.lastAt.y;
                wake(s);
            }
        }
        s.lastAt = pe->pos;
        return true;
    }

    // Up.
    const Target t = s.captured;
    s.captured = Target::None;
    if (stale(s, now)) return true;  // nobody to tell: the pill already says so
    if (t == Target::Pill && !s.dragging) {
        if (!s.active) {
            addTap(s, "begin");
        } else {
            if (speaking(s)) s.speech.stop();
            s.open = !s.open;
            s.openUntil = now + kOpenMs;
        }
    } else if (t == Target::Button && s.capturedButton >= 0 && inside(s.buttonRects[s.capturedButton], pe->pos)) {
        addTap(s, kButtons[s.capturedButton]);
        s.openUntil = now + kOpenMs;
    }
    wake(s);
    return true;
}

void reviewSetHooksForTest(std::function<std::uint64_t(const std::string&)> say, std::function<void()> stop,
                           std::function<ge::tts::Status()> status, std::function<std::uint64_t()> now) {
    State& s = st();
    std::lock_guard lk(s.mu);
    const std::string boot = s.boot;
    s.run = 0;
    s.active = false;
    s.pill.clear();
    s.caption.clear();
    s.word.clear();
    s.seq = s.utterance = s.wordUntil = s.askedAt = s.speechEndedAt = s.openUntil = s.tapCount = 0;
    s.phase = ge::tts::Phase::Idle;
    s.volumeZero = s.open = s.captionDismissed = s.placed = s.dragging = false;
    s.taps.clear();
    s.captured = Target::None;
    s.pillRect = s.rowRect = s.captionRect = {};
    for (auto& r : s.buttonRects) r = {};
    s.surface = {0, 0};
    s.drawnKey.clear();
    s.boot = boot.empty() ? newBoot() : boot;
    s.speech = Speech{};
    if (say) s.speech.say = std::move(say);
    if (stop) s.speech.stop = std::move(stop);
    if (status) s.speech.status = std::move(status);
    s.now = now ? std::move(now) : [] { return std::uint64_t(SDL_GetTicks()); };
}

nlohmann::json reviewCallForTest(const std::string& method, const nlohmann::json& params) {
    return method == "review_step" ? onStep(params) : onState(params);
}

void reviewLayoutForTest(la::float2 surface, const ge::Rect& pill, const ge::Rect buttons[5],
                         const ge::Rect& caption) {
    State& s = st();
    std::lock_guard lk(s.mu);
    s.surface = surface;
    s.pillRect = pill;
    s.captionRect = caption;
    for (int i = 0; i < kButtonCount; ++i) s.buttonRects[i] = buttons ? buttons[i] : ge::Rect{};
}

} // namespace ge::appchannel::detail

#else  // NDEBUG

namespace ge::appchannel::detail {
void registerReview() {}
bool reviewTick(const ge::Context&) { return false; }
void reviewDraw(const ge::Context&, int, int) {}
float reviewCaptionTop() { return 0.f; }
bool reviewEvent(const SDL_Event&) { return false; }
} // namespace ge::appchannel::detail

#endif
