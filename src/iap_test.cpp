// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#include <doctest.h>
#include <ge/button.h>
#include <ge/hint_input.h>
#include <ge/iap.h>
#include <ge/iap_feedback.h>
#include <ge/sdl_input.h>

#include "GestureDispatch.h"
#include "render/PresentRotation.h"
#include "appchannel_internal.h"
#include "TouchSource.h"

#include <SDL3/SDL_init.h>
#include <algorithm>
#include <type_traits>

namespace iap = ge::iap;

namespace {

// Each test starts from a clean slate. The backend singleton is
// process-scoped, but testing::clearAll resets entitlement state.
// Catalogue is additive across tests, which is fine — the tests
// reference distinct IDs and don't assume an empty catalogue.
struct Reset {
    Reset() { iap::testing::clearAll(); }
};

bool listed(const std::vector<iap::LocalisedProduct>& list, const std::string& id) {
    return std::any_of(list.begin(), list.end(),
                       [&](const auto& p) { return p.id == id; });
}

} // namespace

TEST_CASE("iap: owned() is false before setCatalogue") {
    Reset r;
    CHECK_FALSE(iap::owned("never_registered"));
}

TEST_CASE("iap: setCatalogue registers products that appear in products()") {
    Reset r;
    iap::setCatalogue({
        {.id = "pro",      .type = iap::Type::NonConsumable},
        {.id = "hints_10", .type = iap::Type::Consumable},
    });

    auto list = iap::products();
    CHECK(listed(list, "pro"));
    CHECK(listed(list, "hints_10"));
}

TEST_CASE("iap: setCatalogue is idempotent for same-id same-type") {
    Reset r;
    iap::setCatalogue({{.id = "pro", .type = iap::Type::NonConsumable}});
    iap::setCatalogue({{.id = "pro", .type = iap::Type::NonConsumable}});
    // No assertion fired; products() still lists pro.
    CHECK(listed(iap::products(), "pro"));
}

TEST_CASE("iap: buy succeeds and flips owned for non-consumables") {
    Reset r;
    iap::setCatalogue({{.id = "pro", .type = iap::Type::NonConsumable}});

    iap::Result r2;
    iap::buy("pro", [&](iap::Result res) { r2 = std::move(res); });

    CHECK(r2.ok);
    CHECK(r2.id == "pro");
    CHECK(r2.error.empty());
    CHECK(iap::owned("pro"));
}

TEST_CASE("iap: consumables stay un-owned after buy (re-buyable)") {
    Reset r;
    iap::setCatalogue({{.id = "hints_10", .type = iap::Type::Consumable}});

    iap::Result r2;
    iap::buy("hints_10", [&](iap::Result res) { r2 = std::move(res); });

    CHECK(r2.ok);
    CHECK_FALSE(iap::owned("hints_10"));
}

TEST_CASE("iap: buy unknown product returns ok=false") {
    Reset r;
    iap::Result r2;
    iap::buy("never_registered_here", [&](iap::Result res) { r2 = std::move(res); });

    CHECK_FALSE(r2.ok);
    CHECK(r2.id == "never_registered_here");
    CHECK_FALSE(r2.error.empty());
}

static_assert(!std::is_default_constructible_v<ge::UserGesture>);
static_assert(!std::is_constructible_v<ge::UserGesture, bool>);
static_assert(!std::is_destructible_v<ge::UserGesture>);
static_assert(!std::is_copy_constructible_v<ge::UserGesture>);
static_assert(!std::is_move_constructible_v<ge::UserGesture>);

TEST_CASE("iap: Restore needs a button tap during event dispatch") {
    Reset r;
    int calls = 0;
    ge::Button button;
    button.setHitRect({0, 0, 100, 100});
    button.onFire = ge::UserGesture::bind([&](const ge::UserGesture& gesture) {
        iap::Operation answer = 0;
        const auto op = iap::restore(gesture, [&](iap::Result res) {
            ++calls;
            CHECK(res.ok);
            answer = res.op;
        });
        CHECK(answer == op);
    });
    const auto dispatch = ge::detail::GestureDispatch::wrap([&](const SDL_Event& e) {
        if (auto pointer = ge::input::fromSdl(e, {100, 100})) button.handleEvent(*pointer);
    });
    button.onFire(); // startup
    SDL_Event e{};
    e.tfinger.type = SDL_EVENT_FINGER_DOWN;
    e.tfinger.windowID = 1;
    e.tfinger.touchID = 1;
    e.tfinger.fingerID = 1;
    e.tfinger.x = e.tfinger.y = 0.5f;
    dispatch(e);
    CHECK(calls == 0);
    e.tfinger.type = SDL_EVENT_FINGER_UP;
    dispatch(e);
    CHECK(calls == 1);
    button.onFire(); // deferred
    CHECK(calls == 1);
}

TEST_CASE("iap: mobile mouse emulation restores exactly once through Button") {
    Reset r;
    int calls = 0;
    ge::Button button;
    // Pixel Tablet, 2560 x 1600 at 2 px/pt. TiltBuggy's Restore target.
    button.setHitRect({1118, 744, 150, 44});
    button.onFire = ge::UserGesture::bind([&](const ge::UserGesture& gesture) {
        iap::restore(gesture, [&](iap::Result res) {
            CHECK(res.ok);
            ++calls;
        });
    });
    const auto deliver = ge::detail::GestureDispatch::wrap([&](const SDL_Event& e) {
        if (auto pointer = ge::input::fromSdl(e, {1280, 800})) button.handleEvent(*pointer);
    });
    const auto dispatch = [&](SDL_Event e) {
        ge::detail::mousePixelsToPoints(e, 2);
        deliver(e);
    };
    // SDL_PrivateSendMouseButton queues the emulated finger first on both edges.
    SDL_Event finger{}, mouse{};
    finger.tfinger.windowID = mouse.button.windowID = 1;
    finger.tfinger.touchID = SDL_MOUSE_TOUCHID;
    finger.tfinger.fingerID = mouse.button.button = SDL_BUTTON_LEFT;
    finger.tfinger.x = 2386.f / 2560;
    finger.tfinger.y = 1532.f / 1600;
    mouse.button.x = 2386;
    mouse.button.y = 1532;
    mouse.button.which = 0; // SDL_GLOBAL_MOUSE_ID
    finger.type = SDL_EVENT_FINGER_DOWN;
    mouse.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    mouse.button.down = true;
    dispatch(finger);
    dispatch(mouse);
    CHECK(button.tracking());
    finger.type = SDL_EVENT_FINGER_UP;
    mouse.type = SDL_EVENT_MOUSE_BUTTON_UP;
    mouse.button.down = false;
    dispatch(finger);
    CHECK(calls == 0);
    dispatch(mouse);
    CHECK(calls == 1);
    CHECK_FALSE(button.tracking());
}

#ifndef NDEBUG
TEST_CASE("iap: input_inject reaches Button without authorizing Restore") {
    REQUIRE(SDL_InitSubSystem(SDL_INIT_EVENTS));
    struct Quit { ~Quit() { SDL_QuitSubSystem(SDL_INIT_EVENTS); } } quit;
    int fires = 0, actions = 0;
    ge::Button button;
    button.setHitRect({0, 0, 100, 100});
    const auto restore = ge::UserGesture::bind([&](const ge::UserGesture&) { ++actions; });
    button.onFire = [&] { ++fires; restore(); };
    const auto dispatch = ge::detail::GestureDispatch::wrap([&](const SDL_Event& e) {
        if (auto pointer = ge::input::fromSdl(e, {100, 100})) button.handleEvent(*pointer);
    });
    for (const auto type : {SDL_EVENT_FINGER_DOWN, SDL_EVENT_FINGER_UP}) {
        ge::appchannel::detail::invokeMethodForTest("input_inject", {
            {"type", type == SDL_EVENT_FINGER_DOWN ? "finger_down" : "finger_up"},
            {"x", 0.5f}, {"y", 0.5f}});
        SDL_Event e{};
        REQUIRE(SDL_PeepEvents(&e, 1, SDL_GETEVENT, type, type) == 1);
        dispatch(e);
    }
    CHECK(fires == 1);
    CHECK(actions == 0);
}
#endif

TEST_CASE("iap: testing::setOwned controls owned() directly") {
    Reset r;
    iap::setCatalogue({{.id = "pro", .type = iap::Type::NonConsumable}});

    CHECK_FALSE(iap::owned("pro"));
    iap::testing::setOwned("pro", true);
    CHECK(iap::owned("pro"));
    iap::testing::setOwned("pro", false);
    CHECK_FALSE(iap::owned("pro"));
}

TEST_CASE("iap: testing::clearAll wipes entitlement state") {
    Reset r;
    iap::setCatalogue({
        {.id = "pro",       .type = iap::Type::NonConsumable},
        {.id = "premium",   .type = iap::Type::NonConsumable},
    });
    iap::testing::setOwned("pro", true);
    iap::testing::setOwned("premium", true);
    CHECK(iap::owned("pro"));
    CHECK(iap::owned("premium"));

    iap::testing::clearAll();
    CHECK_FALSE(iap::owned("pro"));
    CHECK_FALSE(iap::owned("premium"));
}

TEST_CASE("iap: SkuMapping registers without breaking local-id flow (🎯T67)") {
    Reset r;
    iap::setCatalogue({
        {
            .id   = "legacy_pro",
            .type = iap::Type::NonConsumable,
            .sku  = iap::SkuMapping{
                .apple   = "com.legacy.app.pro",
                .android = "legacy_pro_v1",
            },
        },
    });

    // Local-id continuity: testing::setOwned still operates on the
    // local id, the mapping mechanic doesn't leak into the testing API.
    CHECK_FALSE(iap::owned("legacy_pro"));
    iap::testing::setOwned("legacy_pro", true);
    CHECK(iap::owned("legacy_pro"));

    // The platform SKU is *not* a local id — owned() against it
    // returns false (StubStore indexes by local id only).
    CHECK_FALSE(iap::owned("com.legacy.app.pro"));
    CHECK_FALSE(iap::owned("legacy_pro_v1"));
}

TEST_CASE("iap: mixed-mode SkuMapping (one platform overridden, one auto)") {
    Reset r;
    iap::setCatalogue({
        {
            .id   = "ios_legacy",
            .type = iap::Type::NonConsumable,
            // android field empty => auto-prefix on Android, override on iOS
            .sku  = iap::SkuMapping{.apple = "com.old.bundle.gold"},
        },
    });

    iap::testing::setOwned("ios_legacy", true);
    CHECK(iap::owned("ios_legacy"));
}

TEST_CASE("iap: buy() against StubStore is unaffected by SkuMapping presence") {
    Reset r;
    iap::setCatalogue({
        {
            .id   = "stub_legacy",
            .type = iap::Type::NonConsumable,
            .sku  = iap::SkuMapping{.apple = "com.x.y.z", .android = "stub_legacy_v2"},
        },
    });

    iap::Result res;
    iap::buy("stub_legacy", [&](iap::Result r2) { res = std::move(r2); });

    CHECK(res.ok);
    CHECK(res.id == "stub_legacy");
    CHECK(iap::owned("stub_legacy"));
}

TEST_CASE("iap::DebugPanel: rows() reflects live entitlement state") {
    Reset r;
    iap::setCatalogue({
        {.id = "panel_pro",    .type = iap::Type::NonConsumable},
        {.id = "panel_hints",  .type = iap::Type::Consumable},
    });
    iap::testing::setOwned("panel_pro", true);

    iap::DebugPanel panel;
    auto rows = panel.rows();

    auto findRow = [&](const std::string& id) {
        return std::find_if(rows.begin(), rows.end(),
                            [&](const auto& r) { return r.id == id; });
    };
    auto proRow   = findRow("panel_pro");
    auto hintsRow = findRow("panel_hints");
    REQUIRE(proRow != rows.end());
    REQUIRE(hintsRow != rows.end());
    CHECK(proRow->owned);
    CHECK_FALSE(hintsRow->owned);
}

TEST_CASE("iap::DebugPanel: onRowTap toggles owned state") {
    Reset r;
    iap::setCatalogue({{.id = "tappable", .type = iap::Type::NonConsumable}});

    iap::DebugPanel panel;
    CHECK_FALSE(iap::owned("tappable"));
    panel.onRowTap("tappable");
    CHECK(iap::owned("tappable"));
    panel.onRowTap("tappable");
    CHECK_FALSE(iap::owned("tappable"));
}

TEST_CASE("iap::DebugPanel: onResetAll clears entitlements") {
    Reset r;
    iap::setCatalogue({
        {.id = "a", .type = iap::Type::NonConsumable},
        {.id = "b", .type = iap::Type::NonConsumable},
    });
    iap::testing::setOwned("a", true);
    iap::testing::setOwned("b", true);

    iap::DebugPanel panel;
    panel.onResetAll();
    CHECK_FALSE(iap::owned("a"));
    CHECK_FALSE(iap::owned("b"));
}

TEST_CASE("iap::DebugPanel: visibility helpers") {
    iap::DebugPanel panel;
    CHECK_FALSE(panel.visible);
    panel.show();
    CHECK(panel.visible);
    panel.hide();
    CHECK_FALSE(panel.visible);
    panel.toggle();
    CHECK(panel.visible);
    panel.toggle();
    CHECK_FALSE(panel.visible);
}

TEST_CASE("iap::DebugPanel: a custom menu action needs a pointer press or release") {
    Reset r;
    int calls = 0;
    iap::DebugPanel panel;
    const auto action = ge::UserGesture::bind([&](const ge::UserGesture& gesture) {
        panel.onForceRestore(gesture, [&](iap::Result res) {
            ++calls;
            CHECK(res.ok);
        });
    });
    const auto dispatch = ge::detail::GestureDispatch::wrap([&](const SDL_Event&) { action(); });
    action();
    SDL_Event e{};
    e.type = SDL_EVENT_FINGER_CANCELED;
    dispatch(e);
    e.type = SDL_EVENT_MOUSE_MOTION;
    dispatch(e);
    e.button.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    // A focusless GCMouse can have the same window and mouse ids as
    // a script. Neither button edge can authorize a restore.
    e.button.button = SDL_BUTTON_LEFT;
    e.button.down = true;
    dispatch(e);
    e.type = SDL_EVENT_MOUSE_BUTTON_UP;
    e.button.down = false;
    dispatch(e);
    e.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    e.button.down = true;
    e.button.windowID = 1;
    e.button.which = SDL_TOUCH_MOUSEID;
    dispatch(e);
    CHECK(calls == 0);
    for (auto type : {SDL_EVENT_FINGER_DOWN, SDL_EVENT_FINGER_UP}) {
        SDL_Event touch{};
        touch.type = type;
        dispatch(touch); // InputScript leaves both ids zero
        touch.tfinger.touchID = 42; // new injector with its own id, no SDL window
        touch.tfinger.fingerID = 1;
        dispatch(touch);
        touch.tfinger.windowID = 1; // known synthetic sources stay excluded even with a window
        touch.tfinger.touchID = ge::detail::kAppChannelTouchId;
        dispatch(touch);
        touch.tfinger.touchID = SDL_MOUSE_TOUCHID;
        dispatch(touch);
        touch.tfinger.touchID = ge::hint::kSyntheticTouchId;
        touch.tfinger.fingerID = ge::hint::kSyntheticFingerBase;
        dispatch(touch);
        CHECK(calls == 0);
    }
    e.button.which = 1;
    dispatch(e);
    CHECK(calls == 1);
    e.button.type = SDL_EVENT_MOUSE_BUTTON_UP;
    dispatch(e);
    CHECK(calls == 2);
}

TEST_CASE("iap: nested lifecycle dispatch suspends the gesture and restores it on return") {
    Reset r;
    bool rejected = false;
    const auto action = ge::UserGesture::bind([&](const ge::UserGesture& gesture) {
        const auto nested = ge::detail::GestureDispatch::wrap([&](const SDL_Event&) {
            iap::Result result;
            const auto op = iap::restore(gesture, [&](iap::Result res) { result = res; });
            CHECK(result.op == op);
            rejected = !result.ok && result.error == "gestureRequired";
        });
        SDL_Event background{};
        background.type = SDL_EVENT_DID_ENTER_BACKGROUND;
        nested(background);
        CHECK(gesture.active());
    });
    const auto dispatch = ge::detail::GestureDispatch::wrap([&](const SDL_Event&) { action(); });
    SDL_Event e{};
    e.type = SDL_EVENT_FINGER_DOWN;
    e.tfinger.windowID = 1;
    e.tfinger.touchID = 1;
    e.tfinger.fingerID = 1;
    dispatch(e);
    CHECK(rejected);
}

TEST_CASE("iap stub: undeclared coverage blocks sales and bundle ownership is reversible") {
    Reset r;
    iap::setCatalogue({{.id = "covered", .coveredBy = {"bundle"}}});
    CHECK(iap::ownership("bundle") == iap::Ownership::Unavailable);
    CHECK(iap::ownership("covered") == iap::Ownership::Unavailable);
    iap::Result result;
    iap::buy("covered", [&](auto answer) { result = answer; });
    CHECK(result.error == "ownershipUnconfirmed");
    CHECK_FALSE(iap::owned("covered"));
    iap::setCatalogue({{.id = "bundle"}});
    iap::testing::setOwned("bundle", true);
    CHECK(iap::ownership("covered") == iap::Ownership::Owned);
    iap::buy("covered", [&](auto answer) { result = answer; });
    CHECK(result.ok);
    CHECK(result.alreadyOwned);
    iap::testing::setOwned("bundle", false);
    CHECK(iap::ownership("covered") == iap::Ownership::Unowned);
}

TEST_CASE("store listener reads late prices and grants independently of receipt listener") {
    Reset r;
    int receipts = 0;
    std::vector<iap::Ownership> seen;
    iap::onEntitlementsChanged([&] { ++receipts; });
    iap::onStoreChanged([&] {
        CHECK(listed(iap::products(), "late_price"));
        seen.push_back(iap::ownership("late_price"));
    });
    iap::setCatalogue({{.id = "late_price", .price = "$1.99"}});
    CHECK(receipts == 0);
    iap::testing::setOwned("late_price", true);
    iap::testing::setOwned("late_price", false);
    iap::onStoreChanged({});
    iap::testing::setOwned("late_price", true);
    iap::onEntitlementsChanged({});
    CHECK(receipts == 3);
    CHECK(seen == std::vector<iap::Ownership>{iap::Ownership::Unowned,
                                              iap::Ownership::Owned, iap::Ownership::Unowned});
}

TEST_CASE("iap: pending stub payment confirms only on late credit") {
    Reset r;
    REQUIRE(iap::testing::isStub());
    iap::setCatalogue({{.id = "deferred", .type = iap::Type::NonConsumable}});
    iap::testing::deferNextPurchase();
    iap::Result result;
    auto id = iap::buy("deferred", [&](auto reply) { result = reply; });
    REQUIRE(result.op == id);
    using namespace ge::iap::feedback;
    const auto outcome = buyOutcome(result.ok, result.error);
    CHECK(outcome == StoreOutcome::PurchasePending);
    CHECK_FALSE(iap::owned("deferred"));
    iap::testing::setOwned("deferred", true);
    CHECK(currentOutcome(outcome, iap::owned("deferred")) == StoreOutcome::Confirmed);
}

TEST_CASE("iap: credit watches survive another buy and ignore existing and unrelated access") {
    ge::iap::feedback::CreditWatch watch;
    watch.watch(0b0011, 0b0010);
    watch.watch(0b0100, 0);
    CHECK(watch.take(0b1010) == 0);
    CHECK(watch.take(0b1011) == 0b0001);
    CHECK(watch.take(0b1111) == 0b0100);
    CHECK(watch.take(0b1111) == 0);
}

TEST_CASE("iap: Restore timeout reports no answer without diagnosing the connection") {
    using namespace ge::iap::feedback;
    CHECK(restoreOutcome(false, "timeout", false) == StoreOutcome::RestoreUnconfirmed);
    CHECK(restoreOutcome(false, "serviceUnavailable", false) == StoreOutcome::StoreUnavailable);
}

TEST_CASE("iap: the UI backstop outlasts sync and both walks, then rejects stale answers") {
    using namespace ge::iap::feedback;
    Tracker tracker;
    REQUIRE(tracker.begin(Kind::Restore, 1));
    CHECK_FALSE(tracker.tick(1000, false));
    CHECK_FALSE(tracker.tick(300 + 30 + 30, true));
    CHECK(tracker.tick(30, true) == Kind::Restore);
    CHECK_FALSE(tracker.busy());
    REQUIRE(tracker.begin(Kind::Buy, 2));
    CHECK(tracker.finish(2) == Answer::Current);
    CHECK(tracker.finish(1) == Answer::Stale);
    REQUIRE(tracker.begin(Kind::Buy, 3));
    REQUIRE(tracker.tick(kAnswerTimeoutS, true) == Kind::Buy);
    CHECK(tracker.finish(3) == Answer::Late);
    CHECK(tracker.finish(3) == Answer::Stale);
}

TEST_CASE("iap: banners follow actions and access through retries and dismissal") {
    using namespace ge::iap::feedback;
    using enum StoreOutcome;
    using enum Kind;
    struct Case {
        Kind action;
        bool owned;
        const char* error;
        StoreOutcome result;
    };
    for (auto c : {
        Case{Buy, false, "userCancelled", PurchaseCancelled},
        Case{Restore, false, "userCancelled", RestoreCancelled},
        Case{Buy, false, "billingError", PurchaseFailed},
        Case{Restore, false, "billingError", RestoreFailed},
        Case{Restore, false, "", NothingToRestore},
        Case{Buy, true, "", AlreadyOwned},
        Case{Buy, false, "", OwnershipUnconfirmed},
        Case{Buy, true, nullptr, AlreadyOwned},
        Case{Restore, true, nullptr, AlreadyOwned},
        Case{Buy, false, nullptr, PurchaseUnconfirmed},
        Case{Restore, false, nullptr, RestoreUnconfirmed},
    }) {
        CAPTURE(c.action); CAPTURE(c.owned); CAPTURE(c.result);
        Banner b;
        b.begin(c.action, 1, c.owned);
        b.tick(5, true, c.owned);
        CHECK(b.outcome() == (c.action == Buy ? PurchaseInProgress : RestoreInProgress));
        if (c.error) b.reply(1, !*c.error, c.error, c.owned, c.owned);
        else b.tick(kAnswerTimeoutS, true, c.owned);
        CHECK(b.outcome() == c.result);
        b.tick(10, false, c.owned);
        CHECK(b.outcome() == c.result);
        b.tick(5, true, c.owned);
        CHECK_FALSE(b.outcome());
    }

    Banner b;
    b.begin(Buy, 1, false);
    b.tick(kAnswerTimeoutS, true, false);
    b.reply(1, true, "", false, true);
    CHECK(b.outcome() == Purchased);
    b.tick(0, true, false);
    CHECK_FALSE(b.outcome());
    b.tick(0, true, true);
    CHECK_FALSE(b.outcome());
    b.begin(Restore, 2, true);
    b.reply(2, true, "", false, true);
    CHECK(b.outcome() == Restored);

    Banner cancelled;
    cancelled.begin(Buy, 1, false);
    cancelled.tick(kAnswerTimeoutS, true, false);
    cancelled.reply(1, false, "userCancelled", false, false);
    CHECK(cancelled.outcome() == PurchaseCancelled);
    cancelled.tick(5, true, true);
    CHECK_FALSE(cancelled.outcome());

    for (bool success : {false, true}) {
        CAPTURE(success);
        Banner retry;
        retry.begin(Buy, 1, false);
        retry.reply(1, false, "pending", false, false);
        retry.tick(5, true, false);
        CHECK_FALSE(retry.outcome());
        retry.begin(Buy, 2, false);
        if (!success) {
            retry.tick(0, true, true);
            CHECK(retry.outcome() == Confirmed);
        }
        retry.reply(2, success, success ? "" : "purchaseInProgress", false, true);
        CHECK(retry.outcome() == (success ? Purchased : Confirmed));
        retry.tick(5, true, true);
        CHECK_FALSE(retry.outcome());
        retry.tick(0, true, false);
        retry.tick(0, true, true);
        CHECK_FALSE(retry.outcome());
    }
}

TEST_CASE("iap: a store-busy reply expires even without a credit") {
    using namespace ge::iap::feedback;
    Banner b;
    SUBCASE("retry after pending payment") {
        b.begin(Kind::Buy, 1, false);
        b.reply(1, false, "pending", false, false);
        b.begin(Kind::Buy, 2, false);
        b.reply(2, false, "purchaseInProgress", false, false);
    }
    SUBCASE("the original sheet cancels after timeout and retry") {
        b.begin(Kind::Buy, 1, false);
        b.tick(kAnswerTimeoutS, true, false);
        b.begin(Kind::Buy, 2, false);
        b.reply(2, false, "purchaseInProgress", false, false);
        b.reply(1, false, "userCancelled", false, false);
    }
    SUBCASE("another product holds the sheet") {
        Banner other;
        other.begin(Kind::Buy, 1, false);
        b.begin(Kind::Buy, 2, false);
        b.reply(2, false, "purchaseInProgress", false, false);
        other.tick(5, true, false);
        CHECK(other.busy());
        CHECK(other.outcome() == StoreOutcome::PurchaseInProgress);
    }
    SUBCASE("restore rejected while the sheet is open") {
        b.begin(Kind::Restore, 1, false);
        b.reply(1, false, "purchaseInProgress", false, false);
    }
    CHECK_FALSE(b.busy());
    CHECK(b.needsTime());
    b.tick(5, false, false);
    CHECK(b.outcome() == StoreOutcome::PurchaseInProgress);
    b.tick(5, true, false);
    CHECK_FALSE(b.outcome());
    CHECK_FALSE(b.needsTime());
    b.tick(0, true, true);
    CHECK(b.outcome() == StoreOutcome::Confirmed);
}

TEST_CASE("iap: a successful retry cannot announce an earlier credit twice") {
    using namespace ge::iap::feedback;
    Banner b;
    b.begin(Kind::Buy, 1, false);
    b.reply(1, false, "pending", false, false);
    b.begin(Kind::Buy, 2, false);
    b.tick(0, true, true);
    CHECK(b.outcome() == StoreOutcome::Confirmed);
    b.tick(3, true, true);
    b.reply(2, true, "", false, true);
    CHECK(b.outcome() == StoreOutcome::Confirmed);
    b.tick(2, true, true);
    CHECK_FALSE(b.outcome());
}
