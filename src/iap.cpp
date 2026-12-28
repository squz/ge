// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// ge::iap floor: backend dispatcher + StubStore implementation +
// DebugPanel. Platform backends in iap_apple.mm and iap_android.cpp
// implement Store and provide makePlatformStore(); the dispatcher
// picks one at process startup based on GE_IAP_MODE.

#include "iap_internal.h"
#include "GestureDispatch.h"
#if defined(GE_SERVER_BUILD)
#include "iap_glass.h"
#endif

#include <spdlog/spdlog.h>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdlib>

// A replacement dispatcher cannot link alongside the real store. The
// standalone store test supplies its own definition instead (test/StandaloneGesture.h).
void ge::dispatchUserGesture(const SDL_Event& e, const std::function<void(const SDL_Event&)>& handler) {
    const UserGesture scope(detail::GestureDispatch::isPointerAction(e));
    handler(e);
}

void ge::UserGesture::logRejected() {
    SPDLOG_WARN("UserGesture: rejected bound action outside a live pointer gesture");
}

namespace ge::iap {

namespace detail {

// In-memory backend. CI default, debug-menu backing store, unit-test
// substrate. Threadsafe under a coarse mutex — IAP is not a hot path.
struct StubStore : Store {
    mutable std::mutex                              mu;
    std::unordered_map<std::string, Product>        catalogue;
    std::unordered_set<std::string>                 entitled;

    bool deferNext = false;
    bool isStub() const override { return true; }
    void deferNextPurchase() override {
        std::lock_guard lock(mu);
        deferNext = true;
    }

    void setCatalogue(std::vector<Product> next) override {
        bool added = false;
        {
            std::lock_guard lock(mu);
            for (const auto& p : next) {
                auto [it, inserted] = catalogue.try_emplace(p.id, p);
                assert(inserted || it->second.type == p.type);
                added |= inserted;
            }
        }
        if (added) notifyStoreChanged();
    }

    Ownership ownership(const std::string& id) const override {
        std::lock_guard lock(mu);
        return simulatedOwnership(catalogue, entitled, id);
    }

    bool owned(const std::string& id) const override {
        return ownership(id) == Ownership::Owned;
    }

    std::vector<LocalisedProduct> products() const override {
        std::lock_guard lock(mu);
        std::vector<LocalisedProduct> out;
        out.reserve(catalogue.size());
        // Synthetic prices so dev UI can render. Real prices come
        // from the platform store when GE_IAP_MODE=platform.
        for (const auto& [id, p] : catalogue) {
            out.push_back({
                .id          = id,
                .title       = p.title.empty() ? id : p.title,
                .description = "(stub) " + id,
                .price       = p.price.empty() ? "$0.99" : p.price,
                .currency    = "USD",
            });
        }
        return out;
    }

    void buy(Operation, const std::string& id, BuyCallback cb) override {
        Result r;
        bool changed = false;
        {
            std::lock_guard lock(mu);
            if (catalogue.find(id) == catalogue.end()) {
                r = {.ok = false, .id = id, .error = "unknownProduct"};
            } else {
                const Product& p = catalogue.at(id);
                const auto status = simulatedOwnership(catalogue, entitled, id);
                if (status == Ownership::Unavailable) {
                    r.error = "ownershipUnconfirmed";
                } else if (p.type == Type::NonConsumable && status == Ownership::Owned) {
                    r.alreadyOwned = true;
                } else if (deferNext) {
                    deferNext = false;
                    r.error = "pending";
                } else if (p.type != Type::Consumable) {
                    changed = entitled.insert(id).second;
                }
                r.ok = r.error.empty();
                r.id = id;
            }
        }
        if (cb) cb(std::move(r));
        if (changed) notifyEntitlementsChanged();
    }

    void restore(Operation, RestoreCallback cb) override {
        if (cb) cb({.ok = true, .id = {}, .error = {}});
    }

    void testingSetOwned(const std::string& id, bool yes) override {
        bool changed;
        {
            std::lock_guard lock(mu);
            changed = yes ? entitled.insert(id).second : entitled.erase(id) > 0;
        }
        if (changed) notifyEntitlementsChanged();
    }

    void testingClearAll() override {
        bool changed;
        {
            std::lock_guard lock(mu);
            changed = !entitled.empty();
            entitled.clear();
            deferNext = false;
        }
        if (changed) notifyEntitlementsChanged();
    }
};

namespace {
std::mutex            g_listenerMu;
std::function<void()> g_listener;
std::function<void()> g_storeListener;
std::atomic<OwnershipOverride> g_override{nullptr};
std::mutex g_catalogueMu;
std::vector<std::pair<std::string, std::string>> g_catalogue;
} // namespace

void setOwnershipOverride(OwnershipOverride fn) { g_override.store(fn); }

std::vector<std::pair<std::string, std::string>> catalogueForOverrides() {
    std::lock_guard lock(g_catalogueMu);
    return g_catalogue;
}

void notifyEntitlementsChanged() {
    std::function<void()> cb;
    {
        std::lock_guard lock(g_listenerMu);
        cb = g_listener;
    }
    if (cb) cb();
    notifyStoreChanged();
}

void notifyStoreChanged() {
    std::function<void()> cb;
    {
        std::lock_guard lock(g_listenerMu);
        cb = g_storeListener;
    }
    if (cb) cb();
}

#if !defined(__APPLE__) && !defined(__ANDROID__)
// Desktop / fallback default: no platform store. iap_apple.mm and
// iap_android.cpp override this on their platforms.
std::unique_ptr<Store> makePlatformStore() { return nullptr; }
#endif

#if !defined(__APPLE__)
// 🎯T74: only iOS has a meaningful storekit-bundled check.
bool storekitConfigBundled() { return false; }
#endif

} // namespace detail

namespace {

using detail::Store;
using detail::StubStore;

// Single backend instance, lazily constructed on first access.
// std::once_flag guarantees the env-var probe + selection happens
// exactly once even under concurrent first-touch from multiple threads.
Store& store() {
    static std::unique_ptr<Store> instance;
    static std::once_flag         init;
    std::call_once(init, [] {
#if defined(GE_SERVER_BUILD)
        // 🎯T219.4 A stream server is not the player's device: purchases are
        // confirmed on the glass, never granted here. No mode override.
        if (const char* m = std::getenv("GE_IAP_MODE"); m && *m && std::string(m) != "glass") {
            SPDLOG_WARN("ge::iap: GE_IAP_MODE={} ignored in a server build — "
                        "purchases go to the stream player (glass store)", m);
        }
        SPDLOG_INFO("ge::iap: mode resolved to 'glass' (server build)");
        instance = detail::makeGlassStore();
        return;
#endif
#if defined(GE_IAP_STORE_BUILD)
        // Store build (iap_internal.h): the real store, no switch to read.
        instance = detail::makePlatformStore();
        if (!instance) {
            SPDLOG_ERROR("ge::iap: store build has no platform store; purchases are unavailable");
            instance = std::make_unique<StubStore>();
        }
        return;
#else
        const char* envMode = std::getenv("GE_IAP_MODE");
        std::string mode    = envMode ? envMode : "";
        // Default mode: platform on mobile, stub on desktop. macOS is
        // desktop here — only iOS / iPadOS / tvOS / watchOS qualify
        // as "mobile" for the auto-platform default.
        if (mode.empty()) {
#if defined(__ANDROID__)
            mode = "platform";
#elif defined(__APPLE__) && (TARGET_OS_IPHONE || TARGET_OS_TV || TARGET_OS_WATCH)
            // 🎯T74: prefer local mode when a StoreKit.storekit is bundled
            // with the iOS app — lets devs test the real StoreKit code path
            // on devices without a cached sandbox Apple account. Production
            // builds (which can't ship .storekit through App Store Connect)
            // fall through to "platform" automatically.
            // 🎯T74: treat the presence of a bundled StoreKit.storekit as
            // "this is a dev/test build" and route to stub. The intended
            // long-term behaviour is to route those to "local" mode
            // (SKTestSession-backed real StoreKit calls) — but SKTestSession
            // doesn't reliably intercept from a non-XCTest app process today,
            // so the inner production bridge still triggers a sandbox sign-in
            // modal at launch on devices without a cached sandbox Apple
            // account. Stub mode skips StoreKit entirely → no modal, no IAP
            // (BUY-PRO button visible, tapping it no-ops). Production builds
            // (which can't ship .storekit through App Store Connect) fall
            // through to "platform" automatically.
            const bool sk = detail::storekitConfigBundled();
            mode = sk ? "stub" : "platform";
            SPDLOG_INFO("ge::iap: T74 auto-mode iOS storekitConfigBundled={} mode={}", sk, mode);
#else
            mode = "stub";
#endif
            // Propagate the auto-picked mode to platform impls that re-read
            // the env var on construction (iap_apple.mm checks getenv to
            // choose between GEStoreKit2BridgeImpl and the Local variant).
            // overwrite=1 because the env var is unset when launched outside
            // Xcode (e.g., via spyder deploy); only Xcode-scheme launches set
            // it explicitly, and even then they win because they preempt this
            // default-only branch via the envMode check above.
            ::setenv("GE_IAP_MODE", mode.c_str(), 1);
        }
        SPDLOG_INFO("ge::iap: mode resolved to '{}'", mode);

        if (mode == "stub") {
            instance = std::make_unique<StubStore>();
        } else if (mode == "platform") {
            instance = detail::makePlatformStore();
            if (!instance) {
                SPDLOG_WARN("GE_IAP_MODE=platform but no platform store available; falling back to stub");
                instance = std::make_unique<StubStore>();
            }
        } else if (mode == "local") {
            // local mode (🎯T65.4): iOS reads from StoreKit.storekit via
            // SKTestSession (GEStoreKit2LocalBridgeImpl); Android routes
            // buy() through android.test.* reserved SKUs. On desktop there
            // is no platform store, so local falls through to stub.
            instance = detail::makePlatformStore();
            if (!instance) {
                SPDLOG_WARN("GE_IAP_MODE=local but no platform store available on this platform; falling back to stub");
                instance = std::make_unique<StubStore>();
            }
        } else {
            SPDLOG_WARN("GE_IAP_MODE={} not recognised; falling back to stub", mode);
            instance = std::make_unique<StubStore>();
        }
#endif
    });
    return *instance;
}

} // namespace

void setCatalogue(std::vector<Product> c) {
    // Local IDs are available before either store returns its listings.
    {
        std::lock_guard lock(detail::g_catalogueMu);
        for (const auto& product : c) {
            auto& catalogue = detail::g_catalogue;
            auto matches = [&](const auto& entry) { return entry.first == product.id; };
            if (std::none_of(catalogue.begin(), catalogue.end(), matches))
                catalogue.emplace_back(product.id, product.title);
        }
    }
    store().setCatalogue(std::move(c));
}

bool owned(const std::string& id) {
    if (auto override = detail::g_override.load()) {
        if (auto answer = override(id)) return *answer;
    }
    return store().owned(id);
}

Ownership ownership(const std::string& id) {
    if (auto override = detail::g_override.load()) {
        if (auto answer = override(id)) return *answer ? Ownership::Owned : Ownership::Unowned;
    }
    return store().ownership(id);
}

std::vector<LocalisedProduct> products()                      { return store().products(); }
namespace {

std::atomic<Operation> g_nextOperation{1};

// Stamp every answer with the call it answers, whichever store produced it.
std::function<void(Result)> stamped(Operation op, std::function<void(Result)> cb) {
    if (!cb) return {};
    return [op, cb = std::move(cb)](Result r) {
        r.op = op;
        cb(std::move(r));
    };
}

} // namespace

Operation buy(const std::string& id, BuyCallback cb) {
    const Operation op = g_nextOperation++;
    store().buy(op, id, stamped(op, std::move(cb)));
    return op;
}

Operation restore(const UserGesture& gesture, RestoreCallback cb) {
    const Operation op = g_nextOperation++;
    if (!gesture.active()) {
        if (cb) cb({.error = "gestureRequired", .op = op});
        return op;
    }
    store().restore(op, stamped(op, std::move(cb)));
    return op;
}

void onEntitlementsChanged(std::function<void()> cb) {
    std::lock_guard lock(detail::g_listenerMu);
    detail::g_listener = std::move(cb);
}

void onStoreChanged(std::function<void()> cb) {
    std::lock_guard lock(detail::g_listenerMu);
    detail::g_storeListener = std::move(cb);
}

namespace testing {

bool isStub() { return store().isStub(); }
void deferNextPurchase() { store().deferNextPurchase(); }

void setOwned(const std::string& id, bool yes) { store().testingSetOwned(id, yes); }
void clearAll()                                { store().testingClearAll(); }

} // namespace testing

// ── DebugPanel ─────────────────────────────────────────────────────

std::vector<DebugPanel::Row> DebugPanel::rows() const {
    auto list = products();
    std::vector<Row> out;
    out.reserve(list.size());
    for (const auto& p : list) {
        out.push_back({.id = p.id, .type = Type::NonConsumable, .owned = owned(p.id)});
    }
    return out;
}

void DebugPanel::onRowTap(const std::string& id)        { testing::setOwned(id, !owned(id)); }
void DebugPanel::onResetAll()                            { testing::clearAll(); }
void DebugPanel::onForceRestore(const UserGesture& gesture, RestoreCallback cb) {
    restore(gesture, std::move(cb));
}

} // namespace ge::iap
