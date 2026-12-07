// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// ge::textinput (🎯T219.3) — see <ge/text_input.h>.

#include <ge/text_input.h>

#include "text_input_props.h"

#include <SDL3/SDL.h>
#include <spdlog/spdlog.h>

#include <cmath>
#include <mutex>

namespace ge::detail {
namespace {
std::mutex g_windowlessMu;
WindowlessTextInput g_windowless;
} // namespace

WindowlessTextInput windowlessTextInput() {
    std::lock_guard<std::mutex> lk(g_windowlessMu);
    return g_windowless;
}
} // namespace ge::detail

namespace ge::textinput {

void start(const Context& ctx, const Options& options) {
    (void)ctx;
    SDL_Window* w = detail::hostWindow();
    if (!w) {
        // 🎯T128.6 Headless server: keep the state for the stream host.
        std::lock_guard<std::mutex> lk(detail::g_windowlessMu);
        auto& t = detail::g_windowless;
        t.active = true;
        t.type = options.type;
        t.capitalization = options.capitalization;
        t.autocorrect = options.autocorrect;
        t.multiline = options.multiline;
        return;
    }
    const SDL_PropertiesID winProps = SDL_GetWindowProperties(w);
    SDL_SetNumberProperty(winProps, detail::kPropTextInputType, options.type);
    SDL_SetNumberProperty(winProps, detail::kPropTextInputCapitalization,
                          options.capitalization);
    SDL_SetBooleanProperty(winProps, detail::kPropTextInputAutocorrect, options.autocorrect);
    SDL_SetBooleanProperty(winProps, detail::kPropTextInputMultiline, options.multiline);

    const SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetNumberProperty(props, SDL_PROP_TEXTINPUT_TYPE_NUMBER, options.type);
    SDL_SetNumberProperty(props, SDL_PROP_TEXTINPUT_CAPITALIZATION_NUMBER,
                          options.capitalization);
    SDL_SetBooleanProperty(props, SDL_PROP_TEXTINPUT_AUTOCORRECT_BOOLEAN, options.autocorrect);
    SDL_SetBooleanProperty(props, SDL_PROP_TEXTINPUT_MULTILINE_BOOLEAN, options.multiline);
    if (!SDL_StartTextInputWithProperties(w, props)) {
        SPDLOG_WARN("ge::textinput::start: {}", SDL_GetError());
    }
    SDL_DestroyProperties(props);
}

void stop(const Context& ctx) {
    (void)ctx;
    if (SDL_Window* w = detail::hostWindow()) {
        SDL_StopTextInput(w);
        return;
    }
    std::lock_guard<std::mutex> lk(detail::g_windowlessMu);
    detail::g_windowless.active = false;
}

bool active(const Context& ctx) {
    (void)ctx;
    if (SDL_Window* w = detail::hostWindow()) return SDL_TextInputActive(w);
    std::lock_guard<std::mutex> lk(detail::g_windowlessMu);
    return detail::g_windowless.active;
}

void setArea(const Context& ctx, const Rect& areaPts, float cursorPts) {
    SDL_Window* w = detail::hostWindow();
    if (!w) {
        // 🎯T128.6 Headless server: the area relative to the full rect.
        const Rect full = ctx.fullRectInPts();
        if (full.w <= 0.f || full.h <= 0.f) return;
        std::lock_guard<std::mutex> lk(detail::g_windowlessMu);
        auto& t = detail::g_windowless;
        t.hasArea = areaPts.w > 0.f && areaPts.h > 0.f;
        t.areaX = (areaPts.x - full.x) / full.w;
        t.areaY = (areaPts.y - full.y) / full.h;
        t.areaW = areaPts.w / full.w;
        t.areaH = areaPts.h / full.h;
        t.cursor = cursorPts / full.w;
        return;
    }
    // Context points → SDL window coordinates. They coincide on a device;
    // a server build's hidden window may be sized differently from the
    // glass-shaped Context, so scale by the ratio of the two.
    const Rect full = ctx.fullRectInPts();
    int ww = 0, wh = 0;
    SDL_GetWindowSize(w, &ww, &wh);
    const float sx = (full.w > 0.f && ww > 0) ? float(ww) / full.w : 1.f;
    const float sy = (full.h > 0.f && wh > 0) ? float(wh) / full.h : 1.f;
    const SDL_Rect r{static_cast<int>(std::lround((areaPts.x - full.x) * sx)),
                     static_cast<int>(std::lround((areaPts.y - full.y) * sy)),
                     static_cast<int>(std::lround(areaPts.w * sx)),
                     static_cast<int>(std::lround(areaPts.h * sy))};
    SDL_SetTextInputArea(w, &r, static_cast<int>(std::lround(cursorPts * sx)));
}

} // namespace ge::textinput
