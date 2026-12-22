// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T254 Dev builds update themselves. Engine-internal; development builds
// only (compiled out under NDEBUG with the app channel that drives it).
//
// spyder keeps the latest build published for each package (`make
// ge/android-publish` → `spyder publish-build`) and offers it over the app
// channel the dev build already has open. This follower notices an offer
// newer than the running build, pulls it with build_chunk into a cache file
// (resuming from the file's length after any interruption), and hands the
// complete file to the platform, which verifies it and installs it (Android:
// ge.GeDevUpdate, PackageInstaller). Nothing here trusts the offer: the
// platform checks hash, package, versionCode and signer before installing.
#pragma once

#include <cstdint>
#include <string>

#include <nlohmann/json.hpp>

namespace ge::devupdate {

// The channel's hello completed: ask spyder what it offers. Called on the
// channel's receiver thread; returns at once.
void onChannelLive();

// spyder pushed build_offered (the offer, or null when withdrawn). Receiver
// thread; returns at once.
void onOffer(const nlohmann::json& offer);

// What the follower acts on. Exposed for tests.
struct Offer {
    std::string sha256;
    std::int64_t version = 0;
    std::int64_t size = 0;
};

// Parse and bound an offer; false for anything malformed or absurd.
bool parseOffer(const nlohmann::json& j, Offer* out);

// What the platform made of a complete download.
enum class Verdict {
    Staged,   // verified and staged for install
    Retry,    // nothing wrong with the build is known (bytes did not hash to
              // the offer, storage, Android busy): download again, bounded
    Refused,  // a hash-verified APK that is not an update of this app (other
              // package, version or signer): never again (persisted)
};
struct Handoff {
    Verdict verdict = Verdict::Retry;
    std::string why;
};

// Decode the Android updater's answer: null (staged), "retry: …" or
// "refused: …". Anything else is a retry, so an unknown answer can never
// refuse a build for good. Exposed for tests.
Handoff parseHandoff(const char* answer);

// The platform side. Android: devupdate_android.cpp; elsewhere a stub that
// reports unsupported, so the follower stays idle.
namespace platform {
bool supported();
// versionCode of the running build.
std::int64_t versionCode();
// Private directory the download is cached in, as
// cacheDir()/ge-update-<sha256>.apk.
std::string cacheDir();
// Whether this hash was refused for good, in this run or an earlier one.
bool refusedBefore(const std::string& sha256);
// Verify the complete download of offer and stage it for install. The
// platform names the file itself from the (validated) hash; it is never
// given a path.
Handoff handoff(const Offer& offer);
}  // namespace platform

}  // namespace ge::devupdate
