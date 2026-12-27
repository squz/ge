// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#include <ge/iap.h>

// Compile the old startup expressions in a requires-expression. A missing
// header or broken toolchain must fail this test, not count as a rejection.
namespace {
using namespace ge::iap;

template<class Callback>
concept StartupRestore = requires(Callback cb) { restore(cb); };

template<class Panel>
concept ForceRestore = requires(Panel panel) { panel.onForceRestore(); };

template<class Panel>
concept ForceRestoreWithCallback = requires(Panel panel, RestoreCallback cb) {
    panel.onForceRestore(cb);
};

static_assert(!StartupRestore<RestoreCallback>, "startup restore still compiles");
static_assert(!ForceRestore<DebugPanel>, "debug restore still compiles at startup");
static_assert(!ForceRestoreWithCallback<DebugPanel>, "debug callback bypasses gesture");
}
