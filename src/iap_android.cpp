// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Android Play Billing 8 backend for ge::iap (🎯T65.3, 🎯T241).
//
// JNI bridge to android-shared/src/main/java/ge/IapBridge.java. The Java side
// owns BillingClient and does every Play call on the UI thread; this file
// feeds what Play reports into the shared EntitlementLedger (iap_ledger.h)
// and carries out what the ledger decides. Purchase state lives in the ledger
// and in a file, never in callbacks:
//
//   * Owned non-consumables are persisted (iap_entitlement_file.h) and primed
//     in the constructor, before gameplay, so an offline relaunch keeps them.
//   * Launch, resume and reconnect reconcile with one queryPurchases; a
//     successful query prunes refunds, a failed or timed-out one keeps the set.
//   * Every buy and query carries an id through Java and back, so a late
//     answer cannot complete a newer request.
//   * Acknowledgements retry with backoff until Play confirms (AckTracker).
//   * Consumer callbacks and onEntitlementsChanged run on the game thread
//     (SDL_RunOnMainThread); Play's callbacks arrive on the UI thread.
//
// Bundle-ID prefixing: local ID "pro" becomes "com.squz.tiltbuggy.pro"
// against Play Billing, matching the SKU registered in Play Console.

#include "iap_internal.h"
#include "iap_entitlement_file.h"
#include "iap_ledger.h"
#include "iap_play_billing.h"
#include "iap_local_sku.h"

#if defined(__ANDROID__)

#include <spdlog/spdlog.h>

#include <SDL3/SDL_init.h>
#include <SDL3/SDL_system.h>

#include <jni.h>

#include <cerrno>
#include <cstdio>
#include <ctime>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace ge::iap::detail {

namespace {

JavaVM* g_jvm = nullptr;
jobject g_activity = nullptr;   // global ref, set by app at startup

constexpr const char* kEntitlementFileName = "ge_iap_entitlements";
constexpr const char* kUnverifiedFileName    = "ge_iap_unverified";

// JNIEnv attach helper — callers may be on a thread the JVM does not know.
struct ScopedEnv {
    JNIEnv* env  = nullptr;
    bool    detach = false;

    ScopedEnv() {
        if (!g_jvm) return;
        int s = g_jvm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
        if (s == JNI_EDETACHED) {
            if (g_jvm->AttachCurrentThread(&env, nullptr) == JNI_OK) detach = true;
        }
    }
    ~ScopedEnv() {
        if (detach && g_jvm) g_jvm->DetachCurrentThread();
    }
};

std::string jstr(JNIEnv* env, jstring s) {
    if (!s) return {};
    const char* c = env->GetStringUTFChars(s, nullptr);
    std::string out = c ? c : "";
    env->ReleaseStringUTFChars(s, c);
    return out;
}

std::string packageName(JNIEnv* env) {
    if (!g_activity) return {};
    jclass cls = env->GetObjectClass(g_activity);
    jmethodID m = env->GetMethodID(cls, "getPackageName", "()Ljava/lang/String;");
    jstring pkg = static_cast<jstring>(env->CallObjectMethod(g_activity, m));
    std::string base = jstr(env, pkg);
    env->DeleteLocalRef(pkg);
    env->DeleteLocalRef(cls);
    return base;
}

// Context.getNoBackupFilesDir(): the entitlement cache must not come back from
// a device backup or a transfer to another phone, where it would grant until
// the first trusted store answer (🎯T243). Empty if it cannot be read.
std::string noBackupDir(JNIEnv* env) {
    if (!g_activity) return {};
    jclass cls = env->GetObjectClass(g_activity);
    jmethodID m = env->GetMethodID(cls, "getNoBackupFilesDir", "()Ljava/io/File;");
    jobject file = m ? env->CallObjectMethod(g_activity, m) : nullptr;
    std::string out;
    if (file && !env->ExceptionCheck()) {
        jclass fcls = env->GetObjectClass(file);
        jmethodID abs = env->GetMethodID(fcls, "getAbsolutePath", "()Ljava/lang/String;");
        jstring path = static_cast<jstring>(env->CallObjectMethod(file, abs));
        if (path && !env->ExceptionCheck()) out = jstr(env, path);
        env->DeleteLocalRef(path);
        env->DeleteLocalRef(fcls);
    }
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (file) env->DeleteLocalRef(file);
    env->DeleteLocalRef(cls);
    return out;
}

// Run fn on the game thread (SDL's main thread on Android is the SDL thread).
void postToGameThread(std::function<void()> fn) {
    auto* heap = new std::function<void()>(std::move(fn));
    const bool queued = SDL_RunOnMainThread(
        [](void* u) {
            std::unique_ptr<std::function<void()>> f(static_cast<std::function<void()>*>(u));
            (*f)();
        },
        heap, false);
    if (!queued) {
        SPDLOG_WARN("ge::iap: could not post to the game thread (SDL shutting down?): {}",
                    SDL_GetError());
        delete heap;
    }
}

} // namespace

struct AndroidStore : Store {
    mutable std::mutex                                  mu;
    std::unordered_map<std::string, Product>            catalogue;
    EntitlementLedger                                   ledger{{.restoreNeedsSync = false,
                                                                .settleBuysOnForeground = true}};
    playbilling::AckTracker                             acks;
    std::unordered_map<std::string, LocalisedProduct>   localised;
    // 🎯T67 SKU-mapping support — same shape as AppleStore.
    std::unordered_map<std::string, std::string>        platformSkuByLocal; // local -> platform
    std::unordered_map<std::string, std::string>        localBySkuPlatform; // platform -> local
    jobject                                             bridge = nullptr;   // global ref
    std::string                                         cachePath;
    std::string                                         unverifiedPath;
    long long                                           unverifiedSince = 0;   // 🎯T243 trust bound
    long long                                           billingEpoch = 0;      // 🎯T245 newest connection Java reported

    AndroidStore();
    ~AndroidStore() override;

    void setCatalogue(std::vector<Product>) override;
    bool owned(const std::string&) const override;
    Ownership ownership(const std::string&) const override;
    std::vector<LocalisedProduct> products() const override;
    void buy(Operation, const std::string&, BuyCallback) override;
    void launchPurchase(Operation, const std::string&);
    void restore(Operation, RestoreCallback) override;

    void testingSetOwned(const std::string&, bool) override {
        SPDLOG_WARN("ge::iap::testing::setOwned has no effect against AndroidStore — entitlements are owned by Play Billing");
    }
    void testingClearAll() override {
        SPDLOG_WARN("ge::iap::testing::clearAll has no effect against AndroidStore — entitlements are owned by Play Billing");
    }

    // Platform side of runEffects (iap_ledger.h).
    void run(Effects&& e) { runEffects(std::move(e), *this); }
    void persist(const EntitlementSet& set);
    void startQuery(QueryId id);
    void startSync(SyncId) { SPDLOG_ERROR("ge::iap: AndroidStore asked to sync — Play has no sync step"); }
    void deliver(Effects::Call c) {
        if (!c.cb) return;
        postToGameThread([cb = std::move(c.cb), r = std::move(c.result)]() mutable { cb(std::move(r)); });
    }
    void changed() { postToGameThread([] { notifyEntitlementsChanged(); }); }
    void storeChanged() { postToGameThread([] { notifyStoreChanged(); }); }

    std::string localIdFor(const std::string& sku) const {
        std::lock_guard lock(mu);
        auto it = localBySkuPlatform.find(sku);
        return it == localBySkuPlatform.end() ? std::string{} : it->second;
    }

    // False if the call never reached Java (no JVM, no bridge, no such method,
    // or it threw). A caller that asked for an answer must then settle its own
    // request: no callback is coming (🎯T245).
    bool callBridge(const char* name, const char* sig, ...);
};

namespace {
AndroidStore* g_instance = nullptr;   // set by AndroidStore ctor, cleared by dtor
} // namespace

AndroidStore::AndroidStore() {
    // Bootstrap g_jvm + g_activity from SDL's Android bridge so consumers
    // don't need a separate JNI_OnLoad hook.
    if (!g_jvm) {
        JNIEnv* bootstrapEnv = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
        if (bootstrapEnv) bootstrapEnv->GetJavaVM(&g_jvm);
    }
    if (!g_activity) {
        jobject local = static_cast<jobject>(SDL_GetAndroidActivity());
        if (local) {
            ScopedEnv tmp;
            if (tmp.env) {
                g_activity = tmp.env->NewGlobalRef(local);
                tmp.env->DeleteLocalRef(local);
            }
        }
    }

    // 🎯T241: prime before anything can ask owned(), and before Play is even
    // reachable — an existing purchaser offline stays unlocked.
    std::string dir;
    {
        ScopedEnv tmp;
        if (tmp.env) dir = noBackupDir(tmp.env);
    }
    if (dir.empty()) {
        SPDLOG_ERROR("ge::iap: no no-backup files dir; entitlements will not persist");
    } else {
        cachePath    = dir + "/" + kEntitlementFileName;
        unverifiedPath = dir + "/" + kUnverifiedFileName;
        // Pre-release builds used files/, so even a fresh install could
        // receive a legacy backup. It cannot prove ownership on this device.
        if (const char* old = SDL_GetAndroidInternalStoragePath()) {
            const std::string oldPath = std::string(old) + "/" + kEntitlementFileName;
            if (oldPath != cachePath && std::remove(oldPath.c_str()) != 0 && errno != ENOENT)
                SPDLOG_WARN("ge::iap: could not discard legacy cache {}", oldPath);
        }
        auto read = loadEntitlementFile(cachePath);
        if (!read.error.empty()) SPDLOG_ERROR("ge::iap: entitlement cache unreadable: {}", read.error);
        SPDLOG_INFO("ge::iap: primed {} entitlement(s) from {}", read.ids.size(), cachePath);
        ledger.prime(std::move(read.ids));
        unverifiedSince = loadUnverifiedSince(unverifiedPath).value_or(0);
    }

    ScopedEnv env;
    if (!env.env || !g_activity) {
        SPDLOG_ERROR("AndroidStore: SDL Android bridge unavailable; iap calls will no-op");
        return;
    }
    jclass cls = env.env->FindClass("ge/IapBridge");
    if (!cls) {
        // A failed FindClass leaves NoClassDefFoundError pending; clear it or
        // the next JNI call aborts. The template leaves IapBridge out unless
        // the game opts in (🎯T225).
        env.env->ExceptionClear();
        SPDLOG_ERROR("AndroidStore: ge.IapBridge class not found — set geIap=true in "
                     "android/gradle.properties to include ge::iap's Play Billing bridge");
        return;
    }
    jmethodID ctor = env.env->GetMethodID(cls, "<init>", "(Landroid/app/Activity;)V");
    // g_instance before the bridge exists: BillingClient reports readiness
    // on the main looper, possibly before NewObject returns.
    g_instance = this;
    jobject local = env.env->NewObject(cls, ctor, g_activity);
    {
        std::lock_guard lock(mu);
        bridge = env.env->NewGlobalRef(local);
    }
    env.env->DeleteLocalRef(local);
    env.env->DeleteLocalRef(cls);
}

AndroidStore::~AndroidStore() {
    g_instance = nullptr;
    ScopedEnv env;
    if (env.env && bridge) {
        jclass cls = env.env->GetObjectClass(bridge);
        jmethodID shutdown = env.env->GetMethodID(cls, "shutdown", "()V");
        env.env->CallVoidMethod(bridge, shutdown);
        env.env->DeleteGlobalRef(bridge);
        env.env->DeleteLocalRef(cls);
    }
}

bool AndroidStore::callBridge(const char* name, const char* sig, ...) {
    jobject b;
    {
        std::lock_guard lock(mu);
        b = bridge;
    }
    ScopedEnv env;
    if (!env.env || !b) {
        SPDLOG_ERROR("ge::iap: IapBridge.{} not called — no JVM or no bridge", name);
        return false;
    }
    jclass cls = env.env->GetObjectClass(b);
    jmethodID m = env.env->GetMethodID(cls, name, sig);
    bool delivered = false;
    if (!m) {
        env.env->ExceptionClear();   // NoSuchMethodError stays pending otherwise
        SPDLOG_ERROR("ge::iap: IapBridge.{}{} not found", name, sig);
    } else {
        va_list args;
        va_start(args, sig);
        env.env->CallVoidMethodV(b, m, args);
        va_end(args);
        delivered = true;
        if (env.env->ExceptionCheck()) {
            env.env->ExceptionDescribe();
            env.env->ExceptionClear();
            SPDLOG_ERROR("ge::iap: IapBridge.{} threw", name);
            delivered = false;
        }
    }
    env.env->DeleteLocalRef(cls);
    return delivered;
}

void AndroidStore::persist(const EntitlementSet& set) {
    if (cachePath.empty()) return;
    if (auto err = saveEntitlementFile(cachePath, set); !err.empty()) {
        SPDLOG_ERROR("ge::iap: entitlement cache not saved ({}); a relaunch before the next "
                     "store reconcile may show stale ownership", err);
    }
}

void AndroidStore::startQuery(QueryId id) {
    SPDLOG_INFO("ge::iap: entitlement query {} starts", id);
    if (callBridge("queryPurchases", "(JI)V", static_cast<jlong>(id), static_cast<jint>(kQueryTimeoutMs)))
        return;
    // Java will never answer. Close the query now, as a failed one (the set is
    // kept), so restores and buys waiting on it are answered and the next
    // reconcile can start another, instead of "checking" until restart.
    Effects e;
    {
        std::lock_guard lock(mu);
        if (ledger.outstandingQuery() != id) return;
        e = ledger.queryFinished(id, false, "serviceUnavailable");
    }
    run(std::move(e));
}

void AndroidStore::setCatalogue(std::vector<Product> next) {
    ScopedEnv env;
    if (!env.env || !bridge) return;

    const std::string pkg = packageName(env.env);
    std::vector<std::string> skus;
    std::vector<jboolean>    subs;
    Effects e;
    {
        std::lock_guard lock(mu);
        bool gainedIds = false;
        for (const auto& p : next) {
            catalogue.try_emplace(p.id, p);
            const Product& registered = catalogue.at(p.id);
            ledger.setProduct(p.id, registered.type, registered.coveredBy);
            // 🎯T67: explicit override on Android takes precedence;
            // otherwise auto-prefix via Activity.getPackageName().
            std::string platformId = (p.sku && !p.sku->android.empty())
                ? p.sku->android
                : (pkg.empty() ? p.id : pkg + "." + p.id);
            platformSkuByLocal[p.id] = platformId;
            gainedIds |= localBySkuPlatform.insert_or_assign(platformId, p.id).second;
            skus.push_back(platformId);
            subs.push_back(p.type == Type::AutoRenewingSubscription ? JNI_TRUE : JNI_FALSE);
        }
        e = ledger.catalogueMapped(gainedIds);
    }

    jclass strCls = env.env->FindClass("java/lang/String");
    jobjectArray skuArr = env.env->NewObjectArray(skus.size(), strCls, nullptr);
    for (size_t i = 0; i < skus.size(); ++i) {
        jstring s = env.env->NewStringUTF(skus[i].c_str());
        env.env->SetObjectArrayElement(skuArr, i, s);
        env.env->DeleteLocalRef(s);
    }
    jbooleanArray subArr = env.env->NewBooleanArray(subs.size());
    env.env->SetBooleanArrayRegion(subArr, 0, subs.size(), subs.data());
    callBridge("querySkus", "([Ljava/lang/String;[Z)V", skuArr, subArr);
    env.env->DeleteLocalRef(subArr);
    env.env->DeleteLocalRef(skuArr);
    env.env->DeleteLocalRef(strCls);

    run(std::move(e));
}

bool AndroidStore::owned(const std::string& id) const {
    std::lock_guard lock(mu);
    return ledger.owned(id);
}

Ownership AndroidStore::ownership(const std::string& id) const {
    std::lock_guard lock(mu);
    return ledger.ownership(id);
}

std::vector<LocalisedProduct> AndroidStore::products() const {
    std::lock_guard lock(mu);
    std::vector<LocalisedProduct> out;
    out.reserve(localised.size());
    for (const auto& [id, lp] : localised) out.push_back(lp);
    return out;
}

void AndroidStore::buy(Operation op, const std::string& id, BuyCallback cb) {
    Effects e;
    bool checking;
    {
        std::lock_guard lock(mu);
        e = ledger.beginBuy(op, id, std::move(cb), [this, op, id] { launchPurchase(op, id); });
        checking = ledger.checkingBuy(op);
    }
    if (checking) callBridge("timeBuyCheck", "(JI)V", static_cast<jlong>(op), static_cast<jint>(kQueryTimeoutMs));
    run(std::move(e));
}

void AndroidStore::launchPurchase(Operation op, const std::string& id) {
    std::string platformId;
    {
        std::lock_guard lock(mu);
        platformId = platformSkuByLocal.at(id);
    }
    // 🎯T241: Java posts the billing flow to the UI thread; a launch failure
    // comes back through nativeOnPurchaseResult with this op.
    ScopedEnv env;
    if (!env.env) {
        run([&] { std::lock_guard lock(mu);
                  return ledger.purchaseResult(op, id, {PurchaseOutcome::Failed, "serviceUnavailable"}); }());
        return;
    }
    jstring sku = env.env->NewStringUTF(platformId.c_str());
    // NewStringUTF can fail (out of memory) with an exception pending, and
    // JNI calls made with one pending are undefined: clear it, and settle.
    const bool made = sku && !env.env->ExceptionCheck();
    if (!made && env.env->ExceptionCheck()) env.env->ExceptionClear();
    const bool delivered = made &&
        callBridge("launchPurchase", "(JLjava/lang/String;)V", static_cast<jlong>(op), sku);
    if (sku) env.env->DeleteLocalRef(sku);
    if (delivered) return;
    // The launch never reached Java, so no callback is coming: answer the buy
    // and free the next one instead of leaving it "in progress" until restart.
    Effects e;
    {
        std::lock_guard lock(mu);
        e = ledger.purchaseResult(op, id, {PurchaseOutcome::Failed, "serviceUnavailable"});
    }
    run(std::move(e));
}

void AndroidStore::restore(Operation op, RestoreCallback cb) {
    Effects e;
    {
        std::lock_guard lock(mu);
        // One outstanding query; this restore waits on it (or starts it).
        e = ledger.beginRestore(op, std::move(cb));
    }
    run(std::move(e));
}

#if !defined(GE_IAP_STORE_BUILD)
// ── AndroidLocalStore ──────────────────────────────────────────────────────
//
// GE_IAP_MODE=local on Android. Overrides AndroidStore::setCatalogue to
// substitute the reserved Play Billing test SKUs:
//
//   android.test.purchased        — always succeeds
//   android.test.canceled         — always fails (user cancelled)
//   android.test.item_unavailable — product unavailable
//   android.test.refunded         — immediately refunded
//
// All products map to android.test.purchased by default (the happy-path
// test route). A product can override this by setting
// SkuMapping.android = "android.test.canceled" (or another reserved SKU).
// Play Billing returns no metadata for android.test.* SKUs, so products()
// returns synthetic entries (same as StubStore).

struct AndroidLocalStore : AndroidStore {
    std::unordered_map<std::string, LocalisedProduct> syntheticLocalised;

    void setCatalogue(std::vector<Product> next) override {
        std::vector<Product> remapped = next;
        for (auto& p : remapped) applyAndroidLocalSku(p);   // src/iap_local_sku.h
        {
            std::lock_guard lock(mu);
            for (const auto& p : next) {
                syntheticLocalised[p.id] = {
                    .id          = p.id,
                    .title       = p.id,
                    .description = "(local) " + p.id,
                    .price       = "$0.99",
                    .currency    = "USD",
                };
            }
        }
        AndroidStore::setCatalogue(std::move(remapped));
    }

    std::vector<LocalisedProduct> products() const override {
        std::lock_guard lock(mu);
        std::vector<LocalisedProduct> out;
        out.reserve(syntheticLocalised.size());
        for (const auto& [id, lp] : syntheticLocalised) out.push_back(lp);
        return out;
    }
};

#endif

#if defined(GE_IAP_STORE_BUILD)
// Store build (iap_internal.h): always real Play Billing.
std::unique_ptr<Store> makePlatformStore() { return std::make_unique<AndroidStore>(); }
#else
std::unique_ptr<Store> makePlatformStore() {
    const char* envMode = std::getenv("GE_IAP_MODE");
    if (envMode && std::string(envMode) == "local") {
        SPDLOG_INFO("GE_IAP_MODE=local: AndroidLocalStore active — buy() routes to android.test.purchased");
        return std::make_unique<AndroidLocalStore>();
    }
    return std::make_unique<AndroidStore>();
}

#endif

} // namespace ge::iap::detail

// ── JNI exports (called by IapBridge.java on the UI thread) ─────────────────

extern "C" {

using ge::iap::detail::g_instance;
using ge::iap::detail::jstr;

// Optional: an app's JNI_OnLoad may publish the JavaVM + activity directly.
JNIEXPORT void JNICALL Java_ge_IapBridge_nativeInstall(JNIEnv* env, jclass, jobject activity) {
    env->GetJavaVM(&ge::iap::detail::g_jvm);
    if (ge::iap::detail::g_activity) env->DeleteGlobalRef(ge::iap::detail::g_activity);
    ge::iap::detail::g_activity = env->NewGlobalRef(activity);
}

// Play Billing connected (first time or after a disconnect), or loaded the
// app's products on connection `epoch`: reconcile.
JNIEXPORT void JNICALL Java_ge_IapBridge_nativeOnBillingReady(JNIEnv*, jclass, jlong epoch) {
    if (!g_instance) return;
    ge::iap::detail::Effects e;
    {
        std::lock_guard lock(g_instance->mu);
        if (epoch > g_instance->billingEpoch) g_instance->billingEpoch = epoch;
        e = g_instance->ledger.storeReady();
    }
    g_instance->run(std::move(e));
}

// The activity resumed: reconcile, and settle a buy whose flow ended unheard.
JNIEXPORT void JNICALL Java_ge_IapBridge_nativeOnForeground(JNIEnv*, jclass) {
    if (!g_instance) return;
    ge::iap::detail::Effects e;
    {
        std::lock_guard lock(g_instance->mu);
        e = g_instance->ledger.foreground();
    }
    g_instance->run(std::move(e));
}

JNIEXPORT void JNICALL Java_ge_IapBridge_nativeOnBuyDeadline(JNIEnv*, jclass, jlong op) {
    if (!g_instance) return;
    ge::iap::detail::Effects e;
    {
        std::lock_guard lock(g_instance->mu);
        e = g_instance->ledger.expireCheck(op);
    }
    g_instance->run(std::move(e));
}

JNIEXPORT void JNICALL Java_ge_IapBridge_nativeOnProductFetched(
        JNIEnv* env, jclass,
        jstring sku, jstring title, jstring desc, jstring price, jstring currency) {
    if (!g_instance) return;
    const std::string skuStr = jstr(env, sku);
    const std::string localId = g_instance->localIdFor(skuStr);
    if (localId.empty()) {
        SPDLOG_WARN("Play Billing responded with unmapped product identifier: {}", skuStr);
        return;
    }
    {
        std::lock_guard lock(g_instance->mu);
        g_instance->localised[localId] = {
            .id          = localId,
            .title       = jstr(env, title),
            .description = jstr(env, desc),
            .price       = jstr(env, price),
            .currency    = jstr(env, currency),
        };
    }
    g_instance->storeChanged();
}

// The raw Play result for buy `op` (0 = no flow of ours: a pending purchase
// that completed, or a purchase made while we were away).
JNIEXPORT void JNICALL Java_ge_IapBridge_nativeOnPurchaseResult(
        JNIEnv* env, jclass, jlong op, jstring sku, jint responseCode, jint purchaseState,
        jstring debugMessage) {
    if (!g_instance) return;
    const std::string skuStr = jstr(env, sku);
    const std::string localId = g_instance->localIdFor(skuStr);
    if (localId.empty()) {
        SPDLOG_WARN("Play Billing purchase result for unmapped product identifier: {}", skuStr);
        return;
    }
    auto report = ge::iap::detail::playbilling::classify(responseCode, purchaseState);
    if (debugMessage && !report.error.empty())
        SPDLOG_WARN("Play Billing response {}: {}", (int)responseCode, jstr(env, debugMessage));
    SPDLOG_INFO("ge::iap: purchase result op {} '{}' code {} state {} -> {}", (long long)op,
                localId, (int)responseCode, (int)purchaseState,
                report.error.empty() ? "purchased" : report.error);
    ge::iap::detail::Effects e;
    {
        std::lock_guard lock(g_instance->mu);
        e = g_instance->ledger.purchaseResult(static_cast<ge::iap::Operation>(op), localId,
                                              std::move(report));
    }
    g_instance->run(std::move(e));
}

// A failure Java decided before reaching Play (e.g. product not fetched).
JNIEXPORT void JNICALL Java_ge_IapBridge_nativeOnPurchaseFailed(
        JNIEnv* env, jclass, jlong op, jstring sku, jstring error) {
    if (!g_instance) return;
    const std::string localId = g_instance->localIdFor(jstr(env, sku));
    if (localId.empty()) return;
    ge::iap::detail::Effects e;
    {
        std::lock_guard lock(g_instance->mu);
        e = g_instance->ledger.purchaseResult(
            static_cast<ge::iap::Operation>(op), localId,
            {ge::iap::detail::PurchaseOutcome::Failed, jstr(env, error)});
    }
    g_instance->run(std::move(e));
}

// Pending payments block a duplicate checkout but confer no entitlement.
JNIEXPORT void JNICALL Java_ge_IapBridge_nativeOnQueryPurchase(JNIEnv* env, jclass, jlong qid,
                                                              jstring sku, jint state) {
    using namespace ge::iap::detail;
    if (!g_instance) return;
    const std::string skuStr = jstr(env, sku);
    const std::string localId = g_instance->localIdFor(skuStr);
    if (localId.empty()) {
        SPDLOG_INFO("ge::iap: query {} found {} — not in the catalogue, ignored", (long long)qid, skuStr);
        return;
    }
    std::lock_guard lock(g_instance->mu);
    if (state == playbilling::kPurchased) g_instance->ledger.queryCredit(qid, localId);
    else if (state == playbilling::kPending) g_instance->ledger.queryPending(qid, localId);
    else g_instance->ledger.queryUnverified(qid);
}

// Query `qid` ended: ok, failed, or timed out. `sentEpoch` is the connection
// it was sent on, `catalogueEpoch` the one whose product details make it
// authoritative (0: none); see playbilling::QueryBasis.
JNIEXPORT void JNICALL Java_ge_IapBridge_nativeOnQueryFinished(JNIEnv* env, jclass, jlong qid,
                                                               jboolean ok, jstring error,
                                                               jlong sentEpoch, jlong catalogueEpoch) {
    using namespace ge::iap::detail;
    if (!g_instance) return;
    const std::string err = jstr(env, error);
    const long long now = static_cast<long long>(std::time(nullptr));
    Effects e;
    std::size_t owned = 0;
    auto trust = QueryTrust::Full;
    long long since;
    bool saveWindow;
    {
        std::lock_guard lock(g_instance->mu);
        if (!qid || static_cast<QueryId>(qid) != g_instance->ledger.outstandingQuery()) return;
        since = g_instance->unverifiedSince;
        if (ok == JNI_TRUE) {
            const playbilling::QueryBasis basis{.sentEpoch      = sentEpoch,
                                                .catalogueEpoch = catalogueEpoch,
                                                .currentEpoch   = g_instance->billingEpoch};
            trust = playbilling::trustForAnswer(basis, g_instance->ledger.queryIncomplete(), now, since);
        }
        saveWindow = since != g_instance->unverifiedSince;
        g_instance->unverifiedSince = since;
        e = g_instance->ledger.queryFinished(static_cast<QueryId>(qid), ok == JNI_TRUE, err, trust);
        owned = g_instance->ledger.set().size();
    }
    if (saveWindow && !g_instance->unverifiedPath.empty()) {
        if (auto werr = saveUnverifiedSince(g_instance->unverifiedPath, since); !werr.empty())
            SPDLOG_ERROR("ge::iap: could not save verification window ({})", werr);
    }
    if (trust == QueryTrust::Expired) {
        SPDLOG_WARN("ge::iap: query {} still unconfirmed after {} h; cached access expired ({} owned)",
                    (long long)qid, playbilling::kUnverifiedGraceS / 3600, owned);
    } else if (trust == QueryTrust::AddOnly) {
        SPDLOG_WARN("ge::iap: entitlement query {} incomplete (products not loaded or unknown purchase state): "
                    "added what it found, removed nothing ({} owned)", (long long)qid, owned);
    } else if (ok == JNI_TRUE) {
        SPDLOG_INFO("ge::iap: entitlement query {} done ({} owned)", (long long)qid, owned);
    } else {
        SPDLOG_WARN("ge::iap: entitlement query {} failed ({}); keeping {} owned",
                    (long long)qid, err, owned);
    }
    g_instance->run(std::move(e));
}

// A PURCHASED purchase is unacknowledged. True: acknowledge it now.
JNIEXPORT jboolean JNICALL Java_ge_IapBridge_nativeAckBegin(JNIEnv* env, jclass, jstring token) {
    if (!g_instance) return JNI_TRUE;
    std::lock_guard lock(g_instance->mu);
    return g_instance->acks.begin(jstr(env, token)) ? JNI_TRUE : JNI_FALSE;
}

// An acknowledgement answered. Returns the retry delay, or -1 when done.
JNIEXPORT jlong JNICALL Java_ge_IapBridge_nativeAckResult(JNIEnv* env, jclass, jstring token,
                                                          jint responseCode) {
    if (!g_instance) return -1;
    std::lock_guard lock(g_instance->mu);
    const long long delay = g_instance->acks.result(jstr(env, token), responseCode);
    if (delay >= 0) {
        SPDLOG_WARN("ge::iap: acknowledgement failed (code {}); retrying in {} ms ({} pending)",
                    (int)responseCode, delay, g_instance->acks.pending());
    }
    return delay;
}

} // extern "C"

#endif // defined(__ANDROID__)
