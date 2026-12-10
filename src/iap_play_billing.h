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

#include <string>

namespace ge::iap::detail::playbilling {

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

struct Outcome {
    bool        ok = false;   // true only for a completed purchase: grant + ack
    std::string error;        // Result::error when !ok (Apple's spellings where one exists)
};

// What a purchase update means to ge::iap::buy's callback.
//   * Only OK + PURCHASED completes the buy.
//   * USER_CANCELED reads "userCancelled" and PENDING reads "pending", the
//     same strings the StoreKit 2 path reports, so consumers branch once.
//   * Every other response code is a terminal failure, never a silent drop.
//   * OK with a non-purchased state is pending or unspecified, never a grant.
inline Outcome classify(int responseCode, int purchaseState,
                        const std::string& debugMessage = {}) {
    auto failure = [&](std::string what) {
        if (!debugMessage.empty()) what += ": " + debugMessage;
        return Outcome{false, std::move(what)};
    };
    switch (responseCode) {
    case kOk:
        if (purchaseState == kPurchased) return {true, {}};
        if (purchaseState == kPending)   return {false, "pending"};
        return failure("unspecified purchase state");
    case kUserCanceled:        return {false, "userCancelled"};
    case kItemAlreadyOwned:    return failure("alreadyOwned");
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

} // namespace ge::iap::detail::playbilling
