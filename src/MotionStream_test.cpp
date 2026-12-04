// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T219.1 stream motion sensors: SP2Q MotionSample encode/decode, the
// server-side injection into the game surfaces (gyro → SENSOR_UPDATE,
// attitude → MotionStore → Context::parallax()), and the parallax filter
// both modes share.

#include "doctest.h"

#include "render/ParallaxFilter.h"

#include <ge/MotionStream.h>
#include <ge/Protocol.h>
#include <ge/SensorEvent.h>

#include "render/SensorControl.h"  // kSyntheticAccelWhich

#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <type_traits>
#include <vector>

namespace {

// What the player puts on the wire: header-less payload bytes.
std::vector<std::uint8_t> encode(const wire::MotionSample& s) {
    std::vector<std::uint8_t> b(sizeof(s));
    std::memcpy(b.data(), &s, sizeof(s));
    return b;
}

wire::MotionSample sample(std::uint8_t flags, std::uint8_t orient = SDL_ORIENTATION_PORTRAIT) {
    wire::MotionSample s{};
    s.flags = flags;
    s.orientation = orient;
    s.timestampNs = 123456789ull;
    s.gyro[0] = 0.25f;
    s.gyro[1] = -0.5f;
    s.gyro[2] = 1.0f;
    // 10° about device X.
    const float h = 0.5f * (10.0f * 3.14159265f / 180.0f);
    s.attitude[0] = std::sin(h);
    s.attitude[1] = 0.f;
    s.attitude[2] = 0.f;
    s.attitude[3] = std::cos(h);
    return s;
}

// Unit quaternion for a rotation of `rad` about a unit axis.
ge::la::float4 axisAngle(float ax, float ay, float az, float rad) {
    const float s = std::sin(rad * 0.5f);
    return {ax * s, ay * s, az * s, std::cos(rad * 0.5f)};
}

} // namespace

TEST_CASE("SP2Q / SessionConfig layout and bit allocation") {
    static_assert(std::is_trivially_copyable_v<wire::MotionSample>);
    static_assert(std::is_trivially_copyable_v<wire::SessionConfig>);
    CHECK(wire::kMotionSampleMagic == 0x53503251u);  // "SP2Q"
    CHECK(sizeof(wire::MotionSample) == 48);
    CHECK(offsetof(wire::MotionSample, timestampNs) == 8);
    CHECK(offsetof(wire::MotionSample, gyro) == 16);
    CHECK(offsetof(wire::MotionSample, attitude) == 28);
    CHECK(wire::kStreamFeatMotion == (1u << 4));
    CHECK(wire::kSensorAccelerometer == 1u);
    CHECK(wire::kSensorGyroscope == 2u);
    CHECK(wire::kSensorAttitude == 4u);
    CHECK(sizeof(wire::SessionConfig) == 12);
    CHECK(offsetof(wire::SessionConfig, motionHz) == 8);
    CHECK(wire::kSessionConfigMinBytes == 8);
}

TEST_CASE("SP2Q round-trips through the wire bytes") {
    const wire::MotionSample in = sample(wire::kMotionHasGyro | wire::kMotionHasAttitude);
    const auto bytes = encode(in);
    wire::MotionSample out{};
    REQUIRE(ge::parseMotionSample(bytes.data(), bytes.size(), out));
    CHECK(out.version == wire::kMotionSampleVersion);
    CHECK(out.flags == (wire::kMotionHasGyro | wire::kMotionHasAttitude));
    CHECK(out.orientation == SDL_ORIENTATION_PORTRAIT);
    CHECK(out.timestampNs == in.timestampNs);
    for (int k = 0; k < 3; ++k) CHECK(out.gyro[k] == in.gyro[k]);
    for (int k = 0; k < 4; ++k) CHECK(out.attitude[k] == in.attitude[k]);
}

TEST_CASE("SP2Q parse rejects malformed headers") {
    auto bytes = encode(sample(wire::kMotionHasGyro));
    wire::MotionSample out{};
    CHECK_FALSE(ge::parseMotionSample(nullptr, 48, out));
    CHECK_FALSE(ge::parseMotionSample(bytes.data(), 7, out));

    auto wrongMagic = bytes;
    const std::uint32_t m = wire::kPlayerCapsMagic;
    std::memcpy(wrongMagic.data(), &m, 4);
    CHECK_FALSE(ge::parseMotionSample(wrongMagic.data(), wrongMagic.size(), out));

    auto v0 = bytes;
    const std::uint16_t zero = 0;
    std::memcpy(v0.data() + 4, &zero, 2);
    CHECK_FALSE(ge::parseMotionSample(v0.data(), v0.size(), out));
}

TEST_CASE("SP2Q parse tolerates short (older) and long (newer) payloads") {
    const auto bytes = encode(sample(wire::kMotionHasGyro | wire::kMotionHasAttitude));
    wire::MotionSample out{};

    // Header only: parses, carries nothing.
    REQUIRE(ge::parseMotionSample(bytes.data(), 8, out));
    CHECK(out.flags == 0);

    // Through the gyro but not the attitude: gyro survives, attitude does not.
    const size_t gyroEnd = offsetof(wire::MotionSample, gyro) + 12;
    REQUIRE(ge::parseMotionSample(bytes.data(), gyroEnd, out));
    CHECK(out.flags == wire::kMotionHasGyro);
    CHECK(out.gyro[2] == 1.0f);

    // A future record with extra trailing fields: known prefix is read.
    auto longer = bytes;
    longer.resize(bytes.size() + 16, 0xAB);
    REQUIRE(ge::parseMotionSample(longer.data(), longer.size(), out));
    CHECK(out.flags == (wire::kMotionHasGyro | wire::kMotionHasAttitude));
}

TEST_CASE("SP2Q parse drops non-finite gyro and degenerate attitude") {
    wire::MotionSample s = sample(wire::kMotionHasGyro | wire::kMotionHasAttitude);
    s.gyro[1] = std::numeric_limits<float>::quiet_NaN();
    s.attitude[0] = s.attitude[1] = s.attitude[2] = s.attitude[3] = 0.f;
    const auto bytes = encode(s);
    wire::MotionSample out{};
    REQUIRE(ge::parseMotionSample(bytes.data(), bytes.size(), out));
    CHECK(out.flags == 0);

    s = sample(wire::kMotionHasAttitude);
    s.attitude[3] = std::numeric_limits<float>::infinity();
    const auto inf = encode(s);
    REQUIRE(ge::parseMotionSample(inf.data(), inf.size(), out));
    CHECK(out.flags == 0);
}

TEST_CASE("gyro sample becomes a screen-framed SENSOR_UPDATE tagged as gyro") {
    struct Case { std::uint8_t orient; float x, y; };
    // Device gyro (0.25, -0.5, 1.0) through the accel framing table.
    const Case cases[] = {
        {SDL_ORIENTATION_PORTRAIT,          0.25f, -0.5f},
        {SDL_ORIENTATION_UNKNOWN,           0.25f, -0.5f},
        {SDL_ORIENTATION_LANDSCAPE,         0.5f,   0.25f},
        {SDL_ORIENTATION_LANDSCAPE_FLIPPED, -0.5f, -0.25f},
        {SDL_ORIENTATION_PORTRAIT_FLIPPED,  -0.25f, 0.5f},
        {0xEE /* garbage → UNKNOWN */,      0.25f, -0.5f},
    };
    for (const Case& c : cases) {
        CAPTURE(int(c.orient));
        SDL_Event e{};
        REQUIRE(ge::gyroEventFromSample(sample(wire::kMotionHasGyro, c.orient), e));
        CHECK(e.type == SDL_EVENT_SENSOR_UPDATE);
        CHECK(static_cast<std::uint32_t>(e.sensor.which) == ge::kStreamGyroWhich);
        CHECK(e.sensor.data[0] == doctest::Approx(c.x));
        CHECK(e.sensor.data[1] == doctest::Approx(c.y));
        CHECK(e.sensor.data[2] == doctest::Approx(1.0f));  // out-of-screen axis
        CHECK(e.sensor.sensor_timestamp == 123456789ull);
        CHECK(ge::sensorEventType(e) == SDL_SENSOR_GYRO);
    }
    SDL_Event none{};
    CHECK_FALSE(ge::gyroEventFromSample(sample(wire::kMotionHasAttitude), none));
}

TEST_CASE("sensorEventType keeps every pre-T219.1 sensor stream as the accelerometer") {
    SDL_Event e{};
    e.type = SDL_EVENT_SENSOR_UPDATE;
    e.sensor.which = 0;  // seat-detach neutral sample
    CHECK(ge::sensorEventType(e) == SDL_SENSOR_ACCEL);
    e.sensor.which = static_cast<SDL_SensorID>(ge::detail::kSyntheticAccelWhich);
    CHECK(ge::sensorEventType(e) == SDL_SENSOR_ACCEL);
    e.sensor.which = 3;  // a glass's own accelerometer id, forwarded over SP2I
    CHECK(ge::sensorEventType(e) == SDL_SENSOR_ACCEL);
    SDL_Event key{};
    key.type = SDL_EVENT_KEY_DOWN;
    CHECK(ge::sensorEventType(key) == SDL_SENSOR_INVALID);
}

TEST_CASE("server injection honours SessionConfig.sensors") {
    const wire::MotionSample both = sample(wire::kMotionHasGyro | wire::kMotionHasAttitude);

    SUBCASE("accelerometer-only game sees neither") {
        ge::MotionStore store;
        std::vector<SDL_Event> pushed;
        const auto r = ge::applyMotionSample(both, wire::kSensorAccelerometer, store,
                                             [&](const SDL_Event& e) { pushed.push_back(e); });
        CHECK_FALSE(r.gyro);
        CHECK_FALSE(r.attitude);
        CHECK(pushed.empty());
        ge::MotionStore::Attitude a;
        CHECK_FALSE(store.attitude(a));
    }
    SUBCASE("gyro requested: one SENSOR_UPDATE, attitude not stored") {
        ge::MotionStore store;
        std::vector<SDL_Event> pushed;
        const auto r = ge::applyMotionSample(both, wire::kSensorGyroscope, store,
                                             [&](const SDL_Event& e) { pushed.push_back(e); });
        CHECK(r.gyro);
        CHECK_FALSE(r.attitude);
        REQUIRE(pushed.size() == 1);
        CHECK(ge::sensorEventType(pushed[0]) == SDL_SENSOR_GYRO);
        ge::MotionStore::Attitude a;
        CHECK_FALSE(store.attitude(a));
    }
    SUBCASE("attitude requested: stored with the glass orientation, no event") {
        ge::MotionStore store;
        std::vector<SDL_Event> pushed;
        const auto land = sample(wire::kMotionHasGyro | wire::kMotionHasAttitude,
                                 SDL_ORIENTATION_LANDSCAPE);
        const auto r = ge::applyMotionSample(land, wire::kSensorAttitude, store,
                                             [&](const SDL_Event& e) { pushed.push_back(e); });
        CHECK_FALSE(r.gyro);
        CHECK(r.attitude);
        CHECK(pushed.empty());
        ge::MotionStore::Attitude a;
        REQUIRE(store.attitude(a));
        CHECK(a.orientation == SDL_ORIENTATION_LANDSCAPE);
        CHECK(a.q.x == land.attitude[0]);
        CHECK(a.q.w == land.attitude[3]);
        CHECK(store.attitudeSamples() == 1);
        store.reset();
        CHECK_FALSE(store.attitude(a));
    }
    SUBCASE("requested but absent from the sample: nothing") {
        ge::MotionStore store;
        int pushes = 0;
        const auto r = ge::applyMotionSample(
            sample(0), wire::kSensorGyroscope | wire::kSensorAttitude, store,
            [&](const SDL_Event&) { ++pushes; });
        CHECK_FALSE(r.gyro);
        CHECK_FALSE(r.attitude);
        CHECK(pushes == 0);
    }
}

TEST_CASE("parallax opts the glass's attitude sensor in") {
    CHECK(ge::sessionSensors(0, 0.f) == 0);
    CHECK(ge::sessionSensors(wire::kSensorAccelerometer, 0.f) == wire::kSensorAccelerometer);
    CHECK(ge::sessionSensors(wire::kSensorAccelerometer, 0.5f) ==
          (wire::kSensorAccelerometer | wire::kSensorAttitude));
    CHECK(ge::sessionSensors(wire::kSensorGyroscope, 1.f) ==
          (wire::kSensorGyroscope | wire::kSensorAttitude));
}

TEST_CASE("ParallaxFilter: neutral pose seeds, tilt produces a screen-axis delta") {
    ge::ParallaxFilter f;
    const auto id = ge::la::float4{0, 0, 0, 1};
    const auto p0 = f.update(id, SDL_ORIENTATION_PORTRAIT, 1.0f);
    CHECK(p0.x == 0.f);
    CHECK(p0.y == 0.f);
    // Holding still stays at zero.
    const auto p1 = f.update(id, SDL_ORIENTATION_PORTRAIT, 1.0f);
    CHECK(p1.x == doctest::Approx(0.f));
    CHECK(p1.y == doctest::Approx(0.f));

    // Tilt 0.1 rad about device X: x responds (≈ θ less the baseline's α
    // step), y does not, and the factor scales it.
    const float theta = 0.1f;
    const auto q = axisAngle(1, 0, 0, theta);
    ge::ParallaxFilter g = f;
    const auto px = f.update(q, SDL_ORIENTATION_PORTRAIT, 1.0f);
    CHECK(px.x == doctest::Approx(theta).epsilon(0.03));
    CHECK(px.y == doctest::Approx(0.f).epsilon(1e-4));
    const auto px2 = g.update(q, SDL_ORIENTATION_PORTRAIT, 2.0f);
    CHECK(px2.x == doctest::Approx(2.0f * px.x));

    // Sustained tilt becomes the new neutral (EMA τ ≈ 1 s ≈ 60 frames).
    ge::la::float2 p{};
    for (int i = 0; i < 600; ++i) p = f.update(q, SDL_ORIENTATION_PORTRAIT, 1.0f);
    CHECK(std::fabs(p.x) < 0.001f);
}

TEST_CASE("ParallaxFilter frames the delta by the screen orientation") {
    const float theta = 0.1f;
    const auto id = ge::la::float4{0, 0, 0, 1};
    const auto q = axisAngle(1, 0, 0, theta);  // device-X tilt

    ge::ParallaxFilter portrait;
    portrait.update(id, SDL_ORIENTATION_PORTRAIT, 1.0f);
    const auto pp = portrait.update(q, SDL_ORIENTATION_PORTRAIT, 1.0f);

    ge::ParallaxFilter landscape;
    landscape.update(id, SDL_ORIENTATION_LANDSCAPE, 1.0f);
    const auto pl = landscape.update(q, SDL_ORIENTATION_LANDSCAPE, 1.0f);
    // Same table as the accelerometer: landscape maps device X to screen Y.
    CHECK(pl.x == doctest::Approx(0.f).epsilon(1e-4));
    CHECK(pl.y == doctest::Approx(pp.x));

    // An orientation change re-seeds rather than jumping.
    const auto jump = portrait.update(q, SDL_ORIENTATION_LANDSCAPE, 1.0f);
    CHECK(jump.x == 0.f);
    CHECK(jump.y == 0.f);
}

TEST_CASE("stream parallax equals direct parallax for the same glass attitude") {
    // Direct: the local AttitudeProvider's quaternion goes straight into the
    // filter. Stream: the glass sends the same quaternions as SP2Q bytes; the
    // server parses, stores, and the host feeds the store to its filter.
    ge::ParallaxFilter direct;
    ge::ParallaxFilter stream;
    ge::MotionStore store;
    for (int i = 0; i < 240; ++i) {
        const float t = float(i) / 60.f;
        const auto q = axisAngle(0.6f, 0.8f, 0.f, 0.15f * std::sin(t * 3.f));
        const auto orient = i < 120 ? SDL_ORIENTATION_PORTRAIT : SDL_ORIENTATION_LANDSCAPE;

        wire::MotionSample s{};
        s.flags = wire::kMotionHasAttitude;
        s.orientation = static_cast<std::uint8_t>(orient);
        s.attitude[0] = q.x;
        s.attitude[1] = q.y;
        s.attitude[2] = q.z;
        s.attitude[3] = q.w;
        const auto bytes = encode(s);
        wire::MotionSample parsed{};
        REQUIRE(ge::parseMotionSample(bytes.data(), bytes.size(), parsed));
        ge::applyMotionSample(parsed, wire::kSensorAttitude, store, [](const SDL_Event&) {});

        ge::MotionStore::Attitude a;
        REQUIRE(store.attitude(a));
        const auto ps = stream.update(a.q, a.orientation, 0.7f);
        const auto pd = direct.update(q, orient, 0.7f);
        CHECK(ps.x == pd.x);
        CHECK(ps.y == pd.y);
    }
}
