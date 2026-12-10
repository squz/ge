// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Platform-agnostic entitlement-walk ordering policy (🎯T206, 🎯T211).
// Engine-private, shared by AppleStore (iap_apple.mm) and AndroidStore
// (iap_android.cpp), and unit-tested on desktop because neither platform
// store compiles off-device.
//
// EntitlementCache (iap_entitlement_cache.h) answers "what replaces the live
// set when a walk finishes". This class answers "when may a walk start, when
// may it be applied, and when does a restore callback run":
//
//   * A walk starts only once the store is ready AND the reverse SKU map holds
//     at least one product. A walk run against an empty map credits nothing,
//     and finishing it would replace a primed (Keychain) set with the empty
//     set. The constructor therefore only primes; it never starts a walk.
//   * Walks may overlap (launch walk plus a restore). The accumulated result
//     is applied only when the last in-flight walk has finished; a finish
//     with no walk in flight is ignored.
//   * A restore callback runs only after the walk that follows its store sync
//     has been applied to the cache ("the entitlement cache is updated before
//     cb runs", include/ge/iap.h). A failed sync runs the callback at once,
//     without a walk.
//
// Not thread-safe; the owning Store guards it with its own mutex. Callbacks
// are returned to the caller, never invoked here, so they run off the lock.

#pragma once

#include "iap_entitlement_cache.h"

#include <ge/iap.h>

#include <deque>
#include <string>
#include <utility>
#include <vector>

namespace ge::iap::detail {

class EntitlementSync {
public:
    using Set = EntitlementCache::Set;

    // A restore callback paired with the result it must be called with.
    struct Released {
        RestoreCallback cb;
        Result          result;
    };

    // Outcome of the Apple restore sync step.
    struct SyncStep {
        bool                  startWalk = false;   // caller must start a store walk now
        std::vector<Released> release;             // run these callbacks (off the lock)
    };

    // Outcome of a walk finishing or failing.
    struct WalkEnd {
        bool                  applied = false;     // cache replaced; persist `persist`
        Set                   persist;
        std::vector<Released> release;             // run these callbacks after persisting
    };

    // ── Start-up ─────────────────────────────────────────────────────────

    // Seed the live set from persistent storage. Never starts a walk.
    void prime(Set initial) { cache_.prime(std::move(initial)); }

    bool owned(const std::string& id) const { return cache_.owned(id); }
    const Set& set() const { return cache_.set(); }

    // The store connection is usable (Apple: constructed; Android: Play Billing
    // setup finished). Returns true when the caller must start a walk now —
    // only if the catalogue is already known. Idempotent.
    bool onStoreReady() {
        if (ready_) return false;
        ready_ = true;
        return catalogueKnown_ ? startWalk() : false;
    }

    // setCatalogue mapped `gainedIds` previously unknown platform ids. Returns
    // true when the caller must start a walk now: the first time the map
    // becomes non-empty, and whenever it grows (so a later setCatalogue adding
    // an owned product is reconciled). Waits for onStoreReady() otherwise.
    bool onCatalogueMapped(bool gainedIds) {
        if (!gainedIds) return false;
        catalogueKnown_ = true;
        return ready_ ? startWalk() : false;
    }

    // ── Walk traffic ─────────────────────────────────────────────────────

    // A product the store currently credits (ignored outside a walk).
    void creditFromWalk(const std::string& id) {
        if (cache_.walking()) cache_.creditFromWalk(id);
    }

    // A fresh purchase. Returns true if newly added (caller persists).
    bool creditPurchase(const std::string& id) { return cache_.creditPurchase(id); }

    bool walking() const { return cache_.walking(); }
    int  walksInFlight() const { return inFlight_; }

    // The walk's last result arrived. Applies the accumulated set when no other
    // walk is in flight, then releases the restore callbacks that were waiting.
    // A finish with no walk in flight changes nothing.
    WalkEnd onWalkFinished() {
        WalkEnd end;
        if (inFlight_ == 0) return end;
        if (--inFlight_ > 0) return end;
        end.persist = cache_.finishWalk();
        end.applied = true;
        for (auto& cb : awaitingWalk_) {
            end.release.push_back({std::move(cb), {.ok = true, .id = {}, .error = {}}});
        }
        awaitingWalk_.clear();
        return end;
    }

    // The store's walk query failed. The live set is kept (abandoned once no
    // walk is in flight) and waiting restore callbacks run with the failure.
    WalkEnd onWalkFailed(const std::string& error) {
        WalkEnd end;
        if (inFlight_ == 0) return end;
        if (--inFlight_ == 0) cache_.abortWalk();
        for (auto& cb : awaitingWalk_) {
            end.release.push_back({std::move(cb), {.ok = false, .id = {}, .error = error}});
        }
        awaitingWalk_.clear();
        return end;
    }

    // ── Restore ──────────────────────────────────────────────────────────

    // Apple: restore() was called; its store sync (AppStore.sync) is in flight.
    void requestRestore(RestoreCallback cb) { awaitingSync_.push_back(std::move(cb)); }

    // Apple: the oldest pending sync finished. On success a walk must follow
    // (the callback waits for it), unless no catalogue is known yet — then
    // there is nothing to reconcile against and the callback runs at once.
    SyncStep onRestoreSync(bool ok, const std::string& error) {
        SyncStep step;
        if (awaitingSync_.empty()) return step;
        RestoreCallback cb = std::move(awaitingSync_.front());
        awaitingSync_.pop_front();
        if (!ok) {
            step.release.push_back({std::move(cb), {.ok = false, .id = {}, .error = error}});
        } else if (!catalogueKnown_) {
            step.release.push_back({std::move(cb), {.ok = true, .id = {}, .error = {}}});
        } else {
            awaitingWalk_.push_back(std::move(cb));
            step.startWalk = startWalk();
        }
        return step;
    }

    // Android: restore() was called; the caller starts the purchases query now.
    // The callback waits for that walk (applied by onWalkFinished, or released
    // with the error by onWalkFailed).
    void requestRestoreWalk(RestoreCallback cb) {
        awaitingWalk_.push_back(std::move(cb));
        startWalk();
    }

private:
    bool startWalk() {
        ++inFlight_;
        cache_.beginWalk();
        return true;
    }

    EntitlementCache             cache_;
    bool                         ready_          = false;
    bool                         catalogueKnown_ = false;
    int                          inFlight_       = 0;
    std::deque<RestoreCallback>  awaitingSync_;   // Apple: AppStore.sync in flight
    std::vector<RestoreCallback> awaitingWalk_;   // released when a walk is applied
};

} // namespace ge::iap::detail
