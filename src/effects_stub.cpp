// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Native glass effects where the platform has none to drive (web builds):
// haptics, share and the review prompt log and report failure. Open-URL
// and the clipboard still go through SDL in effects.cpp.

#include "effects_internal.h"

#include <spdlog/spdlog.h>

namespace ge::detail::native {

bool haptic(std::uint8_t style) {
    SPDLOG_DEBUG("ge::haptics: {} ignored (no haptic engine)",
                 glassHapticStyleName(style));
    return false;
}

bool share(const std::string& text, const std::string& url) {
    SPDLOG_INFO("ge::share (no share sheet here): text='{}' url='{}'", text, url);
    return false;
}

bool requestReview() {
    SPDLOG_INFO("ge::requestReview (no store here)");
    return false;
}

} // namespace ge::detail::native
