// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T65.8 / 🎯T211 — what a Play Billing purchase update means to the buy
// callback. IapBridge.java forwards the raw response code and purchase state;
// iap_android.cpp feeds classify()'s outcome to AndroidStore::onPurchaseUpdate.

#include <doctest.h>

#include "iap_play_billing.h"

namespace pb = ge::iap::detail::playbilling;
using ge::iap::detail::PurchaseOutcome;

namespace {
bool grants(const ge::iap::detail::PurchaseReport& r) { return r.outcome == PurchaseOutcome::Purchased; }
} // namespace

TEST_CASE("T65.8: USER_CANCELED fails the buy as userCancelled") {
    auto o = pb::classify(pb::kUserCanceled, pb::kUnspecifiedState, "User pressed back");
    CHECK_FALSE(grants(o));
    CHECK(o.error == "userCancelled");
}

TEST_CASE("T211: a PENDING purchase fails the buy as pending and is never a grant") {
    auto o = pb::classify(pb::kOk, pb::kPending);
    CHECK_FALSE(grants(o));
    CHECK(o.error == "pending");
}

TEST_CASE("OK + PURCHASED is the only success") {
    CHECK(grants(pb::classify(pb::kOk, pb::kPurchased)));
    CHECK_FALSE(grants(pb::classify(pb::kOk, pb::kUnspecifiedState)));
    CHECK_FALSE(grants(pb::classify(pb::kOk, 99)));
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
        CHECK_FALSE(grants(o));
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

TEST_CASE("T241: ITEM_ALREADY_OWNED is reported for reconciling, not as a terminal failure") {
    auto o = pb::classify(pb::kItemAlreadyOwned, pb::kUnspecifiedState, "Item already owned");
    CHECK(o.outcome == PurchaseOutcome::AlreadyOwned);
}

TEST_CASE("T241: a failed acknowledgement retries with capped backoff until Play confirms") {
    pb::AckTracker acks;
    CHECK(acks.begin("tok"));
    CHECK_FALSE(acks.begin("tok"));                     // already in flight: no duplicate send
    CHECK(acks.result("tok", pb::kServiceUnavailable) == 1'000);
    CHECK(acks.result("tok", pb::kNetworkError) == 2'000);
    CHECK(acks.result("tok", pb::kError) == 4'000);
    for (int i = 0; i < 10; ++i) acks.result("tok", pb::kError);
    CHECK(acks.result("tok", pb::kError) == pb::AckTracker::kMaxRetryMs);
    CHECK(acks.pending() == 1);                         // tracked work, never dropped
    CHECK(acks.result("tok", pb::kOk) == -1);           // confirmed
    CHECK(acks.pending() == 0);
    CHECK(acks.begin("tok"));                           // a later reconcile may offer it again
}

TEST_CASE("T241: an acknowledgement for a refunded purchase stops retrying") {
    pb::AckTracker acks;
    acks.begin("tok");
    CHECK(acks.result("tok", pb::kItemNotOwned) == -1);
    CHECK(acks.pending() == 0);
    CHECK(acks.result("unknown", pb::kError) == -1);    // a stray answer changes nothing
}
