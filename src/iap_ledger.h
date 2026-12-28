// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// The entitlement ledger (🎯T241): the one state machine both platform stores
// (iap_apple.mm, iap_android.cpp) drive. Engine-private and platform-neutral,
// so desktop unit tests pin every ordering the stores can meet.
//
// Purchase state is not a stream of callbacks to be caught. It is a persisted
// set of owned products, reconciled against the store, and every request
// (buy, restore, query, sync) carries an id. The stores feed it events and
// carry out the Effects it returns; they hold no purchase state of their own.
//
// Events and what they do:
//
//   prime(set)             The persisted set, read before gameplay. owned() is
//                          right on frame 0 and stays right offline.
//   purchaseResult / liveTransaction
//                          A verified purchase credits at once and persists.
//                          That includes one nobody is waiting for: an approved
//                          Ask-to-Buy, a pending payment that cleared, a buy
//                          whose callback was lost when the process died.
//   revoked(id)            Removes at once and persists (refund, revocation).
//   queryCredit/queryFinished
//                          Ownership is removed only on positive evidence:
//                          on Apple a verified revocation, never an omission;
//                          on Play also a confirmed query that omits it, which
//                          is Play's only revocation signal. A verified
//                          revocation counts even when its walk fails.
//   late success           Apple: a sync or walk that succeeds after its
//                          timeout starts a new walk.
//   primeUnreadable/storeRead
//                          A store that could not be read is not an empty one:
//                          it is never saved over (persistGuarded), and is
//                          retried on resume, reconnect and every save.
//                          (A store whose content is damaged is moved aside by
//                          its reader and counts as empty.)
//   foreground / storeReady
//                          Launch, resume and reconnect reconcile.
//
// Queries are coalesced: at most one is outstanding, and any number of
// waiters (restore callbacks, buys settling by ownership) wait for the first
// query that is fresh enough for them. A query result whose id is not the
// outstanding one (it timed out, or was superseded) credits and completes
// nothing, so a late result can never complete a newer request.
//
// Not thread-safe; the owning store guards it with its own mutex. Callbacks
// come back in Effects, never invoked here, so they run off the lock.

#pragma once

#include <ge/iap.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ge::iap::detail {

using EntitlementSet = std::unordered_set<std::string>;
using QueryId        = std::uint64_t;   // 0 = none
using SyncId         = std::uint64_t;   // 0 = none

// How long a store may take to answer before its request is retired with a
// "timeout" failure. A query waits for the store connection inside this time,
// so restores made while disconnected complete instead of queueing forever.
// AppStore.sync can show a sign-in sheet, so it gets longer.
inline constexpr int kQueryTimeoutMs = 30'000;
inline constexpr int kSyncTimeoutMs  = 2 * kQueryTimeoutMs;

// What a purchase attempt came to, in the platform-neutral terms the buy
// callback reports. Error strings match across platforms ("userCancelled",
// "pending", "alreadyOwned") so consumers branch once.
enum class PurchaseOutcome {
    Purchased,     // verified; credit it
    Pending,       // awaiting approval or payment; the grant arrives later
    Cancelled,
    AlreadyOwned,  // the store says the account owns it; settle by reconciling
    Failed,
};

struct PurchaseReport {
    PurchaseOutcome outcome = PurchaseOutcome::Failed;
    std::string     error;   // empty only for Purchased
};

// How far a successful query's answer may be believed (🎯T243). Play can
// answer a purchases query before it has loaded the app (products
// PRODUCT_NOT_FOUND, purchases OK and empty): a purchase it lists is real, but
// one it leaves out may only be missing. Such an answer is AddOnly.
enum class QueryTrust {
    AddOnly,       // grants and explicit revocations only
    StoreKitWalk,  // also permits checkout for an uncached product
    Full,          // Play confirmed this query on the current connection
};

// What a restore answered by an AddOnly query that found nothing says, instead
// of a false "nothing to restore".
inline constexpr const char* kStoreNotReadyError =
    "storeNotReady";

struct LedgerOptions {
    // Apple: restore is AppStore.sync, then a fresh query. Android: a query.
    bool restoreNeedsSync = false;
    // Android: the billing flow is a separate activity, so a buy still open
    // when ours resumes had its flow end. It settles by ownership after the
    // foreground reconcile instead of waiting for a callback that may be lost.
    bool settleBuysOnForeground = false;
};

// What the store must do after an event, in this order: persist (before
// anything can observe the change), start the query / sync, run the
// callbacks, then notify entitlement observers.
struct Effects {
    struct Call {
        std::function<void(Result)> cb;
        Result                      result;
    };

    bool                persist = false;   // write `persistSet`
    EntitlementSet      persistSet;
    QueryId             startQuery = 0;    // start the store's entitlement query with this id
    SyncId              startSync  = 0;    // Apple: start AppStore.sync with this id
    std::function<void()> launchPurchase;   // only after checking ownership
    std::vector<Call>   calls;
    bool                changed = false;   // owned() answers changed
    bool                checkFinished = false; // UI may change even without a receipt

    void merge(Effects&& o) {
        if (o.persist) { persist = true; persistSet = std::move(o.persistSet); }
        if (o.startQuery) startQuery = o.startQuery;
        if (o.startSync)  startSync  = o.startSync;
        if (o.launchPurchase) launchPurchase = std::move(o.launchPurchase);
        for (auto& c : o.calls) calls.push_back(std::move(c));
        changed |= o.changed;
        checkFinished |= o.checkFinished;
    }
};

class EntitlementLedger {
public:
    explicit EntitlementLedger(LedgerOptions opts = {}) : opts_(opts) {}

    // ── Start-up ─────────────────────────────────────────────────────────

    // Seed the live set from persistent storage. Starts nothing.
    void prime(EntitlementSet initial) { live_ = std::move(initial); }

    // The persisted set could not be read. What it holds is unknown, so
    // nothing may be saved over it until storeRead() supplies it.
    void primeUnreadable() { storeUnread_ = true; }
    bool storeUnread() const { return storeUnread_; }

    // The store became readable: keep what it holds, except what was revoked
    // since launch, and save the result. Once a confirmed answer that prunes
    // has arrived (Play), it is newer than the store: nothing is merged, or
    // the store would bring back what that answer dropped.
    Effects storeRead(const EntitlementSet& stored) {
        Effects e;
        if (!storeUnread_) return e;
        storeUnread_ = false;
        bool gained = false;
        for (const auto& id : stored)
            if (!pruned_ && !removed_.contains(id)) gained |= live_.insert(id).second;
        e.persist    = true;
        e.persistSet = live_;
        e.changed    = gained;
        return e;
    }

    // The catalogue registered a product. Consumables never enter the set.
    void setProduct(const std::string& id, Type type, const std::vector<std::string>& coveredBy = {}) {
        types_[id] = type;
        if (type == Type::NonConsumable && !coveredBy.empty()) covers_[id] = coveredBy;
    }

    // setCatalogue mapped previously unknown platform ids. The first time, the
    // launch reconcile starts; a later growth reconciles again so an owned
    // product added later is found. No query ever runs before this: one run
    // against an empty map would credit nothing and wipe the primed set.
    Effects catalogueMapped(bool gainedIds) {
        Effects e;
        if (!gainedIds) return e;
        catalogueKnown_ = true;
        ensureQuery(nextQuery_, e);
        return e;
    }

    // The store connection came up (first time or reconnect): reconcile.
    // Coalesces with a query already waiting for the connection.
    Effects storeReady() {
        Effects e;
        retryStore(e);
        if (catalogueKnown_) ensureQuery(outstanding_ ? outstanding_ : nextQuery_, e);
        return e;
    }

    // Unlike a Play query parked for its connection, an Apple walk may have
    // taken an offline snapshot already. Recheck after it without treating
    // a network change as a trip to the background (which cancels Buy).
    Effects reconnected() {
        Effects e;
        retryStore(e);
        if (catalogueKnown_) ensureQuery(freshQuery(), e);
        return e;
    }

    // The app came to the foreground: reconcile with a query that starts now,
    // since anything may have happened while it was away. On Android, buys
    // still open settle by ownership once that query is done.
    Effects foreground() {
        Effects e;
        retryStore(e);
        if (!catalogueKnown_) return e;
        const QueryId fresh = freshQuery();
        for (auto& [op, b] : buys_) {
            if (b.checking) {
                // Never open a deferred payment sheet after the player left.
                b.checkout = {};
                b.settleAfter = fresh;
            } else if (opts_.settleBuysOnForeground && b.settleAfter == 0) {
                b.settleAfter = fresh;
                b.settleError = "interrupted";
            }
        }
        ensureQuery(fresh, e);
        return e;
    }

    // ── Reading ──────────────────────────────────────────────────────────

    bool owned(const std::string& id) const { return includes(live_, id); }
    Ownership ownership(const std::string& id) const {
        if (!known(id)) return Ownership::Unavailable;
        if (owned(id)) return Ownership::Owned;
        if (outstanding_ || syncOutstanding_) return Ownership::Checking;
        return confirmed_ && coverageKnown(id) ? Ownership::Unowned : Ownership::Unavailable;
    }
    const EntitlementSet& set() const { return live_; }
    bool known(const std::string& id) const { return types_.contains(id); }

    QueryId outstandingQuery() const { return outstanding_; }
    SyncId  outstandingSync()  const { return syncOutstanding_; }
    std::size_t openBuys()     const { return buys_.size(); }
    bool checkingBuy(Operation op) const {
        auto it = buys_.find(op);
        return it != buys_.end() && it->second.checking;
    }
    std::size_t openRestores() const { return restoresAwaitingSync_.size() + restoresAwaitingQuery_.size(); }

    // ── Buy ──────────────────────────────────────────────────────────────

    // Both stores. A negative cache cannot tell us about another device.
    // Only a fresh, authoritative absence permits a non-consumable checkout,
    // and only within the original tap's lifetime.
    using Clock = std::chrono::steady_clock;
    // The tap has its own timeout, even if it spans more than one query.
    // Platform timers carry the operation id, so a late timer cannot cancel
    // a retry or a sheet that has already opened.
    Effects expireCheck(Operation op) {
        Effects e;
        auto it = buys_.find(op);
        if (it != buys_.end() && it->second.checking)
            finishBuy(it, failure(op, it->second.id, "ownershipUnconfirmed"), e);
        return e;
    }

    void resignActive() {
        for (auto& [_, b] : buys_) {
            if (!b.checking) continue;
            b.checkout = {};
        }
    }

    Effects beginBuy(Operation op, const std::string& id, BuyCallback cb,
                     std::function<void()> checkout, Clock::time_point now = Clock::now()) {
        Effects e;
        if (!known(id) || !catalogueKnown_) {
            e.calls.push_back({std::move(cb), failure(op, id, "unknownProduct")});
            return e;
        }
        // Ownership may have arrived between the offer and this call.
        if (types_.at(id) == Type::NonConsumable && owned(id)) {
            e.calls.push_back({std::move(cb), {.ok = true, .id = id, .error = {},
                                              .op = op, .alreadyOwned = true}});
            return e;
        }
        if (types_.at(id) == Type::NonConsumable && syncOutstanding_) {
            e.calls.push_back({std::move(cb), failure(op, id, "ownershipUnconfirmed")});
            return e;
        }
        if (!buys_.empty() && buys_.begin()->second.checking && now >= buys_.begin()->second.deadline)
            e.merge(expireCheck(buys_.begin()->first));
        if (!buys_.empty()) {
            // One purchase sheet at a time on both stores. A buy left open by a
            // lost callback settles on the next foreground (Android) or when
            // StoreKit's purchase() returns (Apple), so this cannot wedge.
            e.calls.push_back({std::move(cb), failure(op, id, "purchaseInProgress")});
            return e;
        }
        Buy& b = buys_[op];
        b.id = id;
        b.cb = std::move(cb);
        if (types_.at(id) != Type::NonConsumable) {
            e.launchPurchase = std::move(checkout);
            return e;
        }
        b.checking = true;
        b.checkout = std::move(checkout);
        b.deadline = now + std::chrono::milliseconds(kQueryTimeoutMs);
        b.settleAfter = freshQuery();
        // queryFinished schedules a follow-up only if this tap is still live.
        if (!outstanding_) ensureQuery(b.settleAfter, e);
        return e;
    }

    // The platform answered buy `op`. op == 0, or an op no longer open, is an
    // unsolicited report: a Purchased one still credits and completes any buy
    // still open for that product; anything else is ignored.
    Effects purchaseResult(Operation op, const std::string& id, PurchaseReport r) {
        Effects e;
        if (!known(id)) return e;
        const bool nonConsumable = types_.at(id) != Type::Consumable;
        if (r.outcome == PurchaseOutcome::Purchased && nonConsumable) credit(id, e);

        auto it = op ? buys_.find(op) : buys_.end();
        if (it == buys_.end() || it->second.id != id) {
            if (r.outcome == PurchaseOutcome::Purchased) completeBuysFor(id, e);
            return e;
        }
        switch (r.outcome) {
        case PurchaseOutcome::Purchased:
            finishBuy(it, {.ok = true, .id = id, .error = {}, .op = op}, e);
            break;
        case PurchaseOutcome::AlreadyOwned:
            // A resume query can predate this report. Always reconcile after
            // it, including when an earlier snapshot has credited the item.
            it->second.alreadyOwned = true;
            it->second.settleAfter = freshQuery();
            it->second.settleError = "alreadyOwned";
            ensureQuery(it->second.settleAfter, e);
            break;
        default:
            finishBuy(it, failure(op, id, r.error.empty() ? "failed" : r.error), e);
            break;
        }
        return e;
    }

    // A verified transaction nobody asked for (Transaction.updates, an
    // onPurchasesUpdated with no flow open).
    Effects liveTransaction(const std::string& id) {
        return purchaseResult(0, id, {PurchaseOutcome::Purchased, {}});
    }

    Effects revoked(const std::string& id) {
        Effects e;
        if (outstanding_) during_[id] = false;
        removed_.insert(id);
        if (live_.erase(id)) markChanged(e);
        return e;
    }

    // ── Restore ──────────────────────────────────────────────────────────

    // The callback runs once the set reflects the store: after a query that
    // started after this call (on Apple, after the sync and a query that
    // started after that). Restores made together share one query.
    Effects beginRestore(Operation op, RestoreCallback cb) {
        Effects e;
        if (!catalogueKnown_) {
            e.calls.push_back({std::move(cb), failure(op, {}, "noCatalogue")});
            return e;
        }
        if (opts_.restoreNeedsSync) {
            // A pre-sync walk is no longer a valid checkout guard. Do not
            // carry the tap over an authentication sheet, even on success.
            if (!buys_.empty()) e.merge(expireCheck(buys_.begin()->first));
            if (!syncOutstanding_) e.startSync = syncOutstanding_ = nextSync_++;
            restoresAwaitingSync_.push_back({op, std::move(cb), 0});
            return e;
        }
        // 🎯T243: a query that starts after the tap, with its own full timeout.
        // Riding an older outstanding query (the launch reconcile, perhaps held
        // while Play loads the app) would give the restore only what is left
        // of that query's time, and its answer predates the tap. A query that
        // an earlier restore started is shared: repeated taps get one query.
        const bool restoreQueryOut = std::any_of(
            restoresAwaitingQuery_.begin(), restoresAwaitingQuery_.end(),
            [&](const Waiter& w) { return outstanding_ && w.minQuery == outstanding_; });
        const QueryId need = restoreQueryOut ? outstanding_ : freshQuery();
        restoresAwaitingQuery_.push_back({op, std::move(cb), need});
        ensureQuery(need, e);
        return e;
    }

    // Apple: AppStore.sync answered (or timed out). A stale failure changes
    // nothing. A stale success is a sync that outlived its timeout: the
    // store may know more now, so walk again.
    Effects syncFinished(SyncId id, bool ok, const std::string& error) {
        Effects e;
        if (id == 0) return e;
        if (id != syncOutstanding_) {
            if (ok && catalogueKnown_ && failedSyncs_.erase(id)) ensureQuery(freshQuery(), e);
            return e;
        }
        if (!ok) failedSyncs_.insert(id);
        e.checkFinished = true;
        syncOutstanding_ = 0;
        auto waiting = std::move(restoresAwaitingSync_);
        restoresAwaitingSync_.clear();
        if (!ok) {
            for (auto& w : waiting) e.calls.push_back({std::move(w.cb), failure(w.op, {}, error)});
            return e;
        }
        const QueryId fresh = freshQuery();
        for (auto& w : waiting) restoresAwaitingQuery_.push_back({w.op, std::move(w.cb), fresh});
        if (!waiting.empty()) ensureQuery(fresh, e);
        return e;
    }

    // ── Query traffic ────────────────────────────────────────────────────

    // Never trust the product id of an unverified transaction. Even one
    // makes the walk incomplete, but other verified results still count.
    void queryUnverified(QueryId id) {
        if (id && id == outstanding_) unverified_ = true;
    }

    bool queryIncomplete() const { return unverified_; }

    void queryRevoked(QueryId id, const std::string& product) {
        if (id && id == outstanding_ && known(product)) revoked_.insert(product);
    }

    void queryPending(QueryId id, const std::string& product) {
        if (id && id == outstanding_ && known(product)) pendingPayments_.insert(product);
    }

    void queryCredit(QueryId id, const std::string& product) {
        if (id == 0 || id != outstanding_ || !known(product)) return;
        if (types_.at(product) == Type::Consumable) return;
        pending_.insert(product);
    }

    // Query `id` ended (ok, failed, or timed out). A stale id completes
    // nothing. On Apple, a walk that succeeds after its timeout starts another
    // unless one is already out; a late recovery walk does not start a third.
    Effects queryFinished(QueryId id, bool ok, const std::string& error,
                          QueryTrust trust = QueryTrust::AddOnly, Clock::time_point now = Clock::now()) {
        Effects e;
        if (id == 0) return e;
        if (id != outstanding_) {
            if (ok && opts_.restoreNeedsSync && failedQueries_.erase(id) && !outstanding_ &&
                id != recoveryQuery_) {
                ensureQuery(freshQuery(), e);
                recoveryQuery_ = e.startQuery;
            }
            return e;
        }
        if (!ok) failedQueries_.insert(id);
        e.checkFinished = true;
        outstanding_ = 0;
        const bool incomplete = std::exchange(unverified_, false);
        confirmed_ = ok && !incomplete &&
            (opts_.restoreNeedsSync ? trust == QueryTrust::StoreKitWalk : trust == QueryTrust::Full);
        // Play's only revocation signal is a confirmed answer that omits.
        const bool replace = confirmed_ && !opts_.restoreNeedsSync;
        pruned_ |= replace;
        const bool foundNothing = pending_.empty();
        EntitlementSet next = ok ? std::move(pending_) : live_;
        if (ok && !replace) next.insert(live_.begin(), live_.end());
        for (const auto& pid : revoked_) {
            next.erase(pid);
            removed_.insert(pid);
        }
        // Live events during the query are newer than its snapshot.
        for (const auto& [pid, has] : during_) {
            if (has) next.insert(pid); else next.erase(pid);
        }
        if (next != live_) {
            live_ = std::move(next);
            markChanged(e);
        }
        pending_.clear();
        revoked_.clear();
        during_.clear();

        const std::string why = error.empty() ? "queryFailed" : error;
        std::vector<Waiter> still;
        for (auto& w : restoresAwaitingQuery_) {
            if (w.minQuery > id) { still.push_back(std::move(w)); continue; }
            // An unconfirmed answer that found nothing cannot say "nothing to
            // restore": the store may not have loaded the purchase yet.
            const bool answered = ok && !incomplete && (confirmed_ || !foundNothing);
            const char* unavailable = incomplete ? "ownershipUnconfirmed" : kStoreNotReadyError;
            e.calls.push_back({std::move(w.cb), answered ? Result{.ok = true, .id = {}, .error = {}, .op = w.op}
                                                         : failure(w.op, {}, ok ? unavailable : why)});
        }
        restoresAwaitingQuery_ = std::move(still);

        for (auto it = buys_.begin(); it != buys_.end();) {
            Buy& b = it->second;
            const Operation op = it->first;
            if (b.checking && owned(b.id)) {
                // Even a launch query already in flight can prove ownership.
                it = finishBuy(it, {.ok = true, .id = b.id, .error = {}, .op = op}, e);
                continue;
            }
            if (b.checking && now >= b.deadline) {
                it = finishBuy(it, failure(op, b.id, "ownershipUnconfirmed"), e);
                continue;
            }
            if (b.settleAfter == 0 || b.settleAfter > id) { ++it; continue; }
            if (b.checking) {
                if (ok && includes(pendingPayments_, b.id)) {
                    it = finishBuy(it, failure(op, b.id, "pending"), e);
                } else if (!b.checkout || syncOutstanding_ || !confirmed_ || !coverageKnown(b.id)) {
                    it = finishBuy(it, failure(op, b.id, "ownershipUnconfirmed"), e);
                } else {
                    b.settleAfter = 0;
                    b.checking = false;
                    e.launchPurchase = std::exchange(b.checkout, {});
                    ++it;
                }
                continue;
            }
            // The store logs query diagnostics. Preserve the stable outcome
            // even if the follow-up query itself timed out or disconnected.
            Result r = owned(b.id) ? Result{.ok = true, .id = b.id, .error = {}, .op = op}
                                   : failure(op, b.id, b.settleError);
            it = finishBuy(it, std::move(r), e);
        }

        pendingPayments_.clear();
        QueryId need = 0;
        for (const auto& w : restoresAwaitingQuery_) need = need ? std::min(need, w.minQuery) : w.minQuery;
        for (const auto& [_, b] : buys_) {
            if (b.settleAfter) need = need ? std::min(need, b.settleAfter) : b.settleAfter;
        }
        if (rerun_ && (!need || rerun_ < need)) need = rerun_;
        rerun_ = 0;
        if (need) ensureQuery(need, e);
        return e;
    }

private:
    bool includes(const EntitlementSet& set, const std::string& id) const {
        if (set.contains(id)) return true;
        auto it = covers_.find(id);
        if (it == covers_.end()) return false;
        for (const auto& cover : it->second)
            if (known(cover) && types_.at(cover) == Type::NonConsumable && set.contains(cover)) return true;
        return false;
    }

    // An omitted legacy SKU would be invisible to a walk. Fail closed.
    bool coverageKnown(const std::string& id) const {
        auto it = covers_.find(id);
        if (it == covers_.end()) return true;
        for (const auto& cover : it->second)
            if (!known(cover) || types_.at(cover) != Type::NonConsumable) return false;
        return true;
    }

    struct Waiter {
        Operation       op = 0;
        RestoreCallback cb;
        QueryId         minQuery = 0;   // released by the first query with id >= this
    };
    struct Buy {
        std::string id;
        BuyCallback cb;
        QueryId     settleAfter = 0;    // nonzero: answer by ownership after this query
        std::string settleError;
        bool alreadyOwned = false;
        bool checking = false;  // still before checkout, even if the tap was interrupted
        std::function<void()> checkout;
        Clock::time_point deadline{};
    };

    static Result failure(Operation op, std::string id, std::string why) {
        return {.ok = false, .id = std::move(id), .error = std::move(why), .op = op};
    }

    // Saving is what reads an unreadable store again (persistGuarded).
    void retryStore(Effects& e) const {
        if (!storeUnread_) return;
        e.persist    = true;
        e.persistSet = live_;
    }

    // The id of a query that starts after now.
    QueryId freshQuery() const { return nextQuery_; }

    // Make sure a query with id >= need will run. One outstanding at most: an
    // older outstanding query is left to finish and another follows it.
    void ensureQuery(QueryId need, Effects& e) {
        if (!catalogueKnown_) return;
        if (outstanding_) {
            if (outstanding_ < need) rerun_ = rerun_ ? std::min(rerun_, need) : need;
            return;
        }
        outstanding_ = nextQuery_++;
        pending_.clear();
        during_.clear();
        e.startQuery = outstanding_;
    }

    void credit(const std::string& id, Effects& e) {
        if (outstanding_) during_[id] = true;
        removed_.erase(id);
        if (live_.insert(id).second) markChanged(e);
    }

    void markChanged(Effects& e) {
        e.persist    = true;
        e.persistSet = live_;
        e.changed    = true;
    }

    std::map<Operation, Buy>::iterator finishBuy(std::map<Operation, Buy>::iterator it, Result r, Effects& e) {
        r.alreadyOwned = it->second.alreadyOwned || (r.ok && it->second.checking);
        e.calls.push_back({std::move(it->second.cb), std::move(r)});
        return buys_.erase(it);
    }

    void completeBuysFor(const std::string& id, Effects& e) {
        for (auto it = buys_.begin(); it != buys_.end();) {
            if (it->second.id != id && !(it->second.checking && owned(it->second.id))) { ++it; continue; }
            const Operation op = it->first;
            it = finishBuy(it, {.ok = true, .id = it->second.id, .error = {}, .op = op}, e);
        }
    }

    LedgerOptions                          opts_;
    EntitlementSet                         live_;
    std::unordered_map<std::string, Type>  types_;
    std::unordered_map<std::string, std::vector<std::string>> covers_;
    bool                                   catalogueKnown_ = false;
    bool                                   confirmed_ = false;
    bool                                   unverified_ = false;
    EntitlementSet                         revoked_;
    bool                                   storeUnread_ = false;
    bool                                   pruned_ = false;    // a confirmed Play answer has arrived
    EntitlementSet                         removed_;           // revoked since launch
    std::unordered_set<QueryId>            failedQueries_;     // may still succeed late
    std::unordered_set<SyncId>             failedSyncs_;
    QueryId                                recoveryQuery_ = 0; // started by a late walk

    QueryId                                nextQuery_   = 1;
    QueryId                                outstanding_ = 0;
    QueryId                                rerun_       = 0;   // a query with id >= this must follow
    EntitlementSet                         pending_;           // credited by the outstanding query
    EntitlementSet                         pendingPayments_;   // not credited, do not sell again
    std::unordered_map<std::string, bool>  during_;            // live credit/revoke during it

    SyncId                                 nextSync_        = 1;
    SyncId                                 syncOutstanding_ = 0;

    std::map<Operation, Buy>               buys_;
    std::vector<Waiter>                    restoresAwaitingSync_;
    std::vector<Waiter>                    restoresAwaitingQuery_;
};

// The one way to disk. An unreadable store is read again first; while it
// stays unreadable nothing is written over it. `load` returns a read with
// `.unreadable()` and `.ids`; `save` writes a set; `run` carries out the
// Effects that bring a recovered set into the ledger (and persist it).
// Call with no lock held.
template <class Load, class Save, class Run>
void persistGuarded(EntitlementLedger& ledger, std::mutex& mu, const EntitlementSet& set,
                    Load load, Save save, Run run) {
    {
        std::unique_lock lock(mu);
        if (!ledger.storeUnread()) {
            lock.unlock();
            save(set);
            return;
        }
    }
    const auto read = load();
    if (read.unreadable()) {
        SPDLOG_WARN("ge::iap: save blocked, the entitlement store is still unreadable; "
                    "{} entitlement(s) held in memory only", set.size());
        return;
    }
    Effects e;
    {
        std::lock_guard lock(mu);
        e = ledger.storeRead(read.ids);
    }
    run(std::move(e));
}

// Carry out `e` in the documented order. `p` provides persist(set),
// startSync(id), startQuery(id), deliver(Effects::Call), changed() (which
// also invalidates the store UI) and storeChanged() (UI only). Call
// with no lock held: a platform may answer synchronously.
template <class Platform>
void runEffects(Effects&& e, Platform& p) {
    if (e.persist)    p.persist(e.persistSet);
    if (e.startSync)  p.startSync(e.startSync);
    if (e.startQuery) p.startQuery(e.startQuery);
    if (e.launchPurchase) e.launchPurchase();
    for (auto& c : e.calls) p.deliver(std::move(c));
    if (e.changed)    p.changed();
    else if (e.startSync || e.startQuery || e.checkFinished) p.storeChanged();
}

} // namespace ge::iap::detail
