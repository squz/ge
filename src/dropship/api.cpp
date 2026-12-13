// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
#include "internal.h"
#if GE_DS_GRANTS
#include "../iap_internal.h"
#endif
#include <exception>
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
// A grant may have been committed even if the subsequent ack PUT failed.
// Publish that transition before propagating the failure. Listeners can
// safely re-read owned() because no store or client mutex is held here.
template <class Action> void update(Action action) {
    std::exception_ptr error;
#if GE_DS_GRANTS
    bool changed = false;
#endif
    {
        std::lock_guard guard(lock);
        try {
            action();
        } catch (...) {
            error = std::current_exception();
        }
#if GE_DS_GRANTS
        if (client) changed = client->grantsChanged();
#endif
    }
#if GE_DS_GRANTS
    if (changed) iap::detail::notifyEntitlementsChanged();
#endif
    if (error) std::rethrow_exception(error);
}
} // namespace

void detail::installClient(const Tenant& t, Device device, std::function<Ms()> clock) {
    update([&] {
        if (client) throw std::logic_error("Dropship already installed");
        std::vector<std::pair<string, string>> products;
#if GE_DS_GRANTS
        products = iap::detail::catalogueForOverrides();
#endif
        client = std::make_unique<Client>(t, std::move(device), std::move(clock), products);
#if GE_DS_GRANTS
        iap::detail::setOwnershipOverride(grantFor);
#endif
    });
}

void install(const Tenant& t) {
    if (t.app.size() > 200 ||
        !std::regex_match(t.app, std::regex("[A-Za-z][A-Za-z0-9_]*(\\.[A-Za-z0-9_-]+)+")) ||
        !std::regex_match(t.tenant, std::regex("[a-z][a-z0-9-]{1,30}")))
        throw std::invalid_argument("invalid Dropship app or tenant");
    auto time = [] {
        using namespace std::chrono;
        return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
    };
    detail::installClient(t, detail::openDevice(t.app, t.tenant), time);
}
bool handleLink(const std::string& url) {
    bool handled = false;
    update([&] { handled = current().link(url); });
    return handled;
}
void registerOperation(Json spec, Handler handler) {
    std::lock_guard guard(lock);
    current().add(std::move(spec), std::move(handler));
}
void pump(bool foreground) {
    update([&] { current().pump(foreground); });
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
