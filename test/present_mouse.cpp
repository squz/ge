// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

// Exercise the Android redirects on the host with a recorded SDL sample.
#include <ge/present_sdl_redirect.h>
#include "../src/render/PresentRotation.h"
#include <cassert>

static float warpedX, warpedY;
static float density = 2.5f;
SDL_Window* SDL_GetMouseFocus() { return reinterpret_cast<SDL_Window*>(&density); }
float SDL_GetWindowDisplayScale(SDL_Window*) { return density; }
bool (SDL_GetWindowSize)(SDL_Window*, int* w, int* h) {
    *w = 1800;
    *h = 1320;
    return true;
}
SDL_MouseButtonFlags (SDL_GetMouseState)(float* x, float* y) {
    *x = 1500;
    *y = 100;
    return SDL_BUTTON_LMASK;
}
SDL_MouseButtonFlags (SDL_GetRelativeMouseState)(float* x, float* y) {
    *x = 5;
    *y = -10;
    return SDL_BUTTON_LMASK;
}
void (SDL_WarpMouseInWindow)(SDL_Window*, float x, float y) {
    warpedX = x;
    warpedY = y;
}

int main() {
    using R = ge::PresentRotation;
    for (auto rot : {R::None, R::BottomLeft, R::BottomRight}) {
        ge::detail::publishPresentRotation(rot);
        SDL_Event e{};
        e.type = SDL_EVENT_MOUSE_MOTION;
        (SDL_GetMouseState)(&e.motion.x, &e.motion.y);
        (SDL_GetRelativeMouseState)(&e.motion.xrel, &e.motion.yrel);
        ge::detail::mousePixelsToPoints(e, density);
        ge::detail::surfaceToFrameEvent(rot, e, 720, 528);
        float x, y;
        assert(SDL_GetMouseState(&x, &y) == SDL_BUTTON_LMASK);
        assert(x == e.motion.x && y == e.motion.y);
        SDL_WarpMouseInWindow(SDL_GetMouseFocus(), x, y);
        assert(warpedX == 1500 && warpedY == 100);
        assert(SDL_GetRelativeMouseState(&x, &y) == SDL_BUTTON_LMASK);
        assert(x == e.motion.xrel && y == e.motion.yrel);
    }
}
