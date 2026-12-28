// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T242 — the entitlement ledger both platform stores drive. The stores
// (iap_apple.mm, iap_android.cpp) don't compile on desktop; they hold no
// purchase state of their own and only translate platform events into the
// calls below, so the orderings that matter are pinned here: the review
// findings as named sequences, then a randomized walk over event orderings
// checked against a model of the store.

#include <doctest.h>
#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>

#include "iap_entitlement_file.h"
#include "iap_ledger.h"
#include "iap_play_billing.h"

#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <stdlib.h>   // mkdtemp
#include <unistd.h>

using ge::iap::Operation;
using ge::iap::Ownership;
using ge::iap::Result;
using ge::iap::Type;
using namespace ge::iap::detail;
using Set = EntitlementSet;

namespace {

constexpr LedgerOptions kApple{.restoreNeedsSync = true, .settleBuysOnForeground = false};
constexpr LedgerOptions kAndroid{.restoreNeedsSync = false, .settleBuysOnForeground = true};
// A Play query sent on connection 3 with that connection's product details,
// and one sent before any (🎯T245, playbilling::QueryBasis).
constexpr playbilling::QueryBasis kConfirmed{.sentEpoch = 3, .catalogueEpoch = 3, .currentEpoch = 3};
constexpr playbilling::QueryBasis kUnconfirmed{.sentEpoch = 3, .catalogueEpoch = 0, .currentEpoch = 3};

// Plays the store's part: carries out Effects the way runEffects does and
// records what it saw.
struct Rig {
    EntitlementLedger            L;
    QueryTrust                   complete;
    Set                          disk;        // what persist() last wrote
    int                          writes = 0;
    int                          changes = 0;
    int                          checkouts = 0;
    QueryId                      query = 0;   // started and not yet answered (by the rig)
    SyncId                       sync = 0;
    std::vector<QueryId>         queriesStarted;
    std::map<Operation, std::vector<Result>> answers;

    explicit Rig(LedgerOptions o, Set primed = {})
        : L(o), complete(o.restoreNeedsSync ? QueryTrust::StoreKitWalk : QueryTrust::Full) {
        L.prime(primed);
        disk = std::move(primed);
        L.setProduct("pro", Type::NonConsumable);
        L.setProduct("gold", Type::NonConsumable);
        L.setProduct("coins", Type::Consumable);
    }

    void apply(Effects e) {
        if (e.persist) { disk = e.persistSet; ++writes; }
        if (e.startSync) { REQUIRE(sync == 0); sync = e.startSync; }
        if (e.startQuery) {
            REQUIRE(query == 0);                    // never two queries outstanding
            query = e.startQuery;
            queriesStarted.push_back(query);
        }
        if (e.launchPurchase) e.launchPurchase();
        for (auto& c : e.calls) {
            answers[c.result.op].push_back(c.result);
            if (c.cb) c.cb(c.result);
        }
        if (e.changed) ++changes;
        CHECK(disk == L.set());                      // the disk never lags the live set
    }

    // Convenience drivers.
    void catalogue() { apply(L.catalogueMapped(true)); }
    void requestBuy(Operation op, const std::string& id = "pro",
                 EntitlementLedger::Clock::time_point now = EntitlementLedger::Clock::now()) {
        apply(L.beginBuy(op, id, {}, [this] { ++checkouts; }, now));
    }
    bool buy(Operation op, const std::string& id) {
        // Convenience for tests that start at the purchase sheet.
        REQUIRE(query == 0);
        int before = checkouts;
        requestBuy(op, id);
        if (query) finishQuery(L.set());
        return checkouts > before;
    }
    void restore(Operation op) { apply(L.beginRestore(op, {})); }
    void finishQuery(Set credits, bool ok = true, std::string err = {}) {
        finishQuery(std::move(credits), ok, std::move(err), complete);
    }
    void finishQuery(Set credits, bool ok, std::string err, QueryTrust trust) {
        const QueryId q = query;
        query = 0;
        for (const auto& id : credits) L.queryCredit(q, id);
        apply(L.queryFinished(q, ok, err, trust));
    }
    void finishAddOnly(Set credits) { finishQuery(std::move(credits), true, {}, QueryTrust::AddOnly); }
    void finishSync(bool ok = true, std::string err = {}) {
        const SyncId s = sync;
        sync = 0;
        apply(L.syncFinished(s, ok, err));
    }
    const Result& only(Operation op) {
        REQUIRE(answers[op].size() == 1);
        return answers[op].front();
    }
};

// A directory this test made, and the only place its files are.
struct TempDir {
    std::filesystem::path dir;
    TempDir() {
        std::string t = (std::filesystem::temp_directory_path() / "ge-iap-XXXXXX").string();
        REQUIRE(mkdtemp(t.data()) != nullptr);
        dir = t;
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
    std::string file(const char* name) const { return (dir / name).string(); }
};

void writeBytes(const std::string& path, const std::string& bytes) {
    std::ofstream(path, std::ios::binary) << bytes;
}

std::string readBytes(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

} // namespace

// ── Only positive evidence removes (🎯T247) ────────────────────────────────

TEST_CASE("T247: a verified revocation survives its walk timing out") {
    Rig r(kApple, {"pro", "gold"});
    r.catalogue();
    r.L.queryRevoked(r.query, "gold");
    r.finishQuery({}, false, "timeout");
    CHECK_FALSE(r.L.owned("gold"));
    CHECK(r.L.owned("pro"));
    CHECK(r.disk == Set{"pro"});
}

TEST_CASE("T247: an Apple sync that succeeds after its timeout walks again") {
    Rig r(kApple);
    r.catalogue();
    r.finishQuery({});
    r.restore(1);
    const SyncId slow = r.sync;
    r.finishSync(false, "timeout");
    CHECK(r.only(1).error == "timeout");
    r.apply(r.L.syncFinished(slow, true, {}));
    REQUIRE(r.query != 0);
    r.finishQuery({"pro"});
    CHECK(r.L.owned("pro"));
}

TEST_CASE("T247: an Apple walk that succeeds after its timeout walks again, once") {
    Rig r(kApple);
    r.catalogue();
    const QueryId slow = r.query;
    r.finishQuery({}, false, "timeout");
    r.apply(r.L.queryFinished(slow, true, {}));
    REQUIRE(r.query != 0);
    const QueryId recovery = r.query;
    r.finishQuery({}, false, "timeout");
    r.apply(r.L.queryFinished(recovery, true, {}));
    CHECK(r.query == 0);                         // an always-slow store does not loop
}

// ── Start-up and reconcile (🎯T126 / 🎯T206 / 🎯T211, carried over) ─────────

TEST_CASE("T206: priming starts nothing and owned() is right before any store event") {
    Rig r(kApple, {"pro"});
    r.apply(r.L.storeReady());
    CHECK(r.query == 0);                         // no catalogue yet: no query that could wipe the prime
    CHECK(r.L.owned("pro"));
}

TEST_CASE("T206: the launch query starts when the catalogue maps ids, and not for an empty catalogue") {
    Rig r(kAndroid, {"pro"});
    r.apply(r.L.catalogueMapped(false));
    CHECK(r.query == 0);
    r.catalogue();
    CHECK(r.query != 0);
}

TEST_CASE("T247: an empty offline launch after reinstall preserves the Keychain purchase until revoked") {
    Rig r(kApple, {"pro"});
    r.catalogue();
    r.apply(r.L.queryFinished(std::exchange(r.query, 0), true, {}));
    CHECK(r.L.owned("pro"));
    CHECK(r.disk == Set{"pro"});
    CHECK(r.writes == 0);
    CHECK(r.changes == 0);
    r.apply(r.L.revoked("pro"));
    CHECK_FALSE(r.L.owned("pro"));
    CHECK(r.disk.empty());
    CHECK(r.writes == 1);
}

TEST_CASE("T247: no Apple walk prunes by omission, even the one after a restore") {
    Rig r(kApple, {"pro"});
    r.catalogue();
    r.restore(1);
    r.finishSync();
    r.finishQuery({"gold"}); // pre-sync, even though it finished after sync
    CHECK(r.disk == Set{"pro", "gold"});
    REQUIRE(r.query != 0);
    SUBCASE("confirmed empty: another account, or an empty answer") {
        r.finishQuery({});
        CHECK(r.disk == Set{"pro", "gold"});
        CHECK(r.only(1).ok);
    }
    SUBCASE("confirmed partial") {
        r.finishQuery({"gold"});
        CHECK(r.disk == Set{"pro", "gold"});
        CHECK(r.only(1).ok);
    }
    SUBCASE("offline again") {
        r.finishAddOnly({});
        CHECK_FALSE(r.only(1).ok);
        CHECK(r.disk == Set{"pro", "gold"});
    }
    SUBCASE("one unverified result") {
        r.L.queryUnverified(r.query);
        r.finishQuery({});
        CHECK_FALSE(r.only(1).ok);
        CHECK(r.disk == Set{"pro", "gold"});
    }
    r.apply(r.L.liveTransaction("pro"));
    r.apply(r.L.foreground());
    r.finishQuery({});
    CHECK(r.L.owned("pro"));
}

TEST_CASE("T247: reconnect recovers an erased purchase even during the offline launch walk") {
    Rig r(kApple);
    r.catalogue();
    const auto launch = r.query;
    r.apply(r.L.reconnected());
    r.finishAddOnly({});
    REQUIRE(r.query > launch);
    r.finishQuery({"pro"});
    CHECK(r.L.ownership("pro") == Ownership::Owned);
    CHECK(r.disk == Set{"pro"});
    CHECK(r.changes == 1);
}

TEST_CASE("T126: a verified refund in an ordinary walk prunes and persists") {
    Rig r(kApple, {"pro", "gold"});
    r.catalogue();
    r.L.queryRevoked(r.query, "gold");
    r.finishQuery({"pro"});
    CHECK(r.L.owned("pro"));
    CHECK_FALSE(r.L.owned("gold"));
    CHECK(r.disk == Set{"pro"});
    CHECK(r.changes == 1);
}

TEST_CASE("T126: a query that re-credits the same set changes nothing and writes nothing") {
    Rig r(kAndroid, {"pro"});
    r.catalogue();
    r.finishQuery({"pro"});
    CHECK(r.writes == 0);
    CHECK(r.changes == 0);
}

TEST_CASE("T206: a later setCatalogue that maps new ids reconciles again") {
    Rig r(kAndroid);
    r.catalogue();
    r.finishQuery({});
    r.apply(r.L.catalogueMapped(true));
    CHECK(r.query != 0);
}

TEST_CASE("consumables never enter the set, from a purchase or a query") {
    Rig r(kAndroid);
    r.catalogue();
    r.finishQuery({"coins"});
    CHECK(r.buy(1, "coins"));
    r.apply(r.L.purchaseResult(1, "coins", {PurchaseOutcome::Purchased, {}}));
    CHECK(r.only(1).ok);
    CHECK_FALSE(r.L.owned("coins"));
}

// ── Finding 1: iOS live updates (Ask to Buy, pending, revocation) ────────────

TEST_CASE("finding 1: a pending purchase approved later on Transaction.updates unlocks and persists") {
    Rig r(kApple);
    r.catalogue();
    r.finishQuery({});
    REQUIRE(r.buy(7, "pro"));
    r.apply(r.L.purchaseResult(7, "pro", {PurchaseOutcome::Pending, "pending"}));
    CHECK_FALSE(r.only(7).ok);
    CHECK(r.only(7).error == "pending");
    CHECK_FALSE(r.L.owned("pro"));

    // No entitlement query is running: the old store dropped this on the floor.
    r.apply(r.L.liveTransaction("pro"));
    CHECK(r.L.owned("pro"));
    CHECK(r.disk == Set{"pro"});                 // persisted before Swift finishes the transaction
    CHECK(r.changes == 1);                       // onEntitlementsChanged fires
    CHECK(r.answers[7].size() == 1);             // the buy is not answered twice
}

TEST_CASE("finding 1: an approval landing mid-query survives a query snapshot that lacks it") {
    Rig r(kApple);
    r.catalogue();                               // launch query in flight
    r.apply(r.L.liveTransaction("pro"));
    r.finishQuery({});                           // snapshot taken before the approval
    CHECK(r.L.owned("pro"));
    CHECK(r.disk == Set{"pro"});
}

TEST_CASE("finding 1: a revocation on Transaction.updates removes and persists at once") {
    Rig r(kApple, {"pro"});
    r.catalogue();
    r.finishQuery({"pro"});
    r.apply(r.L.revoked("pro"));
    CHECK_FALSE(r.L.owned("pro"));
    CHECK(r.disk.empty());
}

TEST_CASE("finding 1: a revocation during a query beats the query's stale snapshot") {
    Rig r(kApple, {"pro"});
    r.catalogue();
    r.apply(r.L.revoked("pro"));
    r.finishQuery({"pro"});
    CHECK_FALSE(r.L.owned("pro"));
}

// ── Finding 2: Android offline relaunch ──────────────────────────────────────

TEST_CASE("finding 2: ownership survives a relaunch with the store unreachable") {
    const TempDir tmp;
    const std::string path = tmp.file("relaunch");

    {   // First run: buy, persist through the store's file.
        Rig r(kAndroid);
        r.catalogue();
        r.finishQuery({});
        REQUIRE(r.buy(1, "pro"));
        r.apply(r.L.purchaseResult(1, "pro", {PurchaseOutcome::Purchased, {}}));
        REQUIRE(saveEntitlementFile(path, r.disk).empty());
    }
    {   // Relaunch offline: prime before gameplay, then every store call fails.
        auto read = loadEntitlementFile(path);
        REQUIRE(read.error.empty());
        Rig r(kAndroid, read.ids);
        CHECK(r.L.owned("pro"));                 // frame 0, before Play answers
        r.catalogue();
        r.finishQuery({}, false, "serviceUnavailable");
        CHECK(r.L.owned("pro"));                 // a failed query keeps the set
        r.apply(r.L.foreground());
        r.finishQuery({}, false, "timeout");
        CHECK(r.L.owned("pro"));
        CHECK(r.writes == 0);
    }
}

TEST_CASE("finding 2: the entitlement file round-trips") {
    const TempDir tmp;
    const std::string path = tmp.file("entitlements");
    CHECK(loadEntitlementFile(path).ids.empty());
    CHECK(loadEntitlementFile(path).error.empty());

    REQUIRE(saveEntitlementFile(path, {"pro", "gold"}).empty());
    CHECK(loadEntitlementFile(path).ids == Set{"pro", "gold"});
    REQUIRE(saveEntitlementFile(path, {}).empty());
    CHECK(loadEntitlementFile(path).ids.empty());
    CHECK_FALSE(std::filesystem::exists(path + ".tmp"));
    CHECK_FALSE(saveEntitlementFile("/nonexistent-dir/x", {"pro"}).empty());
}

TEST_CASE("T247: a damaged entitlement file is moved aside and the store heals") {
    for (const std::string bytes : {std::string("garbage\npro\n"), std::string(),
                                    std::string("ge.iap.entitlements v9\npro\n")}) {
        CAPTURE(bytes);
        const TempDir tmp;
        const std::string path = tmp.file("entitlements");
        writeBytes(path, bytes);
        const auto read = loadEntitlementFile(path);
        CHECK_FALSE(read.unreadable());
        CHECK(read.ids.empty());
        CHECK(std::filesystem::exists(path + ".damaged"));
        CHECK(readBytes(path + ".damaged") == bytes);
        REQUIRE(saveEntitlementFile(path, {"gold"}).empty());
        CHECK(loadEntitlementFile(path).ids == Set{"gold"});
    }
}

TEST_CASE("T247: a damaged file that cannot be moved aside is kept") {
    const TempDir tmp;
    const std::string path = tmp.file("entitlements");
    writeBytes(path, "garbage\n");
    std::filesystem::create_directories(path + ".damaged/occupied");
    CHECK(loadEntitlementFile(path).unreadable());
    CHECK(readBytes(path) == "garbage\n");
}

// ── Finding 3: repeated restores while disconnected ──────────────────────────

TEST_CASE("finding 3: three restores while disconnected share one query and all get an answer") {
    Rig r(kAndroid, {"pro"});
    r.catalogue();
    r.finishQuery({"pro"});

    r.restore(10);
    r.restore(11);
    r.restore(12);
    CHECK(r.queriesStarted.size() == 2);         // launch + one coalesced restore query
    r.finishQuery({}, false, "timeout");         // Play never connected
    for (Operation op : {10, 11, 12}) {
        CHECK_FALSE(r.only(op).ok);
        CHECK(r.only(op).error == "timeout");
    }
    CHECK(r.L.owned("pro"));                     // failure keeps the set
    CHECK(r.L.openRestores() == 0);              // nothing left queued

    // The next restore works normally once Play is back.
    r.restore(13);
    r.finishQuery({"pro"});
    CHECK(r.only(13).ok);
}

TEST_CASE("T243: an Android restore made while the launch query is held gets its own query and full wait") {
    Rig r(kAndroid, {});
    r.catalogue();                               // launch query held: Play has not loaded the app
    const QueryId launch = r.query;
    r.restore(60);
    r.restore(61);                               // a second tap shares the restore's query
    CHECK(r.queriesStarted.size() == 1);         // nothing new while the launch query is out
    r.finishQuery({}, false, "timed out waiting for Play to load this app's products");
    CHECK(r.answers[60].empty());                // the launch query's timeout is not the restore's
    CHECK(r.answers[61].empty());
    REQUIRE(r.query != launch);                  // a query that started after the taps
    CHECK(r.queriesStarted.size() == 2);
    r.finishQuery({"pro"});                      // Play has loaded the app by now
    CHECK(r.only(60).ok);
    CHECK(r.only(61).ok);
    CHECK(r.L.owned("pro"));
}

TEST_CASE("T243: an Android restore is not answered by a query that was already running when it was made") {
    Rig r(kAndroid, {});
    r.catalogue();
    r.restore(70);
    r.finishQuery({});                           // the launch query answers: Play said nothing owned
    CHECK(r.answers[70].empty());                // its snapshot predates the tap
    r.finishQuery({"pro"});
    CHECK(r.only(70).ok);
    CHECK(r.L.owned("pro"));
}

// ── 🎯T243 review: answers given before Play loaded the app ────────────────

TEST_CASE("T243: an answer from before Play loaded the app adds what it lists and removes nothing") {
    Rig r(kAndroid, {"pro"});
    r.catalogue();
    r.finishAddOnly({});                         // Play: OK, no purchases (not loaded yet)
    CHECK(r.L.owned("pro"));                     // "unknown" does not wipe a purchase
    CHECK(r.writes == 0);

    Rig fresh(kAndroid, {});
    fresh.catalogue();
    fresh.finishAddOnly({"pro"});                // Play lists the purchase even so
    CHECK(fresh.L.owned("pro"));                 // a listed purchase is never ignored
    CHECK(fresh.disk == Set{"pro"});

    // A revocation that arrives while the query is out still wins.
    Rig rv(kAndroid, {"pro", "gold"});
    rv.catalogue();
    rv.apply(rv.L.revoked("gold"));
    rv.finishAddOnly({"pro", "gold"});           // the query's snapshot predates the revocation
    CHECK(rv.L.owned("pro"));
    CHECK_FALSE(rv.L.owned("gold"));
}

TEST_CASE("T243: a restore answered before Play loaded the app never says nothing to restore") {
    Rig r(kAndroid, {});
    r.catalogue();
    r.finishQuery({});                           // launch
    r.restore(80);
    r.finishAddOnly({});                         // Play has not loaded the app
    CHECK_FALSE(r.only(80).ok);                  // a failure the player can retry, not "no purchase"
    CHECK(r.only(80).error == kStoreNotReadyError);

    r.restore(81);
    r.finishAddOnly({"pro"});                    // it lists the purchase: that is an answer
    CHECK(r.only(81).ok);
    CHECK(r.L.owned("pro"));
}

TEST_CASE("T247: repeated incomplete Play answers preserve access until a confirmed refund") {
    Rig r(kAndroid, {"pro"});
    r.catalogue();
    for (auto basis : {kUnconfirmed, kConfirmed}) {
        if (basis.catalogueConfirmed()) r.L.queryUnverified(r.query);
        r.finishQuery({}, true, {}, playbilling::trustForAnswer(basis, r.L.queryIncomplete()));
        CHECK(r.disk == Set{"pro"});
        CHECK(r.writes == 0);
        r.apply(r.L.foreground());
    }
    r.finishQuery({}, true, {}, playbilling::trustForAnswer(kConfirmed, false));
    CHECK(r.disk.empty());
}

TEST_CASE("T245: a query prunes only with product details from the connection it was sent on") {
    using playbilling::QueryBasis;
    using playbilling::trustForAnswer;
    CHECK(trustForAnswer(kConfirmed, false) == QueryTrust::Full);
    // Details from an earlier connection: Play may have restarted since and
    // not reloaded the app, so an empty answer proves nothing.
    CHECK(trustForAnswer(QueryBasis{.sentEpoch = 4, .catalogueEpoch = 3, .currentEpoch = 4}, false) ==
          QueryTrust::AddOnly);
    // No details at all.
    CHECK(trustForAnswer(kUnconfirmed, false) == QueryTrust::AddOnly);
    // Sent and confirmed on a connection Java has since replaced (a late
    // answer the bridge should have dropped).
    CHECK(trustForAnswer(QueryBasis{.sentEpoch = 3, .catalogueEpoch = 3, .currentEpoch = 4}, false) ==
          QueryTrust::AddOnly);
    // Epoch 0 is "no connection", never a match.
    CHECK(trustForAnswer(QueryBasis{}, false) == QueryTrust::AddOnly);
    // A purchase in an unknown state makes even a confirmed answer incomplete.
    CHECK(trustForAnswer(kConfirmed, true) == QueryTrust::AddOnly);
    // End to end through the ledger: an unconfirmed empty answer keeps "pro".
    Rig r(kAndroid, {"pro"});
    r.catalogue();
    r.finishQuery({"pro"});
    REQUIRE(r.L.owned("pro"));
    r.apply(r.L.foreground());
    r.finishQuery({}, true, {},
                  trustForAnswer(QueryBasis{.sentEpoch = 5, .catalogueEpoch = 4, .currentEpoch = 5}, false));
    CHECK(r.L.owned("pro"));
}

TEST_CASE("finding 3: a late Play result for a timed-out query changes nothing and completes nothing") {
    Rig r(kAndroid, {"pro"});
    r.catalogue();
    const QueryId stale = r.query;
    r.finishQuery({}, false, "timeout");
    r.restore(20);                               // starts a newer query
    const QueryId fresh = r.query;
    REQUIRE(fresh != stale);

    r.L.queryCredit(stale, "gold");              // Play finally answers the old one
    r.apply(r.L.queryFinished(stale, true, {}));
    CHECK(r.answers[20].empty());                // the newer restore is still waiting
    CHECK_FALSE(r.L.owned("gold"));
    CHECK(r.L.owned("pro"));
    CHECK(r.L.outstandingQuery() == fresh);

    r.finishQuery({"pro"});
    CHECK(r.only(20).ok);
}

TEST_CASE("Apple restore: sync, then a query that starts after it; repeated taps share both") {
    Rig r(kApple, {"pro"});
    r.catalogue();                               // launch query in flight (started before the sync)
    r.restore(30);
    r.restore(31);
    CHECK(r.sync != 0);
    r.finishSync();
    r.finishQuery({"pro"});                      // the pre-sync query does not satisfy them
    CHECK(r.answers[30].empty());
    REQUIRE(r.query != 0);                       // a fresh one follows
    r.finishQuery({"pro", "gold"});
    CHECK(r.only(30).ok);
    CHECK(r.only(31).ok);
    CHECK(r.L.owned("gold"));
}

TEST_CASE("Apple restore: a failed or timed-out sync answers every waiter and keeps the set") {
    Rig r(kApple, {"pro"});
    r.catalogue();
    r.finishQuery({"pro"});
    r.restore(40);
    r.restore(41);
    const SyncId s = r.sync;
    r.finishSync(false, "timeout");
    CHECK(r.only(40).error == "timeout");
    CHECK(r.only(41).error == "timeout");
    r.apply(r.L.syncFinished(s, true, {}));      // the real answer, too late
    CHECK(r.answers[40].size() == 1);
    CHECK(r.query != 0);                         // nobody is waiting, but walk
    CHECK(r.L.owned("pro"));
}

TEST_CASE("restore before setCatalogue fails visibly instead of wiping the primed set") {
    Rig r(kAndroid, {"pro"});
    r.restore(50);
    CHECK_FALSE(r.only(50).ok);
    CHECK(r.query == 0);
    CHECK(r.L.owned("pro"));
}

// ── Finding 4: launch failures reach the callback ────────────────────────────

TEST_CASE("finding 4: a billing flow that fails to launch answers its buy and frees the next one") {
    Rig r(kAndroid);
    r.catalogue();
    r.finishQuery({});
    REQUIRE(r.buy(60, "pro"));
    r.apply(r.L.purchaseResult(60, "pro", {PurchaseOutcome::Failed, "productNotFetched"}));
    CHECK(r.only(60).error == "productNotFetched");
    CHECK(r.buy(61, "pro"));
}

// ── Finding 5: reconcile on resume and reconnect ─────────────────────────────

TEST_CASE("finding 5: resume and reconnect each reconcile; reconnect coalesces with a held query") {
    Rig r(kAndroid, {"pro"});
    r.catalogue();
    r.apply(r.L.storeReady());                   // connection came up while the launch query was held
    CHECK(r.queriesStarted.size() == 1);
    r.finishQuery({"pro"});

    r.apply(r.L.foreground());
    CHECK(r.queriesStarted.size() == 2);
    r.finishQuery({});                           // refunded while away
    CHECK_FALSE(r.L.owned("pro"));

    r.apply(r.L.storeReady());                   // reconnect after a drop
    CHECK(r.queriesStarted.size() == 3);
}

TEST_CASE("finding 5: a buy whose flow ended unheard settles by ownership after the resume reconcile") {
    Rig r(kAndroid);
    r.catalogue();
    r.finishQuery({});
    REQUIRE(r.buy(70, "pro"));
    r.apply(r.L.foreground());                   // the flow activity closed; no callback came
    r.finishQuery({"pro"});
    CHECK(r.only(70).ok);
    CHECK(r.L.owned("pro"));

    REQUIRE(r.buy(71, "gold"));
    r.apply(r.L.foreground());
    r.finishQuery({"pro"});
    CHECK(r.only(71).error == "interrupted");
    CHECK(r.buy(72, "gold"));                    // not wedged
}

// 🎯T245: Android's native side closes a request itself when the call to Java
// never arrives (no bridge, no JVM, a JNI exception), because no callback is
// coming. These pin the ledger paths that fallback relies on, and the order in
// which a resume reconcile and a late "cancelled" meet.

TEST_CASE("T245: a late USER_CANCELED after the resume reconcile starts still reports userCancelled") {
    Rig r(kAndroid);
    r.catalogue();
    r.finishQuery({});
    REQUIRE(r.buy(120, "pro"));
    r.apply(r.L.foreground());                   // the Play sheet closed; the reconcile is running
    CHECK(r.answers[120].empty());               // not settled as "interrupted" yet
    r.apply(r.L.purchaseResult(120, "pro", {PurchaseOutcome::Cancelled, "userCancelled"}));
    CHECK(r.only(120).error == "userCancelled");
    r.finishQuery({});
    CHECK(r.answers[120].size() == 1);           // the reconcile does not answer it again
    CHECK(r.buy(121, "pro"));                    // and nothing is left wedged
}

TEST_CASE("T245: a buy whose launch never reached Java is answered and frees the next buy") {
    Rig r(kAndroid);
    r.catalogue();
    r.finishQuery({});
    REQUIRE(r.buy(130, "pro"));
    r.apply(r.L.purchaseResult(130, "pro", {PurchaseOutcome::Failed, "serviceUnavailable"}));
    CHECK(r.only(130).error == "serviceUnavailable");
    CHECK(r.L.openBuys() == 0);
    CHECK(r.buy(131, "pro"));
}

TEST_CASE("T245: a query Java never received is closed as failed, keeps the set and answers its waiters") {
    Rig r(kAndroid, {"pro"});
    r.catalogue();
    r.finishQuery({"pro"});
    r.restore(140);
    CHECK(r.queriesStarted.size() == 2);
    const QueryId lost = r.query;
    r.finishQuery({}, false, "serviceUnavailable");
    CHECK(r.only(140).error == "serviceUnavailable");
    CHECK(r.L.owned("pro"));                      // a failed query never prunes
    CHECK(r.L.outstandingQuery() == 0);           // not "checking" until restart
    r.apply(r.L.foreground());                    // the next reconcile starts a fresh one
    CHECK(r.query != 0);
    CHECK(r.query != lost);
}

TEST_CASE("Apple buys do not settle on foreground: purchase() always returns") {
    Rig r(kApple);
    r.catalogue();
    r.finishQuery({});
    REQUIRE(r.buy(80, "pro"));
    r.apply(r.L.foreground());
    r.finishQuery({});
    CHECK(r.answers[80].empty());
    r.apply(r.L.purchaseResult(80, "pro", {PurchaseOutcome::Cancelled, "userCancelled"}));
    CHECK(r.only(80).error == "userCancelled");
}

TEST_CASE("Play interrupted after the sheet reports a stable result even if the check fails") {
    Rig r(kAndroid);
    r.catalogue();
    r.finishQuery({});
    REQUIRE(r.buy(1, "pro"));
    r.apply(r.L.foreground());
    r.finishQuery({}, false, "timeout");
    CHECK_FALSE(r.only(1).ok);
    CHECK(r.only(1).error == "interrupted");
    CHECK_FALSE(r.only(1).alreadyOwned);
}

// ── Finding 7: every operation has its own identity ──────────────────────────

TEST_CASE("finding 7: a late answer to an earlier buy cannot complete the current one") {
    Rig r(kAndroid);
    r.catalogue();
    r.finishQuery({});
    REQUIRE(r.buy(90, "pro"));
    r.apply(r.L.purchaseResult(90, "pro", {PurchaseOutcome::Cancelled, "userCancelled"}));
    REQUIRE(r.buy(91, "pro"));
    r.apply(r.L.purchaseResult(90, "pro", {PurchaseOutcome::Cancelled, "userCancelled"}));   // duplicate, late
    CHECK(r.answers[90].size() == 1);
    CHECK(r.answers[91].empty());                // still open: its busy state stands
    r.apply(r.L.purchaseResult(91, "pro", {PurchaseOutcome::Purchased, {}}));
    CHECK(r.only(91).ok);
    CHECK(r.only(91).op == 91);
}

TEST_CASE("finding 7: a second buy while one is open is refused without touching the first") {
    Rig r(kApple);
    r.catalogue();
    r.finishQuery({});
    REQUIRE(r.buy(100, "pro"));
    CHECK_FALSE(r.buy(101, "gold"));
    CHECK(r.only(101).error == "purchaseInProgress");
    CHECK(r.answers[100].empty());
}

TEST_CASE("finding 7: an unsolicited purchase completes the open buy for that product") {
    Rig r(kAndroid);
    r.catalogue();
    r.finishQuery({});
    REQUIRE(r.buy(110, "pro"));
    r.apply(r.L.purchaseResult(0, "pro", {PurchaseOutcome::Purchased, {}}));
    CHECK(r.only(110).ok);
    CHECK(r.L.owned("pro"));
}

TEST_CASE("ITEM_ALREADY_OWNED reconciles and answers the buy by ownership") {
    Rig r(kAndroid);                             // owned on another device; our set does not know
    r.catalogue();
    r.finishQuery({});
    REQUIRE(r.buy(120, "pro"));
    r.apply(r.L.purchaseResult(120, "pro", {PurchaseOutcome::AlreadyOwned, "alreadyOwned"}));
    CHECK(r.answers[120].empty());
    REQUIRE(r.query != 0);
    r.finishQuery({"pro"});
    CHECK(r.only(120).ok);
    CHECK(r.only(120).alreadyOwned);
    CHECK(r.L.owned("pro"));
}

TEST_CASE("a known non-consumable never opens checkout, including during launch") {
    Rig r(kAndroid, {"pro"});
    r.catalogue();
    r.requestBuy(1);
    CHECK(r.checkouts == 0);
    CHECK(r.only(1).ok);
    CHECK(r.only(1).alreadyOwned);
    CHECK(r.L.openBuys() == 0);
    r.finishQuery({}); // confirmed refund
    r.requestBuy(2);
    r.finishQuery({});
    REQUIRE(r.checkouts == 1);
    r.apply(r.L.purchaseResult(2, "pro", {PurchaseOutcome::Purchased, {}}));
    CHECK_FALSE(r.only(2).alreadyOwned);
}

TEST_CASE("Play Buy before launch reconciliation cannot outrun ownership") {
    Rig r(kAndroid);
    r.catalogue();
    r.requestBuy(1);
    CHECK(r.checkouts == 0);
    r.requestBuy(2);
    CHECK(r.only(2).error == "purchaseInProgress");
    SUBCASE("launch finds it") { r.finishQuery({"pro"}); }
    SUBCASE("launch missed it, fresh query finds it") {
        r.finishQuery({});
        CHECK(r.checkouts == 0);
        REQUIRE(r.query != 0);
        r.finishAddOnly({"pro"});
    }
    SUBCASE("purchase completes on another device") { r.apply(r.L.liveTransaction("pro")); }
    CHECK(r.only(1).ok);
    CHECK(r.only(1).alreadyOwned);
    CHECK(r.disk.contains("pro"));
    CHECK(r.checkouts == 0);
}

TEST_CASE("Play Buy requires a timely, authoritative absence and no pending payment") {
    Rig r(kAndroid, {"gold"});
    r.catalogue();
    r.finishQuery({"gold"});
    using Clock = EntitlementLedger::Clock;
    auto start = Clock::now();
    SUBCASE("too late") {
        r.requestBuy(1, "pro", start - std::chrono::milliseconds(kQueryTimeoutMs));
        r.finishQuery({"gold"});
    }
    SUBCASE("app left during check") {
        r.requestBuy(1);
        r.apply(r.L.foreground());
        r.finishQuery({"gold"});
        r.finishQuery({"gold"});
    }
    SUBCASE("failed query") {
        r.requestBuy(1);
        r.finishQuery({}, false, "timeout");
    }
    SUBCASE("unconfirmed even when another item is found") {
        r.requestBuy(1);
        r.finishAddOnly({"gold"});
    }
    SUBCASE("pending payment") {
        r.requestBuy(1);
        r.L.queryPending(r.query, "pro");
        r.finishQuery({"gold"});
        CHECK(r.only(1).error == "pending");
    }
    CHECK_FALSE(r.only(1).ok);
    CHECK_FALSE(r.L.owned("pro"));
    CHECK(r.L.owned("gold"));
    CHECK(r.checkouts == 0);
}

TEST_CASE("Play opens once after a fresh miss, cancellation and genuine failures stay distinct") {
    Rig r(kAndroid);
    r.catalogue();
    r.finishQuery({});
    r.requestBuy(1);
    CHECK(r.checkouts == 0);
    r.finishQuery({});
    REQUIRE(r.checkouts == 1);
    SUBCASE("cancel") {
        r.apply(r.L.purchaseResult(1, "pro", playbilling::classify(playbilling::kUserCanceled, 0)));
        CHECK(r.only(1).error == "userCancelled");
    }
    SUBCASE("error") {
        r.apply(r.L.purchaseResult(1, "pro", playbilling::classify(playbilling::kError, 0)));
        CHECK(r.only(1).error == "billingError");
    }
    CHECK_FALSE(r.only(1).alreadyOwned);
    CHECK_FALSE(r.L.owned("pro"));
}

TEST_CASE("already-owned waits for a fresh query for this SKU, never grants by response code") {
    Rig r(kAndroid);
    r.catalogue();
    r.finishQuery({});
    REQUIRE(r.buy(1, "pro"));
    r.apply(r.L.foreground());
    const auto stale = r.query;
    r.apply(r.L.purchaseResult(1, "pro", playbilling::classify(
        playbilling::kItemAlreadyOwned, playbilling::kUnspecifiedState)));
    CHECK_FALSE(r.L.owned("pro"));
    r.finishQuery({"gold"});
    CHECK(r.answers.empty());
    REQUIRE(r.query > stale);
    r.L.queryCredit(stale, "pro");
    SUBCASE("another product") { r.finishQuery({"gold"}); }
    SUBCASE("unloaded Play") { r.finishAddOnly({}); }
    SUBCASE("timeout") { r.finishQuery({"pro"}, false, "timeout"); }
    CHECK_FALSE(r.only(1).ok);
    CHECK(r.only(1).alreadyOwned);
    CHECK_FALSE(r.L.owned("pro"));
    CHECK(r.L.owned("gold"));
}

TEST_CASE("an ownership report racing a credit still reconciles and respects a refund") {
    Rig r(kAndroid);
    r.catalogue();
    r.finishQuery({});
    REQUIRE(r.buy(1, "pro"));
    r.apply(r.L.storeReady());
    r.finishQuery({"pro"});
    r.apply(r.L.purchaseResult(1, "pro", {PurchaseOutcome::AlreadyOwned, "alreadyOwned"}));
    REQUIRE(r.query != 0);
    SUBCASE("network failure preserves verified access") {
        r.finishQuery({}, false, "timeout");
        CHECK(r.L.owned("pro"));
    }
    SUBCASE("refund wins") {
        r.apply(r.L.revoked("pro"));
        r.finishQuery({"pro"});
        CHECK_FALSE(r.L.owned("pro"));
    }
    CHECK(r.only(1).ok == r.L.owned("pro"));
    CHECK(r.only(1).alreadyOwned);
}

TEST_CASE("both stores: delayed launch, failed check, verified empty and retry") {
    for (auto opts : {kApple, kAndroid}) {
        Rig r(opts);
        r.catalogue();
        CHECK(r.L.ownership("pro") == Ownership::Checking);
        r.requestBuy(1, "pro", EntitlementLedger::Clock::now() - std::chrono::seconds(5));
        CHECK(r.checkouts == 0);
        r.finishQuery({"pro"});
        CHECK(r.only(1).alreadyOwned);
        CHECK(r.L.ownership("pro") == Ownership::Owned);
        CHECK(r.query == 0);  // the early credit already answered the tap
        r.apply(r.L.foreground());
        r.finishQuery({}, false, "offline");
        CHECK(r.L.ownership("pro") == Ownership::Owned);
        CHECK(r.L.ownership("gold") == Ownership::Unavailable);
        r.requestBuy(2, "gold");
        r.finishQuery({}, false, "timeout");
        CHECK(r.only(2).error == "ownershipUnconfirmed");
        CHECK(r.checkouts == 0);
        r.apply(r.L.foreground());
        if (opts.restoreNeedsSync) r.L.queryRevoked(r.query, "pro");
        r.finishQuery({});
        CHECK(r.L.ownership("pro") == Ownership::Unowned);
        r.requestBuy(3);
        r.finishQuery({});
        REQUIRE(r.checkouts == 1);
        r.apply(r.L.purchaseResult(3, "pro", {PurchaseOutcome::Purchased, {}}));
        CHECK(r.only(3).ok);
        CHECK_FALSE(r.only(3).alreadyOwned);
        CHECK(r.L.ownership("pro") == Ownership::Owned);
    }
}

TEST_CASE("StoreKit: unverified entries cannot revoke cached access or prove absence") {
    Rig r(kApple, {"gold"});
    r.catalogue();
    r.L.queryUnverified(r.query);
    r.finishQuery({});
    CHECK(r.disk == Set{"gold"});
    CHECK(r.L.ownership("pro") == Ownership::Unavailable);
    r.requestBuy(1);
    r.L.queryUnverified(r.query);
    r.finishQuery({});
    CHECK(r.checkouts == 0);
    CHECK(r.only(1).error == "ownershipUnconfirmed");
    r.restore(2);
    r.finishSync();
    r.L.queryUnverified(r.query);
    r.L.queryRevoked(r.query, "gold");
    r.finishQuery({"pro"});
    CHECK(r.disk == Set{"pro"});
    CHECK_FALSE(r.only(2).ok);
    r.apply(r.L.foreground());
    r.L.queryUnverified(r.query - 1);
    r.L.queryRevoked(r.query, "pro");
    r.finishQuery({});
    CHECK(r.L.ownership("pro") == Ownership::Unowned);
}

TEST_CASE("both stores resolve legacy and current bundles before selling one pack") {
    for (auto opts : {kApple, kAndroid}) {
        for (const std::string bundle : {"allpacks", "allpacks2"}) {
            Rig r(opts);
            r.L.setProduct("pro", Type::NonConsumable, {"allpacks", "allpacks2"});
            r.L.setProduct("allpacks", Type::NonConsumable);
            r.L.setProduct("allpacks2", Type::NonConsumable);
            r.catalogue();
            r.requestBuy(1);
            CHECK(r.checkouts == 0);
            r.finishQuery({});
            CHECK(r.checkouts == 0);
            r.finishQuery({bundle});
            CHECK(r.only(1).alreadyOwned);
            CHECK(r.only(1).id == "pro");
            CHECK(r.L.ownership("pro") == Ownership::Owned);
            CHECK(r.checkouts == 0);
            CHECK(r.disk == Set{bundle});
            r.requestBuy(2);
            CHECK(r.only(2).alreadyOwned);
            r.apply(r.L.revoked(bundle));
            CHECK_FALSE(r.L.owned("pro"));
            REQUIRE(r.buy(3, "pro"));
            CHECK(r.checkouts == 1);
        }
    }
}

TEST_CASE("missing a declared covering SKU is not evidence that a pack can be sold") {
    Rig r(kApple);
    r.L.setProduct("pro", Type::NonConsumable, {"legacy"});
    r.catalogue();
    r.finishQuery({});
    CHECK(r.L.ownership("pro") == Ownership::Unavailable);
    r.requestBuy(1);
    r.finishQuery({});
    CHECK(r.checkouts == 0);
    CHECK(r.only(1).error == "ownershipUnconfirmed");
}

TEST_CASE("unknown products are refused at once") {
    Rig r(kAndroid);
    r.catalogue();
    r.requestBuy(130, "nope"); CHECK(r.checkouts == 0);
    CHECK(r.only(130).error == "unknownProduct");
}

// ── Randomized orderings against a model of the store ───────────────────────
//
// The model keeps the store's truth (what the account owns). Purchases,
// approvals and revocations change it and are reported live; refunds and
// purchases on another device change it silently, as when the app is closed.
// A query answers with the truth as it was when the query started. Checked
// after every event: one query at most, the disk equals the live set, every
// operation answered at most once, a successful query leaves exactly the
// truth-at-start plus the live events since, a failed one applies only the
// revocations it verified (Apple), a stale one changes nothing. After draining, every operation has exactly one answer.

TEST_CASE("randomized event orderings keep the ledger consistent with the store") {
    const std::vector<std::string> products = {"pro", "gold", "coins"};
    auto nonConsumable = [](const std::string& p) { return p != "coins"; };

    for (LedgerOptions opts : {kApple, kAndroid}) {
        for (unsigned seed = 1; seed <= 1500; ++seed) {
            CAPTURE(seed);
            CAPTURE(opts.restoreNeedsSync);
            std::mt19937 rng(seed);
            auto pick = [&](int n) { return static_cast<int>(rng() % static_cast<unsigned>(n)); };

            Set truth;
            if (pick(2)) truth.insert("pro");
            Rig r(opts, truth);                       // primed with what was persisted last run
            r.catalogue();

            Set queryStart = truth;                   // what the store's snapshot holds
            Set queryExpect = truth;                  // truth at query start + live events since
            QueryId expectFor = r.query;
            std::vector<QueryId> retired;
            Operation nextOp = 1;
            std::set<Operation> issued;
            std::map<Operation, std::string> openBuys; // launched, store not yet answered
            std::set<std::string> pendingApproval;

            auto onLive = [&](const std::string& p, bool has) {
                if (has) queryExpect.insert(p); else queryExpect.erase(p);
            };
            auto queryStartedIfAny = [&] {
                if (r.query && r.query != expectFor) {
                    expectFor = r.query;
                    queryStart = queryExpect = truth;
                }
            };
            auto finish = [&](bool ok) {
                Set before = r.L.set();
                Set credits = queryStart;             // the harshest snapshot: taken at start
                const QueryId q = r.query;
                retired.push_back(q);
                // This model has complete store data. Apple reports refunds
                // via verified latest transactions for omitted cached SKUs.
                if (opts.restoreNeedsSync) {
                    for (const auto& p : before) if (!credits.contains(p)) r.L.queryRevoked(q, p);
                }
                r.finishQuery(credits, ok, ok ? "" : "timeout");
                if (ok) {
                    Set want;
                    for (const auto& p : queryExpect) if (nonConsumable(p)) want.insert(p);
                    CHECK(r.L.set() == want);
                } else {
                    Set want;                  // verified revocations survive
                    for (const auto& p : before) {
                        // A live grant during the walk outranks its omission.
                        if (!opts.restoreNeedsSync || queryExpect.contains(p)) want.insert(p);
                    }
                    CHECK(r.L.set() == want);
                }
                queryStartedIfAny();
            };

            for (int step = 0; step < 80; ++step) {
                const int ev = pick(13);
                if (ev == 0) {                                       // buy
                    const std::string p = products[pick(3)];
                    const Operation op = nextOp++;
                    issued.insert(op);
                    r.apply(r.L.beginBuy(op, p, {}, [&, op, p] {
                        CHECK_FALSE(r.L.owned(p));
                        openBuys[op] = p;
                    }));
                    queryStartedIfAny();
                } else if (ev == 1 && !openBuys.empty()) {           // the store answers a buy
                    auto it = std::next(openBuys.begin(), pick(static_cast<int>(openBuys.size())));
                    const auto [op, p] = *it;
                    openBuys.erase(it);
                    const int k = pick(5);
                    PurchaseReport rep{PurchaseOutcome::Failed, "failed"};
                    if (k == 0) {
                        rep = {PurchaseOutcome::Purchased, {}};
                        if (nonConsumable(p)) { truth.insert(p); onLive(p, true); }
                    } else if (k == 1) {
                        rep = {PurchaseOutcome::Pending, "pending"};
                        pendingApproval.insert(p);
                    } else if (k == 2) {
                        rep = {PurchaseOutcome::Cancelled, "userCancelled"};
                    } else if (k == 3 && truth.contains(p)) {
                        rep = {PurchaseOutcome::AlreadyOwned, "alreadyOwned"};
                    }
                    const bool wasPurchased = rep.outcome == PurchaseOutcome::Purchased;
                    r.apply(r.L.purchaseResult(op, p, rep));
                    if (wasPurchased && nonConsumable(p)) CHECK(r.L.owned(p));
                    queryStartedIfAny();
                } else if (ev == 2 && !pendingApproval.empty()) {    // Ask to Buy approved later
                    const std::string p = *pendingApproval.begin();
                    pendingApproval.erase(pendingApproval.begin());
                    if (nonConsumable(p)) { truth.insert(p); onLive(p, true); }
                    r.apply(r.L.liveTransaction(p));
                    if (nonConsumable(p)) CHECK(r.L.owned(p));
                } else if (ev == 3) {                                // live revocation
                    const std::string p = products[pick(2)];
                    truth.erase(p);
                    onLive(p, false);
                    r.apply(r.L.revoked(p));
                    CHECK_FALSE(r.L.owned(p));
                } else if (ev == 4) {                                // silent refund / other device
                    const std::string p = products[pick(2)];
                    if (pick(2)) truth.insert(p); else truth.erase(p);
                } else if (ev == 5) {                                // restore
                    const Operation op = nextOp++;
                    issued.insert(op);
                    r.restore(op);
                    queryStartedIfAny();
                } else if (ev == 6) {
                    r.apply(r.L.foreground());
                    queryStartedIfAny();
                } else if (ev == 7) {
                    r.apply(r.L.storeReady());
                    queryStartedIfAny();
                } else if ((ev == 8 || ev == 9) && r.query) {        // query answers
                    finish(ev == 8);
                } else if (ev == 10 && !retired.empty()) {           // a stale answer arrives late
                    Set before = r.L.set();
                    const QueryId stale = retired[pick(static_cast<int>(retired.size()))];
                    r.L.queryCredit(stale, "gold");
                    r.apply(r.L.queryFinished(stale, pick(2) == 0, "late"));
                    CHECK(r.L.set() == before);
                    queryStartedIfAny();              // a late success walks again
                } else if (ev == 11 && r.sync) {                     // sync answers
                    r.finishSync(pick(3) != 0, "timeout");
                    queryStartedIfAny();
                } else if (ev == 12 && !r.answers.empty()) {         // a duplicate answer for a done buy
                    const Operation op = r.answers.begin()->first;
                    if (!openBuys.contains(op)) {
                        r.apply(r.L.purchaseResult(op, "pro", {PurchaseOutcome::Cancelled, "userCancelled"}));
                    }
                }
                for (const auto& [op, rs] : r.answers) CHECK(rs.size() <= 1);
            }

            // Drain: the store answers everything still outstanding.
            for (int guard = 0; guard < 100; ++guard) {
                if (r.sync) { r.finishSync(); queryStartedIfAny(); continue; }
                if (r.query) { finish(true); continue; }
                if (!openBuys.empty()) {
                    const auto [op, p] = *openBuys.begin();
                    openBuys.erase(openBuys.begin());
                    r.apply(r.L.purchaseResult(op, p, {PurchaseOutcome::Cancelled, "userCancelled"}));
                    queryStartedIfAny();
                    continue;
                }
                break;
            }
            for (Operation op : issued) {
                CAPTURE(op);
                CHECK(r.answers[op].size() == 1);
                if (!r.answers[op].empty()) CHECK(r.answers[op].front().op == op);
            }
            CHECK(r.L.openBuys() == 0);
            CHECK(r.L.openRestores() == 0);
        }
    }
}

TEST_CASE("StoreKit sync fences both new and already deferred Buy requests") {
    Rig r(kApple);
    r.L.setProduct("pro", Type::NonConsumable, {"gold"});
    r.catalogue();
    r.finishQuery({});
    SUBCASE("Restore first") {
        r.restore(2);
        r.requestBuy(1);
    }
    SUBCASE("Buy first") {
        r.requestBuy(1);
        r.restore(2);
    }
    if (r.query) r.finishQuery({});
    CHECK(r.checkouts == 0);
    CHECK(r.L.ownership("pro") == Ownership::Checking);
    r.finishSync();
    r.finishQuery({"gold"});
    CHECK(r.checkouts == 0);
    CHECK(r.only(1).error == "ownershipUnconfirmed");
    CHECK(r.L.owned("pro"));
    r.requestBuy(3);
    CHECK(r.only(3).alreadyOwned);
}

TEST_CASE("interrupted preflight preserves recovery provenance and a stable retry reason") {
    Rig r(kApple);
    r.L.setProduct("pro", Type::NonConsumable, {"gold"});
    r.catalogue();
    r.finishQuery({});
    r.requestBuy(1);
    r.apply(r.L.foreground());
    r.finishQuery({});
    SUBCASE("bundle credited live") {
        r.apply(r.L.liveTransaction("gold"));
        CHECK(r.only(1).alreadyOwned);
    }
    SUBCASE("verified on return") {
        r.finishQuery({"gold"});
        CHECK(r.only(1).alreadyOwned);
    }
    SUBCASE("timeout") {
        r.finishQuery({}, false, "timeout");
        CHECK(r.only(1).error == "ownershipUnconfirmed");
    }
    CHECK(r.checkouts == 0);
}

TEST_CASE("expired Buy behind a stalled launch does not reserve another timeout") {
    for (auto opts : {kAndroid, kApple}) {
        Rig r(opts);
        r.catalogue();
        r.requestBuy(1, "pro", EntitlementLedger::Clock::now() - std::chrono::milliseconds(kQueryTimeoutMs));
        r.finishQuery({}, false, "timeout");
        CHECK(r.query == 0);
        CHECK(r.L.openBuys() == 0);
        CHECK(r.only(1).error == "ownershipUnconfirmed");
        r.requestBuy(2);
        r.finishQuery({});
        CHECK(r.checkouts == 1);
    }
}

TEST_CASE("inactive Apple app cannot present a sheet when the checkout query returns") {
    Rig r(kApple);
    r.catalogue();
    r.finishQuery({});
    r.requestBuy(1);
    r.L.resignActive();
    r.finishQuery({});
    CHECK(r.only(1).error == "ownershipUnconfirmed");
    CHECK(r.checkouts == 0);
    r.apply(r.L.foreground());
    r.finishQuery({});
    CHECK(r.checkouts == 0);
    CHECK(r.buy(2, "pro"));
}

TEST_CASE("Buy deadline releases a check spanning two queries, never a retry or an open sheet") {
    Rig r(kAndroid);
    r.catalogue();
    r.requestBuy(1);
    r.finishQuery({});
    REQUIRE(r.query != 0);
    r.apply(r.L.expireCheck(1));
    CHECK(r.only(1).error == "ownershipUnconfirmed");
    r.requestBuy(2);
    r.apply(r.L.expireCheck(1));
    r.finishQuery({});
    CHECK(r.checkouts == 0);
    r.finishQuery({});
    CHECK(r.checkouts == 1);
    r.apply(r.L.expireCheck(2));
    CHECK(r.answers[2].empty());
    r.apply(r.L.purchaseResult(2, "pro", {PurchaseOutcome::Cancelled, "userCancelled"}));
    CHECK(r.only(2).error == "userCancelled");
}

TEST_CASE("idle store UI is woken on checks without any change to receipts") {
    struct View {
        EntitlementLedger ledger{kApple};
        std::vector<Ownership> seen;
        int receiptChanges = 0;
        void persist(const Set&) {}
        void startQuery(QueryId) {}
        void startSync(SyncId) {}
        void deliver(Effects::Call) {}
        void changed() { ++receiptChanges; storeChanged(); }
        void storeChanged() { seen.push_back(ledger.ownership("pack")); }
    } view;
    auto& ledger = view.ledger;
    ledger.setProduct("pack", Type::NonConsumable);
    runEffects(ledger.catalogueMapped(true), view);
    runEffects(ledger.queryFinished(1, false, "timeout"), view);
    runEffects(ledger.storeReady(), view);
    runEffects(ledger.queryFinished(1, true, {}), view);  // stale
    runEffects(ledger.queryFinished(2, true, {}, QueryTrust::StoreKitWalk), view);
    runEffects(ledger.beginRestore(10, {}), view);
    runEffects(ledger.syncFinished(1, false, "cancelled"), view);
    CHECK(view.seen == std::vector<Ownership>{Ownership::Checking, Ownership::Unavailable,
                                             Ownership::Checking, Ownership::Unowned,
                                             Ownership::Checking, Ownership::Unowned});
    CHECK(view.receiptChanges == 0);
    runEffects(ledger.liveTransaction("pack"), view);
    CHECK(view.seen.back() == Ownership::Owned);
    runEffects(ledger.revoked("pack"), view);
    CHECK(view.seen.back() == Ownership::Unowned);
    CHECK(view.receiptChanges == 2);
}

// ── An unreadable store is not an empty one ────────────────────────────────

TEST_CASE("T247: an entitlement file that cannot be opened is unreadable, not empty") {
    const TempDir tmp;
    const std::string path = tmp.file("unopenable");
    REQUIRE(saveEntitlementFile(path, {"pro"}).empty());
    std::filesystem::permissions(path, std::filesystem::perms::none);
    CHECK(loadEntitlementFile(path).unreadable());
    std::filesystem::permissions(path, std::filesystem::perms::owner_all);
    CHECK(loadEntitlementFile(path).ids == Set{"pro"});
}

// NEW-API
TEST_CASE("T247: an unreadable store is never saved over, and is merged once readable") {
    EntitlementLedger L(kApple);
    L.setProduct("pro", Type::NonConsumable);
    L.setProduct("gold", Type::NonConsumable);
    L.setProduct("old", Type::NonConsumable);
    L.primeUnreadable();
    std::mutex mu;
    Set stored{"pro", "old"};
    bool readable = false;
    struct Read {
        Set  ids;
        bool failed;
        bool unreadable() const { return failed; }
    };
    std::function<void(Effects&&)> run;
    auto persist = [&](const Set& set) {
        persistGuarded(L, mu, set,
                       [&] { return Read{readable ? stored : Set{}, !readable}; },
                       [&](const Set& ids) { stored = ids; },
                       [&](Effects&& e) { run(std::move(e)); });
    };
    run = [&](Effects&& e) { if (e.persist) persist(e.persistSet); };

    run(L.liveTransaction("gold"));
    run(L.revoked("old"));
    CHECK(stored == Set{"pro", "old"});          // nothing written over it
    readable = true;
    run(L.liveTransaction("gold"));              // no change, no save
    run(L.revoked("gold"));
    CHECK(stored == Set{"pro"});                 // kept "pro", honoured both revocations
    CHECK(L.owned("pro"));
}

TEST_CASE("T247: a late store read cannot restore what a confirmed Play answer dropped") {
    EntitlementLedger L(kAndroid);
    L.setProduct("pro", Type::NonConsumable);
    L.setProduct("gold", Type::NonConsumable);
    L.primeUnreadable();
    const QueryId q = L.catalogueMapped(true).startQuery;
    L.queryCredit(q, "gold");
    L.queryFinished(q, true, {}, QueryTrust::Full);     // "pro" was refunded
    const Effects e = L.storeRead({"pro"});
    CHECK_FALSE(L.owned("pro"));
    CHECK(L.owned("gold"));
    CHECK(e.persistSet == Set{"gold"});
}

TEST_CASE("T247: a late store read still merges when no answer could have dropped anything") {
    for (const auto trust : {QueryTrust::AddOnly, QueryTrust::StoreKitWalk}) {
        EntitlementLedger L(trust == QueryTrust::AddOnly ? kAndroid : kApple);
        L.setProduct("pro", Type::NonConsumable);
        L.primeUnreadable();
        const QueryId q = L.catalogueMapped(true).startQuery;
        L.queryFinished(q, true, {}, trust);
        L.storeRead({"pro"});
        CHECK(L.owned("pro"));
    }
}

TEST_CASE("T247: an unreadable store is retried on resume and reconnect") {
    for (const auto opts : {kAndroid, kApple}) {
        EntitlementLedger L(opts);
        L.primeUnreadable();                           // nothing bought, nothing revoked
        CHECK(L.foreground().persist);
        CHECK(L.storeReady().persist);
        CHECK(L.reconnected().persist);
        L.storeRead({});
        CHECK_FALSE(L.foreground().persist);
    }
}

TEST_CASE("T247: every blocked save is logged") {
    std::ostringstream log;
    const auto previous = spdlog::default_logger();
    spdlog::set_default_logger(std::make_shared<spdlog::logger>(
        "iap-test", std::make_shared<spdlog::sinks::ostream_sink_mt>(log)));
    EntitlementLedger L(kAndroid);
    L.primeUnreadable();
    std::mutex mu;
    struct Read {
        Set  ids;
        bool unreadable() const { return true; }
    };
    for (int i = 0; i < 2; ++i)
        persistGuarded(L, mu, Set{"pro"}, [] { return Read{}; }, [](const Set&) {}, [](Effects&&) {});
    spdlog::set_default_logger(previous);
    const std::string text = log.str();
    const auto first = text.find("save blocked");
    REQUIRE(first != std::string::npos);
    CHECK(text.find("save blocked", first + 1) != std::string::npos);
}
