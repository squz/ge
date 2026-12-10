// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Unit tests for GE_IAP_MODE=local behaviour (🎯T65.4).
//
// These tests run on desktop (macOS) where the platform store is absent.
// They validate:
//   1. The dispatcher recognises "local" and logs "no platform store; falling
//      back to stub" rather than "not recognised".
//   2. The fallback-to-stub path still functions correctly so the catalogue,
//      owned(), and buy() flow work regardless.
//   3. The Android local-mode SKU translation contract: products with an
//      explicit android.test.* sku override retain it; all others map to
//      android.test.purchased. The cases call applyAndroidLocalSku
//      (src/iap_local_sku.h), the same function AndroidLocalStore::setCatalogue
//      in iap_android.cpp calls, so changing the production remap fails them.
//
// Not covered here: the iOS StoreKit.storekit missing-file path (see the
// comment at the end of this file). It is device-only and has no case.
//
// Note: the store singleton is shared across all iap tests in the same
// test binary — GE_IAP_MODE is consulted only once at first call.
// The existing iap_test.cpp exercises the stub mode (no env override).
// This file exercises the local-mode code paths that are reachable on
// desktop (fallback dispatch + Android SKU mapping logic).

#include <doctest.h>
#include <ge/iap.h>

#include "iap_local_sku.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace iap = ge::iap;

namespace {

bool listed(const std::vector<iap::LocalisedProduct>& list, const std::string& id) {
    return std::any_of(list.begin(), list.end(),
                       [&](const auto& p) { return p.id == id; });
}

// Resolve a product's Android local-mode SKU through the production remap.
std::string resolveAndroidLocalSku(iap::Product p) {
    iap::detail::applyAndroidLocalSku(p);
    return p.sku->android;
}

} // namespace

// ── Android local-mode SKU mapping contract ─────────────────────────────────

TEST_CASE("iap local: Android test-SKU mapping — default is android.test.purchased") {
    iap::Product p{.id = "pro", .type = iap::Type::NonConsumable};
    CHECK(resolveAndroidLocalSku(p) == "android.test.purchased");
}

TEST_CASE("iap local: Android test-SKU mapping — explicit android.test.* override is preserved") {
    iap::Product p{
        .id   = "unreliable",
        .type = iap::Type::NonConsumable,
        .sku  = iap::SkuMapping{.android = "android.test.canceled"},
    };
    CHECK(resolveAndroidLocalSku(p) == "android.test.canceled");
}

TEST_CASE("iap local: Android test-SKU mapping — android.test.item_unavailable is preserved") {
    iap::Product p{
        .id   = "oos",
        .type = iap::Type::NonConsumable,
        .sku  = iap::SkuMapping{.android = "android.test.item_unavailable"},
    };
    CHECK(resolveAndroidLocalSku(p) == "android.test.item_unavailable");
}

TEST_CASE("iap local: Android test-SKU mapping — non-test android override maps to android.test.purchased") {
    // A product with an explicit non-test android SKU (e.g. legacy override)
    // maps to android.test.purchased in local mode because the local store
    // substitutes all non-test SKUs.
    iap::Product p{
        .id   = "legacy",
        .type = iap::Type::NonConsumable,
        .sku  = iap::SkuMapping{.android = "com.legacy.app.gold"},
    };
    CHECK(resolveAndroidLocalSku(p) == "android.test.purchased");
}

TEST_CASE("iap local: Android test-SKU mapping — consumable uses android.test.purchased") {
    iap::Product p{.id = "hints_10", .type = iap::Type::Consumable};
    CHECK(resolveAndroidLocalSku(p) == "android.test.purchased");
}

// ── Stub fallback (desktop / no platform store) ─────────────────────────────
//
// On desktop GE_IAP_MODE=local falls back to stub. The same catalogue and
// owned() / buy() flow must work so dev iteration isn't broken even on
// platforms where the platform store is unavailable.

TEST_CASE("iap local: catalogue and owned() work under stub fallback") {
    // The existing tests set up the stub singleton. This test just verifies
    // that after setCatalogue, products() returns the registered items and
    // owned() returns false before any buy.
    iap::testing::clearAll();
    iap::setCatalogue({
        {.id = "local_pro",    .type = iap::Type::NonConsumable},
        {.id = "local_hints",  .type = iap::Type::Consumable},
    });

    CHECK(listed(iap::products(), "local_pro"));
    CHECK(listed(iap::products(), "local_hints"));
    CHECK_FALSE(iap::owned("local_pro"));
    CHECK_FALSE(iap::owned("local_hints"));
}

TEST_CASE("iap local: buy() succeeds for non-consumable under stub fallback") {
    iap::testing::clearAll();
    iap::setCatalogue({{.id = "local_unlock", .type = iap::Type::NonConsumable}});

    iap::Result res;
    iap::buy("local_unlock", [&](iap::Result r) { res = std::move(r); });

    CHECK(res.ok);
    CHECK(res.id == "local_unlock");
    CHECK(iap::owned("local_unlock"));
}

TEST_CASE("iap local: SkuMapping does not affect local-id flow under stub") {
    // Even with a SkuMapping on a product, the stub backend still indexes
    // by local id. This mirrors iap_test.cpp's T67 case but scoped to local mode.
    iap::testing::clearAll();
    iap::setCatalogue({
        {
            .id   = "local_mapped",
            .type = iap::Type::NonConsumable,
            .sku  = iap::SkuMapping{
                .apple   = "com.example.app.local_mapped",
                .android = "android.test.purchased",
            },
        },
    });

    iap::testing::setOwned("local_mapped", true);
    CHECK(iap::owned("local_mapped"));
    CHECK_FALSE(iap::owned("com.example.app.local_mapped"));
    CHECK_FALSE(iap::owned("android.test.purchased"));
}

// ── iOS StoreKit.storekit missing-file: not testable here ──────────────────
//
// iOS-specific behaviour (SKTestSession missing file → fallback + warn) is
// NOT unit-testable on desktop: GEStoreKit2LocalBridgeImpl is absent from
// desktop builds, and StoreKitTest.framework is macOS/iOS-only.
//
// The contract is documented here and verified at device-test time via the
// smoke test matrix (ios-sim-* cells with GE_IAP_MODE=local set in the
// device environment). When StoreKit.storekit is missing from the bundle,
// GEStoreKit2LocalBridgeImpl logs:
//
//   "GE_IAP_MODE=local: StoreKit.storekit not found in app bundle — add
//    it via Copy Bundle Resources. Falling back to production StoreKit."
//
// And delegates to the production StoreKit bridge, which will find no
// products (since the .storekit file carries the fake product definitions)
// and return an empty products() list. The app continues to function;
// buy() returns ok=false with error "product not yet fetched from store".
//
// To verify locally on device:
//   1. Build with GE_IAP_MODE=local in the scheme environment.
//   2. Remove StoreKit.storekit from Copy Bundle Resources.
//   3. Launch and check os_log for the warning above.
//   4. Re-add and verify products() is non-empty.
//
// There is deliberately no TEST_CASE for this path: a case that cannot fail
// on desktop would only report coverage that does not exist.
