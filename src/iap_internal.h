// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Engine-private — declarations shared between iap.cpp (dispatcher +
// StubStore) and the platform implementations (iap_apple.mm,
// iap_android.cpp). Not part of the public surface.

#pragma once

#include <ge/iap.h>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

// A store build: a mobile (iOS / Android) Release build, i.e. NDEBUG, that is
// not a stream server. It always talks to the real store, and the test-store
// switch (GE_IAP_MODE, the bundled-.storekit stub rule, the local stores) is
// compiled out — not just unused: store review tools flag the switch's name
// in the binary, and a store binary must not carry a control that swaps the
// real store for a test one.
#if defined(NDEBUG) && !defined(GE_SERVER_BUILD) && \
    (defined(__ANDROID__) || (defined(__APPLE__) && (TARGET_OS_IPHONE || TARGET_OS_TV || TARGET_OS_WATCH)))
#define GE_IAP_STORE_BUILD 1
#endif

#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ge::iap::detail {

// Stub and stream sessions have a complete local inventory. As on the
// platforms, credit only actual receipts and fail closed on missing covers.
inline Ownership simulatedOwnership(const std::unordered_map<std::string, Product>& catalogue,
                                    const std::unordered_set<std::string>& receipts,
                                    const std::string& id) {
    auto it = catalogue.find(id);
    if (it == catalogue.end()) return Ownership::Unavailable;
    if (receipts.contains(id)) return Ownership::Owned;
    bool complete = true;
    if (it->second.type == Type::NonConsumable) {
        for (const auto& cover : it->second.coveredBy) {
            auto sku = catalogue.find(cover);
            if (sku == catalogue.end() || sku->second.type != Type::NonConsumable) complete = false;
            else if (receipts.contains(cover)) return Ownership::Owned;
        }
    }
    return complete ? Ownership::Unowned : Ownership::Unavailable;
}

// Internal backend interface. Platform impls subclass and provide a
// makePlatformStore() factory; the dispatcher in iap.cpp delegates
// public-API calls to whichever Store the env-var selected.
struct Store {
    virtual ~Store() = default;
    virtual void setCatalogue(std::vector<Product>)              = 0;
    virtual bool owned(const std::string& id) const              = 0;
    virtual Ownership ownership(const std::string& id) const     = 0;
    virtual std::vector<LocalisedProduct> products() const       = 0;
    // `op` is the id the dispatcher allocated; results must carry it.
    virtual void buy(Operation op, const std::string& id, BuyCallback) = 0;
    virtual void restore(Operation op, RestoreCallback)          = 0;
    virtual bool isStub() const { return false; }
    virtual void deferNextPurchase() {}
    virtual void testingSetOwned(const std::string& id, bool)    = 0;
    virtual void testingClearAll()                               = 0;
};

// Optional app-linked client. Only owned() consults this callback. The
// backend, including purchase and restore, never sees an override.
using OwnershipOverride = std::optional<bool> (*)(const std::string&);
void setOwnershipOverride(OwnershipOverride);
std::vector<std::pair<std::string, std::string>> catalogueForOverrides();

// Tell the consumer's onEntitlementsChanged listener (iap.cpp). Call on the
// game thread, with no store lock held.
void notifyEntitlementsChanged();
void notifyStoreChanged();

// Per-platform factory. Defined in iap_apple.mm on Apple,
// iap_android.cpp on Android, and src/iap.cpp (weak default) on
// desktop. Returns nullptr when the platform backend isn't available
// at runtime — the dispatcher then falls back to StubStore.
std::unique_ptr<Store> makePlatformStore();

// 🎯T74: true on iOS when StoreKit.storekit is present in the app bundle
// (consumer dropped one in via `make ge/storekit-init` + Xcode resource
// wiring). Lets ge::iap auto-default to "local" mode on dev builds so
// devices without a cached sandbox Apple account don't hit a password
// prompt on every launch. Always false on non-iOS platforms.
bool storekitConfigBundled();

} // namespace ge::iap::detail
