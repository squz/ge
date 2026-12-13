// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <ge/dropship.h>
#include <map>
#include <set>

#if defined(DEBUG) && DEBUG && !defined(NDEBUG)
#define GE_DS_DEVELOPMENT 1
#endif
#if !defined(GE_SERVER_BUILD) && (GE_DS_DEVELOPMENT || GE_DROPSHIP_GRANTS == 1)
#define GE_DS_GRANTS 1
#endif

namespace ge::dropship::detail {
using std::string;
using Ms = int64_t;
constexpr Ms skew = 300'000;
constexpr Ms day = 86'400'000;
constexpr size_t maxJws = 16384;
struct Device {
    string platform, environment, spki; // canonical DER bytes
    std::function<string(const string&)> signDer;
    std::function<string()> read;
    std::function<void(const string&)> write; // atomic, throws on failure
};
void installClient(const Tenant&, Device, std::function<Ms()>);
Device openDevice(const string& app, const string& tenant);
string sha256(const string&);
bool verifyDer(const string& spki, const string& bytes, const string& signature);
string encode(const string&);
string decode(const string&);
string installation(const string& spki);
string channelFor(const string& rawProof);
string sign(const Device&, const string& bytes);
bool verify(const string& spki, const string& bytes, const string& signature);
string pairing(const Tenant&, const Device&, const string& code);
string signedJws(const Device&, const string& kid, const string& type, const Json&);
bool verifyAck(const string& jws, const string& spki, const string& command);
Json parse(const string&);
bool idValid(const string&);
bool integer(const Json&);
bool bounded(const Json&, size_t);
bool validState(const Json&);
bool arguments(const Json& spec, Json& args);
void validate(const Json& spec);
struct Operation {
    Json spec;
    Handler handler;
};
struct Verdict {
    string result, reason;
    Json payload;
};
struct Grant {
    bool owned;
    Ms until;
    string command;
};
struct Protocol {
    string tenant, app, id, environment, platform;
    std::map<string, string> keys; // DER
    std::map<string, Operation> ops;
    Json policy;
    Ms serial = -1, confirmed = -1;
    std::map<string, std::set<string>> revoked;
    std::map<string, Ms> seen;
    string adopt(const string&, Ms now);
    Verdict check(const string&, Ms now, bool stored = false, const string& record = {}) const;
    std::optional<Grant> grant(const string&, const string& product, Ms now) const;
    Ms policyLifetime() const;
    bool enabled(Ms now) const;
    bool denied(const string& kind, const string& value) const;
};
#if GE_DS_GRANTS
Json entitlement(const std::vector<std::pair<string, string>>& products);
#endif
struct Client {
    Tenant config;
    Device device;
    Protocol protocol;
    Json lastCaps;
    Json data = Json::object();
    std::function<Ms()> clock;
    Ms offset = 0, next = 0, connected = -1, heartbeat = 0, delay = 2000;
    bool dirty = true, active = true, healthy = true;
    Client(Tenant, Device, std::function<Ms()>, const std::vector<std::pair<string, string>>&);
    Ms now() const { return clock() + offset; }
#if GE_DS_GRANTS
    // Notification state only. Ownership queries never consult this map.
    std::map<string, string> announced;
    Ms nextCheck = 0, lastCheck = 0;
    bool grantsChanged();
#endif
    void save();
    void add(Json spec, Handler);
    Json capabilities() const;
    std::optional<bool> grantFor(const string&) const;
    void commands(const Json&);
    void policy(const string&);
    Reply request(const string&, const string&, Json body = nullptr);
    bool link(const string&);
    void pump(bool);
    string channel() const;
};
} // namespace ge::dropship::detail
