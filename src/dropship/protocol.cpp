// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
#include "internal.h"
#include <algorithm>
#include <regex>

namespace ge::dropship::detail {
namespace {
constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
string base(const string& input, const char* chars, unsigned width) {
    string out;
    unsigned bits = 0, n = 0;
    const unsigned mask = (1u << width) - 1;
    for (unsigned char c : input) {
        bits = (bits << 8) | c;
        n += 8;
        while (n >= width) {
            n -= width;
            out += chars[(bits >> n) & mask];
        }
    }
    if (n) out += chars[(bits << (width - n)) & mask];
    return out;
}

string derInteger(string x) {
    x.erase(0, x.find_first_not_of('\0'));
    if (x.empty() || (x[0] & 128)) x.insert(0, 1, '\0');
    return string{char(2), char(x.size())} + x;
}

bool natural(const Json& v) { return integer(v) && v.get<Ms>() >= 0; }
bool member(const Json& a, const Json& x) { return std::find(a.begin(), a.end(), x) != a.end(); }
bool environmentName(const Json& v) { return v == "development" || v == "beta" || v == "production"; }

struct Token {
    string kid;
    Json payload;
    string read(const string& jws, const string& type, const Protocol& ctx) {
        auto a = jws.find('.'), b = jws.rfind('.');
        if (jws.size() > maxJws || a == b || jws.find('.', a + 1) != b) return "malformed";
        auto header = parse(decode(jws.substr(0, a)));
        auto raw = decode(jws.substr(b + 1));
        if (!header || !header->is_object()) return "malformed";
        auto& h = *header;
        if (h["alg"] != "ES256" || h["typ"] != type || h.contains("crit") || h.contains("b64") ||
            raw.size() != 64)
            return "malformed";
        if (!h["kid"].is_string()) return "unknown-key";
        kid = h["kid"];
        auto key = ctx.keys.find(kid);
        if (key == ctx.keys.end()) return "unknown-key";
        if (ctx.denied("keys", kid)) return "revoked-key";
        if (!verify(key->second, jws.substr(0, b), raw)) return "bad-signature";
        auto body = parse(decode(jws.substr(a + 1, b - a - 1)));
        if (!body) return "malformed";
        payload = std::move(*body);
        if (!payload.is_object() || !integer(payload["v"]) || payload["v"] != 1) return "malformed";
        return {};
    }
};
} // namespace

string encode(const string& s) { return base(s, alphabet, 6); }
string decode(const string& s) {
    string out;
    unsigned bits = 0, n = 0;
    for (char c : s) {
        auto i = std::string_view(alphabet).find(c);
        if (i == string::npos) return {};
        bits = (bits << 6) | unsigned(i);
        n += 6;
        if (n >= 8) {
            n -= 8;
            out += char(bits >> n);
        }
    }
    if (n >= 6 || (bits & ((1u << n) - 1))) return {};
    return out;
}
string installation(const string& spki) {
    return base(sha256(spki).substr(0, 16), "abcdefghijklmnopqrstuvwxyz234567", 5);
}
string channelFor(const string& rawProof) {
    return base(sha256(string("dropship-channel") + '\0' + rawProof).substr(0, 16), "0123456789abcdef",
                4);
}
string sign(const Device& d, const string& bytes) {
    auto der = d.signDer(bytes);
    auto invalid = std::runtime_error("invalid platform P-256 signature");
    if (der.size() < 8 || der.size() > 72 || der[0] != 48 || size_t(der[1]) + 2 != der.size())
        throw invalid;
    string raw;
    size_t i = 2;
    for (int part = 0; part < 2; ++part) {
        if (i + 2 > der.size() || der[i++] != 2) throw invalid;
        size_t n = uint8_t(der[i++]);
        if (!n || n > 33 || i + n > der.size() || (der[i] & 128)) throw invalid;
        if (n == 33) {
            if (der[i++] != 0) throw invalid;
            --n;
        }
        raw.append(32 - n, '\0').append(der, i, n);
        i += n;
    }
    if (i != der.size()) throw invalid;
    return raw;
}
bool verify(const string& spki, const string& bytes, const string& raw) {
    if (raw.size() != 64) return false;
    auto rs = derInteger(raw.substr(0, 32)) + derInteger(raw.substr(32));
    return verifyDer(spki, bytes, string{char(48), char(rs.size())} + rs);
}

std::optional<Json> parse(std::string_view s) {
    // Reject oversized input, duplicate keys and deep nesting before
    // constructing untrusted trees. nlohmann's parser is iterative, so the
    // depth check runs before any recursion can.
    if (s.empty() || s.size() > maxBodyBytes) return std::nullopt;
    std::vector<std::set<string>> stack;
    try {
        return Json::parse(s, [&](int depth, Json::parse_event_t e, Json& value) {
            using E = Json::parse_event_t;
            if (depth > 32) throw std::invalid_argument("nested JSON");
            if (e == E::object_start) stack.emplace_back();
            if (e == E::key && !stack.back().insert(value.get<string>()).second)
                throw std::invalid_argument("duplicate key");
            if (e == E::object_end) stack.pop_back();
            return true;
        });
    } catch (const Json::exception&) {
        return std::nullopt;
    } catch (const std::invalid_argument&) {
        return std::nullopt;
    }
}

string pairing(const Tenant& t, const Device& d, const string& code) {
    return Json{{"v", 1},
                {"typ", "pairing"},
                {"tenant", t.tenant},
                {"app", t.app},
                {"installation", installation(d.spki)},
                {"code", code},
                {"environment", d.environment}}
        .dump();
}
string signedJws(const Device& d, const string& kid, const string& type, const Json& payload) {
    auto input = encode(Json{{"alg", "ES256"}, {"kid", kid}, {"typ", type}}.dump()) + "." +
                 encode(payload.dump());
    return input + "." + encode(sign(d, input));
}
bool verifyAck(const string& jws, const string& spki, const string& command) {
    Protocol ctx;
    ctx.id = installation(spki);
    ctx.keys.emplace(ctx.id, spki);
    Token token;
    if (!token.read(jws, "dropship-ack+jws", ctx).empty()) return false;
    auto& p = token.payload;
    return p["typ"] == "ack" && p["installation"] == ctx.id && idValid(command) &&
           p["command"] == command && natural(p["at"]) &&
           (p["result"] == "rejected"
                ? p["reason"].is_string()
                : ((p["result"] == "applied" || p["result"] == "expired") && !p.contains("reason")));
}

bool idValid(const string& id) {
    return id.size() == 26 && id.find_first_not_of("abcdefghijklmnopqrstuvwxyz234567") == string::npos;
}
bool integer(const Json& v) {
    return v.is_number_integer() && (!v.is_number_unsigned() || v.get<uint64_t>() <= INT64_MAX);
}
bool Protocol::denied(const string& kind, const string& value) const {
    // Policy age limits grant authorization only. Revocations never age out.
    auto it = revoked.find(kind);
    return it != revoked.end() && it->second.contains(value);
}
string Protocol::adopt(const string& jws, Ms now) {
    confirmed = -1; // A fresh but invalid policy response disables grants immediately.
    Token t;
    if (auto why = t.read(jws, "dropship-policy+jws", *this); !why.empty()) return why;
    auto& p = t.payload;
    if (!p.contains("tenant") || p["typ"] != "policy" || !natural(p["serial"]) || !natural(p["iat"]) ||
        !p["grants"].is_object() || !p["revoked"].is_object() || !natural(p["maxStaleS"]) ||
        p["maxStaleS"] < 60 || p["maxStaleS"] > 2592000 || p.size() != 8)
        return "malformed";
    if (p["tenant"] != tenant) return "wrong-tenant";
    for (auto& [name, g] : p["grants"].items()) {
        static const std::set<string> platforms = {"ios", "android", "macos", "windows", "linux", "web"};
        if (!platforms.contains(name) || !g.is_object() || !g["enabled"].is_boolean() ||
            !g["environments"].is_array() || g.size() != 2)
            return "malformed";
        std::set<string> unique;
        for (auto& e : g["environments"])
            if (!environmentName(e) || !unique.insert(e.get<string>()).second) return "malformed";
    }
    auto cumulative = revoked;
    for (auto& [kind, list] : p["revoked"].items()) {
        if ((kind != "keys" && kind != "commands" && kind != "grants" && kind != "installations") ||
            !list.is_array() || list.size() > 1000)
            return "malformed";
        for (auto& item : list) {
            if (!bounded(item, 64)) return "malformed";
            cumulative[kind].insert(item.get<string>());
        }
    }
    if (cumulative["keys"].contains(t.kid)) return "revoked-key";
    auto value = p["serial"].get<Ms>();
    if (value < serial || (value == serial && !policy.is_null() && p != policy)) return "rollback";
    serial = value;
    policy = p;
    revoked = std::move(cumulative);
    confirmed = now;
    return {};
}

Ms Protocol::policyLifetime() const {
    return policy.is_object() ? std::min(7 * day, policy.at("maxStaleS").get<Ms>() * 1000) : 0;
}
bool Protocol::enabled(Ms now) const {
    // Production installations never take grants, whatever a policy says.
    if (environment == "production") return false;
    if (!policy.is_object() || confirmed < 0 || now < confirmed || now - confirmed > policyLifetime())
        return false;
    auto& platforms = policy.at("grants");
    if (!platforms.contains(platform)) return false;
    auto& g = platforms.at(platform);
    return g.at("enabled") == true && member(g.at("environments"), environment);
}

// §3.1. Stored commands share the entire verifier except delivery lifetime
// and replay. Neither check can invalidate an already applied grant.
Verdict Protocol::check(const string& jws, Ms now, bool stored, const string& record) const {
    auto reject = [](string why) -> Verdict { return {"rejected", why, {}}; };
    Token t;
    if (auto why = t.read(jws, "dropship-command+jws", *this); !why.empty()) return reject(why);
    auto& p = t.payload;
    if (p["typ"] != "command" || !p["id"].is_string() || !idValid(p["id"]) || !p["tenant"].is_string() ||
        !p["app"].is_string() || !p["installation"].is_string() || !p["environment"].is_string() ||
        !p["platform"].is_string() || !p["operation"].is_string() || !p["args"].is_object() ||
        !natural(p["iat"]) || !natural(p["exp"]) || p.size() != (p.contains("staff") ? 13 : 12))
        return reject("malformed");
    static const std::regex staff("[0-9a-f]{16}");
    if (p.contains("staff") &&
        (!bounded(p["staff"], 16) || !std::regex_match(p["staff"].get<string>(), staff)))
        return reject("malformed");
    auto start = p["iat"].get<Ms>(), end = p["exp"].get<Ms>();
    if ((!record.empty() && record != p["id"].get<string>()) || end <= start || end - start > day)
        return reject("malformed");
    if (p["tenant"] != tenant) return reject("wrong-tenant");
    if (p["app"] != app) return reject("wrong-app");
    if (p["installation"] != id) return reject("wrong-installation");
    if (p["environment"] != environment) return reject("wrong-environment");
    if (p["platform"] != platform) return reject("wrong-platform");
    if (now < 0 || start - now > skew) return reject("not-yet-valid");
    string cid = p["id"], name = p["operation"];
    if (!stored && now - end > skew) return {"expired", "", p};
    if (!stored && seen.contains(cid)) return reject("replayed");
    if (denied("commands", cid) || denied("installations", id) ||
        (name == "entitlement.set" && denied("grants", cid)))
        return reject("revoked");
    auto op = ops.find(name);
    if (op == ops.end()) return reject("unsupported-operation");
    if (!arguments(op->second.spec, p["args"])) return reject("invalid-args");
#if GE_DS_GRANTS
    if (name == "entitlement.set") {
        auto& a = p["args"];
        if (a["state"] != "store" && (!a.contains("until") || a["until"] <= now))
            return reject("invalid-args");
        if (!enabled(now)) return reject("disabled-by-policy");
    }
#endif
    return {"applied", "", p};
}
std::optional<Grant> Protocol::grant(const string& jws, const string& product, Ms now) const {
#if GE_DS_GRANTS
    auto v = check(jws, now, true);
    if (v.result == "applied" && v.payload["operation"] == "entitlement.set") {
        auto& a = v.payload["args"];
        if (a["product"] == product && (a["state"] == "full" || a["state"] == "trial"))
            return Grant{a["state"] == "full", a.at("until"), v.payload.at("id")};
    }
#endif
    return {};
}
} // namespace ge::dropship::detail
