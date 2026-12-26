// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// A listen with no device, no app channel and no recogniser, for the unit
// tests of src/commentary.cpp (debug builds only): audio goes in through
// hear(), what would go to the Mac comes out of the sink, and the test plays
// the recogniser through Ears and commentary_ears.h's heard/failed.

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace ge::commentary::testing {

using Sink = std::function<void(const std::string& method, nlohmann::json params)>;

struct Ears {
    std::function<bool(std::string& why)> available;
    std::function<bool(int id, const std::vector<std::string>& phrases)> start;
    std::function<void(int id, const std::int16_t* pcm, std::size_t samples)> feed;
    std::function<void(int id)> end;
    std::function<void(int id)> cancel;
};

void listen(Sink sink, Ears with);
// Only the recogniser is a stand-in; {}: the device's own again.
void useEars(Ears with);
// Each of these three returns once the recogniser has been told: the calls to
// Ears are made on a thread of their own, as on a device.
void hear(const std::int16_t* pcm, std::size_t samples);
void stop();
// What has been heard and not yet run was heard this much longer ago.
void ageHeard(std::uint64_t ms);
bool settled();  // wait for the workers
bool captureReleased(std::uint64_t mostMs);  // wait for SDL stream destruction alone

} // namespace ge::commentary::testing
