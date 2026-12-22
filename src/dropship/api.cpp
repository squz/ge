// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// The public facade. The client, its transport and every network call live
// on one Dropship thread. The game thread only exchanges messages with it:
// links and registrations in; notices, previews, operation calls and an
// immutable snapshot for ownership queries out. Nothing here waits on the
// network.
#include "internal.h"
#if GE_DS_GRANTS
#include "../iap_internal.h"
#endif
#include <spdlog/spdlog.h>
#include <chrono>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <exception>
#include <mutex>
#include <regex>
#include <thread>
#if defined(__APPLE__) || defined(__ANDROID__)
#include <pthread.h>
#endif

namespace ge::dropship {
namespace {
using namespace detail;
constexpr auto tick = std::chrono::milliseconds(250);
constexpr auto backgroundTick = std::chrono::seconds(1);
constexpr std::size_t maxLinkBytes = 512;
constexpr std::size_t maxQueuedLinks = 4;
constexpr std::size_t maxQueuedOutput = 16;
constexpr auto handlerWait = std::chrono::seconds(10);

struct Snapshot {
    Protocol protocol;
    Json grants = Json::object(); // product -> command JWS
    Json caps;
    Ms offset = 0;
};

// An operation handler runs app code, so it runs on the game thread.
struct Call {
    Handler handler;
    Json args, result;
    std::exception_ptr error;
    enum State { Pending, Running, Done, Abandoned } state = Pending;
};

struct Engine {
    Tenant app; // the app's own callbacks; game thread only
    Platform platform;
    std::vector<std::pair<string, string>> products;
    bool manual = false;

    std::mutex m;
    std::condition_variable wake, done;
    // game -> worker
    std::deque<string> links;
    std::vector<std::pair<Json, Handler>> ops;
    bool foreground = true, stopping = false;
    int steps = 0;
    // worker -> game
    std::deque<string> notices;
    std::deque<Json> previews;
    std::deque<std::shared_ptr<Call>> calls;
    std::shared_ptr<const Snapshot> snapshot;
    string environment = "pending";
    bool inert = false;
    // game thread only
    std::shared_ptr<const Snapshot> checked;
    std::map<string, string> announced;
    Ms nextCheck = 0, lastCheck = 0;

    std::thread thread;

    void run();
    Json call(const Handler&, const Json&);
    void serve(std::unique_lock<std::mutex>&);
    bool grantsChanged();
};

// Never destroyed: the worker may be inside a request when the process
// exits, and joining it would hold up exit by up to a request deadline.
std::mutex installing;
std::atomic<Engine*> engine{nullptr};

void name() {
#if defined(__APPLE__)
    pthread_setname_np("ge.dropship");
#elif defined(__ANDROID__)
    pthread_setname_np(pthread_self(), "ge.dropship");
#endif
}

Json Engine::call(const Handler& handler, const Json& args) {
    auto c = std::make_shared<Call>();
    c->handler = handler;
    c->args = args;
    std::unique_lock lock(m);
    calls.push_back(c);
    done.notify_all();
    // uninstall() runs on the game thread, which then serves nothing until it
    // has joined this thread: a call nobody has started must give up at once
    // rather than wait out handlerWait.
    done.wait_for(lock, handlerWait,
                  [&] { return c->state == Call::Done || (stopping && c->state == Call::Pending); });
    if (c->state == Call::Pending) {
        c->state = Call::Abandoned;
        // Shutdown is not a failure of the command: the client must not
        // consume it with a signed rejection. A timeout stays a failure.
        if (stopping) throw EngineStopping();
        throw std::runtime_error("operation not run");
    }
    // A handler already running on the game thread is waited for.
    done.wait(lock, [&] { return c->state == Call::Done; });
    if (c->error) std::rethrow_exception(c->error);
    return c->result;
}

// Game thread, lock held on entry and exit.
void Engine::serve(std::unique_lock<std::mutex>& lock) {
    while (!calls.empty()) {
        auto c = calls.front();
        calls.pop_front();
        if (c->state != Call::Pending) continue;
        c->state = Call::Running;
        lock.unlock();
        try {
            c->result = c->handler(c->args);
        } catch (...) {
            c->error = std::current_exception();
        }
        lock.lock();
        c->state = Call::Done;
        done.notify_all();
    }
}

void Engine::run() {
    name();
    std::unique_ptr<Client> client;
    bool decided = false;
    uint64_t published = 0;
    Ms offset = 0;
    std::size_t opsAdded = 0;
    int failures = 0;
    auto say = [this](string text) {
        std::lock_guard lock(m);
        if (notices.size() < maxQueuedOutput) notices.push_back(std::move(text));
    };
    auto log = [&](const char* what, const std::exception& e) {
        if (failures++ % 20 == 0) SPDLOG_INFO("dropship: {} failed ({}x): {}", what, failures, e.what());
    };
    // Decide once per process. Anything but proof of beta or development is
    // production, and production stays inert for the life of the process.
    auto start = [&] {
        if (client) return true;
        if (!decided) {
            decided = true;
            string env;
            try {
                env = platform.resolve();
            } catch (const std::exception& e) {
                log("environment", e);
            }
            if (env != "beta" && env != "development") env = "production";
            SPDLOG_INFO("dropship: environment {}{}", env, env == "production" ? " (inert)" : "");
            std::lock_guard lock(m);
            environment = env;
            inert = env == "production";
            if (inert) links.clear();
        }
        if (environment == "production") return false;
        Tenant t = app;
        t.notice = say;
        t.preview = [this](const Json& j) {
            std::lock_guard lock(m);
            if (previews.size() < maxQueuedOutput) previews.push_back(j);
        };
        client = std::make_unique<Client>(t, platform.open(environment), platform.clock, products);
        published = client->revision - 1;
        opsAdded = 0;
        return true;
    };
    // Registered operations reach the client on its own thread.
    auto sync = [&] {
        std::vector<std::pair<Json, Handler>> added;
        {
            std::lock_guard lock(m);
            added.assign(ops.begin() + opsAdded, ops.end());
            opsAdded = ops.size();
        }
        for (auto& [spec, handler] : added) {
            try {
                client->add(spec, [this, handler](const Json& args) { return call(handler, args); });
            } catch (const std::exception& e) {
                log("operation", e);
            }
        }
    };
    try {
        // A previous pairing, or a pairing attempt, left state behind.
        // Otherwise wait for a link: an install that never sees one never
        // decides its environment, opens a key or touches the network.
        if (platform.stored()) start();
    } catch (const std::exception& e) {
        log("start", e);
    }
    bool wasForeground = true;
    for (;;) {
        std::deque<string> work;
        bool fg;
        {
            std::unique_lock lock(m);
            auto ready = [&] { return stopping || !links.empty() || (client && opsAdded < ops.size()); };
            if (manual)
                wake.wait(lock, [&] { return stopping || steps > 0; });
            else if (client && client->paired())
                wake.wait_for(lock, wasForeground ? tick : backgroundTick, ready);
            else
                wake.wait(lock, ready);
            if (stopping) return;
            work.swap(links);
            fg = foreground;
        }
        fg = fg && platform.foreground();
        wasForeground = fg;
        for (auto& link : work) {
            try {
                if (!start()) break; // inert: drop, silently
                sync();
                client->link(link);
            } catch (const std::exception& e) {
                log("link", e);
                say("PAIRING FAILED");
            }
        }
        if (client) {
            sync();
            try {
                client->pump(fg);
                failures = 0;
            } catch (const std::exception& e) {
                log("pump", e);
            }
            if (client->revision != published || client->offset != offset) {
                auto s = std::make_shared<Snapshot>();
                s->protocol = client->protocol;
                if (client->healthy && client->data.contains("grants")) s->grants = client->data["grants"];
                try {
                    s->caps = client->capabilities();
                } catch (const std::exception& e) {
                    log("capabilities", e);
                }
                s->offset = offset = client->offset;
                published = client->revision;
                std::lock_guard lock(m);
                snapshot = std::move(s);
            }
        }
        if (manual) {
            std::lock_guard lock(m);
            --steps;
            done.notify_all();
        }
    }
}

bool Engine::grantsChanged() {
#if GE_DS_GRANTS
    std::shared_ptr<const Snapshot> s;
    {
        std::lock_guard lock(m);
        s = snapshot;
    }
    const Ms at = platform.clock() + (s ? s->offset : 0);
    // Pump runs every frame. Recompute only on a new snapshot, clock
    // rollback and the first tick after a grant or its policy lapses.
    bool backwards = at < lastCheck;
    lastCheck = at;
    if (s == checked && !backwards && at < nextCheck) return false;
    checked = s;
    std::map<string, string> active;
    Ms deadline = INT64_MAX;
    if (s) {
        auto& p = s->protocol;
        if (at < p.confirmed) deadline = p.confirmed;
        if (p.enabled(at)) {
            for (const auto& [id, jws] : s->grants.items()) {
                if (!jws.is_string()) continue;
                if (auto grant = p.grant(jws, id, at)) {
                    active.emplace(id, grant->command);
                    deadline = std::min(deadline, grant->until);
                }
            }
            // Policy age is inclusive, whereas grant.until is exclusive.
            deadline = std::min(deadline, p.confirmed + p.policyLifetime() + 1);
        }
    }
    nextCheck = deadline;
    if (announced == active) return false;
    announced = std::move(active);
    return true;
#else
    return false;
#endif
}
} // namespace

void detail::installEngine(const Tenant& t, Platform platform, bool manual) {
    trustList(t); // throws on a bad configuration, before anything starts
    std::lock_guard guard(installing);
    if (engine) throw std::logic_error("Dropship already installed");
    auto e = new Engine;
    e->app = t;
    e->platform = std::move(platform);
    e->manual = manual;
#if GE_DS_GRANTS
    e->products = iap::detail::catalogueForOverrides();
#endif
    e->thread = std::thread([e] { e->run(); });
    engine = e;
#if GE_DS_GRANTS
    iap::detail::setOwnershipOverride(grantFor);
#endif
}

bool detail::step(bool serve) {
    Engine* e = engine;
    if (!e || !e->manual) throw std::logic_error("Dropship not in manual mode");
    std::unique_lock lock(e->m);
    ++e->steps;
    e->wake.notify_all();
    for (;;) {
        e->done.wait(lock, [&] { return e->steps == 0 || !e->calls.empty(); });
        if (e->steps == 0) return false;
        if (!serve) return true;
        e->serve(lock);
    }
}

void detail::uninstall() {
    std::lock_guard guard(installing);
    Engine* e = engine.exchange(nullptr);
    if (!e) return;
#if GE_DS_GRANTS
    iap::detail::setOwnershipOverride({});
#endif
    {
        std::lock_guard lock(e->m);
        e->stopping = true;
        e->wake.notify_all();
        e->done.notify_all(); // a worker waiting on the game thread's handler
    }
    e->thread.join();
    delete e;
}

void install(const Tenant& t) {
    if (t.app.size() > 200 ||
        !std::regex_match(t.app, std::regex("[A-Za-z][A-Za-z0-9_]*(\\.[A-Za-z0-9_-]+)+")) ||
        !std::regex_match(t.tenant, std::regex("[a-z][a-z0-9-]{1,30}")))
        throw std::invalid_argument("invalid Dropship app or tenant");
    Platform p;
    p.resolve = [app = t.app] { return resolveEnvironment(app); };
    p.stored = [app = t.app, tenant = t.tenant] { return hasState(app, tenant); };
    p.open = [app = t.app, tenant = t.tenant](const string& env) { return openDevice(app, tenant, env); };
    p.foreground = [] { return appForeground(); };
    p.clock = [] {
        using namespace std::chrono;
        return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
    };
    detail::installEngine(t, std::move(p));
}

std::string environment() {
    Engine* e = engine;
    if (!e) return {};
    std::lock_guard lock(e->m);
    return e->environment;
}

bool handleLink(const std::string& url) {
    Engine* e = engine;
    // Length first: nothing longer than a pairing link reaches a regex.
    if (!e || url.size() > maxLinkBytes || !url.starts_with(e->app.previewLink)) return false;
    std::lock_guard lock(e->m);
    if (e->inert) return false;
    if (e->links.size() < maxQueuedLinks) e->links.push_back(url);
    e->wake.notify_all();
    return true;
}

void registerOperation(Json spec, Handler handler) {
    Engine* e = engine;
    if (!e) throw std::logic_error("Dropship not installed");
    if (!handler) throw std::invalid_argument("missing handler");
    if (!admissible(spec, e->app.tenant)) return;
    std::lock_guard lock(e->m);
    if (e->ops.size() >= 63) throw std::invalid_argument("too many operations");
    for (auto& [existing, _] : e->ops)
        if (existing.at("name") == spec.at("name")) throw std::invalid_argument("duplicate operation");
    e->ops.emplace_back(std::move(spec), std::move(handler));
    e->wake.notify_all();
}

void pump(bool foreground) {
    Engine* e = engine;
    if (!e) return;
    std::deque<string> notices;
    std::deque<Json> previews;
    {
        std::unique_lock lock(e->m);
        if (e->foreground != foreground) {
            e->foreground = foreground;
            e->wake.notify_all();
        }
        e->serve(lock);
        notices.swap(e->notices);
        previews.swap(e->previews);
    }
    for (auto& text : notices)
        if (e->app.notice) e->app.notice(text);
    for (auto& control : previews)
        if (e->app.preview) e->app.preview(control);
#if GE_DS_GRANTS
    // No store or Dropship lock is held, so listeners may re-read owned().
    if (e->grantsChanged()) iap::detail::notifyEntitlementsChanged();
#endif
}

Json capabilities() {
    Engine* e = engine;
    if (!e) return nullptr;
    std::lock_guard lock(e->m);
    return e->snapshot ? e->snapshot->caps : Json();
}

std::optional<bool> grantFor(const std::string& product) {
    Engine* e = engine;
    if (!e) return {};
    std::shared_ptr<const Snapshot> s;
    {
        std::lock_guard lock(e->m);
        s = e->snapshot;
    }
    if (!s) return {};
    auto it = s->grants.find(product);
    if (it == s->grants.end() || !it->is_string()) return {};
    try {
        // Verified again on every query; the snapshot is only its input.
        if (auto grant = s->protocol.grant(it->get<string>(), product, e->platform.clock() + s->offset))
            return grant->owned;
    } catch (const std::exception&) {
        // Crypto provider unavailable. Never cache the answer.
    }
    return {};
}
} // namespace ge::dropship
