// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// The game never steals a system edge gesture.
//
// A touch that starts inside the platform's system-gesture zones (Android:
// WindowInsets systemGestures + mandatorySystemGestures, i.e. the bottom
// home/recents strip and the left/right back strips; iOS: the home
// indicator strip) belongs to the OS whenever it moves. The OS recognises
// its gesture only after a few move events, and until then the app sees an
// ordinary drag: on the Pixel Fold a swipe home panned the globe before the
// app was put away (YourWorld2 4.0.0, 2026-12-13).
//
// So such a touch is held back from the app. If it lifts without moving
// further than the touch slop it was a tap, and the app receives its down
// and up together at lift. If it moves past the slop it is the system's,
// and the app sees nothing of it. Touches that start anywhere else pass
// through untouched, as do all other events.
//
// Coordinates are SDL's normalised finger coordinates (0..1 over the
// window), on the physical surface, before any presentation rotation.
#pragma once

#include <SDL3/SDL_events.h>

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace ge::detail {

// Android's ViewConfiguration touch slop is 8 dp; the same in points.
inline constexpr float kSystemEdgeTouchSlopPts = 8.0f;

// Edge zone depths as fractions of the window (0..1 each).
struct EdgeZones {
    float left = 0, right = 0, top = 0, bottom = 0;
    bool any() const { return left > 0 || right > 0 || top > 0 || bottom > 0; }
    bool contains(float x, float y) const {
        return x < left || x > 1.0f - right || y < top || y > 1.0f - bottom;
    }
};

class SystemEdgeGuard {
public:
    // zones: fractions of the window. windowPts: window size in points, so
    // the slop is the same physical distance on every screen.
    void setZones(const EdgeZones& zones, float windowWPts, float windowHPts) {
        zones_ = zones;
        slopX_ = windowWPts > 0 ? kSystemEdgeTouchSlopPts / windowWPts : 0.0f;
        slopY_ = windowHPts > 0 ? kSystemEdgeTouchSlopPts / windowHPts : 0.0f;
    }
    const EdgeZones& zones() const { return zones_; }

    // How many touches it is holding back right now (tests, state slices).
    int heldCount() const { return int(held_.size()); }

    // Feed one event; `deliver(const SDL_Event&)` is called zero, one or two
    // times with what the app should see.
    template <typename Deliver>
    void filter(const SDL_Event& e, Deliver&& deliver) {
        switch (e.type) {
        case SDL_EVENT_FINGER_DOWN: {
            if (zones_.any() && zones_.contains(e.tfinger.x, e.tfinger.y)) {
                held_[e.tfinger.fingerID] = Held{e, false};
                return;
            }
            deliver(e);
            return;
        }
        case SDL_EVENT_FINGER_MOTION: {
            auto it = held_.find(e.tfinger.fingerID);
            if (it == held_.end()) { deliver(e); return; }
            Held& h = it->second;
            if (!h.system) {
                const float dx = (e.tfinger.x - h.down.tfinger.x) / std::max(slopX_, 1e-6f);
                const float dy = (e.tfinger.y - h.down.tfinger.y) / std::max(slopY_, 1e-6f);
                if (dx * dx + dy * dy > 1.0f) h.system = true;
            }
            return;  // never a drag
        }
        case SDL_EVENT_FINGER_UP:
        case SDL_EVENT_FINGER_CANCELED: {
            auto it = held_.find(e.tfinger.fingerID);
            if (it == held_.end()) { deliver(e); return; }
            const Held h = it->second;
            held_.erase(it);
            if (e.type == SDL_EVENT_FINGER_UP && !h.system) {
                // A tap in the edge zone: the app gets it whole, at lift.
                SDL_Event down = h.down;
                down.tfinger.timestamp = e.tfinger.timestamp;
                deliver(down);
                deliver(e);
            }
            return;
        }
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            // SDL's touch-synthesised mouse mirrors the finger; while a touch
            // is held back its mirror is too.
            if (e.button.which == SDL_TOUCH_MOUSEID && !held_.empty()) return;
            deliver(e);
            return;
        case SDL_EVENT_MOUSE_MOTION:
            if (e.motion.which == SDL_TOUCH_MOUSEID && !held_.empty()) return;
            deliver(e);
            return;
        default:
            deliver(e);
            return;
        }
    }

private:
    struct Held {
        SDL_Event down;
        bool system;  // moved past the slop: the OS's gesture
    };
    EdgeZones zones_;
    float slopX_ = 0, slopY_ = 0;
    std::unordered_map<SDL_FingerID, Held> held_;
};

} // namespace ge::detail
