// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
#include "internal.h"
#include <chrono>
#include <mutex>
#include <regex>

namespace ge::dropship {
namespace {
std::recursive_mutex lock;
std::unique_ptr<detail::Client> client;
detail::Client& current() {
    if (!client) throw std::logic_error("Dropship not installed");
    return *client;
}
} // namespace
void install(const Tenant& t) {
    std::lock_guard guard(lock);
    if (client) throw std::logic_error("Dropship already installed");
    if (t.app.size() > 200 ||
        !std::regex_match(t.app, std::regex("[A-Za-z][A-Za-z0-9_]*(\\.[A-Za-z0-9_-]+)+")) ||
        !std::regex_match(t.tenant, std::regex("[a-z][a-z0-9-]{1,30}")))
        throw std::invalid_argument("invalid Dropship app or tenant");
    auto time = [] {
        using namespace std::chrono;
        return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
    };
    client = std::make_unique<detail::Client>(t, detail::openDevice(t.app, t.tenant), time, t.products);
}
bool handleLink(const std::string& url) {
    std::lock_guard guard(lock);
    return current().link(url);
}
void registerOperation(Json spec, Handler handler) {
    std::lock_guard guard(lock);
    current().add(std::move(spec), std::move(handler));
}
void pump(bool foreground) {
    std::lock_guard guard(lock);
    current().pump(foreground);
}
Json capabilities() {
    std::lock_guard guard(lock);
    return current().capabilities();
}
std::optional<bool> grantFor(const std::string& product) {
    std::lock_guard guard(lock);
    if (!client) return {};
    try {
        return client->grantFor(product);
    } catch (const std::exception&) {
        // Crypto provider unavailable. Never cache the answer.
        return {};
    }
}
} // namespace ge::dropship
