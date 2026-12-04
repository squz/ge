// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#include "ServerIap.h"

#include "../iap_glass.h"

#include <SDL3/SDL_init.h>
#include <spdlog/spdlog.h>

#include <memory>

namespace ge {

namespace {

// Run fn on the SDL main thread, which is the game thread of a server build
// (ge::run → runServer → the direct loop, whose SDL_PumpEvents drains the
// queue every frame). Called from the wire input thread.
void postToGameThread(std::function<void()> fn) {
    auto* heap = new std::function<void()>(std::move(fn));
    const bool queued = SDL_RunOnMainThread(
        [](void* u) {
            std::unique_ptr<std::function<void()>> f(static_cast<std::function<void()>*>(u));
            (*f)();
        },
        heap, false);
    if (!queued) {
        // SDL refused (shutting down): drop rather than run game code on a
        // wire thread.
        SPDLOG_WARN("ge::iap(glass): could not post a result to the game thread: {}",
                    SDL_GetError());
        delete heap;
    }
}

} // namespace

void bindServerIap(std::uint32_t sessionId,
                   std::function<bool(const std::vector<std::uint8_t>&)> sendPrimary,
                   const std::atomic<bool>* capable) {
    iap::detail::GlassLink link;
    link.glassSupportsIap = [capable] { return capable && capable->load(); };
    link.send = std::move(sendPrimary);
    link.post = postToGameThread;
    iap::detail::glassBindSession(sessionId, std::move(link));
}

void unbindServerIap(std::uint32_t sessionId) {
    iap::detail::glassUnbindSession(sessionId);
}

} // namespace ge
