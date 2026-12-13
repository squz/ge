// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Java side of ge::iap's Play Billing 8 backend (🎯T65.3, 🎯T241).
//
// The native side (src/iap_android.cpp) owns purchase state: an entitlement
// ledger that is persisted, reconciled and keyed by request ids. This class
// is the hands: it talks to BillingClient and reports what Play says.
//
// Threading: every BillingClient call and every touch of this class's state
// happens on the UI thread. Public methods may be called from any thread
// (the game thread calls them through JNI) and post themselves to the UI
// thread; Play's callbacks are re-posted there too. Nothing here blocks the
// caller, and every failure goes back to native with the request's id.
//
// Requests carry ids. launchPurchase(op, sku) answers with op; a purchase Play
// reports with no flow of ours open (a pending purchase that completed, one
// made while the app was away) answers with op 0. queryPurchases(qid, ms)
// answers exactly once with qid: with the result, a failure, or "timeout"
// after ms. A query asked for while disconnected is held (one slot: native
// never has two outstanding) and runs when the connection comes up, inside
// the same timeout.
//
// Lifecycle: the bridge reconnects with backoff when Play disconnects, and
// reports resume (nativeOnForeground) so native reconciles. Acknowledgements
// retry with backoff until Play confirms (native AckTracker decides).
//
// Gradle dependency required in the consuming app:
//   implementation 'com.android.billingclient:billing:8.x.x'

package ge;

import android.app.Activity;
import android.app.Application;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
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
import java.util.Collections;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

public class IapBridge implements PurchasesUpdatedListener {
    private static final String TAG = "ge.iap";
    private static final long RECONNECT_FIRST_MS = 1_000;
    private static final long RECONNECT_MAX_MS   = 60_000;

    private final Activity activity;
    private final BillingClient client;
    private final Handler ui = new Handler(Looper.getMainLooper());

    // ── UI-thread state ────────────────────────────────────────────────
    // ProductDetails per SKU, needed to launch a billing flow.
    private final Map<String, ProductDetails> productsBySku = new HashMap<>();
    // The catalogue's SKUs, re-queried on connect/resume until all are fetched.
    private String[] catalogueSkus;
    private boolean[] catalogueSubs;
    // The billing flow now on screen. Play reports a cancelled or failed flow
    // without naming the product, so this is how the answer finds its op.
    private long inFlightOp;
    private String inFlightSku;
    // Queries that have not answered yet (each answers exactly once).
    private final Set<Long> openQueries = new HashSet<>();
    // A query asked for while disconnected; runs when the connection is up.
    private long heldQuery;
    private boolean connecting;
    private long reconnectDelayMs = RECONNECT_FIRST_MS;
    private boolean shutDown;

    private final Application.ActivityLifecycleCallbacks lifecycle;

    public IapBridge(Activity activity) {
        this.activity = activity;
        this.client = BillingClient.newBuilder(activity)
                .setListener(this)
                .enablePendingPurchases(
                        PendingPurchasesParams.newBuilder()
                                .enableOneTimeProducts()
                                .build())
                .build();
        lifecycle = new Application.ActivityLifecycleCallbacks() {
            @Override public void onActivityResumed(Activity a) {
                if (a != IapBridge.this.activity || shutDown) return;
                onResumed();
            }
            @Override public void onActivityCreated(Activity a, Bundle b) {}
            @Override public void onActivityStarted(Activity a) {}
            @Override public void onActivityPaused(Activity a) {}
            @Override public void onActivityStopped(Activity a) {}
            @Override public void onActivitySaveInstanceState(Activity a, Bundle b) {}
            @Override public void onActivityDestroyed(Activity a) {}
        };
        onUi(() -> {
            activity.getApplication().registerActivityLifecycleCallbacks(lifecycle);
            connect();
        });
    }

    // ── Connection ─────────────────────────────────────────────────────

    private void connect() {
        if (shutDown || connecting || client.isReady()) return;
        connecting = true;
        client.startConnection(new BillingClientStateListener() {
            @Override public void onBillingSetupFinished(BillingResult br) {
                onUi(() -> onSetupFinished(br));
            }
            @Override public void onBillingServiceDisconnected() {
                onUi(() -> {
                    connecting = false;
                    Log.w(TAG, "billing service disconnected; reconnecting");
                    scheduleReconnect();
                });
            }
        });
    }

    private void onSetupFinished(BillingResult br) {
        connecting = false;
        if (br.getResponseCode() != BillingClient.BillingResponseCode.OK) {
            Log.e(TAG, "billing setup failed (" + br.getResponseCode() + "): " + br.getDebugMessage());
            // A held query fails now rather than at its timeout, so a restore
            // tapped while Play is unavailable answers promptly.
            if (heldQuery != 0) {
                long qid = heldQuery;
                heldQuery = 0;
                finishQuery(qid, false, "billing unavailable (" + br.getResponseCode() + "): "
                        + br.getDebugMessage());
            }
            scheduleReconnect();
            return;
        }
        Log.i(TAG, "billing connected");
        reconnectDelayMs = RECONNECT_FIRST_MS;
        refetchMissingProducts();
        if (heldQuery != 0) {
            long qid = heldQuery;
            heldQuery = 0;
            runQuery(qid);
        }
        nativeOnBillingReady();   // reconciles (coalesces with the held query)
    }

    private void scheduleReconnect() {
        if (shutDown) return;
        long delay = reconnectDelayMs;
        reconnectDelayMs = Math.min(reconnectDelayMs * 2, RECONNECT_MAX_MS);
        ui.postDelayed(this::connect, delay);
    }

    private void onResumed() {
        if (!client.isReady()) {
            reconnectDelayMs = RECONNECT_FIRST_MS;
            connect();
        } else {
            refetchMissingProducts();
        }
        nativeOnForeground();
    }

    // ── Products ───────────────────────────────────────────────────────

    public void querySkus(String[] skus, boolean[] subscriptionFlags) {
        onUi(() -> {
            catalogueSkus = skus;
            catalogueSubs = subscriptionFlags;
            if (client.isReady()) fetchProducts(skus, subscriptionFlags);
            else Log.i(TAG, "product query waits for the billing connection (" + skus.length + " products)");
        });
    }

    private void refetchMissingProducts() {
        if (catalogueSkus == null) return;
        List<String> missing = new ArrayList<>();
        List<Boolean> subs = new ArrayList<>();
        for (int i = 0; i < catalogueSkus.length; i++) {
            if (!productsBySku.containsKey(catalogueSkus[i])) {
                missing.add(catalogueSkus[i]);
                subs.add(catalogueSubs[i]);
            }
        }
        if (missing.isEmpty()) return;
        boolean[] flags = new boolean[subs.size()];
        for (int i = 0; i < flags.length; i++) flags[i] = subs.get(i);
        fetchProducts(missing.toArray(new String[0]), flags);
    }

    private void fetchProducts(String[] skus, boolean[] subscriptionFlags) {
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
        client.queryProductDetailsAsync(params, (br, result) -> onUi(() -> {
            if (br.getResponseCode() != BillingClient.BillingResponseCode.OK) {
                Log.w(TAG, "queryProductDetailsAsync failed (" + br.getResponseCode() + "): "
                        + br.getDebugMessage() + "; retried on reconnect or resume");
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
                nativeOnProductFetched(pd.getProductId(), pd.getTitle(), pd.getDescription(),
                        price, currency);
            }
        }));
    }

    // ── Entitlement query ──────────────────────────────────────────────

    public void queryPurchases(long qid, int timeoutMs) {
        onUi(() -> {
            openQueries.add(qid);
            ui.postDelayed(() -> finishQuery(qid, false, "timeout"), timeoutMs);
            if (client.isReady()) {
                runQuery(qid);
            } else {
                if (heldQuery != 0 && heldQuery != qid) {
                    // Native starts a query only when the previous one has
                    // answered, so a held one here was already retired.
                    openQueries.remove(heldQuery);
                }
                heldQuery = qid;
                Log.i(TAG, "purchases query " + qid + " waits for the billing connection");
                connect();
            }
        });
    }

    private void runQuery(long qid) {
        QueryPurchasesParams params = QueryPurchasesParams.newBuilder()
                .setProductType(BillingClient.ProductType.INAPP)
                .build();
        client.queryPurchasesAsync(params, (br, purchases) -> onUi(() -> {
            if (!openQueries.contains(qid)) return;   // timed out: the answer is stale
            if (br.getResponseCode() != BillingClient.BillingResponseCode.OK) {
                finishQuery(qid, false, "queryPurchases failed (" + br.getResponseCode() + "): "
                        + br.getDebugMessage());
                return;
            }
            for (Purchase p : purchases) {
                // A PENDING purchase is not an entitlement yet; it arrives
                // through onPurchasesUpdated or a later query when it clears.
                if (p.getPurchaseState() != Purchase.PurchaseState.PURCHASED) continue;
                for (String sku : p.getProducts()) nativeOnQueryEntitlement(qid, sku);
                offerAck(p);
            }
            finishQuery(qid, true, "");
        }));
    }

    // Each query answers native exactly once, whichever comes first.
    private void finishQuery(long qid, boolean ok, String error) {
        if (!openQueries.remove(qid)) return;
        if (heldQuery == qid) heldQuery = 0;
        nativeOnQueryFinished(qid, ok, error);
    }

    // ── Purchase ───────────────────────────────────────────────────────

    public void launchPurchase(long op, String sku) {
        onUi(() -> {
            ProductDetails pd = productsBySku.get(sku);
            if (pd == null) {
                nativeOnPurchaseFailed(op, sku, client.isReady()
                        ? "product not yet fetched from store"
                        : "store not connected");
                if (client.isReady()) refetchMissingProducts(); else connect();
                return;
            }
            if (inFlightSku != null) {
                nativeOnPurchaseFailed(op, sku, "purchaseInProgress");
                return;
            }
            BillingFlowParams.ProductDetailsParams pdp =
                    BillingFlowParams.ProductDetailsParams.newBuilder()
                            .setProductDetails(pd)
                            .build();
            BillingFlowParams flow = BillingFlowParams.newBuilder()
                    .setProductDetailsParamsList(Collections.singletonList(pdp))
                    .build();
            inFlightOp = op;
            inFlightSku = sku;
            BillingResult br = client.launchBillingFlow(activity, flow);
            if (br.getResponseCode() != BillingClient.BillingResponseCode.OK) {
                inFlightOp = 0;
                inFlightSku = null;
                nativeOnPurchaseResult(op, sku, br.getResponseCode(),
                        Purchase.PurchaseState.UNSPECIFIED_STATE, br.getDebugMessage());
            }
        });
    }

    @Override
    public void onPurchasesUpdated(BillingResult br, List<Purchase> purchases) {
        onUi(() -> {
            int code = br.getResponseCode();
            if (code != BillingClient.BillingResponseCode.OK
                    || purchases == null || purchases.isEmpty()) {
                // USER_CANCELED, ITEM_ALREADY_OWNED and every other non-success
                // end the open flow; native decides what the buy hears.
                if (inFlightSku == null) {
                    Log.w(TAG, "purchase update " + code + " with no flow open: " + br.getDebugMessage());
                    return;
                }
                long op = inFlightOp;
                String sku = inFlightSku;
                inFlightOp = 0;
                inFlightSku = null;
                nativeOnPurchaseResult(op, sku, code,
                        Purchase.PurchaseState.UNSPECIFIED_STATE, br.getDebugMessage());
                return;
            }
            for (Purchase p : purchases) {
                // Play enforces the signature before delivering a Purchase.
                for (String sku : p.getProducts()) {
                    long op = 0;
                    if (sku.equals(inFlightSku)) {
                        op = inFlightOp;
                        inFlightOp = 0;
                        inFlightSku = null;
                    }
                    nativeOnPurchaseResult(op, sku, BillingClient.BillingResponseCode.OK,
                            p.getPurchaseState(), "");
                }
                offerAck(p);
            }
        });
    }

    // ── Acknowledgement ────────────────────────────────────────────────
    // Play refunds a purchase not acknowledged within three days. Native's
    // AckTracker dedups and decides the retry delay; a reconcile offers any
    // still-unacknowledged purchase again.

    private void offerAck(Purchase p) {
        if (p.getPurchaseState() != Purchase.PurchaseState.PURCHASED || p.isAcknowledged()) return;
        String token = p.getPurchaseToken();
        if (nativeAckBegin(token)) acknowledge(token, p.getProducts().toString());
    }

    private void acknowledge(String token, String what) {
        if (shutDown) return;
        if (!client.isReady()) {
            onAckResult(token, what, BillingClient.BillingResponseCode.SERVICE_DISCONNECTED);
            connect();
            return;
        }
        AcknowledgePurchaseParams ack = AcknowledgePurchaseParams.newBuilder()
                .setPurchaseToken(token)
                .build();
        client.acknowledgePurchase(ack, br -> onUi(() -> onAckResult(token, what, br.getResponseCode())));
    }

    private void onAckResult(String token, String what, int code) {
        long delay = nativeAckResult(token, code);
        if (delay >= 0) {
            ui.postDelayed(() -> acknowledge(token, what), delay);
        } else if (code == BillingClient.BillingResponseCode.OK) {
            Log.i(TAG, "acknowledged " + what);
        }
    }

    // ── Teardown ───────────────────────────────────────────────────────

    public void shutdown() {
        onUi(() -> {
            shutDown = true;
            ui.removeCallbacksAndMessages(null);
            activity.getApplication().unregisterActivityLifecycleCallbacks(lifecycle);
            if (client.isReady()) client.endConnection();
        });
    }

    private void onUi(Runnable r) {
        if (Looper.myLooper() == Looper.getMainLooper()) r.run();
        else ui.post(r);
    }

    // ── JNI hooks — defined in src/iap_android.cpp ─────────────────────
    private static native void nativeOnBillingReady();
    private static native void nativeOnForeground();
    private static native void nativeOnProductFetched(
            String sku, String title, String description, String price, String currency);
    private static native void nativeOnPurchaseResult(
            long op, String sku, int responseCode, int purchaseState, String debugMessage);
    private static native void nativeOnPurchaseFailed(long op, String sku, String error);
    private static native void nativeOnQueryEntitlement(long qid, String sku);
    private static native void nativeOnQueryFinished(long qid, boolean ok, String error);
    private static native boolean nativeAckBegin(String token);
    private static native long nativeAckResult(String token, int responseCode);
}
