// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// No recogniser for spoken commands on this platform (commentary_ears.h):
// what is said goes out as notes, and the mark says commands are off.

#ifndef NDEBUG

#include "commentary_ears.h"

namespace ge::commentary::ears {

bool available(std::string& why) {
    why = "no speech recogniser here yet";
    return false;
}
bool start(int, const std::vector<std::string>&) { return false; }
void feed(int, const std::int16_t*, std::size_t) {}
void end(int) {}
void cancel(int) {}

} // namespace ge::commentary::ears

#endif  // NDEBUG
