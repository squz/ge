// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#include "IapDemo.h"
#include "../../../src/GestureDispatch.h"
#include <doctest.h>
#include <ge/iap.h>

TEST_CASE("TiltBuggy: feedback follows actual Pro access") {
    namespace iap = ge::iap;
    REQUIRE(iap::testing::isStub());
    iap::testing::clearAll();
    iap::setCatalogue({{.id = "pro"}});
    tiltbuggy::IapDemo demo;
    ge::Context ctx(400, 200, ge::DeviceClass::Desktop, ":memory:");
    ctx.setContinuousRendering(false);
    demo.bind(ctx);
    demo.layout({0, 0, 400, 200});
    auto tap = [&](float x) {
        SDL_Event up{};
        up.type = SDL_EVENT_FINGER_UP;
        up.tfinger.touchID = 1;
        up.tfinger.windowID = 1;
        REQUIRE(demo.handleEvent({ge::PointerEvent::Down, {x, 170}, 1}));
        ge::dispatchUserGesture(up, [&](const SDL_Event&) {
            REQUIRE(demo.handleEvent({ge::PointerEvent::Up, {x, 170}, 1}));
        });
        demo.update(0);
        CHECK_FALSE(demo.slice().at("busy").get<bool>());
        return demo.slice().at("last").get<std::string>();
    };
    CHECK(tap(300) == "No purchases to restore");
    iap::testing::deferNextPurchase();
    CHECK(tap(100) == "Payment pending");
    CHECK(ctx.anyRenderTriggerActive());
    demo.update(5);
    CHECK_FALSE(ctx.anyRenderTriggerActive());
    ctx.takeRedraw();
    iap::testing::setOwned("pro", true);
    CHECK(ctx.takeRedraw());
    demo.update(0);
    CHECK(demo.slice().at("last") == "Purchase confirmed");
    CHECK(tap(100) == "Pro already owned");
    CHECK(tap(300) == "Purchase restored");
    iap::testing::clearAll();
    demo.update(0);
    CHECK(demo.slice().at("last") == "none");
    iap::testing::setOwned("pro", true);
    demo.update(0);
    CHECK(demo.slice().at("last") == "none");
    CHECK(tap(300) == "Purchase restored");
    demo.update(5);
    CHECK(demo.slice().at("last") == "none");
}
