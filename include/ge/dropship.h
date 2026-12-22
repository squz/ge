// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <cstdint>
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

// Limits every transport must honour (docs/dropship.md).
inline constexpr std::size_t maxBodyBytes = 1 << 20;
inline constexpr int64_t requestDeadlineMs = 15'000;

// The raw answer to one HTTPS request. status 0 means no usable HTTP answer:
// network failure, the total deadline passed, a redirect, or a body over
// maxBodyBytes. Dropship parses text itself, through one bounded parser, and
// treats a 2xx whose text is not exactly one valid JSON value as a failure.
struct Reply {
    int status = 0;
    std::string text;
    int64_t serverMs = 0; // HTTP Date in Unix ms, 0 if absent
};

// Outbound adapter. Every call is made on Dropship's own thread, never the
// game thread. request() must finish within requestDeadlineMs in total
// (connect, TLS, upload and the whole body), follow no redirect, and give up
// with status 0 once the body passes maxBodyBytes. poll() only samples state
// that a background stream keeps (it opens the stream on first use) and
// must not block on the network. Each event is a hint to GET the entire
// record. Only a fresh server read may report 200.
struct Transport {
    virtual ~Transport() = default;
    virtual Reply request(const std::string& method, const std::string& url, const std::string& body) = 0;
    enum class Event { Idle, Changed, Disconnected };
    virtual Event poll(const std::string& url) = 0;
    virtual void disconnect() = 0;
    // Document-store adapters (Firestore typed values) for URLs under
    // Tenant::firestoreDocuments. decode returns nullopt for anything
    // malformed; it sees only trees the bounded parser accepted.
    virtual Json encode(const std::string& url, const Json& body) { return body; }
    virtual std::optional<Json> decode(const std::string& url, Json parsed) { return parsed; }
};

struct Tenant {
    std::string tenant, firestoreDocuments, database, previewLink;
    std::vector<std::pair<std::string, std::string>> trustedKeys; // kid, SPKI base64url
    // app is the store identity the tenant knows (bundle id / package). A
    // beta or production decision also requires the running app to be it.
    std::string app, model;
    std::shared_ptr<Transport> transport;
    std::function<void(std::string)> notice;  // game thread, from pump()
    std::function<void(const Json&)> preview; // game thread; untrusted v0 control only
};

// Dropship is a staff and tester tool. In a production environment (a store
// build, or anything that cannot prove otherwise) it is inert: no network,
// no key, no state file, no pairing, no grants, no link handling. Elsewhere
// it stays idle, also with no network, until a pairing link arrives or a
// previous pairing is on disk. All network I/O runs on Dropship's own
// thread; calls below only exchange messages with it and never block on
// the network.
//
// Call install on the game thread after setCatalogue. Configuration
// failures throw.
void install(const Tenant&);
// "pending" until decided, then "production" (inert), "beta" or
// "development". Empty before install.
std::string environment();
// True when url is a Dropship link (it starts with previewLink) and
// Dropship is not inert. The link is queued; the result arrives as a notice.
bool handleLink(const std::string&);
// The next link the operating system delivered to the app, or nullopt.
// Android: VIEW intents queued by ge.GeActivity. Other platforms: always
// nullopt for now (iOS delivers links through SDL). Drain it on the game
// thread and pass each link to handleLink. A link that is not Dropship's
// is the app's to handle.
std::optional<std::string> takeIncomingLink();
void registerOperation(Json spec, Handler);
// Every frame on the game thread. Delivers notices, previews and
// entitlement changes, and runs operation handlers. Pass false while the
// app is in the background; Dropship also watches the platform lifecycle
// itself, so a missed transition cannot keep it online in the background.
void pump(bool foreground = true);
Json capabilities(); // null until Dropship is running
// IAP ownership override callback. Only owned() may use this. nullopt
// preserves the store answer, including before install or on failure.
std::optional<bool> grantFor(const std::string& product);
} // namespace ge::dropship
