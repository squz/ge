// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <ge/dropship.h>
#include <map>
#include <set>
#include <stdexcept>
#include <string_view>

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
// An operation handler was abandoned because the engine is shutting down, so
// it never ran. The command it belongs to must stay unconsumed.
struct EngineStopping : std::runtime_error {
    EngineStopping() : std::runtime_error("engine stopping: operation not run") {}
};
struct Device {
    string platform, environment, spki; // canonical DER bytes
    std::function<string(const string&)> signDer;
    std::function<string()> read;
    std::function<void(const string&)> write; // atomic, throws on failure
};
// Platform. All but appForeground run on Dropship's thread only.
// The environment this running app proves it is in: "development" (DEBUG
// builds), "beta", or "production" for anything else, including any
// failure or doubt. Never "beta" unless the running app's id is `app`.
// May block (StoreKit) but returns within its own deadline.
string resolveEnvironment(const string& app);
// Persisted state exists for this app and tenant. Creates nothing.
bool hasState(const string& app, const string& tenant);
// Opens (creating if needed) the installation key and state file.
Device openDevice(const string& app, const string& tenant, const string& environment);
// The app is in the foreground by the platform's own lifecycle.
bool appForeground();

// Test seam: install with injected platform functions. manual: the
// worker runs one pass per step() instead of on its own schedule.
struct Platform {
    std::function<string()> resolve;
    std::function<bool()> stored;
    std::function<Device(const string& environment)> open;
    std::function<bool()> foreground;
    std::function<Ms()> clock;
};
void installEngine(const Tenant&, Platform, bool manual = false);
bool step(bool serve = true); // manual mode: one worker pass, then wait for it. serve=false
                              // returns as soon as the worker blocks on a handler call the game
                              // thread has not served (the pass is then still running); the
                              // result says whether it did, false once the pass is over
void uninstall(); // tests only: stop the worker and forget the engine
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
// The one parser for untrusted JSON: response bodies, JWS parts and the
// state file. nullopt for anything over maxBodyBytes, nested deeper than
// 32, with duplicate keys, or not exactly one JSON value. A valid "null"
// is a value, never a failure.
std::optional<Json> parse(std::string_view);
bool idValid(const string&);
bool integer(const Json&);
bool bounded(const Json&, size_t);
bool validState(const Json&);
bool arguments(const Json& spec, Json& args);
void validate(const Json& spec);
// Registration rules. False: a dev operation in a release build (skipped).
bool admissible(const Json& spec, const string& tenant);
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
// Validates a tenant configuration and decodes its trust list (kid -> DER).
std::map<string, string> trustList(const Tenant&);
struct Response {
    int status = 0; // 0: failed, including any body that did not parse
    Json body;
};
struct Client {
    Tenant config;
    Device device;
    Protocol protocol;
    Json lastCaps;
    Json data = Json::object();
    std::function<Ms()> clock;
    Ms offset = 0, next = 0, connected = -1, heartbeat = 0, delay = 2000;
    bool dirty = true, active = true, healthy = true;
    uint64_t revision = 0; // bumped on every state change
    Client(Tenant, Device, std::function<Ms()>, const std::vector<std::pair<string, string>>&);
    Ms now() const { return clock() + offset; }
    bool paired() const { return data.contains("channel"); }
    void save();
    void add(Json spec, Handler);
    Json capabilities() const;
    std::optional<bool> grantFor(const string&) const;
    void commands(const Json&);
    void policy(const string&);
    Response request(const string&, const string&, Json body = nullptr);
    bool allowed(const string& url) const;
    bool link(const string&);
    void pump(bool);
    string channel() const;
};
} // namespace ge::dropship::detail
