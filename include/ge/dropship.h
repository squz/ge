// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <nlohmann/json.hpp>

namespace ge::dropship {
using Json = nlohmann::json;
using Handler = std::function<Json(const Json&)>;

// Outbound adapter. Firestore records are decoded (expiresAt in Unix ms).
// Each event is a hint to GET the entire record. Only a fresh server read
// may report 200. A missing policy is 200/null, a network failure is 0.
struct Reply {
    int status;
    Json body;
    int64_t serverMs = 0;
};
struct Transport {
    virtual ~Transport() = default;
    virtual Reply request(std::string method, std::string url, Json body = nullptr) = 0;
    enum class Event { Idle, Changed, Disconnected };
    virtual Event poll(std::string url) = 0; // opens stream on first poll
    virtual void disconnect() = 0;
};

struct Tenant {
    std::string tenant, firestoreDocuments, database, previewLink;
    std::vector<std::pair<std::string, std::string>> trustedKeys; // kid, SPKI base64url
    std::string app, model;
    std::shared_ptr<Transport> transport;
    std::function<void(std::string)> notice;
    std::function<void(const Json&)> preview;                  // untrusted v0 control only
    std::vector<std::pair<std::string, std::string>> products; // local catalogue IDs and titles
};

// Call on the game thread after setCatalogue. Configuration, key and
// persistence failures throw. Pump once after registering operations.
void install(const Tenant&);
bool handleLink(const std::string&);
void registerOperation(Json spec, Handler);
void pump(bool foreground = true);
Json capabilities();
// IAP ownership override callback. Only owned() may use this. nullopt
// preserves the store answer, including before install or on failure.
std::optional<bool> grantFor(const std::string& product);
} // namespace ge::dropship
