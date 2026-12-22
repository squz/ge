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

std::mutex g_mu;
std::condition_variable g_cv;
bool g_started = false;
bool g_ask = false;       // the channel came up: ask for the offer
bool g_haveNew = false;   // a pushed offer is waiting
Offer g_pushed;
std::uint64_t g_generation = 0;  // bumps on every offer; a download checks it

// Per process: what this run already handed off or saw refused, so a refused
// build is not pulled again until spyder publishes a different one.
std::string g_handedOff, g_refused, g_lastNote;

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
        if (!result.is_object() || !result.contains("data") || !result["data"].is_binary()) {
            SPDLOG_WARN("devupdate: malformed chunk at {}", offset);
            ok = false;
            break;
        }
        const auto& data = result["data"].get_binary();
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

void follow(const Offer& o, std::uint64_t generation) {
    const std::int64_t running = platform::versionCode();
    const std::string dir = platform::cacheDir();
    if (dir.empty()) return;
    if (o.version <= running) {
        // Also the refusal of an older build: never offered downward.
        note(o.version == running ? "running the published build (versionCode " + std::to_string(running) + ")"
                                  : "offered versionCode " + std::to_string(o.version) +
                                        " is not above the running " + std::to_string(running) +
                                        "; refused");
        cleanCache(dir, "");
        return;
    }
    if (o.sha256 == g_refused || o.sha256 == g_handedOff) return;
    const std::string path = cachePath(dir, o.sha256);
    cleanCache(dir, path);
    if (!download(path, o, generation)) return;
    SPDLOG_INFO("devupdate: verifying versionCode {} (running {})", o.version, running);
    const std::string why = platform::handoff(path, o);
    if (why.empty()) {
        g_handedOff = o.sha256;
        SPDLOG_INFO("devupdate: versionCode {} verified and staged; installs when the app is paused or at next launch",
                    o.version);
    } else {
        g_refused = o.sha256;
        SPDLOG_WARN("devupdate: refused versionCode {}: {}", o.version, why);
    }
}

void worker() {
    for (;;) {
        bool ask;
        Offer pushed;
        bool havePushed;
        std::uint64_t generation;
        {
            std::unique_lock<std::mutex> lk(g_mu);
            g_cv.wait(lk, [] { return g_ask || g_haveNew; });
            ask = g_ask;
            havePushed = g_haveNew;
            pushed = g_pushed;
            g_ask = g_haveNew = false;
            generation = g_generation;
        }
        Offer o;
        if (havePushed) {
            o = pushed;
        } else if (ask) {
            nlohmann::json result;
            std::string err;
            if (!appchannel::detail::call("build_offer", nlohmann::json::object(), &result, &err, kCallMs)) {
                // An older spyder has no build_offer; that is not an error.
                note("spyder offers no builds (" + err + ")");
                continue;
            }
            if (result.is_null()) {
                note("no build published for this app");
                continue;
            }
            if (!parseOffer(result, &o)) {
                SPDLOG_WARN("devupdate: malformed offer ignored");
                continue;
            }
        }
        if (o.version == 0) {
            note("publication withdrawn");
            continue;
        }
        follow(o, generation);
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
            g_ask = ask;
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
