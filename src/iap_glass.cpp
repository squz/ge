// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T219.4 GlassStore — see iap_glass.h for the model.

#include "iap_glass.h"

#include <ge/Protocol.h>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace ge::iap::detail {

// ── wire codec ─────────────────────────────────────────────────────────

namespace {

std::string_view clampString(std::string_view s) {
    return s.size() > wire::kIapMaxString ? s.substr(0, wire::kIapMaxString) : s;
}

void appendBytes(std::vector<std::uint8_t>& out, std::string_view s) {
    out.insert(out.end(), s.begin(), s.end());
}

// Read `len` bytes at `off` into a string; false when the payload is short.
bool readString(const std::uint8_t* p, std::size_t n, std::size_t& off,
                std::size_t len, std::string& out) {
    if (len > wire::kIapMaxString || off > n || n - off < len) return false;
    out.assign(reinterpret_cast<const char*>(p + off), len);
    off += len;
    return true;
}

std::uint8_t wireProductType(Type t) {
    switch (t) {
    case Type::NonConsumable:            return wire::kIapProductNonConsumable;
    case Type::Consumable:               return wire::kIapProductConsumable;
    case Type::AutoRenewingSubscription: return wire::kIapProductSubscription;
    }
    return wire::kIapProductNonConsumable;
}

} // namespace

std::vector<std::uint8_t> encodeIapRequest(std::uint8_t kind, std::uint8_t productType,
                                           std::uint32_t requestId, std::string_view productId,
                                           std::string_view title, std::string_view price) {
    productId = clampString(productId);
    title     = clampString(title);
    price     = clampString(price);
    wire::IapRequest h{};
    h.kind        = kind;
    h.productType = productType;
    h.requestId   = requestId;
    h.idLen       = static_cast<std::uint16_t>(productId.size());
    h.titleLen    = static_cast<std::uint16_t>(title.size());
    h.priceLen    = static_cast<std::uint16_t>(price.size());
    h.headerBytes = sizeof(h);
    std::vector<std::uint8_t> out(sizeof(h));
    std::memcpy(out.data(), &h, sizeof(h));
    appendBytes(out, productId);
    appendBytes(out, title);
    appendBytes(out, price);
    return out;
}

bool decodeIapRequest(const std::uint8_t* p, std::size_t n, IapRequestMsg& out) {
    if (!p || n < sizeof(wire::IapRequest)) return false;
    wire::IapRequest h{};
    std::memcpy(&h, p, sizeof(h));
    if (h.magic != wire::kIapRequestMagic || h.version < 1) return false;
    if (h.headerBytes < sizeof(h) || h.headerBytes > n) return false;
    std::size_t off = h.headerBytes;
    out.kind        = h.kind;
    out.productType = h.productType;
    out.requestId   = h.requestId;
    return readString(p, n, off, h.idLen, out.productId) &&
           readString(p, n, off, h.titleLen, out.title) &&
           readString(p, n, off, h.priceLen, out.price);
}

std::vector<std::uint8_t> encodeIapResult(std::uint8_t kind, std::uint8_t status,
                                          std::uint32_t requestId, std::string_view reason,
                                          const std::vector<std::string>& restored) {
    reason = clampString(reason);
    const std::size_t count = std::min<std::size_t>(restored.size(), wire::kIapMaxRestored);
    wire::IapResult h{};
    h.kind        = kind;
    h.status      = status;
    h.requestId   = requestId;
    h.reasonLen   = static_cast<std::uint16_t>(reason.size());
    h.count       = static_cast<std::uint16_t>(count);
    h.headerBytes = sizeof(h);
    std::vector<std::uint8_t> out(sizeof(h));
    std::memcpy(out.data(), &h, sizeof(h));
    appendBytes(out, reason);
    for (std::size_t i = 0; i < count; ++i) {
        const std::string_view id = clampString(restored[i]);
        const auto len = static_cast<std::uint16_t>(id.size());
        out.push_back(static_cast<std::uint8_t>(len & 0xFF));
        out.push_back(static_cast<std::uint8_t>(len >> 8));
        appendBytes(out, id);
    }
    return out;
}

bool decodeIapResult(const std::uint8_t* p, std::size_t n, IapResultMsg& out) {
    if (!p || n < sizeof(wire::IapResult)) return false;
    wire::IapResult h{};
    std::memcpy(&h, p, sizeof(h));
    if (h.magic != wire::kIapResultMagic || h.version < 1) return false;
    if (h.headerBytes < sizeof(h) || h.headerBytes > n) return false;
    if (h.count > wire::kIapMaxRestored) return false;
    std::size_t off = h.headerBytes;
    out.kind      = h.kind;
    out.status    = h.status;
    out.requestId = h.requestId;
    if (!readString(p, n, off, h.reasonLen, out.reason)) return false;
    out.restored.clear();
    for (std::uint16_t i = 0; i < h.count; ++i) {
        if (n - off < 2) return false;
        const std::size_t len = std::size_t(p[off]) | (std::size_t(p[off + 1]) << 8);
        off += 2;
        std::string id;
        if (!readString(p, n, off, len, id)) return false;
        out.restored.push_back(std::move(id));
    }
    return true;
}

// ── per-session state ──────────────────────────────────────────────────

namespace {

struct Pending {
    std::uint8_t kind = 0;
    std::string  productId;
    Type         type = Type::NonConsumable;
    std::function<void(Result)> cb;
};

struct SessionIap {
    GlassLink link;
    std::unordered_set<std::string> entitled;
    std::map<std::uint32_t, Pending> pending;
};

struct Hub {
    std::mutex mu;
    std::unordered_map<std::string, Product> catalogue;
    std::map<std::uint32_t, SessionIap> sessions;
    std::uint32_t nextRequest = 1;
};

Hub& hub() {
    static Hub h;
    return h;
}

// The session a Context-less call acts on: the sole bound one. Caller holds
// hub().mu. On failure, `why` says what went wrong.
SessionIap* soleSession(std::uint32_t* sidOut, std::string& why) {
    auto& h = hub();
    if (h.sessions.size() == 1) {
        if (sidOut) *sidOut = h.sessions.begin()->first;
        return &h.sessions.begin()->second;
    }
    why = h.sessions.empty()
              ? "no stream session is bound (the player has not attached yet)"
              : "ambiguous: " + std::to_string(h.sessions.size()) +
                    " stream sessions share this process";
    return nullptr;
}

void fireNow(const std::function<void(Result)>& cb, Result r) {
    if (cb) cb(std::move(r));
}

Result failure(const std::string& id, std::string why) {
    return {.ok = false, .id = id, .error = std::move(why)};
}

struct GlassStore : Store {
    void setCatalogue(std::vector<Product> next) override {
        std::unique_lock lock(hub().mu);
        bool added = false;
        for (auto& p : next) {
            auto [it, inserted] = hub().catalogue.try_emplace(p.id, p);
            added |= inserted;
            if (!inserted && it->second.type != p.type) {
                SPDLOG_ERROR("ge::iap(glass): product '{}' re-registered with a "
                             "different type — keeping the first", p.id);
            }
        }
        lock.unlock();
        if (added) notifyStoreChanged();
    }

    bool owned(const std::string& id) const override {
        return ownership(id) == Ownership::Owned;
    }

    Ownership ownership(const std::string& id) const override {
        std::lock_guard lock(hub().mu);
        std::string why;
        const SessionIap* s = soleSession(nullptr, why);
        if (!s) return Ownership::Unavailable;
        auto status = simulatedOwnership(hub().catalogue, s->entitled, id);
        if (status == Ownership::Unowned)
            for (const auto& [_, p] : s->pending)
                if (p.kind == wire::kIapKindRestore) return Ownership::Checking;
        return status;
    }

    std::vector<LocalisedProduct> products() const override {
        std::lock_guard lock(hub().mu);
        std::vector<LocalisedProduct> out;
        out.reserve(hub().catalogue.size());
        for (const auto& [id, p] : hub().catalogue) {
            out.push_back({
                .id          = id,
                .title       = p.title.empty() ? id : p.title,
                .description = "(simulated) " + id,
                .price       = p.price.empty() ? "$0.99" : p.price,
                .currency    = "USD",
            });
        }
        return out;
    }

    void buy(Operation op, const std::string& id, BuyCallback cb) override {
        std::uint32_t sid = 0, req = 0;
        GlassLink link;
        std::vector<std::uint8_t> payload;
        {
            std::unique_lock lock(hub().mu);
            auto answer = [&](Result r) {
                lock.unlock();  // callbacks may immediately read owned()
                r.op = op;
                fireNow(cb, std::move(r));
            };
            auto pit = hub().catalogue.find(id);
            if (pit == hub().catalogue.end()) {
                return answer(failure(id, "unknown product"));
            }
            std::string why;
            SessionIap* s = soleSession(&sid, why);
            if (!s) return answer(failure(id, "cannot buy on a stream server: " + why));
            if (pit->second.type == Type::NonConsumable) {
                const auto status = simulatedOwnership(hub().catalogue, s->entitled, id);
                if (status == Ownership::Owned)
                    return answer({.ok = true, .id = id, .error = {}, .op = op, .alreadyOwned = true});
                if (status == Ownership::Unavailable) return answer(failure(id, "ownershipUnconfirmed"));
            }
            for (const auto& [_, p] : s->pending) {
                if (p.kind == wire::kIapKindRestore && pit->second.type == Type::NonConsumable)
                    return answer(failure(id, "ownershipUnconfirmed"));
                if (p.kind == wire::kIapKindBuy) {
                    return answer(failure(id, "a purchase is already awaiting the player"));
                }
            }
            link = s->link;
            const Product& prod = pit->second;
            req = hub().nextRequest++;
            payload = encodeIapRequest(wire::kIapKindBuy, wireProductType(prod.type), req, id,
                                       prod.title.empty() ? id : prod.title,
                                       prod.price.empty() ? "$0.99" : prod.price);
            s->pending[req] = {.kind = wire::kIapKindBuy, .productId = id,
                               .type = prod.type, .cb = std::move(cb)};
        }
        // Link calls happen outside the hub lock: ServerSession takes its own
        // locks, and the wire thread that delivers results takes them first.
        std::string why;
        if (!link.glassSupportsIap || !link.glassSupportsIap()) {
            why = "the stream player cannot confirm purchases (it did not advertise "
                  "kStreamFeatIap) — nothing was granted";
        } else if (!link.send || !link.send(payload)) {
            why = "no stream player is attached — nothing was granted";
        }
        if (why.empty()) {
            SPDLOG_INFO("ge::iap(glass): session {} buy '{}' → request {} sent to the player",
                        sid, id, req);
            return;
        }
        SPDLOG_WARN("ge::iap(glass): session {} buy '{}' failed: {}", sid, id, why);
        BuyCallback failed;
        {
            std::lock_guard lock(hub().mu);
            auto sit = hub().sessions.find(sid);
            if (sit == hub().sessions.end()) return;
            auto it = sit->second.pending.find(req);
            if (it == sit->second.pending.end()) return;
            failed = std::move(it->second.cb);
            sit->second.pending.erase(it);
        }
        fireNow(failed, failure(id, why));
    }

    void restore(Operation, RestoreCallback cb) override {
        std::uint32_t sid = 0, req = 0;
        GlassLink link;
        std::vector<std::uint8_t> payload;
        {
            std::unique_lock lock(hub().mu);
            std::string why;
            SessionIap* s = soleSession(&sid, why);
            if (!s) {
                lock.unlock();  // restore callbacks read owned(), even on failure
                return fireNow(cb, failure({}, "cannot restore on a stream server: " + why));
            }
            link = s->link;
            req = hub().nextRequest++;
            payload = encodeIapRequest(wire::kIapKindRestore, 0, req, {}, {}, {});
            s->pending[req] = {.kind = wire::kIapKindRestore, .cb = std::move(cb)};
        }
        notifyStoreChanged();
        std::string why;
        if (!link.glassSupportsIap || !link.glassSupportsIap()) {
            why = "the stream player cannot restore purchases (it did not advertise "
                  "kStreamFeatIap)";
        } else if (!link.send || !link.send(payload)) {
            why = "no stream player is attached";
        }
        if (why.empty()) {
            SPDLOG_INFO("ge::iap(glass): session {} restore → request {} sent to the player",
                        sid, req);
            return;
        }
        SPDLOG_WARN("ge::iap(glass): session {} restore failed: {}", sid, why);
        RestoreCallback failed;
        {
            std::lock_guard lock(hub().mu);
            auto sit = hub().sessions.find(sid);
            if (sit == hub().sessions.end()) return;
            auto it = sit->second.pending.find(req);
            if (it == sit->second.pending.end()) return;
            failed = std::move(it->second.cb);
            sit->second.pending.erase(it);
        }
        fireNow(failed, failure({}, why));
        notifyStoreChanged();
    }

    // Dev surface (DebugPanel): authoritative on the sole session's set, the
    // same as StubStore. It never reaches the glass.
    void testingSetOwned(const std::string& id, bool yes) override {
        std::lock_guard lock(hub().mu);
        std::string why;
        if (SessionIap* s = soleSession(nullptr, why)) {
            if (yes) s->entitled.insert(id);
            else     s->entitled.erase(id);
        } else {
            SPDLOG_WARN("ge::iap(glass): testing::setOwned('{}') ignored: {}", id, why);
        }
    }

    void testingClearAll() override {
        std::lock_guard lock(hub().mu);
        std::string why;
        if (SessionIap* s = soleSession(nullptr, why)) s->entitled.clear();
    }
};

// Deliver a callback on the game thread via the session's link (or inline
// when the link has no poster, e.g. in unit tests).
void deliver(const GlassLink& link, std::function<void(Result)> cb, Result r) {
    if (!cb) return;
    if (link.post) {
        link.post([cb = std::move(cb), r = std::move(r)]() mutable { cb(std::move(r)); });
    } else {
        cb(std::move(r));
    }
}

} // namespace

std::unique_ptr<Store> makeGlassStore() { return std::make_unique<GlassStore>(); }

void glassBindSession(std::uint32_t sessionId, GlassLink link) {
    std::lock_guard lock(hub().mu);
    hub().sessions[sessionId].link = std::move(link);
    SPDLOG_INFO("ge::iap(glass): session {} bound — purchases go to its player", sessionId);
}

void glassUnbindSession(std::uint32_t sessionId) {
    SessionIap gone;
    {
        std::lock_guard lock(hub().mu);
        auto it = hub().sessions.find(sessionId);
        if (it == hub().sessions.end()) return;
        gone = std::move(it->second);
        hub().sessions.erase(it);
    }
    for (const auto& [req, p] : gone.pending) {
        if (gone.link.send) {
            gone.link.send(encodeIapRequest(wire::kIapKindCancel, 0, req, p.productId, {}, {}));
        }
        SPDLOG_WARN("ge::iap(glass): session {} ended with request {} ('{}') open — "
                    "cancelled on the player, callback dropped", sessionId, req, p.productId);
    }
}

void glassOnGlassLost(std::uint32_t sessionId) {
    GlassLink link;
    std::map<std::uint32_t, Pending> open;
    {
        std::lock_guard lock(hub().mu);
        auto it = hub().sessions.find(sessionId);
        if (it == hub().sessions.end()) return;
        link = it->second.link;
        open.swap(it->second.pending);
    }
    for (auto& [req, p] : open) {
        SPDLOG_WARN("ge::iap(glass): session {} request {} ('{}') failed: the player "
                    "detached before answering", sessionId, req, p.productId);
        deliver(link, std::move(p.cb),
                failure(p.productId, "the stream player detached before answering — "
                                     "nothing was granted"));
    }
}

void glassOnResult(std::uint32_t sessionId, const std::uint8_t* payload, std::size_t n) {
    IapResultMsg msg;
    if (!decodeIapResult(payload, n, msg)) {
        SPDLOG_WARN("ge::iap(glass): session {} malformed SP2p ({} bytes) — ignored",
                    sessionId, n);
        return;
    }
    GlassLink link;
    Pending p;
    Result r;
    bool changed = false;
    {
        std::lock_guard lock(hub().mu);
        auto sit = hub().sessions.find(sessionId);
        if (sit == hub().sessions.end()) {
            SPDLOG_WARN("ge::iap(glass): SP2p for unbound session {} — ignored", sessionId);
            return;
        }
        SessionIap& s = sit->second;
        auto it = s.pending.find(msg.requestId);
        if (it == s.pending.end() || it->second.kind != msg.kind) {
            SPDLOG_WARN("ge::iap(glass): session {} SP2p for unknown request {} (kind {}) — "
                        "ignored, nothing granted", sessionId, msg.requestId, msg.kind);
            return;
        }
        p = std::move(it->second);
        s.pending.erase(it);
        link = s.link;
        const auto before = s.entitled;

        if (p.kind == wire::kIapKindBuy) {
            switch (msg.status) {
            case wire::kIapStatusPurchased:
                if (p.type != Type::Consumable) s.entitled.insert(p.productId);
                r = {.ok = true, .id = p.productId, .error = {}};
                break;
            case wire::kIapStatusCancelled:
                r = failure(p.productId, "cancelled on the player");
                break;
            default:
                r = failure(p.productId, msg.reason.empty()
                                             ? "the player reported a failure"
                                             : "player: " + msg.reason);
                break;
            }
            SPDLOG_INFO("ge::iap(glass): session {} buy '{}' request {} → {} (owned={})",
                        sessionId, p.productId, msg.requestId,
                        r.ok ? "purchased" : r.error, s.entitled.contains(p.productId));
        } else if (p.kind == wire::kIapKindRestore && msg.status == wire::kIapStatusRestored) {
            // Clear-then-populate (🎯T126): the glass's ledger is the account
            // of record. Consumables are never restorable; unknown ids are
            // not this game's catalogue.
            s.entitled.clear();
            std::string list;
            for (const auto& id : msg.restored) {
                auto cit = hub().catalogue.find(id);
                if (cit == hub().catalogue.end() || cit->second.type == Type::Consumable) {
                    SPDLOG_WARN("ge::iap(glass): session {} restore: '{}' is not a "
                                "restorable catalogue product — skipped", sessionId, id);
                    continue;
                }
                s.entitled.insert(id);
                list += (list.empty() ? "" : ",") + id;
            }
            r = {.ok = true, .id = {}, .error = {}};
            SPDLOG_INFO("ge::iap(glass): session {} restore request {} → owned=[{}]",
                        sessionId, msg.requestId, list);
        } else {
            r = failure({}, msg.reason.empty() ? "the player could not restore"
                                               : "player: " + msg.reason);
            SPDLOG_WARN("ge::iap(glass): session {} restore request {} failed: {}",
                        sessionId, msg.requestId, r.error);
        }
        changed = before != s.entitled;
    }
    deliver(link, std::move(p.cb), std::move(r));
    if (changed) {
        // 🎯T241: the same entitlement-change signal the device stores give.
        if (link.post) link.post([] { notifyEntitlementsChanged(); });
        else           notifyEntitlementsChanged();
    } else if (p.kind == wire::kIapKindRestore) {
        if (link.post) link.post([] { notifyStoreChanged(); });
        else           notifyStoreChanged();
    }
}

void glassResetForTest() {
    std::lock_guard lock(hub().mu);
    hub().catalogue.clear();
    hub().sessions.clear();
    hub().nextRequest = 1;
}

} // namespace ge::iap::detail
