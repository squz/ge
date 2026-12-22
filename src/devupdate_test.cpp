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

#endif  // NDEBUG
