// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T219.4 ServerSession → ge::iap glue. Binds a stream session's GlassLink
// (src/iap_glass.h): SP2P goes to the session's primary glass, results are
// delivered on the game thread (SDL's main-thread queue).
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <vector>

namespace ge {

// `sendPrimary` sends an SP2P payload (no MessageHeader) to the primary
// glass and returns false when there is none. `capable` mirrors the primary
// glass's kStreamFeatIap bit; it must outlive the binding.
void bindServerIap(std::uint32_t sessionId,
                   std::function<bool(const std::vector<std::uint8_t>&)> sendPrimary,
                   const std::atomic<bool>* capable);
void unbindServerIap(std::uint32_t sessionId);

} // namespace ge
