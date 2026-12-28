// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

// Optional, game-thread presentation policy for non-consumable purchases.
// This never grants access. Read the entitlement again before presenting it.
namespace ge::iap::feedback {

enum class Kind { Buy, Restore };
enum class Answer { Current, Late, Stale };

// Keep the UI backstop generous for interactive purchases. Apple Restore
// has its own shorter timeout (60 s for sync plus up to two 30 s walks).
// Play bounds each query (including reconnects) at 4 x 30 s.
inline constexpr float kAnswerTimeoutS = 300.f + 3 * 30.f;

// Queue even synchronous replies until begin() has recorded the returned
// operation id. Only the most recent unanswered call can still report late.
class Tracker {
public:
    bool busy() const { return current_ != 0; }
    std::optional<Kind> active() const { return busy() ? std::optional{kind_} : std::nullopt; }

    bool begin(Kind kind, std::uint64_t id) {
        if (busy() || !id) return false;
        late_ = 0;
        current_ = id;
        kind_ = kind;
        waited_ = 0;
        return true;
    }

    Answer finish(std::uint64_t id) {
        if (id && id == current_) {
            current_ = 0;
            return Answer::Current;
        }
        if (id && id == late_) {
            late_ = 0;
            return Answer::Late;
        }
        return Answer::Stale;
    }

    std::optional<Kind> tick(float dt, bool foreground) {
        if (!busy() || !foreground) return std::nullopt;
        waited_ += dt;
        if (waited_ < kAnswerTimeoutS) return std::nullopt;
        late_ = current_;
        current_ = 0;
        return kind_;
    }

private:
    std::uint64_t current_ = 0, late_ = 0;
    Kind kind_ = Kind::Buy;
    float waited_ = 0;
};

enum class StoreOutcome {
    Purchased, AlreadyOwned, OwnershipUnconfirmed, PurchaseCancelled, PurchasePending,
    PurchaseFailed, PurchaseUnconfirmed, PurchaseInProgress, RestoreInProgress,
    RestoreUnconfirmed, Restored, NothingToRestore, RestoreFailed, RestoreCancelled,
    PriceUnavailable, StoreLoading, StoreUnavailable, BillingUnavailable, ItemUnavailable,
    Confirmed
};

// Match only stable codes. Unknown provider diagnostics cannot affect the
// advice shown to players and are never interpolated into messages.
inline StoreOutcome failure(Kind kind, std::string_view code) {
    using enum StoreOutcome;
    if (code == "ownershipUnconfirmed" || code == "alreadyOwned") return OwnershipUnconfirmed;
    if (code == "userCancelled") return kind == Kind::Buy ? PurchaseCancelled : RestoreCancelled;
    if (code == "pending" || code == "deferred") return PurchasePending;
    if (code == "interrupted") return PurchaseUnconfirmed;
    if (code == "purchaseInProgress") return PurchaseInProgress;
    if (code == "productNotFetched") return PriceUnavailable;
    if (code == "storeNotReady") return StoreLoading;
    if (code == "billingUnavailable") return BillingUnavailable;
    if (kind == Kind::Restore && code == "timeout") return RestoreUnconfirmed;
    if (code == "serviceUnavailable" || code == "timeout") return StoreUnavailable;
    if (code == "itemUnavailable" || code == "unknownProduct") return ItemUnavailable;
    return kind == Kind::Buy ? PurchaseFailed : RestoreFailed;
}

inline StoreOutcome buyOutcome(bool ok, std::string_view error, bool alreadyOwned = false) {
    if (alreadyOwned) return ok ? StoreOutcome::AlreadyOwned : StoreOutcome::OwnershipUnconfirmed;
    return ok ? StoreOutcome::Purchased : failure(Kind::Buy, error);
}

inline StoreOutcome restoreOutcome(bool ok, std::string_view error, bool owned) {
    if (!ok) return failure(Kind::Restore, error);
    return owned ? StoreOutcome::Restored : StoreOutcome::NothingToRestore;
}

inline StoreOutcome timeoutOutcome(Kind kind) {
    return kind == Kind::Buy ? StoreOutcome::PurchaseUnconfirmed : StoreOutcome::RestoreUnconfirmed;
}

// Watch the affected product even after the message has been dismissed.
inline bool awaitingCredit(StoreOutcome outcome) {
    using enum StoreOutcome;
    return outcome == PurchasePending || outcome == PurchaseUnconfirmed ||
           outcome == OwnershipUnconfirmed || outcome == RestoreUnconfirmed;
}

inline StoreOutcome currentOutcome(StoreOutcome outcome, bool accessible) {
    using enum StoreOutcome;
    if (accessible && awaitingCredit(outcome)) return Confirmed;
    if (!accessible && (outcome == Purchased || outcome == AlreadyOwned ||
                        outcome == Restored || outcome == Confirmed)) return OwnershipUnconfirmed;
    return outcome;
}

// One bit per non-consumable (use bit 0 for a single unlock). A new
// operation can replace the active callback without losing older credits.
// Only take() discards watched bits, and only those now accessible.
class CreditWatch {
public:
    void watch(std::uint64_t products, std::uint64_t alreadyAccessible) {
        pending_ |= products & ~alreadyAccessible;
    }

    std::uint64_t take(std::uint64_t accessible) {
        const auto credited = pending_ & accessible;
        pending_ &= ~credited;
        return credited;
    }

private:
    std::uint64_t pending_ = 0;
};

// One per non-consumable. Snapshot access before calling the store (a
// synchronous purchase can grant it before begin receives the operation id).
// Deliver queued replies on the game thread. Only tick advances foreground time.
class Banner {
public:
    bool busy() const { return tracker_.busy(); }
    std::optional<StoreOutcome> outcome() const {
        // Only the tracker can keep progress visible. Even a store reply
        // saying another purchase is in progress is a timed message.
        if (auto active = tracker_.active(); active && !credited_)
            return *active == Kind::Buy ? StoreOutcome::PurchaseInProgress : StoreOutcome::RestoreInProgress;
        return shown_;
    }

    void begin(Kind kind, std::uint64_t id, bool owned) {
        if (!tracker_.begin(kind, id)) return;
        // A retry supersedes the late callback, but its credit can still arrive.
        if (timedOut_) watch_.watch(1, 0);
        timedOut_ = false;
        kind_ = kind;
        ownedAtStart_ = owned;
        credited_ = false;
        shown_.reset();
    }

    void reply(std::uint64_t id, bool ok, std::string_view error, bool alreadyOwned, bool owned) {
        using enum StoreOutcome;
        const auto answer = tracker_.finish(id);
        if (answer == Answer::Stale) return;
        timedOut_ = false; // a definitive late cancellation ends this wait
        const bool credit = watch_.take(owned);
        // An earlier approval may have resolved this retry (or timeout)
        // even if the store still thinks a sheet is open.
        if (credited_ && owned) return;
        auto result = kind_ == Kind::Buy ? buyOutcome(ok, error, alreadyOwned)
                                       : restoreOutcome(ok, error, owned);
        if (ok && !owned && kind_ == Kind::Buy) result = OwnershipUnconfirmed;
        if (awaitingCredit(result) || result == PurchaseInProgress) {
            if (owned) result = accessibleOutcome();
            else watch_.watch(1, 0);
        }
        // An explicit successful reply identifies what unlocked the item.
        show(credit && !ok ? Confirmed : result);
    }

    void tick(float dt, bool foreground, bool owned) {
        using enum StoreOutcome;
        if (!owned && (shown_ == Purchased || shown_ == AlreadyOwned ||
                       shown_ == Restored || shown_ == Confirmed)) shown_.reset();
        if (shown_ && foreground && (remaining_ -= dt) <= 0) shown_.reset();
        if (auto missed = tracker_.tick(dt, foreground)) {
            if (!owned) {
                if (!credited_) {
                    timedOut_ = true;
                    show(timeoutOutcome(*missed));
                }
            } else if (!credited_) show(accessibleOutcome());
        }
        if (watch_.take(owned) || (timedOut_ && owned)) {
            timedOut_ = false;
            credited_ = true;
            show(Confirmed);
        }
    }

    bool needsTime() const { return busy() || shown_.has_value(); }

private:
    StoreOutcome accessibleOutcome() const {
        return ownedAtStart_ ? StoreOutcome::AlreadyOwned : StoreOutcome::Confirmed;
    }
    void show(StoreOutcome result) {
        shown_ = result;
        remaining_ = 4.f; // foreground seconds to read a terminal banner
    }

    Tracker tracker_;
    CreditWatch watch_;
    Kind kind_ = Kind::Buy;
    bool ownedAtStart_ = false, credited_ = false, timedOut_ = false;
    std::optional<StoreOutcome> shown_;
    float remaining_ = 0;
};

struct Message {
    const char* title;
    const char* body = "";
    const char* brief = nullptr; // for a single-line banner that cannot fit the body
    const char* banner() const { return brief ? brief : title; }
};

inline Message message(StoreOutcome outcome) {
    using enum StoreOutcome;
    switch (outcome) {
    case Purchased: return {"Pack unlocked!"};
    case AlreadyOwned: return {"Good news!", "You already own this pack. No need to pay again.", "Pack already owned"};
    case Confirmed: return {"Purchase confirmed", "Your purchase is unlocked."};
    case PurchaseCancelled: return {"Purchase cancelled"};
    case RestoreCancelled: return {"Restore cancelled"};
    case PurchasePending: return {"Payment pending", "Your purchase unlocks when the payment goes through."};
    case PurchaseInProgress: return {"Purchase in progress", "Finish the purchase in the store or try again in a moment."};
    case RestoreInProgress: return {"Restore in progress", "We're checking your purchases. You can keep playing."};
    case PurchaseUnconfirmed:
    case OwnershipUnconfirmed:
        return {"Purchase not confirmed", "If you paid, tap Restore purchase to check again.", "Not confirmed. Try Restore."};
    case RestoreUnconfirmed:
        return {"Restore not confirmed", "The store hasn't answered yet. Try Restore purchase again.", "Not confirmed. Try Restore."};
    case Restored: return {"Purchase restored"};
    case NothingToRestore: return {"No purchases to restore"};
    case PriceUnavailable: return {"Price unavailable", "Try again in a moment.", "Price unavailable. Try later."};
    case StoreLoading: return {"Store still loading", "Try again in a minute.", "Store loading. Try later."};
    case StoreUnavailable: return {"Store unavailable", "Check your connection and try again.", "Store unreachable. Try again."};
    case BillingUnavailable: return {"Store unavailable", "The store is unavailable on this device. Please try again later.", "Store unavailable. Try later."};
    case ItemUnavailable: return {"Pack unavailable", "Please try again later.", "Pack unavailable. Try later."};
    case RestoreFailed: return {"Restore failed", "Please try again later."};
    case PurchaseFailed: return {"Purchase failed", "Please try again later."};
    }
    return {"Please try again later."};
}

} // namespace ge::iap::feedback
