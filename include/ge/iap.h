// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Cross-platform in-app purchases. The consumer game registers a
// product catalogue, queries owned() for current entitlements, and
// initiates purchases through buy() with a callback. The same code
// compiles and runs on macOS (StubStore), iOS (StoreKit 2), and
// Android (Play Billing) without #ifdef.
//
// Backend selection happens once at init from the GE_IAP_MODE env var:
//   stub      — pure C++ in-memory, no platform calls. CI default.
//   local     — .storekit (iOS) / android.test.* (Android). Dev iteration.
//   platform  — real StoreKit / Play Billing. Release default on mobile.
// On platforms where the requested backend isn't implemented, the
// dispatcher falls back to stub and logs a warning.
//
// A mobile Release build (iOS / Android with NDEBUG) is a store build: it
// always uses the platform store, and GE_IAP_MODE and the test stores are
// compiled out of it entirely (store review tools flag the switch's name).
//
// A stream-server build (GE_SERVER_BUILD, 🎯T219.4) ignores GE_IAP_MODE and
// always uses the glass store: buy / restore go to the session's player,
// which shows a simulated purchase sheet; nothing is granted on the server
// without the player's answer, and a player that cannot confirm makes buy
// fail. See src/iap_glass.h.
//
// Product IDs are local — the consumer writes "pro", and ge prepends
// the bundle ID to form the platform SKU "com.squz.tiltbuggy.pro".
// The same string registered in App Store Connect and Play Console
// is what appears in the game's source — no separate mapping table.
//
// Threat model: the platform frameworks return signature-verified
// transactions (StoreKit 2 JWS, Play Billing signed receipts). ge
// writes only verified entitlements to the cache. Server-side
// validation is not provided and is genuinely not needed for paid
// non-consumable unlocks against the casual game audience — the
// JWS floor handles replay, account-binding, and bundle-ID-binding.
// Add server-side validation when shipping subscriptions or
// high-value-currency consumables.

#pragma once

#include <ge/UserGesture.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace ge::iap {

enum class Type {
    NonConsumable,            // One-shot unlock (remove ads, pro upgrade)
    Consumable,               // Re-buyable (currency packs, hint bundles)
    AutoRenewingSubscription, // Monthly/yearly. Server validation recommended.
};

// Optional per-platform SKU override for legacy / migration cases.
// When a field is non-empty, that string is sent to the platform store
// verbatim instead of the auto-prefixed `<bundle-id>.<local-id>`. Leave
// either field empty to keep auto-prefix behaviour on that platform
// (mixed mode — e.g. legacy SKUs on iOS, greenfield on Android).
struct SkuMapping {
    std::string apple;       // App Store Connect product ID; e.g. "com.legacy.app.pro"
    std::string android;     // Play Console product ID; e.g. "legacy_pro"
};

struct Product {
    std::string                 id;                          // Local ID, e.g. "pro"
    Type                        type = Type::NonConsumable;
    std::optional<SkuMapping>   sku;                         // Optional override (🎯T67)
    // Simulated listing (🎯T219.4): what StubStore's products() reports and
    // what a stream glass shows on its simulated purchase sheet. Empty means
    // the id and "$0.99". Platform stores ignore these and use the store's
    // own localised metadata.
    std::string                 title;
    std::string                 price;
    // Local IDs of non-consumables that also unlock this product. Declare
    // all direct alternatives, including legacy restore-only bundles, in
    // the catalogue. No transitive expansion or synthetic receipts.
    std::vector<std::string>    coveredBy;
};

struct LocalisedProduct {
    std::string id;
    std::string title;
    std::string description;
    std::string price;        // Pre-formatted with currency, e.g. "$2.99"
    std::string currency;     // ISO 4217, e.g. "USD"
};

// Identifies one buy() or restore() call. Every Result carries the id of the
// call it answers, so a consumer tracking several requests (or a busy state)
// can tell a late answer to an earlier call from the answer to the current
// one. Never 0 for a real call.
using Operation = std::uint64_t;

struct Result {
    bool        ok       = false;
    std::string id;
    std::string error;        // Stable platform-store code when !ok. Never display verbatim.
    Operation   op       = 0; // The buy()/restore() this answers
    // A non-consumable was already held or the store reported it owned.
    // This distinguishes recovery from a new payment. It is never proof
    // of access: check owned() before showing a confirmation.
    bool        alreadyOwned = false;
};

using BuyCallback     = std::function<void(Result)>;
using RestoreCallback = std::function<void(Result)>;

// Register the catalogue. Call once at startup, before any owned/buy/
// products/restore call. Subsequent calls with the same products are
// a no-op; re-registering an existing ID with a different type aborts
// (assertion failure — catch in development, not at runtime in the field).
void setCatalogue(std::vector<Product> catalogue);

// True iff the product is currently entitled (including coveredBy). An
// installed Dropship client verifies any signed override on each query.
// Otherwise this reads only the store cache. Returns false before
// setCatalogue or for unregistered IDs. Safe to call from render loops.
bool owned(const std::string& id);

// Presentation state for a non-consumable. Cached access stays Owned
// during a check or outage. Only Unowned means the store confirmed
// absence. Unavailable is retryable via restore(). Poll like owned().
// On Apple a complete online walk allows checkout for an uncached item.
// Missing entries never erase cached purchases, after a restore included:
// only a verified refund, revocation or upgrade does. A past expiry date alone
// does not, so on Apple a lapsed subscription stays Owned on a device that
// cached it. Reconnect retries the walk.
// Only call restore() on explicit user request:
// AppStore.sync can prompt for authentication.
enum class Ownership { Checking, Owned, Unowned, Unavailable };
Ownership ownership(const std::string& id);

// Localised product metadata for price labels in UI. Empty before
// setCatalogue has run, or while the platform store hasn't yet
// returned product info (StoreKit / Play Billing populate
// asynchronously). Returns a copy.
std::vector<LocalisedProduct> products();

// Initiate a purchase. cb fires exactly once:
//   ok = true,  id = product ID on success
//   ok = false, error = reason on failure or user cancel
// Common errors, the same on every platform: "userCancelled"; "pending"
// (Ask to Buy, or a slow payment method: the grant arrives later through
// onEntitlementsChanged); "purchaseInProgress" (another buy is open);
// "interrupted" (the purchase sheet closed without an answer — owned() and
// onEntitlementsChanged still report it if it went through).
// Play and StoreKit check non-consumables before checkout. "ownershipUnconfirmed"
// means ownership could not be verified, including after checkout.
// "billingUnavailable", "serviceUnavailable", "timeout", "storeNotReady"
// and "itemUnavailable" report device, connection, deadline, catalogue
// and listing failures. See <ge/iap_feedback.h> for presentation.
// "productNotFetched" means the store has not listed the
// product (yet); no sheet was opened and ge fetches the listing again.
// Result::alreadyOwned distinguishes recovery from a new purchase.
// May fire synchronously (StubStore) or asynchronously (platform stores).
// Callback runs on the game thread. Returns the call's Operation id.
Operation buy(const std::string& id, BuyCallback cb);

// Re-query the platform for previously-purchased non-consumables.
// Apple App Review requires a visible "Restore Purchases" button —
// bind its onFire with UserGesture::bind and pass the gesture here.
// A gesture outside its dispatch fails with "gestureRequired". Otherwise
// cb fires once after the query completes, fails or times out. The cache is updated
// before cb runs. Repeated calls while one is in flight share one store
// query and all get an answer. Returns the call's Operation id.
Operation restore(const UserGesture& gesture, RestoreCallback cb);

// Called on the game thread whenever owned() answers change for any reason:
// a purchase, a purchase approved later (Ask to Buy, a pending payment that
// cleared), a refund or revocation, or a reconcile with the store at launch,
// resume or reconnect. Dropship also reports grant transitions on the game
// thread, including expiry while purchased. Re-read owned() in the listener.
// Replaces any earlier listener. Pass {} to remove it. A purchase whose
// callback was lost (the app was killed mid-purchase) shows up here.
void onEntitlementsChanged(std::function<void()> cb);

// Game-thread invalidation for store UI, including render-on-demand games.
// Re-read ownership() and products() and request a redraw. Fires for
// entitlement changes, price arrivals, and checks starting or finishing
// even when no receipts changed. May fire synchronously or coalesce.
// Independent of onEntitlementsChanged. Pass {} to remove this listener.
void onStoreChanged(std::function<void()> cb);

// Testing surface — for unit tests and the in-engine debug menu (T65.6).
// On StubStore these are authoritative. On platform stores they are
// no-ops with a warning log; the entitlement cache there is owned by
// the real store.
namespace testing {

// Check the active backend before driving a non-charging test checkout.
bool isStub();
// On the stub only, report a pending payment until setOwned simulates approval.
void deferNextPurchase();
void setOwned(const std::string& id, bool owned);
void clearAll();

} // namespace testing

// In-engine debug panel for toggling entitlements without touching a
// real store. Pure state + actions — the game renders the panel using
// its own UI primitives (ge::Sprite + lunasvg recommended) and pumps
// pointer events through onRowTap/onResetAll/onForceRestore. Compile
// out of release builds by guarding instantiation with #ifndef NDEBUG.
struct DebugPanel {
    struct Row {
        std::string id;
        Type        type;
        bool        owned;
    };

    bool visible = false;

    void show()   { visible = true;  }
    void hide()   { visible = false; }
    void toggle() { visible = !visible; }

    // Live snapshot of registered products with current owned state.
    std::vector<Row> rows() const;

    // Flip a product's owned state via testing::setOwned. The next
    // call to rows() reflects the change.
    void onRowTap(const std::string& id);

    // Wipe all entitlements via testing::clearAll.
    void onResetAll();

    // Trigger restore(). Useful for verifying the restore code path
    // on stub before sandbox accounts are wired up.
    void onForceRestore(const UserGesture& gesture, RestoreCallback cb = {});
};

} // namespace ge::iap
