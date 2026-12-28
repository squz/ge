// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
#pragma once

// Several gates run on one machine at once, so a fixed name under the temp
// directory lets one run truncate another's files. Tests write under a
// directory made here instead.

#include <doctest.h>

#include <stdlib.h> // mkdtemp
#include <unistd.h> // mkdtemp on macOS

#include <filesystem>
#include <string>

namespace ge::test {

// Creates a new directory under the system temp directory and returns it.
inline std::filesystem::path makeTempDir() {
    std::string t = (std::filesystem::temp_directory_path() / "ge-test-XXXXXX").string();
    REQUIRE(::mkdtemp(t.data()) != nullptr);
    return t;
}

} // namespace ge::test
