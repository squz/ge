// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Engine-internal: device attitude → Context::parallax() (🎯T9).
//
// One filter per session. Each frame the host hands it the latest attitude
// quaternion (device-hardware frame) and the screen orientation that frames
// it — the local device's in direct mode, the glass's in stream mode
// (🎯T219.1) — and gets back the screen-local tilt delta, scaled by
// SessionHostConfig.parallaxFactor. Pure: no SDL calls, no sensors, so the
// stream path and unit tests drive the exact math direct mode uses.
#pragma once

#include <ge/AccelScreen.h>
#include <ge/Linalg.h>

#include <SDL3/SDL_video.h>
#include <spdlog/spdlog.h>

#include <cmath>

namespace ge {

class ParallaxFilter {
public:
    // Forget the neutral pose (attitude source changed or went away). The
    // next update re-seeds it and returns {0, 0}.
    void reset() {
        baselineSet_ = false;
        lastOrient_ = SDL_ORIENTATION_UNKNOWN;
    }

    // `cur` is the latest attitude (unit quaternion x, y, z, w, device
    // frame). Called once per frame.
    la::float2 update(la::float4 cur, SDL_DisplayOrientation orient, float factor) {
        using la::float4;
        // When the UI rotates (portrait↔landscape), the device-frame axes no
        // longer map to the same screen axes — re-seed the baseline in the
        // new frame rather than jump until τ settles.
        if (orient != lastOrient_) {
            lastOrient_ = orient;
            baselineSet_ = false;
            SPDLOG_INFO("parallax: tilt framed for screen orientation {}", int(orient));
        }

        // Quaternion EMA: with α small the result stays close to a unit
        // quaternion, so plain componentwise lerp is fine — no slerp, no
        // renormalization needed (drift is self-correcting under repeated
        // blends toward unit-length samples).
        constexpr float kBaselineTau = 1.0f;  // seconds
        constexpr float kAssumedDt   = 1.0f / 60.0f;
        const float a = 1.0f - std::exp(-kAssumedDt / kBaselineTau);

        if (!baselineSet_) {
            baseline_ = cur;
            baselineSet_ = true;
            return {0, 0};
        }
        baseline_ = linalg::lerp(baseline_, cur, a);

        // delta = inverse(baseline) * current. Quaternion inverse for a unit
        // quaternion is the conjugate.
        const float4 b = baseline_;
        const float4 binv{-b.x, -b.y, -b.z, b.w};
        // Hamilton product binv * cur.
        const float4 d{
            binv.w * cur.x + binv.x * cur.w + binv.y * cur.z - binv.z * cur.y,
            binv.w * cur.y - binv.x * cur.z + binv.y * cur.w + binv.z * cur.x,
            binv.w * cur.z + binv.x * cur.y - binv.y * cur.x + binv.z * cur.w,
            binv.w * cur.w - binv.x * cur.x - binv.y * cur.y - binv.z * cur.z,
        };
        // Small-angle approx in *device* frame: rx≈2dx about device-X, ry≈2dy
        // about device-Y. Remap to screen-local axes (same table as accel).
        float screen[3] = {2.0f * d.x, 2.0f * d.y, 0.0f};
        rotateAccelToScreen(orient, screen);
        // Sign: "tilt toward +screen-axis = positive" — consumers (e.g.
        // esfera) may invert for natural peek polarity.
        return la::float2{screen[0], screen[1]} * factor;
    }

private:
    bool baselineSet_ = false;
    la::float4 baseline_{0, 0, 0, 1};
    SDL_DisplayOrientation lastOrient_ = SDL_ORIENTATION_UNKNOWN;
};

} // namespace ge
