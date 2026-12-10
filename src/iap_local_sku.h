// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Android local-mode (GE_IAP_MODE=local) SKU remap (🎯T65.4, 🎯T207).
// Engine-private and JNI-free so the desktop unit binary compiles the very
// function AndroidLocalStore::setCatalogue (iap_android.cpp) calls.

#pragma once

#include <ge/iap.h>

namespace ge::iap::detail {

// Play Billing serves no product data for real SKUs in local mode, so every
// product is pointed at a reserved android.test.* SKU. An explicit
// android.test.* override on the product is preserved (it selects the failure
// paths: canceled, item_unavailable, refunded); anything else, including a
// non-test android override, becomes android.test.purchased.
inline void applyAndroidLocalSku(Product& p) {
    if (p.sku && !p.sku->android.empty() &&
            p.sku->android.rfind("android.test.", 0) == 0) {
        return;
    }
    if (!p.sku) p.sku = SkuMapping{};
    p.sku->android = "android.test.purchased";
}

} // namespace ge::iap::detail
