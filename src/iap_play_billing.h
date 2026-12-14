// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Play Billing result classification (🎯T65.8, 🎯T211). Engine-private and
// platform-agnostic so desktop unit tests can pin it; the Java side
// (android-shared/src/main/java/ge/IapBridge.java) forwards the raw
// BillingResponseCode / Purchase.PurchaseState ints through JNI and this
// decides what the buy callback sees.
//
// The numeric values are Play Billing's public, stable constants
// (BillingClient.BillingResponseCode, Purchase.PurchaseState).

#pragma once

#include "iap_ledger.h"

#include <string>
#include <unordered_map>

namespace ge::iap::detail::playbilling {

using detail::PurchaseOutcome;
using detail::PurchaseReport;

enum ResponseCode : int {
    kServiceTimeout      = -3,
    kFeatureNotSupported = -2,
    kServiceDisconnected = -1,
    kOk                  = 0,
    kUserCanceled        = 1,
    kServiceUnavailable  = 2,
    kBillingUnavailable  = 3,
    kItemUnavailable     = 4,
    kDeveloperError      = 5,
    kError               = 6,
    kItemAlreadyOwned    = 7,
    kItemNotOwned        = 8,
    kNetworkError        = 12,
};

enum PurchaseState : int {
    kUnspecifiedState = 0,
    kPurchased        = 1,
    kPending          = 2,
};

// What a purchase update means to ge::iap::buy's callback.
//   * Only OK + PURCHASED completes the buy.
//   * USER_CANCELED reads "userCancelled" and PENDING reads "pending", the
//     same strings the StoreKit 2 path reports, so consumers branch once.
//   * ITEM_ALREADY_OWNED is not a failure to show: the ledger reconciles and
//     answers the buy by ownership (bought on another device, or before a
//     reinstall).
//   * Every other response code is a terminal failure, never a silent drop.
//   * OK with a non-purchased state is pending or unspecified, never a grant.
inline PurchaseReport classify(int responseCode, int purchaseState,
                               const std::string& debugMessage = {}) {
    auto failure = [&](std::string what) {
        if (!debugMessage.empty()) what += ": " + debugMessage;
        return PurchaseReport{PurchaseOutcome::Failed, std::move(what)};
    };
    switch (responseCode) {
    case kOk:
        if (purchaseState == kPurchased) return {PurchaseOutcome::Purchased, {}};
        if (purchaseState == kPending)   return {PurchaseOutcome::Pending, "pending"};
        return failure("unspecified purchase state");
    case kUserCanceled:        return {PurchaseOutcome::Cancelled, "userCancelled"};
    case kItemAlreadyOwned:    return {PurchaseOutcome::AlreadyOwned, "alreadyOwned"};
    case kItemUnavailable:     return failure("itemUnavailable");
    case kBillingUnavailable:  return failure("billingUnavailable");
    case kServiceUnavailable:
    case kServiceDisconnected:
    case kServiceTimeout:
    case kNetworkError:        return failure("serviceUnavailable");
    case kFeatureNotSupported: return failure("featureNotSupported");
    case kDeveloperError:      return failure("developerError");
    default:                   return failure("billingError " + std::to_string(responseCode));
    }
}

// Acknowledgement bookkeeping (🎯T241). Play refunds a purchase that is not
// acknowledged within three days, so a failed acknowledgement is retried with
// backoff until Play confirms it, and every reconcile (launch, resume,
// reconnect) offers unacknowledged purchases again. Java does the calls and
// the timers; this decides. Not thread-safe; the store's mutex guards it.
class AckTracker {
public:
    static constexpr long long kFirstRetryMs = 1'000;
    static constexpr long long kMaxRetryMs   = 60'000;

    // A PURCHASED, unacknowledged purchase was seen. True: send the
    // acknowledgement now. False: one is already in flight or scheduled.
    bool begin(const std::string& token) {
        return attempts_.try_emplace(token, 0).second;
    }

    // An acknowledgement answered. Returns -1 when done (acknowledged, or the
    // purchase is gone), else the delay before the retry.
    long long result(const std::string& token, int responseCode) {
        auto it = attempts_.find(token);
        if (it == attempts_.end()) return -1;
        if (responseCode == kOk || responseCode == kItemNotOwned) {
            attempts_.erase(it);
            return -1;
        }
        const int n = ++it->second;
        long long delay = kFirstRetryMs;
        for (int i = 1; i < n && delay < kMaxRetryMs; ++i) delay *= 2;
        return delay < kMaxRetryMs ? delay : kMaxRetryMs;
    }

    std::size_t pending() const { return attempts_.size(); }

private:
    std::unordered_map<std::string, int> attempts_;   // token -> failed attempts
};

// ── How far to believe a purchases query (🎯T243, 🎯T245) ───────────────────
//
// A purchases query is authoritative only if Play had loaded the app's
// products on the very connection the query was sent on: right after an
// install, or after Play restarts, it answers OK with an empty list though the
// account owns the product. IapBridge numbers its connections (epochs, see
// PlayConnection.java) and reports, with every answer, the epoch the query was
// sent on and the epoch whose product details made it authoritative (0 when
// none). The answer is believed in full only when the two match each other
// and the newest epoch Java has reported ready. There is no boolean to pass
// instead: a caller cannot claim authority without naming the connection.
//
// Otherwise a purchase the answer lists is real but one it leaves out may only
// be missing, so the answer may add entitlements and not remove them.
//
// Bound the grace period to three days of repeated connected, successful
// but unconfirmed answers. Time offline before the first miss does not count.
// Expiring cached access is not positive evidence of a refund: Restore still
// says it could not check. Only a confirmed catalogue resets this window.
inline constexpr long long kUnverifiedGraceS = 72LL * 60 * 60;

struct QueryBasis {
    long long sentEpoch      = 0;   // the connection the query was sent on
    long long catalogueEpoch = 0;   // the connection that returned the app's product details; 0: none
    long long currentEpoch   = 0;   // the newest connection Java reported ready

    bool catalogueConfirmed() const {
        return sentEpoch != 0 && catalogueEpoch == sentEpoch && sentEpoch == currentEpoch;
    }
};

// `incomplete`: the answer held a purchase in an unknown state (the ledger's
// queryIncomplete), which also stops it from pruning.
inline QueryTrust trustForAnswer(const QueryBasis& basis, bool incomplete, long long nowS,
                                 long long& unverifiedSince) {
    if (basis.catalogueConfirmed() && !incomplete) {
        unverifiedSince = 0;
        return QueryTrust::Full;
    }
    if (unverifiedSince <= 0 || unverifiedSince > nowS) unverifiedSince = nowS;
    return nowS - unverifiedSince >= kUnverifiedGraceS ? QueryTrust::Expired : QueryTrust::AddOnly;
}

} // namespace ge::iap::detail::playbilling
