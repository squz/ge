// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
#include <doctest.h>
#include "internal.h"
#include "../../src/GestureDispatch.h"
#include <ge/iap.h>
#import <Foundation/Foundation.h>
#import <Security/Security.h>
#include <fstream>
#include <thread>

using namespace ge::dropship;
using namespace ge::dropship::detail;

namespace {
const Json& vectors() {
    static Json input = [] {
        std::ifstream f("test/dropship/vectors.json");
        return Json::parse(f);
    }();
    return input;
}

Device ephemeral() {
    NSDictionary* attrs = @{
        (__bridge id)kSecAttrKeyType : (__bridge id)kSecAttrKeyTypeECSECPrimeRandom,
        (__bridge id)kSecAttrKeySizeInBits : @256
    };
    id owner = CFBridgingRelease(SecKeyCreateRandomKey((__bridge CFDictionaryRef)attrs, nullptr));
    if (!owner) throw std::runtime_error("no test key");
    SecKeyRef pub = SecKeyCopyPublicKey((__bridge SecKeyRef)owner);
    NSData* point = CFBridgingRelease(SecKeyCopyExternalRepresentation(pub, nullptr));
    CFRelease(pub);
    Device d;
    d.platform = "macos";
    d.environment = "beta";
    d.spki = decode(vectors().at("pairingProof").at("publicKeySpki")).substr(0, 26) +
             string((const char*)point.bytes, point.length);
    d.signDer = [owner](const string& msg) {
        NSData* data = [NSData dataWithBytes:msg.data() length:msg.size()];
        NSData* sig = CFBridgingRelease(SecKeyCreateSignature(
            (__bridge SecKeyRef)owner, kSecKeyAlgorithmECDSASignatureMessageX962SHA256,
            (__bridge CFDataRef)data, nullptr));
        return string((const char*)sig.bytes, sig.length);
    };
    auto storage = std::make_shared<string>();
    d.read = [storage] { return *storage; };
    d.write = [storage](const string& s) { *storage = s; };
    return d;
}

detail::Protocol context(const Json& c) {
    detail::Protocol p{c.at("tenant"), c.at("app"), c.at("installation"), c.at("environment"),
                       c.at("platform")};
    for (auto& k : c.at("trustedKids"))
        p.keys[k] = decode(vectors().at("trustedKeys").at(k.get<string>()));
    for (auto& name : c.at("operations")) {
        for (auto& op : vectors().at("operations"))
            if (op.at("name") == name) {
                validate(op);
                p.ops[name] = {op, {}};
            }
    }
    if (c.at("policy").is_string()) REQUIRE((p.adopt(c.at("policy"), c.at("policyVerifiedAtMs")) == ""));
    p.seen = c.at("seen").get<decltype(p.seen)>();
    return p;
}

struct Fake : Transport {
    std::map<string, Json> reads, writes;
    std::map<string, string> raw; // exact response text for a GET
    std::map<string, int> ackStatus;
    std::map<string, int> gets;
    std::set<string> events;
    std::map<string, std::vector<string>> attempts;
    bool failAck = false, changed = false, failReads = false, failClose = false;
    int closes = 0, polls = 0, requests = 0;
    Reply request(const string& method, const string& url, const string& text) override {
        ++requests;
        if (method == "GET") {
            ++gets[url];
            if (failReads) return {0, {}};
            if (raw.contains(url)) return {200, raw.at(url)};
            return {200, reads[url].dump()};
        }
        auto body = text.empty() ? Json() : Json::parse(text);
        constexpr std::string_view prefix = "/acks/";
        if (auto pos = url.find(prefix); pos != string::npos) {
            attempts[url].push_back(body.at("jws"));
            if (failAck) return {0, {}};
            if (ackStatus.contains(url)) return {ackStatus.at(url), {}};
            auto start = pos + prefix.size();
            auto id = url.substr(start, url.rfind('.') - start);
            reads[url.substr(0, pos) + "/acks.json"][id] = body;
        }
        writes[url] = body;
        if (method == "POST") return {200, Json{{"channel", string(32, 'f')}}.dump()};
        return {200, body.dump()};
    }
    Event poll(const string& url) override {
        ++polls;
        return changed || events.erase(url) ? Event::Changed : Event::Idle;
    }
    void disconnect() override {
        ++closes;
        if (failClose) throw std::runtime_error("cannot close");
    }
};

const string code(32, 'a'), a(26, 'a'), b(26, 'b'), c(26, 'c');
struct Fixture {
    std::shared_ptr<Fake> net = std::make_shared<Fake>();
    Device device = ephemeral(), authority = ephemeral();
    Ms now = 1765584000000;
    string notice;
    Tenant tenant{"example",
                  "https://doc",
                  "https://db",
                  "demo://preview?id=",
                  {{"current", encode(authority.spki)}},
                  "com.example.game",
                  "model",
                  net,
                  [this](string s) { notice = s; }};
    string root;
    void readClaim() {
        auto& claim = net->writes.at("https://doc/tenants/example/claims?documentId=" + code);
        root = "https://db/t/example/channels/" + channelFor(decode(claim.at("proof")));
    }
    Client open() {
        return Client(tenant, device, [this] { return now; }, {{"base", "Base"}});
    }
    Json policy(int serial = 1) {
        return {{"v", 1},
                {"typ", "policy"},
                {"tenant", "example"},
                {"serial", serial},
                {"iat", now},
                {"grants", {{"macos", {{"enabled", true}, {"environments", {"beta"}}}}}},
                {"revoked", Json::object()},
                {"maxStaleS", 604800}};
    }
    string token(const Json& p) {
        return signedJws(authority, "current",
                         p.at("typ") == "policy" ? "dropship-policy+jws" : "dropship-command+jws", p);
    }
    Json command(string id, string state = "full") {
        return {{"v", 1},
                {"typ", "command"},
                {"id", id},
                {"tenant", "example"},
                {"app", tenant.app},
                {"installation", installation(device.spki)},
                {"environment", device.environment},
                {"platform", device.platform},
                {"iat", now},
                {"exp", now + 60'000},
                {"operation", "entitlement.set"},
                {"args", {{"product", "base"}, {"state", state}, {"until", now + 12 * day}}}};
    }
    void pair(Client& client) {
        net->reads["https://doc/tenants/example/codes/" + code] = {
            {"label", "test"}, {"createdBy", "staff"}, {"expiresAt", now + 60000}};
        REQUIRE((client.link(tenant.previewLink + code)));
        REQUIRE((notice == "PAIRED"));
        readClaim();
        REQUIRE(client.channel() == root);
    }
    Json ack(string id) {
        string jws = net->writes.at(root + "/acks/" + id + ".json").at("jws");
        REQUIRE((verifyAck(jws, device.spki, id)));
        auto dot = jws.find('.');
        return parse(decode(jws.substr(dot + 1, jws.rfind('.') - dot - 1))).value();
    }
};
} // namespace

#if GE_DS_GRANTS
TEST_CASE("every frozen v1 command, grant, policy and ack") {
    auto& v = vectors();
    std::set<string> reasons;
    for (auto& row : v.at("commands")) {
        CAPTURE(row.at("name"));
        auto& ctx = row.at("context");
        auto p = context(ctx);
        auto actual = p.check(row.at("jws"), ctx.at("nowMs"));
        CHECK((actual.result == row.at("result").get<string>()));
        CHECK((actual.reason == row.at("reason").get<string>()));
        if (actual.result == "rejected") reasons.insert(actual.reason);
    }
    CHECK(reasons.size() == 15); // failed requires a real handler, below
    for (auto& row : v.at("grants")) {
        CAPTURE(row.at("name"));
        auto& ctx = row.at("context");
        auto p = context(ctx);
        auto jws = row.at("grant");
        auto grant =
            p.grant(jws.is_string() ? jws.get<string>() : "", row.at("product"), ctx.at("nowMs"));
        CHECK(((grant ? grant->owned : row.at("storeOwned").get<bool>()) == row.at("effective")));
    }
    for (auto& row : v.at("policies")) {
        CAPTURE(row.at("name"));
        detail::Protocol p;
        p.tenant = v.at("pairingProof").at("tenant");
        for (auto& [k, key] : v.at("trustedKeys").items())
            p.keys[k] = decode(key);
        p.serial = row.at("storedSerial");
        CHECK((p.adopt(row.at("jws"), 100) == row.at("reason").get<string>()));
        if (!row.at("serial").is_null())
            CHECK(p.serial == row.at("serial"));
        else
            CHECK(p.serial == row.at("storedSerial"));
    }
    for (auto& row : v.at("acks")) {
        CAPTURE(row.at("name"));
        CHECK((verifyAck(row.at("jws"), decode(row.at("installationSpki")), row.at("command")) ==
               row.at("valid")));
    }
}
TEST_CASE("grants are separate, durable, checked on every read, and expire independently") {
    Fixture f;
    auto client = f.open();
    f.pair(client);
    auto first = f.command(a);
    auto second = f.command(b, "trial");
    first["iat"] = f.now - 100;
    client.policy(f.token(f.policy()));
    client.commands({{b, {{"jws", f.token(second)}}}, {a, {{"jws", f.token(first)}}}});
    REQUIRE((f.ack(a)["result"] == "applied"));
    REQUIRE((f.ack(b)["result"] == "applied"));
    CHECK((client.grantFor("base") == false));
    auto restarted = f.open();
    CHECK((restarted.protocol.check(f.token(first), f.now).reason == "replayed"));
    CHECK((restarted.grantFor("base") == false));
    CHECK_FALSE(restarted.grantFor("other").has_value());
    auto saved = restarted.data["grants"]["base"];
    restarted.data["grants"]["base"] = saved.get<string>() + "x";
    CHECK_FALSE(restarted.grantFor("base").has_value());
    restarted.data["grants"]["base"] = saved;
    f.now += 7 * day;
    CHECK((restarted.grantFor("base") == false));
    ++f.now;
    CHECK_FALSE(restarted.grantFor("base").has_value());
    restarted.policy(f.token(f.policy(2)));
    CHECK((restarted.grantFor("base") == false));
    restarted.commands({{c, {{"jws", f.token(f.command(c, "store"))}}}});
    CHECK_FALSE(f.open().grantFor("base").has_value());
}
TEST_CASE("signed platform binding applies to live commands and stored grants on every query") {
    Fixture f;
    auto client = f.open();
    f.pair(client);
    auto policy = f.policy();
    policy["grants"]["ios"] = policy["grants"]["macos"];
    client.policy(f.token(policy));
    auto other = f.command(a);
    other["platform"] = "ios";
    auto legacy = f.command(b);
    legacy.erase("platform");
    auto wrong = f.token(other), missing = f.token(legacy);
    client.commands({{a, {{"jws", wrong}}}, {b, {{"jws", missing}}}});
    CHECK(f.ack(a)["reason"] == "wrong-platform");
    CHECK(f.ack(b)["reason"] == "malformed");
    CHECK_FALSE(client.grantFor("base").has_value());
    client.commands({{c, {{"jws", f.token(f.command(c))}}}});
    REQUIRE(client.grantFor("base") == true);
    for (const auto& invalid : {wrong, missing}) {
        client.data["grants"]["base"] = invalid;
        client.save();
        CHECK_FALSE(client.grantFor("base").has_value());
        CHECK_FALSE(f.open().grantFor("base").has_value());
    }
}
TEST_CASE("policy failure, rollback and cumulative revocation survive restart") {
    Fixture f;
    auto client = f.open();
    f.pair(client);
    auto on = f.token(f.policy());
    client.policy(on);
    client.commands({{a, {{"jws", f.token(f.command(a))}}}});
    REQUIRE((client.grantFor("base") == true));
    client.policy("invalid");
    CHECK_FALSE(f.open().grantFor("base").has_value());
    client.policy(on);
    auto off = f.policy(2);
    off["grants"]["macos"]["enabled"] = false;
    client.policy(f.token(off));
    CHECK_FALSE(client.grantFor("base").has_value());
    auto restart = f.open();
    restart.policy(on);
    CHECK((f.notice == "POLICY REFUSED: rollback"));
    CHECK_FALSE(restart.grantFor("base").has_value());
    auto revoke = f.policy(3);
    revoke["revoked"]["grants"] = {a};
    restart.policy(f.token(revoke));
    restart.policy(f.token(f.policy(4)));
    CHECK_FALSE(f.open().grantFor("base").has_value());
}
TEST_CASE("durable ack retry and event reread") {
    Fixture f;
    auto client = f.open();
    f.pair(client);
    f.net->reads["https://db/t/example/policy.json"] = {{"jws", f.token(f.policy())}};
    f.net->reads[f.root + "/commands.json"] = {{a, {{"jws", f.token(f.command(a))}}}};
    f.net->failAck = true;
    CHECK_THROWS(client.pump(true));
    auto count = f.net->polls;
    client.pump(true);
    CHECK((f.net->polls == count));
    f.net->failAck = false;
    auto restarted = f.open();
    restarted.pump(true);
    CHECK((f.ack(a)["result"] == "applied"));
    CHECK((restarted.grantFor("base") == true));
    CHECK(
        (f.net->writes.at(f.root + "/capabilities.json")["operations"][0]["state"]["state"] == "full"));
    restarted.pump(false);
    CHECK((f.net->writes.at(f.root + "/status.json")["background"] == true));
    auto off = f.policy(2);
    off["grants"]["macos"]["enabled"] = false;
    f.net->reads["https://db/t/example/policy.json"] = {{"jws", f.token(off)}};
    restarted.pump(true);
    CHECK_FALSE(restarted.grantFor("base").has_value());
}
TEST_CASE("storage failure cannot apply grants, and copied state cannot move installations") {
    Fixture f;
    auto client = f.open();
    f.pair(client);
    client.policy(f.token(f.policy()));
    client.device.write = [](const string&) { throw std::runtime_error("disk full"); };
    CHECK_THROWS(client.commands({{a, {{"jws", f.token(f.command(a))}}}}));
    CHECK_FALSE(client.grantFor("base").has_value());
    CHECK_FALSE(f.open().grantFor("base").has_value());
    auto other = ephemeral();
    f.device.spki = other.spki;
    CHECK_THROWS(f.open());
}
TEST_CASE("a failed ack signature withdraws the old grant from the published state") {
    Fixture f;
    auto client = f.open();
    f.pair(client);
    client.policy(f.token(f.policy()));
    client.commands({{a, {{"jws", f.token(f.command(a))}}}});
    REQUIRE((client.grantFor("base") == true));
    auto published = client.revision;
    auto sign = client.device.signDer;
    client.device.signDer = [](const string&) -> string { throw std::runtime_error("keystore locked"); };
    CHECK_THROWS(client.commands({{b, {{"jws", f.token(f.command(b, "store"))}}}}));
    CHECK_FALSE(client.healthy);
    // api.cpp republishes only on a new revision; without one the engine
    // keeps answering from a snapshot that still holds the old grant.
    CHECK(client.revision > published);
    CHECK_FALSE(client.grantFor("base").has_value());
    client.device.signDer = sign;
}
#else
TEST_CASE("production defaults to no grants, including a valid authority command") {
    Fixture f;
    auto client = f.open();
    client.policy(f.token(f.policy()));
    CHECK((client.capabilities()["operations"].empty()));
    CHECK((client.protocol.check(f.token(f.command(a)), f.now).reason == "unsupported-operation"));
    CHECK_FALSE(client.grantFor("base").has_value());
}
#endif

TEST_CASE("pairing bytes, proof and actual claim") {
    auto& v = vectors().at("pairingProof");
    Device d;
    d.spki = decode(v.at("publicKeySpki"));
    d.environment = v.at("environment");
    Tenant t;
    t.tenant = v.at("tenant");
    t.app = v.at("app");
    CHECK((installation(d.spki) == v.at("installation").get<string>()));
    CHECK((pairing(t, d, v.at("code")) == v.at("signedBytes").get<string>()));
    CHECK((verify(d.spki, v.at("signedBytes"), decode(v.at("proof")))));
    // Dropship 76a2dc2 channel_for on the frozen proof.
    CHECK(channelFor(decode(v.at("proof"))) == "4e95a5e2173ceebe016034a7d7127469");
    Fixture f;
    auto client = f.open();
    CHECK_FALSE(client.link("other://"));
    CHECK((client.link(f.tenant.previewLink + "../")));
    CHECK((f.notice == "NOT A PAIRING CODE"));
    f.pair(client);
    auto claim = f.net->writes.at("https://doc/tenants/example/claims?documentId=" + code);
    CHECK((verify(f.device.spki, pairing(f.tenant, f.device, code), decode(claim.at("proof")))));
    CHECK(f.open().channel() == f.root);
    CHECK_FALSE(f.root.ends_with(code));
    claim["code"] = code;
    claim["channel"] = client.data.at("channel");
    std::ofstream("build/dropship/claim.json") << claim.dump();
}
TEST_CASE("legacy code-based pairings require a fresh proof without losing replay state") {
    Fixture f;
    auto client = f.open();
    client.data.erase("decisions");
    client.data["channel"] = code;
    client.data["sent"] = {{a, true}};
    client.data["acks"] = {{b, "old"}};
    client.protocol.seen[a] = f.now;
    client.save();
    auto reopened = f.open();
    CHECK(f.notice == "PAIR AGAIN");
    CHECK(reopened.protocol.seen.contains(a));
    CHECK_FALSE(f.open().data.contains("channel"));
    f.pair(reopened);
    reopened.commands(nullptr);
    CHECK(f.net->attempts.empty());
}
TEST_CASE("resends after restart deliver identical applied and rejected acks without another dispatch") {
    Fixture f;
    auto client = f.open();
    f.pair(client);
    int calls = 0;
    auto add = [&](Client& target) {
        target.add(vectors().at("operations")[1], [&](const Json&) {
            ++calls;
            return Json::object();
        });
    };
    add(client);
    auto tune = [&](string id) {
        auto cmd = f.command(id);
        cmd["operation"] = "tunable.set";
        cmd["args"] = {{"name", "gain"}, {"value", 2}};
        return f.token(cmd);
    };
    auto& records = f.net->reads[f.root + "/commands.json"];
    f.net->reads["https://db/t/example/policy.json"] = {{"jws", f.token(f.policy())}};
    records = {{a, {{"jws", tune(a)}}}, {b, {{"jws", "invalid"}}}};
    client.pump(true);
    REQUIRE(f.ack(a)["result"] == "applied");
    REQUIRE(f.ack(b)["result"] == "rejected");
    REQUIRE(calls == 1);
    f.now += day; // replay window over, but the records are still live
    auto reopened = f.open();
    add(reopened);
    reopened.pump(true);
    for (auto& [url, attempts] : f.net->attempts) {
        CHECK(attempts.size() == 1);
        f.net->writes.erase(url);
    }
    records = {{a, {{"jws", tune(a)}}}, {b, {{"jws", tune(b)}}}};
    f.net->changed = true;
    reopened.pump(true);
    reopened.pump(true);
    CHECK(calls == 1);
    for (auto id : {a, b}) {
        auto url = f.root + "/acks/" + id + ".json";
        auto& attempts = f.net->attempts.at(url);
        REQUIRE(attempts.size() == 2);
        CHECK(attempts[0] == attempts[1]);
        CHECK(f.net->writes.at(url)["jws"] == attempts[0]);
    }
    records = nullptr;
    reopened.pump(true);
    CHECK(f.open().data.at("decisions").empty());
}
TEST_CASE("ack-only changes and quiet heartbeats repair live slots with the original bytes") {
    Fixture f;
    auto client = f.open();
    f.pair(client);
    int calls = 0;
    client.add(vectors().at("operations")[1], [&](const Json&) {
        ++calls;
        return Json::object();
    });
    auto tune = f.command(a);
    tune["operation"] = "tunable.set";
    tune["args"] = {{"name", "gain"}, {"value", 2}};
    auto commands = f.root + "/commands.json", acks = f.root + "/acks.json";
    auto url = [&](string id) { return f.root + "/acks/" + id + ".json"; };
    f.net->reads["https://db/t/example/policy.json"] = {{"jws", f.token(f.policy())}};
    f.net->reads[commands] = {{a, {{"jws", f.token(tune)}}}, {b, {{"jws", "invalid"}}}};
    client.pump(true);
    REQUIRE(f.ack(a)["result"] == "applied");
    REQUIRE(f.ack(b)["result"] == "rejected");
    auto& slots = f.net->reads.at(acks);
    const auto original = slots;
    auto& attempts = f.net->attempts;
    slots.erase(a);
    slots[b] = original.at(a); // valid signature, different command
    f.net->events.insert(acks);
    client.pump(true);
    CHECK(slots == original);
    CHECK(attempts.at(url(a)).size() == 2);
    CHECK(attempts.at(url(b)).size() == 2);
    f.net->events.insert(commands);
    client.pump(true);
    CHECK(f.net->gets.at(acks) == 3);
    CHECK(attempts.at(url(a)).size() == 2);
    CHECK(attempts.at(url(b)).size() == 2);
    slots = nullptr;
    f.now += 30'000;
    client.pump(true);
    CHECK(slots == original);
    CHECK(calls == 1);
    f.net->reads[commands].erase(a);
    slots.erase(a);
    f.net->events.insert(acks);
    client.pump(true);
    CHECK_FALSE(slots.contains(a));
    CHECK(attempts.at(url(a)).size() == 3);
    // An unreadable snapshot isn't proof that every slot is empty.
    slots = "bad snapshot";
    f.net->events.insert(acks);
    CHECK_THROWS(client.pump(true));
    CHECK(attempts.at(url(b)).size() == 3);
    slots = nullptr;
    f.now += 2'000;
    client.pump(true);
    CHECK(slots.at(b) == original.at(b));
    CHECK_FALSE(slots.contains(a));
}
TEST_CASE("a refused repair stays undelivered across restart until a command resend") {
    Fixture f;
    auto client = f.open();
    f.pair(client);
    Json records = {{a, {{"jws", "invalid"}}}, {b, {{"jws", "invalid"}}}};
    client.commands(records);
    auto& slots = f.net->reads.at(f.root + "/acks.json");
    const auto original = slots;
    const auto url = f.root + "/acks/" + a + ".json";
    slots[a] = {{"jws", "overwritten"}};
    slots.erase(b);
    f.net->ackStatus[url] = 403;
    client.commands(records);
    CHECK(f.notice == "ACKNOWLEDGEMENT REFUSED");
    CHECK(slots.at(a) != original.at(a));
    CHECK(slots.at(b) == original.at(b));
    f.net->ackStatus.clear();
    auto reopened = f.open();
    CHECK(reopened.data.at("decisions").at(a).at("frozen") == true);
    reopened.commands(records);
    CHECK(f.net->attempts.at(url).size() == 2);
    records[a]["jws"] = f.token(f.command(a));
    reopened.commands(records);
    CHECK(f.net->attempts.at(url).size() == 3);
    CHECK(slots == original);
    slots.erase(a);
    f.net->ackStatus[url] = 503;
    CHECK_THROWS(reopened.commands(records));
    f.net->ackStatus.clear();
    f.open().commands(records);
    CHECK(slots == original);
    CHECK(f.net->attempts.at(url).size() == 5);
}
TEST_CASE("a 403 stops retries and a transient failure cannot block later acks") {
    Fixture f;
    auto client = f.open();
    f.pair(client);
    auto url = [&](string id) { return f.root + "/acks/" + id + ".json"; };
    Json records;
    for (auto id : {a, b, c})
        records[id] = {{"jws", "invalid"}};
    f.net->ackStatus[url(a)] = 503;
    f.net->ackStatus[url(b)] = 403;
    CHECK_THROWS(client.commands(records));
    CHECK(f.notice == "ACKNOWLEDGEMENT REFUSED");
    CHECK(f.ack(c)["result"] == "rejected");
    f.net->ackStatus.clear();
    auto restarted = f.open();
    restarted.commands(records);
    auto& attempts = f.net->attempts;
    REQUIRE(attempts.at(url(a)).size() == 2);
    CHECK(attempts.at(url(a))[0] == attempts.at(url(a))[1]);
    CHECK(attempts.at(url(b)).size() == 1);
    CHECK(attempts.at(url(c)).size() == 1);
    records[b]["jws"] = "resend";
    restarted.commands(records);
    REQUIRE(attempts.at(url(b)).size() == 2);
    CHECK(attempts.at(url(b))[0] == attempts.at(url(b))[1]);
    f.net->ackStatus[url(b)] = 403;
    records[b]["jws"] = "another resend";
    CHECK_NOTHROW(restarted.commands(records));
    f.open().commands(records);
    CHECK(attempts.at(url(b)).size() == 3);
}
TEST_CASE("a stale policy still revokes non-grant commands after restart") {
    Fixture f;
    auto client = f.open();
    f.pair(client);
    client.policy(f.token(f.policy()));
    auto latest = f.policy(2);
    latest["maxStaleS"] = 60;
    latest["revoked"]["commands"] = {a};
    client.policy(f.token(latest));
    f.now += 60'001;
    auto restarted = f.open();
    CHECK_FALSE(restarted.protocol.enabled(f.now));
    int calls = 0;
    restarted.add(vectors().at("operations")[1], [&](const Json&) {
        ++calls;
        return Json::object();
    });
    Json records;
    for (auto id : {a, b}) {
        auto cmd = f.command(id);
        cmd["operation"] = "tunable.set";
        cmd["args"] = {{"name", "gain"}, {"value", 2}};
        records[id] = {{"jws", f.token(cmd)}};
    }
    restarted.commands(records);
    CHECK(f.ack(a)["reason"] == "revoked");
    CHECK(f.ack(b)["result"] == "applied");
    CHECK(calls == 1);
}
TEST_CASE("typed operations, order, failed handler, wrong record id and no release dev operations") {
    Fixture f;
    auto client = f.open();
    f.pair(client);
    auto spec = vectors().at("operations").at(1);
    spec["dev"] = true;
    client.add(spec, [](const Json&) { return Json::object(); });
    CHECK_FALSE(client.protocol.ops.contains("tunable.set"));
    spec["dev"] = false;
    spec["params"][0]["default"] = "gain";
    std::vector<int> values;
    client.add(spec, [&](const Json& args) -> Json {
        CHECK((args.at("name") == "gain"));
        values.push_back(args.at("value"));
        if (values.size() == 2) throw std::runtime_error("stop");
        return Json{{"value", args.at("value")}};
    });
    auto cmd = f.command(a);
    cmd["operation"] = "tunable.set";
    cmd["args"] = {{"value", 2}};
    auto last = f.token(cmd);
    cmd["iat"] = f.now - 100;
    cmd["id"] = b;
    cmd["args"]["value"] = 1;
    auto first = f.token(cmd);
    client.commands({{a, {{"jws", last}}}, {b, {{"jws", first}}}, {c, {{"jws", first}}}});
    CHECK((values == std::vector<int>{1, 2}));
    CHECK((f.ack(b)["result"] == "applied"));
    CHECK((f.ack(a)["reason"] == "failed"));
    CHECK((f.ack(c)["reason"] == "malformed"));
    CHECK((client.protocol.check(first, f.now).reason == "replayed"));
    CHECK_THROWS(client.add(spec, {}));
    CHECK_FALSE(parse(R"({"a":1,"a":2})").has_value());
}

TEST_CASE("a handler abandoned by shutdown leaves its command unconsumed, a timeout fails it") {
    Fixture f;
    auto client = f.open();
    f.pair(client);
    bool stopping = true;
    int ran = 0;
    auto add = [&](Client& target) {
        target.add(vectors().at("operations")[1], [&](const Json&) -> Json {
            if (stopping) throw EngineStopping();
            ++ran;
            return Json::object();
        });
    };
    add(client);
    auto tune = [&](string id) {
        auto cmd = f.command(id);
        cmd["operation"] = "tunable.set";
        cmd["args"] = {{"name", "gain"}, {"value", 2}};
        return f.token(cmd);
    };
    auto jws = tune(a);
    f.net->reads["https://db/t/example/policy.json"] = {{"jws", f.token(f.policy())}};
    f.net->reads[f.root + "/commands.json"] = {{a, {{"jws", jws}}}};
    client.pump(true);
    CHECK(ran == 0);
    // Nothing was signed, saved as a decision or sent: the server's slot is still open.
    CHECK_FALSE(f.net->attempts.contains(f.root + "/acks/" + a + ".json"));
    CHECK_FALSE(f.net->writes.contains(f.root + "/acks/" + a + ".json"));
    CHECK(client.data.at("decisions").empty());
    // The replay id was forgotten too, so the next start runs the command.
    auto reopened = f.open();
    add(reopened);
    CHECK((reopened.protocol.check(jws, f.now).result == "applied"));
    stopping = false;
    f.net->changed = true;
    reopened.pump(true);
    CHECK(ran == 1);
    CHECK((f.ack(a)["result"] == "applied"));

    // Any other failure of the handler (a timeout included) still consumes the command.
    auto failing = f.open();
    failing.add(vectors().at("operations")[1], [](const Json&) -> Json { throw std::runtime_error("operation not run"); });
    f.net->reads[f.root + "/commands.json"] = {{b, {{"jws", tune(b)}}}};
    f.net->changed = true;
    failing.pump(true);
    CHECK((f.ack(b)["reason"] == "failed"));
}

#if GE_DS_GRANTS
TEST_CASE("an abandoned handler stops the pass: a later entitlement.set is not applied or acked") {
    Fixture f;
    auto client = f.open();
    f.pair(client);
    bool stopping = true;
    int ran = 0;
    auto add = [&](Client& target) {
        target.add(vectors().at("operations")[1], [&](const Json&) -> Json {
            if (stopping) throw EngineStopping();
            ++ran;
            return Json::object();
        });
    };
    add(client);
    // The handler command is older (lower iat), so it runs first; the entitlement.set,
    // which calls no handler, follows it in the same pass.
    auto tune = f.command(a);
    tune["operation"] = "tunable.set";
    tune["args"] = {{"name", "gain"}, {"value", 2}};
    tune["iat"] = f.now - 100;
    auto grant = f.command(b);
    f.net->reads["https://db/t/example/policy.json"] = {{"jws", f.token(f.policy())}};
    f.net->reads[f.root + "/commands.json"] = {{a, {{"jws", f.token(tune)}}},
                                               {b, {{"jws", f.token(grant)}}}};
    client.pump(true);
    CHECK(ran == 0);
    CHECK_FALSE(client.grantFor("base").has_value());
    CHECK_FALSE(f.net->attempts.contains(f.root + "/acks/" + a + ".json"));
    CHECK_FALSE(f.net->attempts.contains(f.root + "/acks/" + b + ".json"));
    CHECK_FALSE(f.net->writes.contains(f.root + "/acks/" + b + ".json"));
    CHECK(client.data.at("decisions").empty());
    // The next start runs both, oldest first.
    stopping = false;
    auto reopened = f.open();
    add(reopened);
    f.net->changed = true;
    reopened.pump(true);
    CHECK(ran == 1);
    CHECK((f.ack(a)["result"] == "applied"));
    CHECK((f.ack(b)["result"] == "applied"));
    CHECK((reopened.grantFor("base") == true));
}
#endif

#if GE_DS_GRANTS
TEST_CASE("ownership callback rechecks the signed grant and leaves store operations independent") {
    Fixture f;
    auto client = f.open();
    f.pair(client);
    std::function<std::optional<bool>(const string&)> override = ge::dropship::grantFor;
    CHECK_FALSE(override("base").has_value());
    override = [&](const string& product) { return client.grantFor(product); };
    bool storeOwned = false;
    auto owned = [&] { return override("base").value_or(storeOwned); };
    auto p = f.policy();
    p["maxStaleS"] = 60;
    f.net->reads["https://db/t/example/policy.json"] = {{"jws", f.token(p)}};
    f.net->reads[f.root + "/commands.json"] = {{a, {{"jws", f.token(f.command(a))}}}};
    client.pump(true);
    REQUIRE(owned());
    CHECK_FALSE(storeOwned);
    f.now += 30'000;
    client.pump(true); // re-confirm even without an SSE change
    f.now += 30'001;
    CHECK(owned());
    client.commands({{b, {{"jws", f.token(f.command(b, "trial"))}}}});
    storeOwned = true;
    CHECK_FALSE(owned());
    f.now += 30'000;
    CHECK(owned());
    CHECK_FALSE(override("base").has_value());
}
#endif

TEST_CASE("malformed type, lifetime, signature order and reserved registration") {
    Fixture f;
    auto client = f.open();
    auto spec = vectors().at("operations")[0];
    CHECK_THROWS(client.add(spec, [](const Json&) { return Json::object(); }));
    auto cmd = f.command(a);
    for (auto field : {"v", "iat", "exp", "args", "id", "staff", "platform"}) {
        auto invalid = cmd;
        invalid[field] = true;
        CHECK(client.protocol.check(f.token(invalid), f.now).reason == "malformed");
    }
    cmd["exp"] = cmd.at("iat");
    CHECK(client.protocol.check(f.token(cmd), f.now).reason == "malformed");
    auto altered = f.token(cmd);
    auto at = altered.rfind('.') + 1;
    altered[at] = altered[at] == 'A' ? 'B' : 'A';
    CHECK(client.protocol.check(altered, f.now).reason == "bad-signature");
    client.protocol.revoked["keys"].insert("current");
    CHECK(client.protocol.check(altered, f.now).reason == "revoked-key");
}

namespace {
// Counts what the engine asks of the platform.
struct Probe {
    int resolves = 0, opens = 0;
    string environment = "beta";
    bool stored = false;
};
detail::Platform platform(Fixture& f, Probe& probe) {
    return {[&probe] {
                ++probe.resolves;
                return probe.environment;
            },
            [&probe] { return probe.stored; },
            [&f, &probe](const string& env) {
                ++probe.opens;
                auto d = f.device;
                d.environment = env;
                return d;
            },
            [] { return true; },
            [&f] { return f.now; }};
}
void cycle() {
    detail::step();
    pump();
}
struct Uninstall {
    ~Uninstall() { detail::uninstall(); }
};
} // namespace

TEST_CASE("the client refuses to exist in production") {
    Fixture f;
    f.device.environment = "production";
    CHECK_THROWS_AS(f.open(), std::logic_error);
    f.device.environment = "";
    CHECK_THROWS_AS(f.open(), std::logic_error);
}

TEST_CASE("production is inert: no decision without a link, then no key, state, network or links") {
    Fixture f;
    Probe probe;
    probe.environment = "production";
    Uninstall stop;
    detail::installEngine(f.tenant, platform(f, probe), true);
    cycle();
    CHECK(probe.resolves == 0);
    CHECK(environment() == "pending");
    REQUIRE(handleLink(f.tenant.previewLink + code)); // queued while undecided
    cycle();
    CHECK(probe.resolves == 1);
    CHECK(environment() == "production");
    CHECK_FALSE(handleLink(f.tenant.previewLink + code));
    cycle();
    CHECK(probe.opens == 0);
    CHECK(f.net->requests == 0);
    CHECK(f.net->polls == 0);
    CHECK(f.notice.empty());
    CHECK(capabilities().is_null());
    CHECK_FALSE(grantFor("base").has_value());
}

TEST_CASE("production stays inert even with state on disk; anything unproven is production") {
    for (string env : {"production", "", "sandbox", "unknown"}) {
        CAPTURE(env);
        Fixture f;
        Probe probe;
        probe.environment = env;
        probe.stored = true;
        Uninstall stop;
        detail::installEngine(f.tenant, platform(f, probe), true);
        cycle();
        cycle();
        CHECK(environment() == "production");
        CHECK(probe.opens == 0);
        CHECK(f.net->requests == 0);
        CHECK_FALSE(handleLink(f.tenant.previewLink + code));
    }
}

TEST_CASE("a beta install never touches the network until a pairing link") {
    Fixture f;
    Probe probe;
    Uninstall stop;
    detail::installEngine(f.tenant, platform(f, probe), true);
    for (int i = 0; i < 5; ++i) cycle();
    CHECK(probe.resolves == 0);
    CHECK(probe.opens == 0);
    CHECK(f.net->requests == 0);
    CHECK(f.net->polls == 0);
    // Not Dropship's, or longer than any pairing link: the app's, untouched.
    CHECK_FALSE(handleLink("other://x"));
    CHECK_FALSE(handleLink(f.tenant.previewLink + string(600, 'a')));
    cycle();
    CHECK(probe.resolves == 0);
    // A bad code costs no network either.
    REQUIRE(handleLink(f.tenant.previewLink + "nope"));
    cycle();
    CHECK(f.notice == "NOT A PAIRING CODE");
    CHECK(f.net->requests == 0);
    CHECK(environment() == "beta");
}

TEST_CASE("an unpaired client makes no requests, and unpairing drops its grants") {
    Fixture f;
    auto client = f.open();
    for (int i = 0; i < 3; ++i) client.pump(true);
    client.pump(false);
    CHECK(f.net->requests == 0);
    CHECK(f.net->polls == 0);
#if GE_DS_GRANTS
    f.pair(client);
    f.net->reads["https://db/t/example/policy.json"] = {{"jws", f.token(f.policy())}};
    f.net->reads[f.root + "/control.json"] = {{"mode", "x"}};
    f.net->reads[f.root + "/commands.json"] = {{a, {{"jws", f.token(f.command(a))}}}};
    client.pump(true);
    REQUIRE(client.grantFor("base") == true);
    f.net->reads[f.root + "/control.json"] = nullptr;
    f.net->events.insert(f.root + "/control.json");
    client.pump(true);
    CHECK(f.notice == "UNPAIRED");
    CHECK_FALSE(client.paired());
    CHECK_FALSE(client.grantFor("base").has_value());
    CHECK_FALSE(f.open().grantFor("base").has_value());
#endif
}

TEST_CASE("registering an operation publishes new capabilities") {
    Fixture f;
    auto client = f.open();
    auto before = client.revision;
    auto spec = vectors().at("operations").at(1);
    spec["dev"] = false;
    client.add(spec, [](const Json&) { return Json::object(); });
    CHECK(client.revision > before);
}

TEST_CASE("a transport that cannot close neither hides the failure nor skips the backoff") {
    Fixture f;
    f.net->failClose = true;
    auto client = f.open();
    f.pair(client); // closes the old stream, and still pairs
    f.net->failReads = true;
    string what;
    try {
        client.pump(true);
    } catch (const std::exception& e) {
        what = e.what();
    }
    CHECK((what == "Dropship read failed"));
    CHECK(client.next == f.now + 2000);
    CHECK(client.delay == 4000);
    CHECK(f.net->closes >= 2);
    f.net->failReads = false;
    client.next = 0;
    client.pump(false); // background: closes the stream, then reports status
    CHECK(f.net->writes.contains(f.root + "/status.json"));
}

TEST_CASE("a captive-portal page or any malformed 200 is a failure, never an empty record") {
    Fixture f;
    auto client = f.open();
    f.pair(client);
    auto control = f.root + "/control.json", commands = f.root + "/commands.json";
    f.net->reads["https://db/t/example/policy.json"] = {{"jws", f.token(f.policy())}};
    f.net->reads[control] = {{"mode", "x"}};
    client.pump(true);
    REQUIRE(client.data.at("controlled") == true);
    for (string page : std::vector<string>{"<html><body>Sign in to Wi-Fi</body></html>", "", "{\"a\":", "null x",
                        string(maxBodyBytes + 1, ' ')}) {
        f.net->raw[control] = page;
        f.net->events.insert(control);
        f.now += 60'000;
        CHECK_THROWS(client.pump(true));
        CHECK(client.paired());
    }
    f.net->raw.erase(control);
    f.net->raw[commands] = "<html>portal</html>";
    f.now += 60'000;
    CHECK_THROWS(client.pump(true));
    CHECK(client.paired());
    CHECK(client.data.at("decisions").empty());
    // A real, parsed null still means the console removed this installation.
    f.net->raw.erase(commands);
    f.net->reads[control] = nullptr;
    f.now += 60'000;
    client.pump(true);
    CHECK_FALSE(client.paired());
    CHECK(f.notice == "UNPAIRED");
}

TEST_CASE("one bounded parser: size, depth, duplicates, trailing bytes; null is a value") {
    CHECK(parse("null").has_value());
    CHECK(parse("null")->is_null());
    CHECK_FALSE(parse("").has_value());
    CHECK_FALSE(parse("{} x").has_value());
    CHECK_FALSE(parse(R"({"a":1,"a":2})").has_value());
    CHECK(parse(string(32, '[') + string(32, ']')).has_value());
    CHECK_FALSE(parse(string(40, '[') + string(40, ']')).has_value());
    CHECK_FALSE(parse(string(100000, '[') + string(100000, ']')).has_value());
    CHECK_FALSE(parse("\"" + string(maxBodyBytes, 'a') + "\"").has_value());
}

TEST_CASE("requests and streams stay inside the tenant's two roots") {
    Fixture f;
    auto client = f.open();
    for (string url : {"https://evil.example/x", "https://dbx/t", "https://db", "http://db/x"})
        CHECK_THROWS_AS(client.request("GET", url), std::logic_error);
    CHECK(f.net->requests == 0);
    CHECK(client.request("GET", "https://db/x").status == 200);
}

TEST_CASE("signed grants overlay owned() without changing purchases or restore") {
    namespace iap = ge::iap;
    // The engine runs the client on its own thread; step() runs one of its
    // passes and pump() is the game thread's side.
    Fixture f;
    Probe probe;
    iap::setCatalogue({{.id = "base", .title = "Countries pack"}, {.id = "extra"}});
    iap::testing::clearAll();
    CHECK_FALSE(iap::owned("base"));
    Uninstall stop;
    detail::installEngine(f.tenant, platform(f, probe), true);
    auto& policy = f.net->reads["https://db/t/example/policy.json"];
    policy = {{"jws", f.token(f.policy())}};
    f.net->reads["https://doc/tenants/example/codes/" + code] = {
        {"label", "test"}, {"createdBy", "staff"}, {"expiresAt", f.now + 60'000}};
    REQUIRE(handleLink(f.tenant.previewLink + code));
    cycle();
    REQUIRE(f.notice == "PAIRED");
    CHECK(environment() == "beta");
    f.readClaim();
    auto& commands = f.net->reads[f.root + "/commands.json"];
    commands = {{a, {{"jws", f.token(f.command(a))}}}};
    f.net->events.insert(f.root + "/commands.json");
    std::vector<bool> notices;
    struct ClearListener {
        ~ClearListener() { iap::onEntitlementsChanged({}); }
    } clear;
    iap::onEntitlementsChanged([&] { notices.push_back(iap::owned("base")); });
    auto purchase = [] {
        iap::Result result;
        auto op = iap::buy("base", [&](iap::Result r) { result = r; });
        REQUIRE(result.ok);
        CHECK(result.op == op);
        CHECK(result.id == "base");
    };
    auto restore = [] {
        iap::Result result;
        const auto action = ge::UserGesture::bind([&](const ge::UserGesture& gesture) {
            const auto op = iap::restore(gesture, [&](iap::Result r) { result = r; });
            CHECK(result.op == op);
        });
        const auto dispatch = ge::detail::GestureDispatch::wrap([&](const SDL_Event&) { action(); });
        SDL_Event tap{};
        tap.type = SDL_EVENT_FINGER_UP;
        tap.tfinger.touchID = 1;
        tap.tfinger.windowID = 1;
        tap.tfinger.fingerID = 1;
        dispatch(tap);
        REQUIRE(result.op != 0);
        return result.ok;
    };
    const bool storeRestore = restore();
#if GE_DS_GRANTS
    auto spec = capabilities().at("operations").at(0);
    CHECK((spec.at("params")[0]["values"][0]["value"] == "base"));
    CHECK((spec.at("params")[0]["values"][0]["label"] == "Countries pack"));
    // A failed ack PUT cannot hide an already committed grant from the UI.
    f.net->failAck = true;
    cycle();
    REQUIRE(iap::owned("base"));
    CHECK_FALSE(iap::owned("extra"));
    CHECK((notices == std::vector<bool>{true}));
    CHECK(restore() == storeRestore);
    CHECK(grantFor("base") == true);
    f.net->failAck = false;
    f.now += 2'000;
    cycle();
    CHECK((f.ack(a)["result"] == "applied"));
    CHECK(notices.size() == 1);
    f.net->changed = true;
    auto disabled = f.policy(2);
    disabled["grants"]["macos"]["enabled"] = false;
    policy = {{"jws", f.token(disabled)}};
    cycle();
    CHECK_FALSE(iap::owned("base")); // grant only, never entered the store
    CHECK((notices == std::vector<bool>{true, false}));
    policy = {{"jws", f.token(f.policy(3))}};
    cycle();
    CHECK(iap::owned("base"));
    auto revoked = f.policy(4);
    revoked["revoked"]["grants"] = {a};
    policy = {{"jws", f.token(revoked)}};
    cycle();
    CHECK_FALSE(iap::owned("base"));
    CHECK((notices == std::vector<bool>{true, false, true, false}));

    purchase(); // purchase only
    REQUIRE(iap::owned("base"));
    CHECK_FALSE(grantFor("base").has_value());
    notices.clear();
    auto full = f.command(b);
    full["args"]["until"] = f.now + 1000;
    commands = {{b, {{"jws", f.token(full)}}}};
    cycle(); // both
    CHECK(grantFor("base") == true);
    CHECK(iap::owned("base"));
    CHECK((notices == std::vector<bool>{true}));
    f.net->changed = false;
    f.now += 1000;
    CHECK_FALSE(grantFor("base").has_value());
    CHECK(iap::owned("base")); // full expired while purchased
    cycle();
    cycle();
    CHECK((notices == std::vector<bool>{true, true}));

    f.net->changed = true;
    auto trial = f.command(c, "trial");
    trial["args"]["until"] = f.now + 1000;
    commands = {{c, {{"jws", f.token(trial)}}}};
    cycle();
    CHECK_FALSE(iap::owned("base"));
    CHECK(restore() == storeRestore);
    CHECK_FALSE(iap::owned("base"));
    f.net->changed = false;
    f.now += 1000;
    // Re-verified on query even before pump gets a chance to notify the UI.
    CHECK(iap::owned("base"));
    cycle();
    CHECK((notices == std::vector<bool>{true, true, false, true}));

    iap::testing::clearAll();
    f.net->changed = true;
    const string d(26, 'd'), e(26, 'e');
    commands = {{d, {{"jws", f.token(f.command(d, "trial"))}}}};
    cycle();
    purchase(); // a real store purchase during a trial remains credited
    CHECK_FALSE(iap::owned("base"));
    commands = {{e, {{"jws", f.token(f.command(e, "store"))}}}};
    cycle();
    CHECK(iap::owned("base"));
    CHECK_FALSE(grantFor("base").has_value());
#else
    cycle();
    CHECK(capabilities().at("operations").empty());
    CHECK((f.ack(a)["reason"] == "unsupported-operation"));
    CHECK_FALSE(iap::owned("base"));
    CHECK(notices.empty());
    purchase();
    CHECK(iap::owned("base"));
    CHECK(restore() == storeRestore);
    CHECK_FALSE(grantFor("base").has_value());
#endif
}

TEST_CASE("operation handlers run on the game thread, from pump") {
    Fixture f;
    Probe probe;
    probe.stored = false;
    Uninstall stop;
    detail::installEngine(f.tenant, platform(f, probe), true);
    auto game = std::this_thread::get_id();
    int calls = 0;
    registerOperation(vectors().at("operations")[1], [&](const Json&) {
        CHECK(std::this_thread::get_id() == game);
        ++calls;
        return Json::object();
    });
    f.net->reads["https://db/t/example/policy.json"] = {{"jws", f.token(f.policy())}};
    f.net->reads["https://doc/tenants/example/codes/" + code] = {
        {"label", "test"}, {"createdBy", "staff"}, {"expiresAt", f.now + 60'000}};
    REQUIRE(handleLink(f.tenant.previewLink + code));
    cycle();
    f.readClaim();
    auto cmd = f.command(a);
    cmd["operation"] = "tunable.set";
    cmd["args"] = {{"name", "gain"}, {"value", 2}};
    f.net->reads[f.root + "/commands.json"] = {{a, {{"jws", f.token(cmd)}}}};
    f.net->events.insert(f.root + "/commands.json");
    cycle();
    CHECK(calls == 1);
    CHECK(f.ack(a)["result"] == "applied");
}

TEST_CASE("uninstall does not wait out a pending handler call, and its command stays unconsumed") {
    Fixture f;
    Probe probe;
    int ran = 0;
    {
        Uninstall stop;
        detail::installEngine(f.tenant, platform(f, probe), true);
        registerOperation(vectors().at("operations")[1], [&](const Json&) {
            ++ran;
            return Json::object();
        });
        f.net->reads["https://db/t/example/policy.json"] = {{"jws", f.token(f.policy())}};
        f.net->reads["https://doc/tenants/example/codes/" + code] = {
            {"label", "test"}, {"createdBy", "staff"}, {"expiresAt", f.now + 60'000}};
        REQUIRE(handleLink(f.tenant.previewLink + code));
        cycle();
        REQUIRE(f.notice == "PAIRED");
        f.readClaim();
        auto cmd = f.command(a);
        cmd["operation"] = "tunable.set";
        cmd["args"] = {{"name", "gain"}, {"value", 2}};
        f.net->reads[f.root + "/commands.json"] = {{a, {{"jws", f.token(cmd)}}}};
        f.net->events.insert(f.root + "/commands.json");
        // Returns once the worker is inside its handler call, which only the
        // game thread (this one, not pumping) can serve.
        REQUIRE(detail::step(false)); // a call is queued, so uninstall() has one to abandon
        auto begin = std::chrono::steady_clock::now();
        detail::uninstall();
        // handlerWait is 10 s; a call nobody started must give up at once.
        CHECK(std::chrono::steady_clock::now() - begin < std::chrono::seconds(5));
    }
    CHECK(ran == 0);
    CHECK_FALSE(f.net->attempts.contains(f.root + "/acks/" + a + ".json"));
    CHECK_FALSE(f.net->writes.contains(f.root + "/acks/" + a + ".json"));
    // The next start still has the command to run.
    auto reopened = f.open();
    reopened.add(vectors().at("operations")[1], [&](const Json&) {
        ++ran;
        return Json::object();
    });
    f.net->changed = true;
    reopened.pump(true);
    CHECK(ran == 1);
    CHECK((f.ack(a)["result"] == "applied"));
}

#if GE_DS_GRANTS
TEST_CASE("the published snapshot drops a grant whose acknowledgement could not be signed") {
    namespace iap = ge::iap;
    Fixture f;
    Probe probe;
    auto locked = std::make_shared<bool>(false);
    auto real = f.device.signDer;
    f.device.signDer = [real, locked](const string& message) -> string {
        if (*locked) throw std::runtime_error("keystore locked");
        return real(message);
    };
    iap::setCatalogue({{.id = "base", .title = "Countries pack"}});
    iap::testing::clearAll();
    Uninstall stop;
    detail::installEngine(f.tenant, platform(f, probe), true);
    f.net->reads["https://db/t/example/policy.json"] = {{"jws", f.token(f.policy())}};
    f.net->reads["https://doc/tenants/example/codes/" + code] = {
        {"label", "test"}, {"createdBy", "staff"}, {"expiresAt", f.now + 60'000}};
    REQUIRE(handleLink(f.tenant.previewLink + code));
    cycle();
    REQUIRE(f.notice == "PAIRED");
    f.readClaim();
    auto& commands = f.net->reads[f.root + "/commands.json"];
    commands = {{a, {{"jws", f.token(f.command(a))}}}};
    f.net->events.insert(f.root + "/commands.json");
    cycle();
    REQUIRE(grantFor("base") == true);
    // The client writes the new grant before it signs the ack. When signing
    // fails it is unhealthy, and the engine must publish a snapshot without
    // grants rather than keep the old one or expose the new one.
    *locked = true;
    commands = {{b, {{"jws", f.token(f.command(b))}}}};
    f.net->events.insert(f.root + "/commands.json");
    cycle();
    CHECK_FALSE(grantFor("base").has_value());
    CHECK_FALSE(iap::owned("base"));
}
#endif
