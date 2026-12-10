// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T65.8 / 🎯T211 — what a Play Billing purchase update means to the buy
// callback. IapBridge.java forwards the raw response code and purchase state;
// iap_android.cpp feeds classify()'s outcome to AndroidStore::onPurchaseUpdate.

#include <doctest.h>

#include "iap_play_billing.h"

namespace pb = ge::iap::detail::playbilling;

TEST_CASE("T65.8: USER_CANCELED fails the buy as userCancelled") {
    auto o = pb::classify(pb::kUserCanceled, pb::kUnspecifiedState, "User pressed back");
    CHECK_FALSE(o.ok);
    CHECK(o.error == "userCancelled");
}

TEST_CASE("T211: a PENDING purchase fails the buy as pending and is never a grant") {
    auto o = pb::classify(pb::kOk, pb::kPending);
    CHECK_FALSE(o.ok);
    CHECK(o.error == "pending");
}

TEST_CASE("OK + PURCHASED is the only success") {
    CHECK(pb::classify(pb::kOk, pb::kPurchased).ok);
    CHECK_FALSE(pb::classify(pb::kOk, pb::kUnspecifiedState).ok);
    CHECK_FALSE(pb::classify(pb::kOk, 99).ok);
}

TEST_CASE("T65.8: every terminal non-success response code fails with a reason") {
    const int codes[] = {
        pb::kServiceTimeout,   pb::kFeatureNotSupported, pb::kServiceDisconnected,
        pb::kUserCanceled,     pb::kServiceUnavailable,  pb::kBillingUnavailable,
        pb::kItemUnavailable,  pb::kDeveloperError,      pb::kError,
        pb::kItemAlreadyOwned, pb::kItemNotOwned,        pb::kNetworkError,
        42,  // a code a newer Play Billing adds
    };
    for (int code : codes) {
        CAPTURE(code);
        // Even if a (buggy) caller reports PURCHASED with a failed code, no grant.
        auto o = pb::classify(code, pb::kPurchased);
        CHECK_FALSE(o.ok);
        CHECK_FALSE(o.error.empty());
    }
}

TEST_CASE("failure reasons carry the debug message when there is one") {
    CHECK(pb::classify(pb::kItemUnavailable, 0, "not in Play Console").error
          == "itemUnavailable: not in Play Console");
    CHECK(pb::classify(pb::kItemAlreadyOwned, 0).error == "alreadyOwned");
    CHECK(pb::classify(pb::kNetworkError, 0).error == "serviceUnavailable");
    CHECK(pb::classify(42, 0).error == "billingError 42");
}
