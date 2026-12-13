// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T219.4 GlassStore: a stream-server build's ge::iap. The fake glass below
// stands in for ServerSession + the player: it records the SP2P payloads the
// store sends and answers with SP2p payloads built by the same codec.

#include "iap_glass.h"

#include <doctest.h>
#include <ge/Protocol.h>

#include <cstring>
#include <optional>
#include <string>
#include <vector>

namespace iap    = ge::iap;
namespace detail = ge::iap::detail;

namespace {

constexpr iap::Operation kOp = 1;

struct FakeGlass {
    bool capable  = true;
    bool attached = true;
    std::vector<detail::IapRequestMsg> sent;
    std::vector<std::function<void()>> posted;  // game-thread queue

    detail::GlassLink link() {
        detail::GlassLink l;
        l.glassSupportsIap = [this] { return capable; };
        l.send = [this](const std::vector<std::uint8_t>& p) {
            if (!attached) return false;
            detail::IapRequestMsg m;
            REQUIRE(detail::decodeIapRequest(p.data(), p.size(), m));
            sent.push_back(m);
            return true;
        };
        l.post = [this](std::function<void()> fn) { posted.push_back(std::move(fn)); };
        return l;
    }

    void runGameThread() {
        auto q = std::move(posted);
        posted.clear();
        for (auto& f : q) f();
    }
};

struct Fixture {
    std::unique_ptr<detail::Store> store = detail::makeGlassStore();
    FakeGlass glass;
    static constexpr std::uint32_t kSid = 7;

    Fixture() {
        detail::glassResetForTest();
        store->setCatalogue({
            {.id = "pro", .type = iap::Type::NonConsumable, .title = "TiltBuggy Pro",
             .price = "$2.99"},
            {.id = "boost", .type = iap::Type::Consumable},
        });
        detail::glassBindSession(kSid, glass.link());
    }
    ~Fixture() { detail::glassResetForTest(); }

    void answer(std::uint8_t status, std::string_view reason = {},
                const std::vector<std::string>& restored = {}) {
        REQUIRE_FALSE(glass.sent.empty());
        const auto& req = glass.sent.back();
        const auto p = detail::encodeIapResult(req.kind, status, req.requestId, reason, restored);
        detail::glassOnResult(kSid, p.data(), p.size());
    }
};

} // namespace

TEST_CASE("iap glass: codec round-trips request and result") {
    const auto rq = detail::encodeIapRequest(wire::kIapKindBuy,
                                             wire::kIapProductConsumable, 42, "pro",
                                             "Pro unlock", "$1.99");
    detail::IapRequestMsg m;
    REQUIRE(detail::decodeIapRequest(rq.data(), rq.size(), m));
    CHECK(m.kind == wire::kIapKindBuy);
    CHECK(m.productType == wire::kIapProductConsumable);
    CHECK(m.requestId == 42);
    CHECK(m.productId == "pro");
    CHECK(m.title == "Pro unlock");
    CHECK(m.price == "$1.99");

    const auto rs = detail::encodeIapResult(wire::kIapKindRestore,
                                            wire::kIapStatusRestored, 9, "", {"pro", "x"});
    detail::IapResultMsg r;
    REQUIRE(detail::decodeIapResult(rs.data(), rs.size(), r));
    CHECK(r.requestId == 9);
    CHECK(r.restored == std::vector<std::string>{"pro", "x"});
}

TEST_CASE("iap glass: codec rejects truncated payloads and tolerates a larger header") {
    auto rq = detail::encodeIapRequest(wire::kIapKindBuy, 0, 1, "pro", "t", "p");
    detail::IapRequestMsg m;
    CHECK_FALSE(detail::decodeIapRequest(rq.data(), rq.size() - 1, m));
    CHECK_FALSE(detail::decodeIapRequest(rq.data(), sizeof(wire::IapRequest) - 1, m));

    // A future sender with a 4-byte-longer header: strings start later.
    wire::IapRequest h{};
    std::memcpy(&h, rq.data(), sizeof(h));
    h.headerBytes = sizeof(h) + 4;
    std::vector<std::uint8_t> grown(sizeof(h));
    std::memcpy(grown.data(), &h, sizeof(h));
    grown.insert(grown.end(), {0, 0, 0, 0});
    grown.insert(grown.end(), rq.begin() + sizeof(h), rq.end());
    REQUIRE(detail::decodeIapRequest(grown.data(), grown.size(), m));
    CHECK(m.productId == "pro");

    auto rs = detail::encodeIapResult(wire::kIapKindRestore, wire::kIapStatusRestored,
                                      1, "", {"pro"});
    detail::IapResultMsg r;
    CHECK_FALSE(detail::decodeIapResult(rs.data(), rs.size() - 1, r));
}

TEST_CASE("iap glass: buy sends the listing to the glass and Buy grants") {
    Fixture f;
    std::optional<iap::Result> got;
    f.store->buy(kOp, "pro", [&](iap::Result r) { got = r; });

    REQUIRE(f.glass.sent.size() == 1);
    CHECK(f.glass.sent[0].kind == wire::kIapKindBuy);
    CHECK(f.glass.sent[0].productId == "pro");
    CHECK(f.glass.sent[0].title == "TiltBuggy Pro");
    CHECK(f.glass.sent[0].price == "$2.99");
    CHECK_FALSE(got);                       // waits for the glass
    CHECK_FALSE(f.store->owned("pro"));     // nothing granted yet

    f.answer(wire::kIapStatusPurchased);
    CHECK(f.store->owned("pro"));
    CHECK_FALSE(got);                       // callback runs on the game thread
    f.glass.runGameThread();
    REQUIRE(got);
    CHECK(got->ok);
    CHECK(got->id == "pro");
}

TEST_CASE("iap glass: Cancel on the glass does not grant") {
    Fixture f;
    std::optional<iap::Result> got;
    f.store->buy(kOp, "pro", [&](iap::Result r) { got = r; });
    f.answer(wire::kIapStatusCancelled);
    f.glass.runGameThread();
    REQUIRE(got);
    CHECK_FALSE(got->ok);
    CHECK(got->error.find("cancelled") != std::string::npos);
    CHECK_FALSE(f.store->owned("pro"));
}

TEST_CASE("iap glass: a glass without the feature bit fails buy and grants nothing") {
    Fixture f;
    f.glass.capable = false;
    std::optional<iap::Result> got;
    f.store->buy(kOp, "pro", [&](iap::Result r) { got = r; });
    REQUIRE(got);  // synchronous failure
    CHECK_FALSE(got->ok);
    CHECK(got->error.find("kStreamFeatIap") != std::string::npos);
    CHECK(f.glass.sent.empty());
    CHECK_FALSE(f.store->owned("pro"));

    // A later answer for a request that never went out grants nothing.
    const auto p = detail::encodeIapResult(wire::kIapKindBuy,
                                           wire::kIapStatusPurchased, 1, "");
    detail::glassOnResult(Fixture::kSid, p.data(), p.size());
    CHECK_FALSE(f.store->owned("pro"));
}

TEST_CASE("iap glass: no session or no attached glass fails cleanly") {
    detail::glassResetForTest();
    auto store = detail::makeGlassStore();
    store->setCatalogue({{.id = "pro"}});
    std::optional<iap::Result> got;
    store->buy(kOp, "pro", [&](iap::Result r) { got = r; });
    REQUIRE(got);
    CHECK_FALSE(got->ok);
    CHECK_FALSE(store->owned("pro"));

    FakeGlass g;
    g.attached = false;
    detail::glassBindSession(1, g.link());
    got.reset();
    store->buy(kOp, "pro", [&](iap::Result r) { got = r; });
    REQUIRE(got);
    CHECK_FALSE(got->ok);
    CHECK(got->error.find("attached") != std::string::npos);
    detail::glassResetForTest();
}

TEST_CASE("iap glass: consumables complete but are never owned") {
    Fixture f;
    std::optional<iap::Result> got;
    f.store->buy(kOp, "boost", [&](iap::Result r) { got = r; });
    CHECK(f.glass.sent.back().productType == wire::kIapProductConsumable);
    f.answer(wire::kIapStatusPurchased);
    f.glass.runGameThread();
    REQUIRE(got);
    CHECK(got->ok);
    CHECK_FALSE(f.store->owned("boost"));
}

TEST_CASE("iap glass: a second buy while one awaits the glass fails") {
    Fixture f;
    f.store->buy(kOp, "pro", {});
    std::optional<iap::Result> got;
    f.store->buy(kOp, "pro", [&](iap::Result r) { got = r; });
    REQUIRE(got);
    CHECK_FALSE(got->ok);
    CHECK(f.glass.sent.size() == 1);
}

TEST_CASE("iap glass: restore reconciles to the glass's ledger") {
    Fixture f;
    f.store->testingSetOwned("stale", true);
    std::optional<iap::Result> got;
    f.store->restore(kOp, [&](iap::Result r) { got = r; });
    REQUIRE(f.glass.sent.size() == 1);
    CHECK(f.glass.sent[0].kind == wire::kIapKindRestore);
    // The ledger lists pro, a consumable (never restorable) and a stranger.
    f.answer(wire::kIapStatusRestored, {}, {"pro", "boost", "other_game_item"});
    f.glass.runGameThread();
    REQUIRE(got);
    CHECK(got->ok);
    CHECK(f.store->owned("pro"));
    CHECK_FALSE(f.store->owned("boost"));
    CHECK_FALSE(f.store->owned("other_game_item"));
    CHECK_FALSE(f.store->owned("stale"));
}

TEST_CASE("iap glass: the glass detaching fails the open request") {
    Fixture f;
    std::optional<iap::Result> got;
    f.store->buy(kOp, "pro", [&](iap::Result r) { got = r; });
    detail::glassOnGlassLost(Fixture::kSid);
    f.glass.runGameThread();
    REQUIRE(got);
    CHECK_FALSE(got->ok);
    CHECK_FALSE(f.store->owned("pro"));
    // A late Purchased for the abandoned request grants nothing.
    f.answer(wire::kIapStatusPurchased);
    CHECK_FALSE(f.store->owned("pro"));
}

TEST_CASE("iap glass: unbinding cancels the sheet on the glass") {
    Fixture f;
    f.store->buy(kOp, "pro", {});
    detail::glassUnbindSession(Fixture::kSid);
    REQUIRE(f.glass.sent.size() == 2);
    CHECK(f.glass.sent[1].kind == wire::kIapKindCancel);
    CHECK(f.glass.sent[1].requestId == f.glass.sent[0].requestId);
}

TEST_CASE("iap glass: entitlements are per session") {
    detail::glassResetForTest();
    auto store = detail::makeGlassStore();
    store->setCatalogue({{.id = "pro"}});
    FakeGlass a, b;
    detail::glassBindSession(1, a.link());
    detail::glassBindSession(2, b.link());
    // Context-less calls are ambiguous with two sessions: fail, never grant.
    std::optional<iap::Result> got;
    store->buy(kOp, "pro", [&](iap::Result r) { got = r; });
    REQUIRE(got);
    CHECK_FALSE(got->ok);
    CHECK(a.sent.empty());
    CHECK(b.sent.empty());

    // Session 2 leaves; session 1 is now the sole session and buys.
    detail::glassUnbindSession(2);
    store->buy(kOp, "pro", {});
    REQUIRE(a.sent.size() == 1);
    const auto p = detail::encodeIapResult(wire::kIapKindBuy,
                                           wire::kIapStatusPurchased,
                                           a.sent[0].requestId, "");
    // An answer arriving on the wrong session grants nothing there.
    detail::glassBindSession(2, b.link());
    detail::glassOnResult(2, p.data(), p.size());
    detail::glassUnbindSession(2);
    CHECK_FALSE(store->owned("pro"));
    detail::glassOnResult(1, p.data(), p.size());
    CHECK(store->owned("pro"));
    detail::glassResetForTest();
}

TEST_CASE("iap glass: restoring a covering bundle blocks duplicate simulated checkout") {
    Fixture f;
    f.store->setCatalogue({{.id = "pack", .coveredBy = {"pro", "legacy"}}});
    CHECK(f.store->ownership("unknown") == iap::Ownership::Unavailable);
    CHECK(f.store->ownership("pack") == iap::Ownership::Unavailable);
    std::optional<iap::Result> got;
    auto capture = [&](iap::Result r) { got = r; };
    f.store->buy(1, "pack", capture);
    REQUIRE(got);
    CHECK(got->error == "ownershipUnconfirmed");
    CHECK(f.glass.sent.empty());
    f.store->setCatalogue({{.id = "legacy"}});
    f.store->restore(2, {});
    CHECK(f.store->ownership("pack") == iap::Ownership::Checking);
    got.reset();
    f.store->buy(3, "pack", capture);
    REQUIRE(got);
    CHECK(got->error == "ownershipUnconfirmed");
    f.answer(wire::kIapStatusRestored, {}, {"legacy"});
    CHECK(f.store->owned("pack"));
    for (const auto& id : {"pack", "legacy"}) {
        got.reset();
        f.store->buy(4, id, [&](iap::Result r) {
            CHECK(f.store->owned(id));
            got = r;
        });
        REQUIRE(got);
        CHECK(got->ok);
        CHECK(got->alreadyOwned);
    }
    CHECK(f.glass.sent.size() == 1);
    f.store->testingSetOwned("legacy", false);
    CHECK(f.store->ownership("pack") == iap::Ownership::Unowned);
}

TEST_CASE("iap glass: an unbound restore can read ownership in its failure callback") {
    detail::glassResetForTest();
    auto store = detail::makeGlassStore();
    store->setCatalogue({{.id = "pack"}});
    int answers = 0;
    store->restore(kOp, [&](iap::Result r) {
        ++answers;
        CHECK_FALSE(r.ok);
        CHECK_FALSE(store->owned("pack"));
    });
    CHECK(answers == 1);
    detail::glassResetForTest();
}
