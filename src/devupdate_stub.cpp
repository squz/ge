// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T254 Platforms without a self-updater (iOS, desktop, web): the follower
// sees supported() == false and stays idle. iOS would need a development
// install path an app cannot drive itself; see docs in devupdate.h.

#include "devupdate.h"

namespace ge::devupdate::platform {
bool supported() { return false; }
std::int64_t versionCode() { return 0; }
std::string cacheDir() { return {}; }
bool refusedBefore(const std::string&) { return false; }
Handoff handoff(const Offer&) { return {Verdict::Retry, "no self-updater on this platform"}; }
}  // namespace ge::devupdate::platform
