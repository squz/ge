// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T231 Rotated presentation: the GPU half. While the host presents the
// app's frame rotated, the app's swapchain pass is really this offscreen
// target at the frame's size, with the swapchain's own color format, depth
// format and sample count (so every pipeline the app made for the swapchain
// is valid in it). At the end of the frame the target is drawn onto the real
// swapchain turned a quarter (ge::Sprite's pipeline, blitMatrix).
//
// Only used by DirectRenderHost; allocated on the first rotated frame,
// resized when the frame size changes, freed when the rotation stops.
#pragma once

#include <ge/SessionHost.h>

#include <memory>

namespace ge {

class PresentRotator {
public:
    PresentRotator();
    ~PresentRotator();
    PresentRotator(const PresentRotator&) = delete;
    PresentRotator& operator=(const PresentRotator&) = delete;

    // Open the offscreen pass for a frame of w × h pixels, clearing to
    // `clear` (RGBA). Must be followed by end(), then blit() inside the
    // swapchain pass.
    void begin(int w, int h, const float clear[4]);
    void end();
    // Draw the frame onto the active (swapchain) pass, turned per `r`.
    void blit(PresentRotation r);
    // Free the GPU resources (rotation stopped).
    void release();

private:
    struct M;
    std::unique_ptr<M> m;
};

}  // namespace ge
