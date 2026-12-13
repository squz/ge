// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
#include "internal.h"
#include <algorithm>
#include <cmath>
#include <regex>

namespace ge::dropship::detail {
bool bounded(const Json& j, size_t max) {
    if (!j.is_string()) return false;
    auto& s = j.get_ref<const string&>();
    return size_t(std::count_if(s.begin(), s.end(), [](unsigned char c) { return (c & 192) != 128; })) <=
           max;
}
bool validState(const Json& v) { return v.is_object() && v.size() <= 16 && v.dump().size() <= 8192; }
namespace {
bool valid(const Json& p, const Json& v) {
    auto& type = p.at("type");
    if (type == "bool") return v.is_boolean();
    if (type == "string") return bounded(v, p.value("maxLength", 200));
    if (type == "time") return integer(v) && v >= 0;
    if (type == "enum") {
        for (auto& e : p.at("values")) {
            auto& choice = e.at("value");
            if (v == choice && (!integer(choice) || integer(v))) return true;
        }
        return false;
    }
    if (type == "int" ? !integer(v) : (!v.is_number() || !std::isfinite(v.get<double>()))) return false;
    return (!p.contains("min") || v >= p.at("min")) && (!p.contains("max") || v <= p.at("max"));
}
bool fields(const Json& j, const std::set<string>& allowed) {
    if (!j.is_object()) return false;
    for (auto& [k, v] : j.items()) {
        if (!allowed.contains(k)) return false;
        if ((k == "label" || k == "group") && (!bounded(v, 60) || v == "")) return false;
        if ((k == "sensitive" || k == "dev" || k == "hidden" || k == "required") && !v.is_boolean())
            return false;
        if ((k == "min" || k == "max" || k == "step") &&
            (!v.is_number() || !std::isfinite(v.get<double>())))
            return false;
    }
    return true;
}
} // namespace
void validate(const Json& s) {
    static const std::regex op(R"([a-z][a-z0-9]*(\.[a-z][a-z0-9-]*)+)");
    static const std::regex param("[a-z][a-zA-Z0-9]{0,31}");
    static const std::set<string> types = {"bool", "int", "number", "string", "time", "enum"};
    auto bad = std::invalid_argument("invalid Dropship operation");
    if (!fields(s,
                {"name", "version", "params", "state", "label", "group", "help", "sensitive", "dev"}) ||
        !s.contains("name") || !bounded(s.at("name"), 64) ||
        !std::regex_match(s.at("name").get<string>(), op) || !s.contains("version") ||
        !integer(s.at("version")) || s.at("version") < 1 || !s.contains("params") ||
        !s.at("params").is_array() || s.at("params").size() > 16 ||
        (s.contains("help") && !bounded(s.at("help"), 200)) ||
        (s.contains("state") && !validState(s.at("state"))))
        throw bad;
    std::set<string> names;
    for (auto& p : s.at("params")) {
        if (!fields(p, {"name", "type", "label", "min", "max", "maxLength", "step", "values", "required",
                        "hidden", "default"}) ||
            !p.contains("name") || !bounded(p.at("name"), 32) ||
            !std::regex_match(p.at("name").get<string>(), param) ||
            !names.insert(p.at("name").get<string>()).second || !p.contains("type") ||
            !p.at("type").is_string() || !types.contains(p.at("type")) ||
            (p.contains("step") && p.at("step") <= 0) ||
            (p.contains("min") && p.contains("max") && p.at("min") > p.at("max")) ||
            (p.contains("maxLength") &&
             (!integer(p.at("maxLength")) || p.at("maxLength") < 1 || p.at("maxLength") > 200)) ||
            (p.at("type") == "enum" && !p.contains("values")) ||
            (p.value("hidden", false) && !p.contains("default")))
            throw bad;
        if (p.contains("values")) {
            auto& values = p.at("values");
            if (!values.is_array() || values.empty() || values.size() > 20) throw bad;
            for (auto& e : values) {
                if (!fields(e, {"label", "value"}) || e.size() != 2) throw bad;
                auto& v = e.at("value");
                if (!v.is_string() && !integer(v) && !v.is_boolean()) throw bad;
            }
        }
        if (p.contains("default") && !valid(p, p.at("default"))) throw bad;
    }
}
bool arguments(const Json& spec, Json& args) {
    if (!args.is_object()) return false;
    size_t known = 0;
    for (auto& p : spec.at("params")) {
        string name = p.at("name");
        if (!args.contains(name)) {
            if (p.contains("default"))
                args[name] = p.at("default");
            else if (p.value("required", true))
                return false;
            else
                continue;
        }
        if (!valid(p, args.at(name)) || (p.value("hidden", false) && args.at(name) != p.at("default")))
            return false;
        ++known;
    }
    return known == args.size();
}

#if GE_DS_GRANTS
Json entitlement(const std::vector<std::pair<string, string>>& products) {
    Json choices = Json::array();
    static const std::regex product("[a-z0-9][a-z0-9._-]{0,63}");
    for (auto& [id, title] : products) {
        if (!std::regex_match(id, product)) throw std::invalid_argument("invalid Dropship product");
        choices.push_back({{"value", id}, {"label", title.empty() ? id : title}});
    }
    Json op = Json::parse(R"({
        "name":"entitlement.set","version":1,"label":"Entitlement","group":"Store","sensitive":true,
        "params":[
            {"name":"product","type":"enum"},
            {"name":"state","type":"enum","values":[
                {"value":"full","label":"Full game"},{"value":"trial","label":"Trial"},
                {"value":"store","label":"Use store entitlement"}]},
            {"name":"until","type":"time","required":false},
            {"name":"purpose","type":"enum","required":false,"values":[
                {"value":"test","label":"Testing"},{"value":"review","label":"Store review"}]},
            {"name":"reason","type":"string","required":false,"maxLength":200}
        ]})");
    op["params"][0]["values"] = choices;
    validate(op);
    return op;
}
#endif
} // namespace ge::dropship::detail
