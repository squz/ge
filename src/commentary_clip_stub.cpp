// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// No video encoder for "take a video" on this platform yet
// (commentary_clip.h): the command is heard and says so.

#ifndef NDEBUG

#include "commentary_clip.h"

namespace ge::commentary::clip {

std::unique_ptr<Encoder> deviceEncoder(std::string& why) {
    why = "no video encoder here yet";
    return nullptr;
}

} // namespace ge::commentary::clip

#endif  // NDEBUG
