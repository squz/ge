// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// manifest_test.cpp — 🎯T64.5 build manifest reader unit tests
//
// Tests ge::parseBuildManifestJson, the parser ge::readBuildManifest() calls
// (src/manifest.cpp). The bundle/APK file lookup (readManifestJson) is NOT
// covered: no case here calls ge::readBuildManifest(), and there is no
// integration test for it in the tree.

#include <doctest.h>

#include <ge/manifest.h>

#include <string>
#include <optional>

namespace {

auto parseManifest(const std::string& json) { return ge::parseBuildManifestJson(json); }

// Canonical manifest blob matching the format produced by tools/ship/manifest.sh.
constexpr auto kGoodManifest = R"({
  "tag": "v0.31.0",
  "git_sha": "abc1234ef567890abc1234ef567890abc1234ef5",
  "git_branch": "master",
  "build_timestamp_utc": "2026-05-24T19:00:00Z",
  "ge_version": "0.31.0",
  "lane": "release",
  "builder": "marcelo@mbp.local"
})";

constexpr auto kAlphaManifest = R"({
  "tag": "alpha-42",
  "git_sha": "deadbeefdeadbeefdeadbeefdeadbeefdeadbeef",
  "git_branch": "feature-branch",
  "build_timestamp_utc": "2026-05-24T09:00:00Z",
  "ge_version": "0.31.0",
  "lane": "alpha",
  "builder": "ci@runner-001"
})";

} // namespace

// ---------------------------------------------------------------------------
// Tests
// ---------------------------------------------------------------------------

TEST_CASE("manifest: parse canonical release blob") {
    auto m = parseManifest(kGoodManifest);
    REQUIRE(m.has_value());
    CHECK(m->tag == "v0.31.0");
    CHECK(m->git_sha == "abc1234ef567890abc1234ef567890abc1234ef5");
    CHECK(m->git_branch == "master");
    CHECK(m->build_timestamp_utc == "2026-05-24T19:00:00Z");
    CHECK(m->ge_version == "0.31.0");
    CHECK(m->lane == "release");
    CHECK(m->builder == "marcelo@mbp.local");
}

TEST_CASE("manifest: parse alpha blob") {
    auto m = parseManifest(kAlphaManifest);
    REQUIRE(m.has_value());
    CHECK(m->tag == "alpha-42");
    CHECK(m->lane == "alpha");
    CHECK(m->git_branch == "feature-branch");
}

TEST_CASE("manifest: missing tag returns nullopt") {
    // A manifest without a "tag" field should parse as nullopt.
    constexpr auto bad = R"({
      "git_sha": "abc1234",
      "lane": "alpha"
    })";
    auto m = parseManifest(bad);
    CHECK_FALSE(m.has_value());
}

TEST_CASE("manifest: missing git_sha returns nullopt") {
    constexpr auto bad = R"({
      "tag": "v0.31.0",
      "lane": "release"
    })";
    auto m = parseManifest(bad);
    CHECK_FALSE(m.has_value());
}

TEST_CASE("manifest: empty string returns nullopt") {
    auto m = parseManifest("");
    CHECK_FALSE(m.has_value());
}

TEST_CASE("manifest: extra unknown fields are ignored") {
    constexpr auto extra = R"({
      "tag": "v0.1.0",
      "git_sha": "cafebabe",
      "unknown_field": "ignored",
      "lane": "beta",
      "git_branch": "master",
      "build_timestamp_utc": "2026-01-01T00:00:00Z",
      "ge_version": "0.1.0",
      "builder": "x@y"
    })";
    auto m = parseManifest(extra);
    REQUIRE(m.has_value());
    CHECK(m->tag == "v0.1.0");
    CHECK(m->lane == "beta");
}

TEST_CASE("manifest: value with escaped quote in string (robustness)") {
    // builder contains a backslash-escaped quote — shouldn't crash.
    constexpr auto weird = R"({
      "tag": "v0.1.0",
      "git_sha": "abc123",
      "builder": "user\\\"weird@host",
      "lane": "alpha",
      "git_branch": "HEAD",
      "build_timestamp_utc": "2026-01-01T00:00:00Z",
      "ge_version": "0.1.0"
    })";
    auto m = parseManifest(weird);
    // We may or may not parse the weird builder correctly — the key check is
    // that we don't crash and the required fields (tag, git_sha) still work.
    REQUIRE(m.has_value());
    CHECK(m->tag == "v0.1.0");
}
