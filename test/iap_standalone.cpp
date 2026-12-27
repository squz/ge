// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#include "StandaloneGesture.h"
#include <ge/iap.h>

int main() {
    int calls = 0;
    const auto action = ge::UserGesture::bind([&](const ge::UserGesture&) { ++calls; });
    action();
    if (calls != 0) return 1;
    ge::testing::tap([&](const ge::UserGesture& gesture) {
        if (gesture.active()) action();
    });
    action();
    return calls == 1 ? 0 : 1;
}
