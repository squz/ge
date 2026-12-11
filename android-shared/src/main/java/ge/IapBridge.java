// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Java side of ge::iap's Play Billing 7+ backend (🎯T65.3).
//
// The native C++ side (src/iap_android.cpp) creates an IapBridge
// instance during AppleStore-equivalent construction; the bridge
// wires up BillingClient and forwards every state change back to
// native via the static nativeOn* JNI methods at the bottom.
//
// Gradle dependency required in the consuming app:
//   implementation 'com.android.billingclient:billing:8.x.x'
//
// Verification status: this file has NOT been verified end-to-end on
// a real Android device yet — that's part of 🎯T65.7's demonstration.
// The flow follows Google's Play Billing 7 documentation; subtle bugs
// may surface at first device run.

package ge;

import android.app.Activity;
import android.content.Context;
import android.util.Log;

import com.android.billingclient.api.AcknowledgePurchaseParams;
import com.android.billingclient.api.BillingClient;
import com.android.billingclient.api.BillingClientStateListener;
import com.android.billingclient.api.BillingFlowParams;
import com.android.billingclient.api.BillingResult;
import com.android.billingclient.api.PendingPurchasesParams;
import com.android.billingclient.api.ProductDetails;
import com.android.billingclient.api.Purchase;
import com.android.billingclient.api.PurchasesUpdatedListener;
import com.android.billingclient.api.QueryProductDetailsParams;
import com.android.billingclient.api.QueryPurchasesParams;
import com.android.billingclient.api.UnfetchedProduct;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

public class IapBridge implements PurchasesUpdatedListener {
    private static final String TAG = "ge.iap";

    private final Activity activity;
    private final BillingClient client;
    // Cached ProductDetails for each SKU — needed to launch a billing
    // flow. Populated by querySkus().
    private final Map<String, ProductDetails> productsBySku = new HashMap<>();
    // The SKU of the billing flow now on screen. Play reports a cancelled or
    // failed flow (onPurchasesUpdated with a non-OK code) without naming the
    // product, so this is how the failure finds its buy callback (🎯T65.8).
    private volatile String inFlightSku;
    // A product query made before Play Billing connected. setCatalogue runs
    // at launch, usually before onBillingSetupFinished; a query then fails
    // with "Service connection is disconnected" and was never retried, so
    // prices never loaded and every buy failed "product not yet fetched".
    // Kept here and re-run when the connection is up.
    private String[] pendingSkus;
    private boolean[] pendingSubs;
    // A purchases query (the launch walk, or Restore) asked for before the
    // connection was up; run when it is, instead of failing.
    private boolean pendingPurchases;
    private final BillingClientStateListener connectionListener;

    public IapBridge(Activity activity) {
        this.activity = activity;
        this.client = BillingClient.newBuilder(activity)
                .setListener(this)
                .enablePendingPurchases(
                        PendingPurchasesParams.newBuilder()
                                .enableOneTimeProducts()
                                .build())
                .build();
        connectionListener = new BillingClientStateListener() {
            @Override public void onBillingSetupFinished(BillingResult br) {
                if (br.getResponseCode() == BillingClient.BillingResponseCode.OK) {
                    Log.i(TAG, "billing connected");
                    nativeOnBillingReady();
                    String[] skus;
                    boolean[] subs;
                    synchronized (IapBridge.this) {
                        skus = pendingSkus;
                        subs = pendingSubs;
                        pendingSkus = null;
                        pendingSubs = null;
                    }
                    if (skus != null) querySkus(skus, subs);
                    boolean purchases;
                    synchronized (IapBridge.this) {
                        purchases = pendingPurchases;
                        pendingPurchases = false;
                    }
                    if (purchases) queryPurchases();
                } else {
                    Log.e(TAG, "billing setup failed: " + br.getDebugMessage());
                }
            }
            @Override public void onBillingServiceDisconnected() {
                Log.w(TAG, "billing service disconnected; reconnecting");
                client.startConnection(connectionListener);
            }
        };
        client.startConnection(connectionListener);
    }

    public void querySkus(String[] skus, boolean[] subscriptionFlags) {
        if (!client.isReady()) {
            synchronized (this) {
                pendingSkus = skus;
                pendingSubs = subscriptionFlags;
            }
            Log.i(TAG, "product query waits for the billing connection (" + skus.length + " products)");
            // The connection may have come up between the check and the
            // store above; if so, nothing else will pick the query up.
            if (!client.isReady()) return;
            synchronized (this) {
                if (pendingSkus != skus) return;  // onBillingSetupFinished took it
                pendingSkus = null;
                pendingSubs = null;
            }
        }
        List<QueryProductDetailsParams.Product> products = new ArrayList<>();
        for (int i = 0; i < skus.length; i++) {
            String productType = subscriptionFlags[i]
                    ? BillingClient.ProductType.SUBS
                    : BillingClient.ProductType.INAPP;
            products.add(QueryProductDetailsParams.Product.newBuilder()
                    .setProductId(skus[i])
                    .setProductType(productType)
                    .build());
        }
        QueryProductDetailsParams params = QueryProductDetailsParams.newBuilder()
                .setProductList(products)
                .build();
        client.queryProductDetailsAsync(params, (br, result) -> {
            if (br.getResponseCode() != BillingClient.BillingResponseCode.OK) {
                Log.w(TAG, "queryProductDetailsAsync failed: " + br.getDebugMessage());
                return;
            }
            // Billing 8: products Play could not fetch (unknown SKU, no
            // offer for this user) come back in getUnfetchedProductList().
            for (UnfetchedProduct up : result.getUnfetchedProductList()) {
                Log.w(TAG, "product not fetched: " + up.getProductId()
                        + " status " + up.getStatusCode());
            }
            for (ProductDetails pd : result.getProductDetailsList()) {
                productsBySku.put(pd.getProductId(), pd);
                String price = "";
                String currency = "";
                if (pd.getOneTimePurchaseOfferDetails() != null) {
                    price    = pd.getOneTimePurchaseOfferDetails().getFormattedPrice();
                    currency = pd.getOneTimePurchaseOfferDetails().getPriceCurrencyCode();
                }
                nativeOnProductFetched(
                        pd.getProductId(),
                        pd.getTitle(),
                        pd.getDescription(),
                        price,
                        currency);
            }
        });
    }

    public void queryPurchases() {
        if (!client.isReady()) {
            synchronized (this) { pendingPurchases = true; }
            Log.i(TAG, "purchases query waits for the billing connection");
            if (!client.isReady()) return;
            synchronized (this) {
                if (!pendingPurchases) return;  // onBillingSetupFinished took it
                pendingPurchases = false;
            }
        }
        QueryPurchasesParams params = QueryPurchasesParams.newBuilder()
                .setProductType(BillingClient.ProductType.INAPP)
                .build();
        client.queryPurchasesAsync(params, (br, purchases) -> {
            if (br.getResponseCode() != BillingClient.BillingResponseCode.OK) {
                Log.w(TAG, "queryPurchasesAsync failed: " + br.getDebugMessage());
                nativeOnRestoreFinished(false, br.getDebugMessage());
                return;
            }
            for (Purchase p : purchases) {
                // A PENDING purchase is not an entitlement yet; it is reported
                // through onPurchasesUpdated when it completes (🎯T211).
                if (p.getPurchaseState() != Purchase.PurchaseState.PURCHASED) continue;
                for (String sku : p.getProducts()) nativeOnEntitlement(sku);
                acknowledgeIfNeeded(p);
            }
            nativeOnRestoreFinished(true, "");
        });
    }

    public boolean launchPurchase(String sku) {
        ProductDetails pd = productsBySku.get(sku);
        if (pd == null) {
            nativeOnPurchaseUpdate(sku, false, "product not yet fetched from store");
            return false;
        }
        BillingFlowParams.ProductDetailsParams pdp =
                BillingFlowParams.ProductDetailsParams.newBuilder()
                        .setProductDetails(pd)
                        .build();
        BillingFlowParams flow = BillingFlowParams.newBuilder()
                .setProductDetailsParamsList(java.util.Collections.singletonList(pdp))
                .build();
        inFlightSku = sku;
        BillingResult br = client.launchBillingFlow(activity, flow);
        if (br.getResponseCode() != BillingClient.BillingResponseCode.OK) {
            inFlightSku = null;
            nativeOnPurchaseResult(sku, br.getResponseCode(),
                    Purchase.PurchaseState.UNSPECIFIED_STATE, br.getDebugMessage());
            return false;
        }
        return true;
    }

    @Override
    public void onPurchasesUpdated(BillingResult br, List<Purchase> purchases) {
        int code = br.getResponseCode();
        if (code != BillingClient.BillingResponseCode.OK
                || purchases == null || purchases.isEmpty()) {
            // USER_CANCELED and every other terminal non-success code end the
            // flow: report it so the buy callback runs with ok=false and the
            // consumer can clear its in-flight UI (🎯T65.8). Nothing is granted.
            String sku = inFlightSku;
            inFlightSku = null;
            if (sku == null) {
                Log.w(TAG, "purchase update " + code + " with no flow in flight: "
                        + br.getDebugMessage());
                return;
            }
            nativeOnPurchaseResult(sku, code,
                    Purchase.PurchaseState.UNSPECIFIED_STATE, br.getDebugMessage());
            return;
        }
        for (Purchase p : purchases) handlePurchase(p);
    }

    private void handlePurchase(Purchase p) {
        // The purchase state goes to native as-is: PURCHASED grants, PENDING
        // (slow payment methods) completes the buy as not-owned (🎯T211) and
        // the grant arrives in a later onPurchasesUpdated.
        //
        // Signature verification is enforced by the Play Billing
        // library before delivering a Purchase here — additional
        // signature checks against the app's public key are
        // recommended but not added in this v1 path. Server-side
        // verification is the upgrade target when subscriptions ship.
        for (String sku : p.getProducts()) {
            if (sku.equals(inFlightSku)) inFlightSku = null;
            nativeOnPurchaseResult(sku, BillingClient.BillingResponseCode.OK,
                    p.getPurchaseState(), "");
        }
        if (p.getPurchaseState() == Purchase.PurchaseState.PURCHASED) acknowledgeIfNeeded(p);
    }

    // Acknowledge to prevent auto-refund after 3 days. Skip for
    // already-acknowledged purchases.
    private void acknowledgeIfNeeded(Purchase p) {
        if (p.isAcknowledged()) return;
        AcknowledgePurchaseParams ack = AcknowledgePurchaseParams.newBuilder()
                .setPurchaseToken(p.getPurchaseToken())
                .build();
        client.acknowledgePurchase(ack, br -> {
            if (br.getResponseCode() != BillingClient.BillingResponseCode.OK) {
                Log.w(TAG, "acknowledge failed for " + p.getProducts() + ": " + br.getDebugMessage());
            }
        });
    }

    public void shutdown() {
        if (client.isReady()) client.endConnection();
    }

    // ── JNI hooks — defined in src/iap_android.cpp ─────────────────
    private static native void nativeOnBillingReady();
    private static native void nativeOnProductFetched(
            String sku, String title, String description, String price, String currency);
    // An outcome Java decided itself (e.g. the product was never fetched).
    private static native void nativeOnPurchaseUpdate(String sku, boolean ok, String error);
    // The raw Play Billing result; native classifies it (src/iap_play_billing.h).
    private static native void nativeOnPurchaseResult(
            String sku, int responseCode, int purchaseState, String debugMessage);
    // A product the queryPurchases walk found purchased (an entitlement).
    private static native void nativeOnEntitlement(String sku);
    private static native void nativeOnRestoreFinished(boolean ok, String error);
}
