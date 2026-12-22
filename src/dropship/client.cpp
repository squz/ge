// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
#include "internal.h"
#include <algorithm>
#include <regex>

namespace ge::dropship::detail {
namespace {
constexpr Ms heartbeatMs = 30'000;
constexpr Ms firstRetry = 2'000;
constexpr Ms maxRetry = 30'000;
const std::regex codePattern("[0-9a-f]{32}");
string field(const Json& j, const string& key) {
    if (!j.is_object() || !j.contains(key) || !j.at(key).is_string()) return {};
    return j.at(key);
}
bool success(int code) { return code >= 200 && code < 300; }
} // namespace

std::map<string, string> trustList(const Tenant& config) {
    if (!std::regex_match(config.tenant, std::regex("[a-z][a-z0-9-]{1,30}")) || config.app.empty() ||
        config.app.size() > 200 || !bounded(config.model, 100) ||
        !config.database.starts_with("https://") || !config.firestoreDocuments.starts_with("https://") ||
        config.previewLink.empty() || config.previewLink.size() > 200 || !config.transport ||
        !config.notice)
        throw std::invalid_argument("invalid Dropship configuration");
    std::map<string, string> keys;
    for (auto& [kid, key] : config.trustedKeys) {
        auto der = decode(key);
        if (kid.empty() || der.size() != 91 || !keys.emplace(kid, der).second)
            throw std::invalid_argument("invalid Dropship trust list");
    }
    if (keys.empty()) throw std::invalid_argument("empty Dropship trust list");
    return keys;
}

Client::Client(Tenant t, Device d, std::function<Ms()> time,
               const std::vector<std::pair<string, string>>& products)
    : config(std::move(t)), device(std::move(d)), clock(std::move(time)) {
    auto& p = protocol;
    p.keys = trustList(config);
    // Inert in production: the engine never gets this far there, and the
    // client refuses to exist if it somehow does.
    if (device.environment != "beta" && device.environment != "development")
        throw std::logic_error("Dropship is inert in production");
    p.tenant = config.tenant;
    p.app = config.app;
    p.id = installation(device.spki);
    p.environment = device.environment;
    p.platform = device.platform;
    auto saved = device.read();
    if (!saved.empty()) {
        if (saved.size() <= 64 ||
            !verify(device.spki, "ge.dropship.state\n" + saved.substr(64), saved.substr(0, 64)))
            throw std::runtime_error("invalid Dropship state");
        auto parsed = parse(saved.substr(64));
        if (!parsed || !parsed->is_object()) throw std::runtime_error("invalid Dropship state");
        data = std::move(*parsed);
        if (data.at("tenant") != p.tenant || data.at("app") != p.app)
            throw std::runtime_error("wrong Dropship state");
        p.seen = data.at("seen").get<decltype(p.seen)>();
        p.revoked = data.at("revoked").get<decltype(p.revoked)>();
        p.serial = data.at("serial");
        if (data.contains("policy")) p.adopt(data.at("policy"), data.at("confirmed"));
        if (!data.contains("decisions")) {
            // Older clients stored a public pairing code as the channel. The original
            // proof is unavailable, so retain installation state but require a new claim.
            bool paired = data.erase("channel") != 0;
            data.erase("sent");
            data.erase("acks");
            data["decisions"] = Json::object();
            save();
            if (paired) config.notice("PAIR AGAIN");
        }
        if (!paired() && data.contains("grants")) {
            // An unpaired installation never fetches policy, so nothing could
            // revoke these. Fall back to the store's answer.
            data.erase("grants");
            save();
        }
    } else {
        data = {{"tenant", p.tenant}, {"app", p.app}, {"decisions", Json::object()}};
        save();
    }
#if GE_DS_GRANTS
    if (!products.empty()) p.ops.emplace("entitlement.set", Operation{entitlement(products), {}});
#endif
}

// Closing a stream is housekeeping. A transport that cannot close must not
// replace the error being handled, skip the state that follows, or turn a
// backoff into a tight retry loop.
static void closeQuietly(Transport& transport) noexcept {
    try {
        transport.disconnect();
    } catch (...) {
    }
}

void Client::save() {
    // A failed write leaves the process unable to guarantee replay protection.
    // Stop accepting commands and overrides until a clean reopen.
    healthy = false;
    ++revision;
    data["seen"] = protocol.seen;
    data["revoked"] = protocol.revoked;
    data["serial"] = protocol.serial;
    data["confirmed"] = protocol.confirmed;
    auto body = data.dump();
    auto signature = sign(device, "ge.dropship.state\n" + body);
    if (!verify(device.spki, "ge.dropship.state\n" + body, signature))
        throw std::runtime_error("installation key changed");
    device.write(signature + body);
    healthy = true;
    ++revision;
}

bool admissible(const Json& spec, const string& tenant) {
    validate(spec);
    string name = spec.at("name");
    if (name.starts_with("entitlement.") ||
        (name.starts_with("x.") && !name.starts_with("x." + tenant + ".")))
        throw std::invalid_argument("reserved operation");
#if !GE_DS_DEVELOPMENT
    if (spec.value("dev", false)) return false;
#endif
    return true;
}

void Client::add(Json spec, Handler handler) {
    if (!handler) throw std::invalid_argument("missing handler");
    if (!admissible(spec, config.tenant)) return;
    string name = spec.at("name");
    if (protocol.ops.size() >= 64 ||
        !protocol.ops.emplace(name, Operation{std::move(spec), std::move(handler)}).second)
        throw std::invalid_argument("too many or duplicate operations");
    dirty = true;
    ++revision; // capabilities() changed: publish them
}

Json Client::capabilities() const {
    Json ops = Json::array();
    for (auto& [name, op] : protocol.ops) {
        auto spec = op.spec;
#if GE_DS_GRANTS
        if (name == "entitlement.set") {
            auto product =
                data.value("lastProduct", spec["params"][0]["values"][0]["value"].get<string>());
            auto grant = grantFor(product);
            spec["state"] = {{"product", product},
                             {"state", grant ? (*grant ? "full" : "trial") : "store"},
                             {"effective", grant.has_value()}};
        }
#endif
        ops.push_back(std::move(spec));
    }
    return {{"v", 1},
            {"typ", "capabilities"},
            {"installation", protocol.id},
            {"app", protocol.app},
            {"platform", protocol.platform},
            {"environment", protocol.environment},
            {"protocols", {1}},
            {"operations", ops}};
}

std::optional<bool> Client::grantFor(const string& product) const {
#if GE_DS_GRANTS
    if (healthy && data.contains("grants")) {
        auto grant = field(data.at("grants"), product);
        if (!grant.empty()) {
            if (auto verified = protocol.grant(grant, product, now())) return verified->owned;
        }
    }
#endif
    return {};
}


void Client::policy(const string& jws) {
    auto why = protocol.adopt(jws, now());
    if (why.empty()) data["policy"] = jws;
    save();
    dirty = true;
    if (!why.empty()) config.notice("POLICY REFUSED: " + why);
}

void Client::commands(const Json& records) {
    if (!data.contains("channel")) throw std::logic_error("Dropship not paired");
    if (!healthy || (!records.is_object() && !records.is_null()))
        throw std::runtime_error("invalid Dropship command state");
    auto acks = request("GET", channel() + "/acks.json");
    if (acks.status != 200 || (!acks.body.is_object() && !acks.body.is_null()))
        throw std::runtime_error("Dropship acknowledgement read failed");
    // Sort on authenticated payloads only. Recheck immediately before
    // dispatch so earlier commands and the clock are reflected.
    std::vector<std::pair<Ms, string>> order;
    auto& p = protocol;
    std::erase_if(p.seen, [&](auto& v) { return now() - v.second > skew; });
    auto& decisions = data["decisions"];
    bool changed = false;
    for (auto& [id, row] : records.items()) {
        if (!idValid(id)) continue;
        auto jws = field(row, "jws");
        if (decisions.contains(id)) {
            auto& decision = decisions.at(id);
            auto digest = encode(sha256(jws));
            if (decision.at("digest") != digest) {
                // A resend can replace an overwritten ack, never the original outcome.
                decision["digest"] = digest;
                decision.erase("frozen");
            } else {
                if (decision.at("pending").get<bool>() || decision.value("frozen", false)) continue;
                auto slot = acks.body.find(id);
                if (slot != acks.body.end() && decision.at("ack") == field(*slot, "jws")) continue;
            }
            // A resend, deleted slot or overwritten slot needs the original signed bytes.
            decision["pending"] = true;
            changed = true;
            continue;
        }
        auto v = p.check(jws, now(), false, id);
        order.emplace_back(v.result == "applied" ? v.payload["iat"].get<Ms>() : 0, id);
    }
    if (changed) save();
    std::sort(order.begin(), order.end());
    for (auto& [_, id] : order) {
        string jws = field(records.at(id), "jws");
        auto at = now();
        auto v = p.check(jws, at, false, id);
        Json state;
        if (v.result == "applied") {
            p.seen[id] = v.payload["exp"];
            string name = v.payload["operation"];
            auto& args = v.payload["args"];
#if GE_DS_GRANTS
            if (name == "entitlement.set") {
                string product = args.at("product");
                // Never expose this change if signing or saving the ack fails.
                // The revision moves with the flag, as in save(), so a throw
                // before save() republishes without the old grant too.
                healthy = false;
                ++revision;
                data["lastProduct"] = product;
                if (args["state"] == "store") {
                    if (data.contains("grants")) data["grants"].erase(product);
                } else
                    data["grants"][product] = jws;
                state = {{"product", product},
                         {"state", args["state"]},
                         {"effective", args["state"] != "store"}};
            } else
#endif
            {
                save(); // arbitrary app effects cannot be transacted with our file
                auto& op = p.ops.at(name);
                try {
                    state = op.handler(args);
                    if (!validState(state)) throw std::runtime_error("invalid state");
                    op.spec["state"] = state;
                } catch (const EngineStopping&) {
                    // The handler never ran. Sign and send nothing, and forget
                    // the replay id saved above, so the command runs on the
                    // next start instead of being consumed by a rejection.
                    // Stop the pass: a later command (entitlement.set calls no
                    // handler) must not be applied ahead of this one.
                    p.seen.erase(id);
                    save();
                    break;
                } catch (...) {
                    state = nullptr;
                    v = {"rejected", "failed", {}};
                }
            }
            dirty = true;
        }
        Json ack = {{"v", 1},   {"typ", "ack"},      {"command", id}, {"installation", p.id},
                    {"at", at}, {"result", v.result}};
        if (!v.reason.empty()) ack["reason"] = v.reason;
        if (v.reason == "failed") ack["message"] = "Operation failed";
        if (!state.is_null()) ack["state"] = state;
        decisions[id] = {{"ack", signedJws(device, p.id, "dropship-ack+jws", ack)},
                         {"digest", encode(sha256(jws))},
                         {"pending", true}};
        save(); // replay id, grant and unsent ack are one atomic write
    }
    bool refused = false, retry = false;
    changed = false;
    for (auto it = decisions.begin(); it != decisions.end();) {
        if (it->at("pending")) {
            int status = 0;
            try {
                status =
                    request("PUT", channel() + "/acks/" + it.key() + ".json", {{"jws", it->at("ack")}})
                        .status;
            } catch (const std::exception&) {
                // Treat transport exceptions like status 0. Try every other ack first.
            }
            if (status == 403 || status == 401) {
                // The database closed this slot. Only a new command JWS reopens it.
                (*it)["frozen"] = true;
                refused = true;
            } else if (!success(status)) {
                retry = true;
                ++it;
                continue;
            }
            (*it)["pending"] = false;
            changed = true;
        }
        if (!records.contains(it.key())) {
            it = decisions.erase(it);
            changed = true;
        } else
            ++it;
    }
    if (changed) save();
    if (refused) config.notice("ACKNOWLEDGEMENT REFUSED");
    if (retry) throw std::runtime_error("Dropship acknowledgement pending");
}

bool Client::allowed(const string& url) const {
    for (auto* root : {&config.database, &config.firestoreDocuments})
        if (url.size() > root->size() && url.starts_with(*root) && url[root->size()] == '/') return true;
    return false;
}
// Every response passes through here: one bounded parse, then the
// document-store decode. Anything malformed is a failure (status 0), never
// a 2xx with an empty body, so callers cannot mistake it for "no record".
Response Client::request(const string& method, const string& url, Json body) {
    if (!allowed(url)) throw std::logic_error("Dropship URL outside the tenant");
    string text;
    if (!body.is_null()) text = config.transport->encode(url, body).dump();
    auto r = config.transport->request(method, url, text);
    if (r.status < 100 || r.status > 599) return {};
    if (r.serverMs > 0) {
        auto delta = r.serverMs - clock();
        offset = (delta > skew || delta < -skew) ? delta : 0;
    }
    if (!success(r.status)) return {r.status, nullptr};
    auto parsed = parse(r.text);
    if (!parsed) return {};
    auto decoded = config.transport->decode(url, std::move(*parsed));
    if (!decoded) return {};
    return {r.status, std::move(*decoded)};
}
string Client::channel() const {
    return config.database + "/t/" + config.tenant + "/channels/" + data.at("channel").get<string>();
}
bool Client::link(const string& url) {
    if (!url.starts_with(config.previewLink)) return false;
    auto notice = [&](string text) {
        config.notice(text);
        return true;
    };
    auto code = url.substr(config.previewLink.size());
    if (code.size() != 32 || !std::regex_match(code, codePattern)) return notice("NOT A PAIRING CODE");
    if (!healthy) return notice("STORAGE UNAVAILABLE");
    auto base = config.firestoreDocuments + "/tenants/" + config.tenant;
    auto get = request("GET", base + "/codes/" + code);
    if (get.status == 404) return notice("CODE NOT FOUND");
    if (!success(get.status)) return notice("NO CONNECTION");
    auto& doc = get.body;
    if (!doc.is_object() || !integer(doc["expiresAt"]) || field(doc, "label").empty() ||
        field(doc, "createdBy").empty())
        return notice("BAD CODE");
    auto expires = doc["expiresAt"].get<Ms>();
    if (expires <= now()) return notice("CODE EXPIRED");
    if (expires - now() > 30 * 60 * 1000) return notice("BAD CODE");
    auto proof = sign(device, pairing(config, device, code));
    Json claim = {{"v", 1},
                  {"tenant", config.tenant},
                  {"app", config.app},
                  {"installation", protocol.id},
                  {"environment", device.environment},
                  {"platform", device.platform},
                  {"model", config.model},
                  {"publicKey", encode(device.spki)},
                  {"proof", encode(proof)}};
    auto post = request("POST", base + "/claims?documentId=" + code, claim);
    if (post.status == 409) return notice("CODE ALREADY USED");
    if (post.status == 403) return notice("CODE EXPIRED");
    if (!success(post.status)) return notice("NO CONNECTION");
    closeQuietly(*config.transport);
    data["channel"] = channelFor(proof);
    data["decisions"] = Json::object();
    data["controlled"] = false;
    save();
    dirty = true;
    next = heartbeat = 0;
    connected = -1;
    return notice("PAIRED");
}

void Client::pump(bool foreground) {
    if (!healthy) throw std::runtime_error("Dropship storage unavailable");
    // Unpaired: no network at all. Only a pairing link (link()) starts it.
    if (!paired()) {
        active = foreground;
        return;
    }
    if (!active && !foreground) return;
    active = foreground;
    auto status = [&] {
        Json body = {{"protocol", 1},
                     {"installation", protocol.id},
                     {"heartbeatS", 30},
                     {"policySerial", protocol.serial},
                     {"background", !active},
                     {"state", active ? "connected" : "background"},
                     {"at", {{".sv", "timestamp"}}}};
        if (!success(request("PUT", channel() + "/status.json", body).status))
            throw std::runtime_error("Dropship status unavailable");
        heartbeat = clock() + heartbeatMs;
    };
    if (!active) {
        connected = -1;
        next = 0;
        closeQuietly(*config.transport);
        status();
        return;
    }
    if (clock() < next) return;
    try {
        bool refreshed = false;
        auto poll = [&](const string& url) {
            if (!allowed(url)) throw std::logic_error("Dropship URL outside the tenant");
            auto event = config.transport->poll(url);
            if (event == Transport::Event::Disconnected)
                throw std::runtime_error("Dropship disconnected");
            return event == Transport::Event::Changed;
        };
        auto follow = [&](const string& url, auto consume, bool refresh = false) {
            if (!poll(url) && !refresh && connected >= 0) return;
            auto r = request("GET", url);
            if (r.status != 200) throw std::runtime_error("Dropship read failed");
            consume(r.body);
            refreshed = true;
        };
        // A healthy but quiet stream can outlive maxStaleS. Only a fresh
        // read can extend the policy, never the heartbeat or a cached event.
        bool renew = protocol.confirmed >= 0 &&
                     now() - protocol.confirmed >= protocol.policyLifetime() - heartbeatMs;
        follow(
            config.database + "/t/" + config.tenant + "/policy.json",
            [&](auto& j) { policy(field(j, "jws")); }, renew);
        if (data.contains("channel")) {
            follow(channel() + "/control.json", [&](auto& j) {
                if (j.is_null() && data.value("controlled", false)) {
                    // A parsed, authentic-transport null: the console removed
                    // this installation. Failures never reach here.
                    data.erase("channel");
                    data.erase("grants");
                    data["decisions"] = Json::object();
                    save();
                    closeQuietly(*config.transport);
                    config.notice("UNPAIRED");
                } else if (j.is_object()) {
                    if (!data.value("controlled", false)) {
                        data["controlled"] = true;
                        save();
                    }
                    if (config.preview) config.preview(j);
                }
            });
            if (!data.contains("channel")) {
                connected = -1;
                return;
            }
            // Read both snapshots on each pass, including ack-only events. The heartbeat
            // covers a missed event without a GET on every worker pass.
            bool repair = poll(channel() + "/acks.json") || refreshed || clock() >= heartbeat;
            follow(channel() + "/commands.json", [&](auto& j) { commands(j); }, repair);
            if (dirty || connected < 0 || clock() >= heartbeat) {
                auto caps = capabilities();
                if (dirty || connected < 0 || caps != lastCaps) {
                    if (!success(request("PUT", channel() + "/capabilities.json", caps).status))
                        throw std::runtime_error("Dropship capability write failed");
                    lastCaps = std::move(caps);
                    dirty = false;
                }
            }
            if (connected < 0 || clock() >= heartbeat) status();
        }
        if (connected < 0) connected = clock();
        if (clock() - connected >= heartbeatMs) delay = firstRetry;
    } catch (...) {
        connected = -1;
        next = clock() + delay;
        delay = std::min(delay * 2, maxRetry);
        closeQuietly(*config.transport);
        throw;
    }
}
} // namespace ge::dropship::detail
