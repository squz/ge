// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// File-backed entitlement persistence (🎯T241), used by AndroidStore (the
// Apple store keeps its set in the Keychain). Engine-private and
// platform-neutral so desktop tests pin the format and the failure handling.
//
// The file holds the set of owned non-consumables: a header line, then one
// local id per line. A save writes a sibling temp file, flushes it to disk and
// renames it over the old one, so a crash mid-save leaves the previous set,
// never a truncated one. A missing file is "nothing owned"; an unreadable or
// foreign file is reported and treated as nothing owned (the next successful
// store query rebuilds it).

#pragma once

#include <cstdio>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <unordered_set>

#if defined(_WIN32)
#include <io.h>
#else
#include <unistd.h>
#endif

namespace ge::iap::detail {

inline constexpr const char* kEntitlementFileHeader = "ge.iap.entitlements v1";

struct EntitlementFileRead {
    std::unordered_set<std::string> ids;
    std::string                     error;   // empty: read fine (or no file yet)
};

inline EntitlementFileRead loadEntitlementFile(const std::string& path) {
    EntitlementFileRead out;
    std::ifstream in(path, std::ios::binary);
    if (!in) return out;   // never saved: nothing owned
    std::string line;
    if (!std::getline(in, line) || line != kEntitlementFileHeader) {
        out.error = "not a ge entitlement file: " + path;
        return out;
    }
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) out.ids.insert(line);
    }
    return out;
}

// Write `bytes` to `path` so a crash leaves the old file or the new one, never
// a torn one. Returns an empty string on success, else what went wrong.
inline std::string writeFileAtomically(const std::string& path, const std::string& bytes) {
    const std::string tmp = path + ".tmp";

    std::FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return "cannot open " + tmp;
    bool ok = std::fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size();
    ok = std::fflush(f) == 0 && ok;
#if !defined(_WIN32)
    ok = ::fsync(::fileno(f)) == 0 && ok;
#endif
    ok = std::fclose(f) == 0 && ok;
    if (!ok) {
        std::remove(tmp.c_str());
        return "cannot write " + tmp;
    }
    if (std::rename(tmp.c_str(), path.c_str()) != 0) {
        std::remove(tmp.c_str());
        return "cannot replace " + path;
    }
    return {};
}

// Returns an empty string on success, else what went wrong.
inline std::string saveEntitlementFile(const std::string& path,
                                       const std::unordered_set<std::string>& ids) {
    std::ostringstream body;
    body << kEntitlementFileHeader << '\n';
    for (const auto& id : ids) body << id << '\n';
    return writeFileAtomically(path, body.str());
}

// When unconfirmed Play answers began (zero after confirmation) (🎯T243), as wall-clock
// seconds, beside the entitlement file. nullopt: never recorded, or unreadable.
inline constexpr const char* kUnverifiedFileHeader = "ge.iap.unverified v1";

inline std::optional<long long> loadUnverifiedSince(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::string header;
    long long s = 0;
    if (!in || !std::getline(in, header) || header != kUnverifiedFileHeader || !(in >> s)) return std::nullopt;
    return s;
}

inline std::string saveUnverifiedSince(const std::string& path, long long seconds) {
    return writeFileAtomically(path, std::string(kUnverifiedFileHeader) + "\n" + std::to_string(seconds) + "\n");
}

} // namespace ge::iap::detail
