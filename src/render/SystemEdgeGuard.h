// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// The game never steals a system edge gesture.
//
// A touch that starts inside the platform's system-gesture zones (Android:
// WindowInsets systemGestures + mandatorySystemGestures, i.e. the bottom
// home/recents strip and the left/right back strips; iOS: the home
// indicator strip) may be the start of a system gesture. The OS recognises
// its gesture only after a few move events, and until then the app sees an
// ordinary drag: on the Pixel Fold a swipe home panned the globe before the
// app was put away (YourWorld2 4.0.0, 2026-12-13).
//
// So such a touch is held back from the app until it shows what it is:
// - it moves past the touch slop the way a system gesture goes (up or
//   along the bottom edge: home, recents, quick switch; down from the top;
//   inward from a side): it is the system's, and the app sees nothing of it;
// - it moves past the slop along a side or top edge, or away from the
//   edge: it is the game's, and the app receives its down and then its
//   moves;
// - another finger touches while it is held: a pinch or other multi-touch
//   gesture, which no system edge gesture is, so it is the game's;
// - it lifts within the slop: a tap, delivered whole at lift.
// Touches that start anywhere else pass through untouched.
//
// SDL synthesises mouse events from the first finger and queues them just
// before the finger event they mirror (SDL_touch.c: motion, button down,
// then FINGER_DOWN; button up, then FINGER_UP). Each synthetic mouse event
// is therefore buffered until the next finger event and shares its fate,
// so a press is never delivered without its release.
//
// Coordinates are SDL's normalised finger coordinates (0..1 over the
// window), on the physical surface, before any presentation rotation.
#pragma once

#include <SDL3/SDL_events.h>

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>
#include <vector>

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
        wPts_ = windowWPts;
        hPts_ = windowHPts;
    }
    const EdgeZones& zones() const { return zones_; }

    // How many touches it is holding back or has given to the system right
    // now (tests, state slices).
    int heldCount() const { return int(held_.size()); }

    // Feed one event; `deliver(const SDL_Event&)` is called zero or more
    // times with what the app should see, in order.
    template <typename Deliver>
    void filter(const SDL_Event& e, Deliver&& deliver) {
        if (isTouchMouse(e)) {
            mouse_.push_back(e);  // decided by the finger event that follows
            return;
        }
        switch (e.type) {
        case SDL_EVENT_FINGER_DOWN:   fingerDown(e, deliver); return;
        case SDL_EVENT_FINGER_MOTION: fingerMotion(e, deliver); return;
        case SDL_EVENT_FINGER_UP:
        case SDL_EVENT_FINGER_CANCELED: fingerUp(e, deliver); return;
        default:
            flushMouse(deliver);
            deliver(e);
            return;
        }
    }

    // Deliver any synthetic mouse events still waiting for their finger
    // event (call at the end of each event pump; SDL queues the pair
    // together, so this normally finds nothing).
    template <typename Deliver>
    void flushMouse(Deliver&& deliver) {
        for (const SDL_Event& m : mouse_) deliver(m);
        mouse_.clear();
    }

private:
    enum class Fate { Held, System };
    struct Held {
        SDL_Event down;
        std::vector<SDL_Event> mouse;  // synthetic mouse events paired with it
        Fate fate = Fate::Held;
    };

    static bool isTouchMouse(const SDL_Event& e) {
        switch (e.type) {
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:   return e.button.which == SDL_TOUCH_MOUSEID;
        case SDL_EVENT_MOUSE_MOTION:      return e.motion.which == SDL_TOUCH_MOUSEID;
        default:                          return false;
        }
    }

    // The pending mouse events belong to finger event `e`; pass them on.
    template <typename Deliver>
    void passWith(const SDL_Event& e, Deliver& deliver) {
        flushMouse(deliver);
        deliver(e);
    }

    // Hand a held touch to the game: its down (with its mouse mirror) now.
    template <typename Deliver>
    void release(SDL_FingerID id, Deliver& deliver) {
        auto it = held_.find(id);
        if (it == held_.end() || it->second.fate != Fate::Held) return;
        for (const SDL_Event& m : it->second.mouse) deliver(m);
        deliver(it->second.down);
        held_.erase(it);
        game_.insert(id);
    }

    template <typename Deliver>
    void releaseAll(Deliver& deliver) {
        std::vector<SDL_FingerID> ids;
        for (const auto& [id, h] : held_)
            if (h.fate == Fate::Held) ids.push_back(id);
        for (SDL_FingerID id : ids) release(id, deliver);
    }

    template <typename Deliver>
    void fingerDown(const SDL_Event& e, Deliver& deliver) {
        const bool otherTouch = !game_.empty() || !held_.empty();
        const bool inZone = zones_.any() && zones_.contains(e.tfinger.x, e.tfinger.y);
        if (!inZone || otherTouch) {
            // A second finger: whatever is held is part of a multi-touch
            // gesture, which belongs to the game.
            releaseAll(deliver);
            game_.insert(e.tfinger.fingerID);
            passWith(e, deliver);
            return;
        }
        Held h;
        h.down = e;
        h.mouse.swap(mouse_);
        held_[e.tfinger.fingerID] = std::move(h);
    }

    template <typename Deliver>
    void fingerMotion(const SDL_Event& e, Deliver& deliver) {
        auto it = held_.find(e.tfinger.fingerID);
        if (it == held_.end()) { passWith(e, deliver); return; }
        Held& h = it->second;
        if (h.fate == Fate::System) { mouse_.clear(); return; }
        // Displacement in points (y down).
        const float dx = (e.tfinger.x - h.down.tfinger.x) * wPts_;
        const float dy = (e.tfinger.y - h.down.tfinger.y) * hPts_;
        if (dx * dx + dy * dy <= kSystemEdgeTouchSlopPts * kSystemEdgeTouchSlopPts) {
            h.mouse.insert(h.mouse.end(), mouse_.begin(), mouse_.end());
            mouse_.clear();
            return;  // still deciding
        }
        if (towardSystem(h.down.tfinger.x, h.down.tfinger.y, dx, dy)) {
            h.fate = Fate::System;
            h.mouse.clear();
            mouse_.clear();
            return;
        }
        // Along the edge or away from it: a game drag.
        h.mouse.insert(h.mouse.end(), mouse_.begin(), mouse_.end());
        mouse_.clear();
        release(e.tfinger.fingerID, deliver);
        deliver(e);
    }

    template <typename Deliver>
    void fingerUp(const SDL_Event& e, Deliver& deliver) {
        auto it = held_.find(e.tfinger.fingerID);
        if (it == held_.end()) {
            game_.erase(e.tfinger.fingerID);
            passWith(e, deliver);
            return;
        }
        const bool tap = it->second.fate == Fate::Held && e.type == SDL_EVENT_FINGER_UP;
        if (tap) {
            // A tap in the edge zone: the app gets it whole, at lift.
            release(e.tfinger.fingerID, deliver);
            game_.erase(e.tfinger.fingerID);
            passWith(e, deliver);
            return;
        }
        held_.erase(it);
        mouse_.clear();  // its mouse release goes with it
    }

    // Whether a move of (dx, dy) points from (x, y) heads the way the
    // system gesture of the zone it started in goes.
    bool towardSystem(float x, float y, float dx, float dy) const {
        const float ax = std::fabs(dx), ay = std::fabs(dy);
        // The bottom strip has two gestures: up (home, recents) and along
        // the edge (quick switch between apps; a sideways drag there switched
        // the lab Pixel Tablet to the previous app, 2026-12-14). Only a move
        // down, off the bottom, is not a system gesture.
        if (y > 1.0f - zones_.bottom && !(dy > 0 && ay >= ax)) return true;
        if (y < zones_.top && dy > 0 && ay >= ax) return true;            // down
        if (x < zones_.left && dx > 0 && ax >= ay) return true;           // right
        if (x > 1.0f - zones_.right && dx < 0 && ax >= ay) return true;   // left
        return false;
    }

    EdgeZones zones_;
    float wPts_ = 0, hPts_ = 0;
    std::unordered_map<SDL_FingerID, Held> held_;
    std::unordered_set<SDL_FingerID> game_;  // fingers the game is seeing
    std::vector<SDL_Event> mouse_;           // synthetic mouse awaiting its finger
};

} // namespace ge::detail
