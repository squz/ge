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
// never a truncated one. A missing file is "nothing owned". Two failures differ:
//
//   cannot read now   (open or read error) *unreadable*: the contents are
//                     unknown, so it is never saved over (persistGuarded).
//   damaged content   (no header, or not ours) waiting cannot help, so the file
//                     is renamed to <path>.damaged and nothing is owned until
//                     the store answers. If the rename fails it is unreadable.

#pragma once

#include <spdlog/spdlog.h>

#include <cerrno>
#include <cstdio>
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
    bool unreadable() const { return !error.empty(); }
};

inline EntitlementFileRead loadEntitlementFile(const std::string& path) {
    EntitlementFileRead out;
    errno = 0;
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        if (errno != ENOENT) out.error = "cannot open " + path;
        return out;        // ENOENT: never saved, nothing owned
    }
    // stdio, because ferror() tells a failed read from a short file.
    std::string bytes;
    char chunk[4096];
    while (const std::size_t n = std::fread(chunk, 1, sizeof chunk, f)) bytes.append(chunk, n);
    const bool failed = std::ferror(f) != 0;
    std::fclose(f);
    if (failed) {
        out.error = "cannot read " + path;
        return out;
    }

    std::istringstream in(bytes);
    std::string line;
    if (!std::getline(in, line) || line != kEntitlementFileHeader) {
        const std::string aside = path + ".damaged";
        if (std::rename(path.c_str(), aside.c_str()) != 0) {
            out.error = "damaged, and cannot be moved aside: " + path;
        } else {
            SPDLOG_ERROR("ge::iap: not a ge entitlement file, moved to {}", aside);
        }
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

} // namespace ge::iap::detail
