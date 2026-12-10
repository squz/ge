// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Sensor-authority mode and latch checks. doctest cases linked from
// ge/TEST_SRC, so `make unit-test` runs them (🎯T207). They were a standalone
// main() of assert()s that no gate built or ran, and that NDEBUG would have
// compiled to nothing.

#include "SensorControl.h"

#include <doctest.h>

using ge::detail::SensorStreamMode;
using ge::detail::accelLatch;
using ge::detail::accelStreamMode;
using ge::detail::resetSensorControl;
using ge::detail::setAccelLatch;
using ge::detail::setAccelStreamMode;

namespace {
// Other test files in the binary touch the process-default sensor store;
// start and finish every case from factory defaults.
struct ResetGuard {
    ResetGuard() { resetSensorControl(); }
    ~ResetGuard() { resetSensorControl(); }
};
} // namespace

TEST_CASE("SensorControl: defaults are passthrough with no latch") {
    ResetGuard guard;
    float x = 1, y = 1, z = 1;
    CHECK(accelStreamMode() == SensorStreamMode::Passthrough);
    CHECK_FALSE(accelLatch(x, y, z));
    // A failed read leaves the out-params alone.
    CHECK(x == 1.f);
    CHECK(y == 1.f);
    CHECK(z == 1.f);
}

TEST_CASE("SensorControl: override mode returns the latched sample") {
    ResetGuard guard;
    float x = 0, y = 0, z = 0;
    setAccelStreamMode(SensorStreamMode::Override);
    CHECK(accelStreamMode() == SensorStreamMode::Override);
    setAccelLatch(1.5f, -0.5f, 9.8f);
    REQUIRE(accelLatch(x, y, z));
    CHECK(x == 1.5f);
    CHECK(y == -0.5f);
    CHECK(z == 9.8f);
}

TEST_CASE("SensorControl: the latch is retained across mode changes") {
    ResetGuard guard;
    float x = 0, y = 0, z = 0;
    setAccelStreamMode(SensorStreamMode::Override);
    setAccelLatch(1.5f, -0.5f, 9.8f);

    setAccelStreamMode(SensorStreamMode::Mute);
    CHECK(accelStreamMode() == SensorStreamMode::Mute);
    // A script can re-override without re-setting the latch.
    REQUIRE(accelLatch(x, y, z));
    CHECK(x == 1.5f);

    setAccelStreamMode(SensorStreamMode::Passthrough);
    CHECK(accelStreamMode() == SensorStreamMode::Passthrough);
    REQUIRE(accelLatch(x, y, z));
    CHECK(z == 9.8f);
}

TEST_CASE("SensorControl: reset restores passthrough and clears the latch") {
    ResetGuard guard;
    float x = 0, y = 0, z = 0;
    setAccelStreamMode(SensorStreamMode::Mute);
    setAccelLatch(3.f, 4.f, 5.f);
    REQUIRE(accelLatch(x, y, z));

    resetSensorControl();
    CHECK(accelStreamMode() == SensorStreamMode::Passthrough);
    CHECK_FALSE(accelLatch(x, y, z));
}
