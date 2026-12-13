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
// answers exactly once with qid: with the result, a failure, or a timeout
// after ms. A query asked for before the store is ready is held (one slot:
// native never has two outstanding) and runs when it is, inside the same
// timeout.
//
// "Ready" means connected AND Play has returned product details for this
// app's catalogue. Right after a fresh install Play can connect at once yet
// not have loaded the app: product details come back PRODUCT_NOT_FOUND and
// queryPurchasesAsync answers OK with an empty list, though the account owns
// the product (lab ASUS, Play internal vc5, 2026-12-13). That empty answer is
// not "not owned", it is "not known yet", and native would replace the
// owned set with it. So no purchases query runs until the catalogue has been
// fetched; product details are retried with backoff until they arrive, and
// arriving reports nativeOnBillingReady so native reconciles at once.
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
import android.content.pm.ApplicationInfo;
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
    // Product details retry: quickly at first, since a buyer is looking at
    // padlocks until Play loads the app, then slowly in case a product is
    // missing for good (not configured in Play Console).
    private static final long PRODUCTS_RETRY_FIRST_MS = 1_000;
    private static final long PRODUCTS_RETRY_FAST_MAX_MS = 4_000;
    private static final long PRODUCTS_RETRY_FAST_WINDOW_MS = 120_000;
    private static final long PRODUCTS_RETRY_SLOW_MS = 60_000;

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
    // A query asked for before the store was ready; runs when it is.
    private long heldQuery;
    private boolean connecting;
    private long reconnectDelayMs = RECONNECT_FIRST_MS;
    // Play has returned details for at least one catalogue product, so it has
    // this app's data loaded and a purchases query answers for real.
    private boolean catalogueLoaded;
    private boolean productFetchInFlight;
    private boolean productRetryScheduled;
    private long productRetryDelayMs = PRODUCTS_RETRY_FIRST_MS;
    private long productRetriesSinceMs;   // uptime of the first retry in this run of misses
    private boolean resumed = true;
    private boolean shutDown;
    // Debuggable builds only: until this uptime, act as if Play has not loaded
    // the app (see simulateUnloadedPlay).
    private final long simulateUnloadedUntilMs;

    private final Application.ActivityLifecycleCallbacks lifecycle;

    public IapBridge(Activity activity) {
        this.activity = activity;
        this.simulateUnloadedUntilMs = simulateUnloadedPlay(activity);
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
            @Override public void onActivityPaused(Activity a) {
                if (a == IapBridge.this.activity) resumed = false;
            }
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
            Log.e(TAG, "billing setup failed: " + describe(br));
            // A held query fails now rather than at its timeout, so a restore
            // tapped while Play is unavailable answers promptly.
            if (heldQuery != 0) {
                long qid = heldQuery;
                heldQuery = 0;
                finishQuery(qid, false, "billing unavailable: " + describe(br));
            }
            scheduleReconnect();
            return;
        }
        Log.i(TAG, "billing connected: " + describe(br));
        reconnectDelayMs = RECONNECT_FIRST_MS;
        refetchMissingProducts();
        if (storeReady()) {
            runHeldQuery();
            nativeOnBillingReady();   // reconciles (coalesces with the held query)
        } else if (heldQuery != 0) {
            Log.i(TAG, "purchases query " + heldQuery + " waits for Play to load the app's products");
        }
    }

    // A purchases query answers for real only when this is true.
    private boolean storeReady() {
        return client.isReady() && catalogueLoaded;
    }

    private void runHeldQuery() {
        if (heldQuery == 0) return;
        long qid = heldQuery;
        heldQuery = 0;
        runQuery(qid);
    }

    private void scheduleReconnect() {
        if (shutDown) return;
        long delay = reconnectDelayMs;
        reconnectDelayMs = Math.min(reconnectDelayMs * 2, RECONNECT_MAX_MS);
        ui.postDelayed(this::connect, delay);
    }

    private void onResumed() {
        resumed = true;
        productRetryDelayMs = PRODUCTS_RETRY_FIRST_MS;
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
            // Play returns no details for the reserved android.test.* SKUs
            // (GE_IAP_MODE=local), so their absence says nothing about Play.
            boolean allReserved = skus.length > 0;
            for (String s : skus) allReserved &= s.startsWith("android.test.");
            if (allReserved) catalogueLoaded = true;
            if (client.isReady()) fetchProducts(skus, subscriptionFlags);
            else Log.i(TAG, "product details query waits for the billing connection (" + skus.length + " products)");
        });
    }

    private void refetchMissingProducts() {
        if (catalogueSkus == null || productFetchInFlight) return;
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
        productFetchInFlight = true;
        client.queryProductDetailsAsync(params, (br, result) -> onUi(() -> {
            productFetchInFlight = false;
            if (br.getResponseCode() != BillingClient.BillingResponseCode.OK) {
                Log.w(TAG, "product details query failed: " + describe(br) + "; retrying");
                scheduleProductRetry();
                return;
            }
            // Billing 8: products Play could not fetch (unknown SKU, no
            // offer for this user, or Play has not loaded a just-installed
            // app yet) come back in getUnfetchedProductList().
            List<UnfetchedProduct> unfetched = result.getUnfetchedProductList();
            List<ProductDetails> fetched = result.getProductDetailsList();
            if (simulatingUnloadedPlay()) {
                Log.w(TAG, "SIMULATED: Play has not loaded this app; " + fetched.size()
                        + " product(s) reported PRODUCT_NOT_FOUND");
                for (ProductDetails pd : fetched) {
                    Log.w(TAG, "product not fetched: " + pd.getProductId() + " PRODUCT_NOT_FOUND (simulated)");
                }
                fetched = Collections.emptyList();
            }
            Log.i(TAG, "product details query: " + describe(br) + ", "
                    + fetched.size() + " fetched, "
                    + (skus.length - fetched.size()) + " not fetched");
            for (UnfetchedProduct up : unfetched) {
                Log.w(TAG, "product not fetched: " + up.getProductId() + " "
                        + unfetchedStatusName(up.getStatusCode()));
            }
            for (ProductDetails pd : fetched) {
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
            if (fetched.size() < skus.length) scheduleProductRetry();
            else productRetryDelayMs = PRODUCTS_RETRY_FIRST_MS;
            if (!catalogueLoaded && !productsBySku.isEmpty()) {
                catalogueLoaded = true;
                Log.i(TAG, "Play has loaded this app's products; purchases queries may run");
                if (client.isReady()) {
                    runHeldQuery();
                    nativeOnBillingReady();   // reconcile now (coalesces with the held query)
                }
            }
        }));
    }

    // Product details missing: ask again with backoff while the app is in the
    // foreground (resume and reconnect also ask again).
    private void scheduleProductRetry() {
        if (shutDown || productRetryScheduled) return;
        long now = android.os.SystemClock.uptimeMillis();
        if (productRetryDelayMs == PRODUCTS_RETRY_FIRST_MS) productRetriesSinceMs = now;
        long delay = productRetryDelayMs;
        productRetryDelayMs = now - productRetriesSinceMs < PRODUCTS_RETRY_FAST_WINDOW_MS
                ? Math.min(productRetryDelayMs * 3 / 2, PRODUCTS_RETRY_FAST_MAX_MS)
                : PRODUCTS_RETRY_SLOW_MS;
        productRetryScheduled = true;
        ui.postDelayed(() -> {
            productRetryScheduled = false;
            if (shutDown) return;
            if (!resumed) {
                Log.i(TAG, "product details retry deferred until resume");
                return;
            }
            if (client.isReady()) refetchMissingProducts(); else connect();
        }, delay);
    }

    // ── Entitlement query ──────────────────────────────────────────────

    public void queryPurchases(long qid, int timeoutMs) {
        onUi(() -> {
            openQueries.add(qid);
            ui.postDelayed(() -> finishQuery(qid, false, client.isReady()
                    ? (catalogueLoaded ? "timed out waiting for Play"
                                       : "timed out waiting for Play to load this app's products")
                    : "timed out waiting for the billing connection"), timeoutMs);
            if (storeReady()) {
                runQuery(qid);
            } else {
                if (heldQuery != 0 && heldQuery != qid) {
                    // Native starts a query only when the previous one has
                    // answered, so a held one here was already retired.
                    openQueries.remove(heldQuery);
                }
                heldQuery = qid;
                if (client.isReady()) {
                    Log.i(TAG, "purchases query " + qid + " waits for Play to load the app's products");
                    refetchMissingProducts();
                } else {
                    Log.i(TAG, "purchases query " + qid + " waits for the billing connection");
                    connect();
                }
            }
        });
    }

    private void runQuery(long qid) {
        QueryPurchasesParams params = QueryPurchasesParams.newBuilder()
                .setProductType(BillingClient.ProductType.INAPP)
                .build();
        client.queryPurchasesAsync(params, (br, reported) -> onUi(() -> {
            List<Purchase> purchases = reported;
            if (!openQueries.contains(qid)) return;   // timed out: the answer is stale
            if (br.getResponseCode() != BillingClient.BillingResponseCode.OK) {
                finishQuery(qid, false, "queryPurchases failed: " + describe(br));
                return;
            }
            if (simulatingUnloadedPlay()) {
                Log.w(TAG, "SIMULATED: Play has not loaded this app; purchases query " + qid
                        + " answers OK with no purchases (Play said " + purchases.size() + ")");
                purchases = Collections.emptyList();
            }
            Log.i(TAG, "purchases query " + qid + ": " + describe(br) + ", "
                    + purchases.size() + " purchase(s)");
            for (Purchase p : purchases) {
                Log.i(TAG, "purchases query " + qid + " found " + p.getProducts()
                        + " " + purchaseStateName(p.getPurchaseState())
                        + (p.isAcknowledged() ? " acknowledged" : " unacknowledged"));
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
                    Log.w(TAG, "purchase update with no flow open: " + describe(br));
                    return;
                }
                long op = inFlightOp;
                String sku = inFlightSku;
                inFlightOp = 0;
                inFlightSku = null;
                Log.i(TAG, "purchase flow for " + sku + " ended: " + describe(br));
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

    // ── Fault injection (debuggable builds only) ───────────────────────
    // `adb shell setprop debug.ge.iap.unloaded_ms 20000` makes the next launch
    // see what Play returned on the lab ASUS on 2026-12-13 for the first 20 s:
    // every product PRODUCT_NOT_FOUND and purchases queries OK with no
    // purchases. It is how the fresh-install fix is checked on a device, since
    // that Play state cannot be produced on demand. Release builds ignore it.

    private static long simulateUnloadedPlay(Activity activity) {
        if ((activity.getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) == 0) return 0;
        long ms = 0;
        try {
            Class<?> sp = Class.forName("android.os.SystemProperties");
            ms = (Long) sp.getMethod("getLong", String.class, long.class)
                    .invoke(null, "debug.ge.iap.unloaded_ms", 0L);
        } catch (Exception e) {
            return 0;
        }
        if (ms <= 0) return 0;
        Log.w(TAG, "SIMULATED: acting as if Play has not loaded this app for " + ms + " ms");
        return android.os.SystemClock.uptimeMillis() + ms;
    }

    private boolean simulatingUnloadedPlay() {
        return simulateUnloadedUntilMs != 0 && android.os.SystemClock.uptimeMillis() < simulateUnloadedUntilMs;
    }

    // ── Names for logs ─────────────────────────────────────────────────

    static String describe(BillingResult br) {
        String msg = br.getDebugMessage();
        return responseCodeName(br.getResponseCode())
                + (msg == null || msg.isEmpty() ? "" : " (" + msg + ")");
    }

    static String responseCodeName(int code) {
        switch (code) {
            case BillingClient.BillingResponseCode.OK:                  return "OK";
            case BillingClient.BillingResponseCode.USER_CANCELED:       return "USER_CANCELED";
            case BillingClient.BillingResponseCode.SERVICE_UNAVAILABLE: return "SERVICE_UNAVAILABLE";
            case BillingClient.BillingResponseCode.BILLING_UNAVAILABLE: return "BILLING_UNAVAILABLE";
            case BillingClient.BillingResponseCode.ITEM_UNAVAILABLE:    return "ITEM_UNAVAILABLE";
            case BillingClient.BillingResponseCode.DEVELOPER_ERROR:     return "DEVELOPER_ERROR";
            case BillingClient.BillingResponseCode.ERROR:               return "ERROR";
            case BillingClient.BillingResponseCode.ITEM_ALREADY_OWNED:  return "ITEM_ALREADY_OWNED";
            case BillingClient.BillingResponseCode.ITEM_NOT_OWNED:      return "ITEM_NOT_OWNED";
            case BillingClient.BillingResponseCode.NETWORK_ERROR:       return "NETWORK_ERROR";
            case BillingClient.BillingResponseCode.SERVICE_DISCONNECTED: return "SERVICE_DISCONNECTED";
            case BillingClient.BillingResponseCode.FEATURE_NOT_SUPPORTED: return "FEATURE_NOT_SUPPORTED";
            default: return "code " + code;
        }
    }

    static String unfetchedStatusName(int status) {
        switch (status) {
            case UnfetchedProduct.StatusCode.UNKNOWN:                   return "UNKNOWN";
            case UnfetchedProduct.StatusCode.INVALID_PRODUCT_ID_FORMAT: return "INVALID_PRODUCT_ID_FORMAT";
            case UnfetchedProduct.StatusCode.PRODUCT_NOT_FOUND:         return "PRODUCT_NOT_FOUND";
            case UnfetchedProduct.StatusCode.NO_ELIGIBLE_OFFER:         return "NO_ELIGIBLE_OFFER";
            default: return "status " + status;
        }
    }

    static String purchaseStateName(int state) {
        switch (state) {
            case Purchase.PurchaseState.PURCHASED: return "PURCHASED";
            case Purchase.PurchaseState.PENDING:   return "PENDING";
            default: return "UNSPECIFIED_STATE";
        }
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
