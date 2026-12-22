// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// 🎯T254 The platform-neutral half of the dev self-updater: follow spyder's
// offer for this package, pull it over the app channel with resume, and hand
// the complete file to the platform. See devupdate.h.

#include "devupdate.h"

#ifndef NDEBUG

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>

#include <spdlog/spdlog.h>

#include "appchannel_internal.h"

namespace ge::devupdate {

namespace {

namespace fs = std::filesystem;

// Under the channel's 16 MiB frame limit with room to spare; big enough that
// a 40 MB game is a few dozen round trips.
constexpr std::int64_t kChunk = 1 << 20;
// Matches spyder's devbuild.MaxSize.
constexpr std::int64_t kMaxSize = std::int64_t(512) << 20;
constexpr int kCallMs = 30000;
// A whole transfer ends by this deadline even if every chunk arrives just in
// time; what was written stays and the next offer resumes from it.
constexpr auto kTransferLimit = std::chrono::minutes(10);

// A transfer that fails for a reason not known to be the build's (a dropped
// channel, a chunk refused, bytes that do not hash to the offer) is tried
// again this many times, backing off, before the follower waits for spyder
// to offer the build again (the next reconnect or publication).
constexpr int kMaxAttempts = 5;
constexpr auto kFirstRetry = std::chrono::seconds(2);

// The worker thread is detached and outlives main(), so everything it
// touches is built once and never destroyed: a static destructor at exit
// would pull a mutex or string out from under it (lock on a destroyed
// mutex aborts the process).
std::mutex& g_mu = *new std::mutex;
std::condition_variable& g_cv = *new std::condition_variable;
bool g_started = false;
bool g_ask = false;       // the channel came up: ask for the offer
bool g_haveNew = false;   // a pushed offer is waiting
Offer& g_pushed = *new Offer;
std::uint64_t g_generation = 0;  // bumps on every offer; a download checks it

// Worker thread only: what this run already staged (refusals persist in the
// platform, platform::refusedBefore), and the last line said.
std::string& g_handedOff = *new std::string;
std::string& g_lastNote = *new std::string;

void note(const std::string& line) {
    // Repeated offers of the same build are normal (every reconnect); say a
    // thing once.
    if (line == g_lastNote) return;
    g_lastNote = line;
    SPDLOG_INFO("devupdate: {}", line);
}

std::string cachePath(const std::string& dir, const std::string& sha) {
    return dir + "/ge-update-" + sha + ".apk";
}

// Leave only `keep` (may be empty) among cached downloads.
void cleanCache(const std::string& dir, const std::string& keep) {
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        const std::string name = e.path().filename().string();
        if (name.rfind("ge-update-", 0) == 0 && e.path().string() != keep) fs::remove(e.path(), ec);
    }
}

// Pull the rest of the build into path. False when interrupted; the bytes
// already written stay for the next attempt.
bool download(const std::string& path, const Offer& o, std::uint64_t generation) {
    std::error_code ec;
    std::int64_t offset = fs::exists(path, ec) ? std::int64_t(fs::file_size(path, ec)) : 0;
    if (ec || offset > o.size) {
        fs::remove(path, ec);
        offset = 0;
    }
    if (offset == o.size) return true;
    std::FILE* f = std::fopen(path.c_str(), offset ? "ab" : "wb");
    if (!f) {
        note("cannot write " + path);
        return false;
    }
    SPDLOG_INFO("devupdate: {} versionCode {} ({} bytes) at {}", offset ? "resuming" : "downloading",
                o.version, o.size, offset);
    const auto t0 = std::chrono::steady_clock::now();
    const std::int64_t start = offset;
    int lastTenth = int(offset * 10 / o.size);
    bool ok = true;
    while (offset < o.size) {
        {
            std::lock_guard<std::mutex> lk(g_mu);
            if (g_generation != generation) {
                ok = false;  // superseded; the loop picks up the new offer
                break;
            }
        }
        if (std::chrono::steady_clock::now() - t0 > kTransferLimit) {
            SPDLOG_INFO("devupdate: download paused at {}/{}: transfer deadline", offset, o.size);
            ok = false;
            break;
        }
        nlohmann::json result;
        std::string err;
        if (!appchannel::detail::call("build_chunk",
                                      {{"sha256", o.sha256}, {"offset", offset}, {"length", kChunk}},
                                      &result, &err, kCallMs)) {
            SPDLOG_INFO("devupdate: download paused at {}/{}: {}", offset, o.size, err);
            ok = false;
            break;
        }
        const auto data_it = result.is_object() ? result.find("data") : result.end();
        if (!result.is_object() || data_it == result.end() || !data_it->is_binary()) {
            SPDLOG_WARN("devupdate: malformed chunk at {}", offset);
            ok = false;
            break;
        }
        const auto& data = data_it->get_binary();
        if (data.empty() || offset + std::int64_t(data.size()) > o.size) {
            SPDLOG_WARN("devupdate: chunk of {} bytes at {} does not fit {}", data.size(), offset, o.size);
            ok = false;
            break;
        }
        if (std::fwrite(data.data(), 1, data.size(), f) != data.size()) {
            note("write failed (storage full?)");
            ok = false;
            break;
        }
        offset += std::int64_t(data.size());
        if (int tenth = int(offset * 10 / o.size); tenth != lastTenth) {
            lastTenth = tenth;
            SPDLOG_INFO("devupdate: {}%", tenth * 10);
        }
    }
    if (std::fflush(f) != 0) ok = false;
    std::fclose(f);
    if (ok) {
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - t0)
                            .count();
        SPDLOG_INFO("devupdate: downloaded {} bytes in {} ms", o.size - start, ms);
    }
    return ok;
}

enum class Outcome { Idle, Staged, Retry };

Outcome follow(const Offer& o, std::uint64_t generation) {
    const std::int64_t running = platform::versionCode();
    const std::string dir = platform::cacheDir();
    if (dir.empty()) return Outcome::Idle;
    if (o.version <= running) {
        // Also the refusal of an older build: never offered downward.
        note(o.version == running ? "running the published build (versionCode " + std::to_string(running) + ")"
                                  : "offered versionCode " + std::to_string(o.version) +
                                        " is not above the running " + std::to_string(running) +
                                        "; refused");
        cleanCache(dir, "");
        return Outcome::Idle;
    }
    if (o.sha256 == g_handedOff) return Outcome::Idle;
    if (platform::refusedBefore(o.sha256)) {
        // Checked before a byte is pulled, across restarts.
        note("versionCode " + std::to_string(o.version) + " was refused before; not downloading it again");
        cleanCache(dir, "");
        return Outcome::Idle;
    }
    const std::string path = cachePath(dir, o.sha256);
    cleanCache(dir, path);
    if (!download(path, o, generation)) return Outcome::Retry;
    SPDLOG_INFO("devupdate: verifying versionCode {} (running {})", o.version, running);
    const Handoff h = platform::handoff(o);
    // The updater keeps its own copy of what it staged; the download is done
    // with whatever the verdict. A retry starts from the first byte, since
    // these bytes did not verify.
    std::error_code ec;
    fs::remove(path, ec);
    switch (h.verdict) {
        case Verdict::Staged:
            g_handedOff = o.sha256;
            SPDLOG_INFO("devupdate: versionCode {} verified and staged; installs when the app is paused or at next launch",
                        o.version);
            return Outcome::Staged;
        case Verdict::Refused:
            SPDLOG_WARN("devupdate: refused versionCode {} for good: {}", o.version, h.why);
            return Outcome::Idle;
        case Verdict::Retry:
            break;
    }
    SPDLOG_WARN("devupdate: versionCode {} not staged: {}", o.version, h.why);
    return Outcome::Retry;
}

// Ask spyder for its offer. This is also what makes the session a follower,
// so it is done on every connect, whatever else is pending.
bool askOffer(Offer* o) {
    nlohmann::json result;
    std::string err;
    if (!appchannel::detail::call("build_offer", nlohmann::json::object(), &result, &err, kCallMs)) {
        // An older spyder has no build_offer; that is not an error.
        note("spyder offers no builds (" + err + ")");
        return false;
    }
    if (result.is_null()) {
        note("no build published for this app");
        *o = Offer{};
        return true;
    }
    if (!parseOffer(result, o)) {
        SPDLOG_WARN("devupdate: malformed offer ignored");
        return false;
    }
    return true;
}

void worker() {
    Offer retrying;     // the offer a transient failure left unfinished
    int attempts = 0;   // automatic retries of it so far
    for (;;) {
        bool ask = false, havePushed = false, retryDue = false;
        Offer pushed;
        std::uint64_t generation;
        {
            std::unique_lock<std::mutex> lk(g_mu);
            auto woken = [] { return g_ask || g_haveNew; };
            if (attempts > 0) {
                // Back off 2, 4, 8, 16 s; a new offer or reconnect cuts it short.
                retryDue = !g_cv.wait_for(lk, kFirstRetry * (1 << (attempts - 1)), woken);
            } else {
                g_cv.wait(lk, woken);
            }
            ask = g_ask;
            havePushed = g_haveNew;
            pushed = g_pushed;
            g_ask = g_haveNew = false;
            generation = g_generation;
        }
        Offer o;
        if (ask) {
            // Even with a push waiting: asking is what registers this session
            // with spyder for the pushes that follow.
            if (!askOffer(&o)) {
                attempts = 0;
                continue;
            }
        } else if (havePushed) {
            o = pushed;
        } else if (retryDue) {
            o = retrying;
        }
        if (!retryDue) attempts = 0;  // a fresh offer gets the full budget
        if (o.version == 0) {
            if (!ask) note("publication withdrawn");  // asking said "none published"
            attempts = 0;
            continue;
        }
        if (follow(o, generation) != Outcome::Retry) {
            attempts = 0;
            continue;
        }
        if (++attempts >= kMaxAttempts) {
            SPDLOG_WARN("devupdate: versionCode {} failed {} times; waiting for spyder to offer it again "
                        "(reconnect or republish)",
                        o.version, attempts);
            attempts = 0;
            continue;
        }
        retrying = o;
        SPDLOG_INFO("devupdate: retrying versionCode {} (attempt {} of {})", o.version, attempts + 1, kMaxAttempts);
    }
}

void wake(bool ask, const Offer* pushed) {
    if (!platform::supported()) return;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_started) {
            g_started = true;
            std::thread(worker).detach();  // dev-only; the OS reaps it at exit
        }
        ++g_generation;
        if (pushed) {
            g_pushed = *pushed;
            g_haveNew = true;
        } else {
            g_ask = g_ask || ask;
        }
    }
    g_cv.notify_all();
}

}  // namespace

bool parseOffer(const nlohmann::json& j, Offer* out) {
    if (!j.is_object()) return false;
    Offer o;
    try {
        o.sha256 = j.value("sha256", std::string{});
        o.version = j.value("version", std::int64_t{0});
        o.size = j.value("size", std::int64_t{0});
    } catch (...) {
        return false;
    }
    if (o.sha256.size() != 64) return false;
    for (char c : o.sha256)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    if (o.version < 1 || o.size < 1 || o.size > kMaxSize) return false;
    *out = o;
    return true;
}

Handoff parseHandoff(const char* answer) {
    if (!answer) return {Verdict::Staged, {}};
    const std::string a = answer;
    if (a.rfind("refused: ", 0) == 0) return {Verdict::Refused, a.substr(9)};
    if (a.rfind("retry: ", 0) == 0) return {Verdict::Retry, a.substr(7)};
    return {Verdict::Retry, a.empty() ? std::string("no reason given") : a};
}

void onChannelLive() { wake(true, nullptr); }

void onOffer(const nlohmann::json& offer) {
    Offer o;  // version 0: withdrawn
    if (!offer.is_null() && !parseOffer(offer, &o)) {
        SPDLOG_WARN("devupdate: malformed offer pushed; ignored");
        return;
    }
    wake(false, &o);
}

}  // namespace ge::devupdate

#endif  // NDEBUG
