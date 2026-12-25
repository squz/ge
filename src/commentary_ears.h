// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// The device's own speech recogniser, as spoken commands use it
// (src/commentary.cpp): a burst of speech goes in as it is said, the words so
// far come back. Nothing leaves the device. Android: ge.GeCommandEars
// (android-shared/src/debug). Elsewhere there is none yet, and no
// commands: every burst is a note, and nothing else stands in for it.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ge::commentary::ears {

// Every one of these may take its time (Android asks other processes), so they
// are called from one thread of their own and with no lock held.

// Whether this device has one. why: what to tell the developer when not.
bool available(std::string& why);

// A burst of 16 kHz mono begins; the recogniser leans towards `phrases`.
// False: it could not be asked.
bool start(int id, const std::vector<std::string>& phrases);
void feed(int id, const std::int16_t* pcm, std::size_t samples);
void end(int id);     // the burst is over; its last words may still come
void cancel(int id);  // nothing more is wanted of it

// The platform's answers, on any thread (src/commentary.cpp). readings: what
// it takes the words so far to be, the likeliest first.
void heard(int id, std::vector<std::string> readings, bool last);
void failed(int id, int code);

} // namespace ge::commentary::ears
