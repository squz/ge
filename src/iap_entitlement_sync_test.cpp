// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T206 / 🎯T211 — walk start, apply and restore-callback ordering. The
// Apple and Android stores call exactly these methods from their constructors,
// setCatalogue, billing-ready hook and restore paths; the stores themselves
// don't compile on desktop, so the policy is pinned here.

#include <doctest.h>

#include "iap_entitlement_sync.h"

#include <string>
#include <vector>

using ge::iap::Result;
using ge::iap::detail::EntitlementSync;
using Set = EntitlementSync::Set;

namespace {

struct Calls {
    std::vector<Result> seen;
    ge::iap::RestoreCallback cb() {
        return [this](Result r) { seen.push_back(std::move(r)); };
    }
};

// Run what the store would run off-lock.
void run(std::vector<EntitlementSync::Released>& rel) {
    for (auto& r : rel) if (r.cb) r.cb(std::move(r.result));
}

} // namespace

// ── 🎯T206 criterion 1: a walk before the catalogue leaves the primed set ──

TEST_CASE("T206: construction (prime + store ready) starts no walk") {
    EntitlementSync sync;
    sync.prime({"pro"});                       // Keychain-primed
    CHECK_FALSE(sync.onStoreReady());          // the Apple ctor's only call: must NOT request a walk
    CHECK_FALSE(sync.walking());
    CHECK(sync.walksInFlight() == 0);
    CHECK(sync.owned("pro"));
}

TEST_CASE("T206: a walk finishing before setCatalogue leaves a primed non-empty set unchanged") {
    EntitlementSync sync;
    sync.prime({"pro"});
    sync.onStoreReady();

    // StoreKit's currentEntitlements completes anyway (stale/spurious finish).
    auto end = sync.onWalkFinished();
    CHECK_FALSE(end.applied);
    CHECK(end.persist.empty());                // nothing to persist: Keychain is not rewritten
    CHECK(sync.set() == Set{"pro"});
    CHECK(sync.owned("pro"));
}

TEST_CASE("T206: credits arriving with no walk in flight are not accumulated") {
    EntitlementSync sync;
    sync.prime({"pro"});
    sync.onStoreReady();
    sync.creditFromWalk("pro");                // ignored: not walking
    CHECK_FALSE(sync.walking());
    CHECK(sync.onWalkFinished().applied == false);
    CHECK(sync.owned("pro"));
}

// ── criterion 2: after setCatalogue, a walk replaces the set ───────────────

TEST_CASE("T206: setCatalogue starts the walk; a walk crediting the catalogue ids replaces the set") {
    EntitlementSync sync;
    sync.prime({"pro", "revoked"});
    sync.onStoreReady();

    CHECK(sync.onCatalogueMapped(true));       // first ids mapped -> start the walk
    CHECK(sync.walking());
    CHECK(sync.owned("revoked"));              // frame-0 behaviour holds mid-walk
    sync.creditFromWalk("pro");
    auto end = sync.onWalkFinished();

    CHECK(end.applied);
    CHECK(end.persist == Set{"pro"});          // revoked pruned, pro kept
    CHECK_FALSE(sync.owned("revoked"));
    CHECK_FALSE(sync.walking());
}

TEST_CASE("T206: an empty setCatalogue does not start a walk") {
    EntitlementSync sync;
    sync.prime({"pro"});
    sync.onStoreReady();
    CHECK_FALSE(sync.onCatalogueMapped(false));
    CHECK_FALSE(sync.walking());
    CHECK(sync.owned("pro"));
}

TEST_CASE("T206: a later setCatalogue that maps new ids re-walks") {
    EntitlementSync sync;
    sync.onStoreReady();
    CHECK(sync.onCatalogueMapped(true));
    sync.creditFromWalk("a");
    sync.onWalkFinished();
    CHECK(sync.owned("a"));

    CHECK_FALSE(sync.onCatalogueMapped(false));   // same ids again: nothing to do
    CHECK(sync.onCatalogueMapped(true));          // "b" is new: reconcile against it
    sync.creditFromWalk("a");
    sync.creditFromWalk("b");
    auto end = sync.onWalkFinished();
    CHECK(end.persist == Set{"a", "b"});
}

// ── Android: billing-ready starts the walk, but only once a catalogue exists ─

TEST_CASE("T211: billing-ready starts the entitlement walk when the catalogue is known") {
    EntitlementSync sync;
    CHECK_FALSE(sync.onCatalogueMapped(true));    // catalogue first, store not ready yet
    CHECK_FALSE(sync.walking());
    CHECK(sync.onStoreReady());                   // nativeOnBillingReady -> queryPurchases
    CHECK(sync.walking());
    CHECK_FALSE(sync.onStoreReady());             // idempotent: a second ready does not re-walk
    CHECK(sync.walksInFlight() == 1);
}

TEST_CASE("T211: billing-ready before the catalogue defers the walk to setCatalogue") {
    EntitlementSync sync;
    CHECK_FALSE(sync.onStoreReady());
    CHECK(sync.onCatalogueMapped(true));
    CHECK(sync.walking());
}

// ── criterion 3: restore callback ordering ─────────────────────────────────

TEST_CASE("T206: restore's callback runs only after the walk's finish is applied") {
    EntitlementSync sync;
    sync.prime({"pro", "revoked"});
    sync.onStoreReady();
    sync.onCatalogueMapped(true);
    sync.creditFromWalk("pro");
    sync.onWalkFinished();                        // launch walk done

    Calls calls;
    sync.requestRestore(calls.cb());
    auto step = sync.onRestoreSync(true, "");     // AppStore.sync finished OK
    CHECK(step.startWalk);                        // a walk must follow...
    CHECK(step.release.empty());                  // ...and the callback must NOT run yet
    CHECK(calls.seen.empty());

    sync.creditFromWalk("pro");
    auto end = sync.onWalkFinished();
    CHECK(end.applied);                           // cache reconciled first
    REQUIRE(end.release.size() == 1);
    run(end.release);
    REQUIRE(calls.seen.size() == 1);
    CHECK(calls.seen[0].ok);
}

TEST_CASE("T206: restore sync failure runs the callback without a walk") {
    EntitlementSync sync;
    sync.prime({"pro"});
    sync.onStoreReady();
    sync.onCatalogueMapped(true);
    sync.creditFromWalk("pro");
    sync.onWalkFinished();

    Calls calls;
    sync.requestRestore(calls.cb());
    auto step = sync.onRestoreSync(false, "no network");
    CHECK_FALSE(step.startWalk);
    CHECK_FALSE(sync.walking());
    REQUIRE(step.release.size() == 1);
    run(step.release);
    REQUIRE(calls.seen.size() == 1);
    CHECK_FALSE(calls.seen[0].ok);
    CHECK(calls.seen[0].error == "no network");
    CHECK(sync.owned("pro"));                     // failure leaves the set alone
}

TEST_CASE("T206: restore before any catalogue runs the callback without an empty-set walk") {
    EntitlementSync sync;
    sync.prime({"pro"});
    sync.onStoreReady();

    Calls calls;
    sync.requestRestore(calls.cb());
    auto step = sync.onRestoreSync(true, "");
    CHECK_FALSE(step.startWalk);                  // an empty-map walk would wipe the primed set
    REQUIRE(step.release.size() == 1);
    CHECK(step.release[0].result.ok);
    CHECK(sync.owned("pro"));
}

TEST_CASE("overlapping walks apply once, when the last finishes, and hold the restore callback") {
    EntitlementSync sync;
    sync.onStoreReady();
    sync.onCatalogueMapped(true);                 // launch walk (1 in flight)

    Calls calls;
    sync.requestRestore(calls.cb());
    auto step = sync.onRestoreSync(true, "");     // restore walk (2 in flight)
    CHECK(step.startWalk);
    CHECK(sync.walksInFlight() == 2);

    sync.creditFromWalk("pro");
    auto first = sync.onWalkFinished();           // launch walk finishes first
    CHECK_FALSE(first.applied);
    CHECK(first.release.empty());
    CHECK(sync.walking());

    sync.creditFromWalk("pro");
    auto last = sync.onWalkFinished();
    CHECK(last.applied);
    CHECK(last.persist == Set{"pro"});
    REQUIRE(last.release.size() == 1);
    run(last.release);
    CHECK(calls.seen.size() == 1);
}

TEST_CASE("two restore calls both get their callback") {
    EntitlementSync sync;
    sync.onStoreReady();
    sync.onCatalogueMapped(true);
    sync.onWalkFinished();

    Calls a, b;
    sync.requestRestore(a.cb());
    sync.requestRestore(b.cb());
    sync.onRestoreSync(true, "");
    sync.onRestoreSync(true, "");
    auto end = sync.onWalkFinished();             // first walk (2 in flight): held
    CHECK(end.release.empty());
    end = sync.onWalkFinished();
    CHECK(end.release.size() == 2);
}

TEST_CASE("Android restore: callback waits for the purchases query; failure releases it with the error") {
    EntitlementSync sync;
    sync.onStoreReady();
    sync.onCatalogueMapped(true);
    sync.creditFromWalk("pro");
    sync.onWalkFinished();

    Calls ok, bad;
    sync.requestRestoreWalk(ok.cb());
    CHECK(sync.walking());
    CHECK(ok.seen.empty());
    sync.creditFromWalk("pro");
    auto end = sync.onWalkFinished();
    REQUIRE(end.release.size() == 1);
    run(end.release);
    CHECK(ok.seen[0].ok);

    sync.requestRestoreWalk(bad.cb());
    auto failed = sync.onWalkFailed("SERVICE_DISCONNECTED");
    REQUIRE(failed.release.size() == 1);
    run(failed.release);
    CHECK_FALSE(bad.seen[0].ok);
    CHECK(bad.seen[0].error == "SERVICE_DISCONNECTED");
    CHECK_FALSE(sync.walking());
    CHECK(sync.owned("pro"));                     // abandoned walk keeps the live set
}

TEST_CASE("a purchase that lands mid-walk survives the walk's finish") {
    EntitlementSync sync;
    sync.onStoreReady();
    sync.onCatalogueMapped(true);                 // walk issued before the purchase
    CHECK(sync.creditPurchase("pro"));
    CHECK(sync.owned("pro"));                     // visible to the buy callback at once
    auto end = sync.onWalkFinished();             // the walk's query predates the purchase
    CHECK(end.persist == Set{"pro"});
    CHECK(sync.owned("pro"));
}
