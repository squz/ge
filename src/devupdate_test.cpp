// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T254 The follower acts only on a well-formed, bounded offer.

#include "devupdate.h"

#include <doctest.h>

#ifndef NDEBUG

TEST_CASE("devupdate: offers are parsed and bounded") {
    const std::string sha(64, 'a');
    ge::devupdate::Offer o;
    CHECK(ge::devupdate::parseOffer({{"sha256", sha}, {"version", 5}, {"size", 100}, {"published", 1}}, &o));
    CHECK(o.sha256 == sha);
    CHECK(o.version == 5);
    CHECK(o.size == 100);

    CHECK_FALSE(ge::devupdate::parseOffer(nullptr, &o));
    CHECK_FALSE(ge::devupdate::parseOffer({{"sha256", "abc"}, {"version", 5}, {"size", 100}}, &o));
    CHECK_FALSE(ge::devupdate::parseOffer({{"sha256", std::string(64, 'G')}, {"version", 5}, {"size", 100}}, &o));
    CHECK_FALSE(ge::devupdate::parseOffer({{"sha256", sha}, {"version", 0}, {"size", 100}}, &o));
    CHECK_FALSE(ge::devupdate::parseOffer({{"sha256", sha}, {"version", 5}, {"size", 0}}, &o));
    CHECK_FALSE(ge::devupdate::parseOffer({{"sha256", sha}, {"version", 5}, {"size", int64_t(1) << 40}}, &o));
    CHECK_FALSE(ge::devupdate::parseOffer({{"sha256", sha}, {"version", "5"}, {"size", 100}}, &o));
}

// A checksum mismatch, a crash in the updater or any answer it was not built
// to give is a retry; only an explicit refusal (a hash-verified APK that is
// not an update of this app) is for good.
TEST_CASE("devupdate: only an explicit refusal is permanent") {
    using ge::devupdate::Verdict;
    CHECK(ge::devupdate::parseHandoff(nullptr).verdict == Verdict::Staged);
    auto r = ge::devupdate::parseHandoff("refused: signed by a different key");
    CHECK(r.verdict == Verdict::Refused);
    CHECK(r.why == "signed by a different key");
    r = ge::devupdate::parseHandoff("retry: checksum mismatch");
    CHECK(r.verdict == Verdict::Retry);
    CHECK(r.why == "checksum mismatch");
    CHECK(ge::devupdate::parseHandoff("").verdict == Verdict::Retry);
    CHECK(ge::devupdate::parseHandoff("refused:no space").verdict == Verdict::Retry);
    CHECK(ge::devupdate::parseHandoff("something else").verdict == Verdict::Retry);
}

#endif  // NDEBUG
