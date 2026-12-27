// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#include <ge/iap.h>
#include <concepts>
#include <new>
#include <type_traits>

// Compile the old startup expressions in a requires-expression. A missing
// header or broken toolchain must fail this test, not count as a rejection.
namespace {
using ge::UserGesture;
using namespace ge::iap;

static_assert(requires(const UserGesture& gesture, RestoreCallback cb, DebugPanel& panel) {
    { restore(gesture, cb) } -> std::same_as<Operation>;
    { panel.onForceRestore(gesture) } -> std::same_as<void>;
    { panel.onForceRestore(gesture, cb) } -> std::same_as<void>;
    { UserGesture::bind([](const UserGesture&) {}) } -> std::same_as<std::function<void()>>;
});

static_assert(!std::is_default_constructible_v<UserGesture>);
static_assert(!std::is_constructible_v<UserGesture, bool>);
static_assert(!std::is_copy_constructible_v<UserGesture>);
static_assert(!std::is_move_constructible_v<UserGesture>);
static_assert(!std::is_destructible_v<UserGesture>);

// A private destructor alone can make is_constructible false. Placement
// new checks constructor access independently, without destroying a T.
template<class T>
concept CanMint = requires(void* storage) { ::new (storage) T(true); };
static_assert(!CanMint<UserGesture>);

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

// A null reference is invalid C++. Keep this ABI regression out of the
// ordinary test runner and disable null-check deletion only in this caller.
// The real restore implementation is compiled with its normal semantics.
int main() {
    ge::UserGesture::bind([](const ge::UserGesture&) {})();
    const ge::UserGesture* volatile missing = nullptr;
    ge::iap::Result result;
    const auto op = ge::iap::restore(*missing, [&](ge::iap::Result r) { result = r; });
    if (!op || result.op != op || result.ok || result.error != "gestureRequired") return 1;
}
