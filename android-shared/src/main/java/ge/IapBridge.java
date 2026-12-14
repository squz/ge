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
// that runs from when the query was sent to Play.
//
// When a query may be sent is PlayQueryGate's call (see its header). Right
// after a fresh install Play can connect at once yet not have loaded the app:
// product details come back PRODUCT_NOT_FOUND and queryPurchasesAsync answers
// OK with an empty list, though the account owns the product (lab ASUS, Play
// internal vc5, 2026-12-13). So a query waits briefly for the products and,
// if they do not come, is sent anyway and reported as not authoritative:
// native lets it add entitlements but not remove them (🎯T243). Product
// details retry with backoff, and their arrival reports nativeOnBillingReady
// so native reconciles with an authoritative query at once.
//
// Lifecycle: the bridge reconnects with backoff when Play disconnects, and
// reports resume (nativeOnForeground) so native reconciles. Acknowledgements
// retry with backoff until Play confirms (native AckTracker decides).
//
// In-flight state (🎯T245). What this class remembers about work in flight (the
// billing flow on screen, a product fetch, a purchases query, the activity) is
// a hint for routing Play's callbacks to native, never a gate on new work: it
// lives in PlayBillingState and PlayQueryGate, which replace stale state
// instead of refusing because of it, close it when the Play connection drops
// (Play drops callbacks then) and ignore a late callback from the old
// connection. A recreated activity (rotation, fold, dark mode, font size)
// stands in for the old one.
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
import java.util.List;
import java.util.Map;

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

    private final Application application;
    // Replaced when a connection attempt hangs: an ended BillingClient cannot
    // be started again.
    private BillingClient client;
    private final Handler ui = new Handler(Looper.getMainLooper());

    // ── UI-thread state ────────────────────────────────────────────────
    // ProductDetails per SKU, needed to launch a billing flow.
    private final Map<String, ProductDetails> productsBySku = new HashMap<>();
    // The catalogue's SKUs, re-queried on connect/resume until all are fetched.
    private String[] catalogueSkus;
    private boolean[] catalogueSubs;
    // The current activity, the billing flow on screen, whether Play has
    // loaded the app on this connection, the product fetch in flight.
    private final PlayBillingState state;
    // Purchases queries in flight or waiting to be sent (each answers native
    // exactly once). Created by the first query, which brings the timeout.
    private PlayQueryGate gate;
    private final Runnable gatePoll = this::pollGate;
    private long reconnectDelayMs = RECONNECT_FIRST_MS;
    private boolean productRetryScheduled;
    private long productRetryDelayMs = PRODUCTS_RETRY_FIRST_MS;
    private long productRetriesSinceMs;   // uptime of the first retry in this run of misses
    private boolean shutDown;
    // Debuggable builds only: until this uptime, act as if Play has not loaded
    // the app (see simulateUnloadedPlay).
    private final long simulateUnloadedUntilMs;

    private final Application.ActivityLifecycleCallbacks lifecycle;

    public IapBridge(Activity activity) {
        this.application = activity.getApplication();
        this.state = new PlayBillingState(activity);
        this.simulateUnloadedUntilMs = simulateUnloadedPlay(activity);
        this.client = buildClient();
        lifecycle = new Application.ActivityLifecycleCallbacks() {
            @Override public void onActivityResumed(Activity a) {
                if (shutDown) return;
                Activity current = (Activity) state.activity();
                // The same Activity class resuming is our activity coming
                // back, or its recreation after a config change. Play's own
                // proxy activity, which runs in this process during a
                // purchase, is another class and never ours, even when ours
                // has been destroyed behind it.
                boolean sameKind = a.getClass() == current.getClass();
                if (!state.onResumed(a, sameKind)) return;
                if (a != current) Log.i(TAG, "activity recreated; billing flows now use " + a);
                onResumed();
            }
            @Override public void onActivityCreated(Activity a, Bundle b) {}
            @Override public void onActivityStarted(Activity a) {}
            @Override public void onActivityPaused(Activity a) {
                state.onPaused(a);
            }
            @Override public void onActivityStopped(Activity a) {}
            @Override public void onActivitySaveInstanceState(Activity a, Bundle b) {}
            @Override public void onActivityDestroyed(Activity a) {}
        };
        onUi(() -> {
            application.registerActivityLifecycleCallbacks(lifecycle);
            connect();
        });
    }

    // ── Connection ─────────────────────────────────────────────────────

    // The application context: the client outlives any one activity.
    private BillingClient buildClient() {
        return BillingClient.newBuilder(application)
                .setListener(this)
                .enablePendingPurchases(
                        PendingPurchasesParams.newBuilder()
                                .enableOneTimeProducts()
                                .build())
                .build();
    }

    private void connect() {
        if (shutDown) return;
        if (client.isReady()) {
            // Whatever a stale callback told the gate, the client is connected.
            if (gate != null) applyGate(gate.setConnected(true, now()));
            return;
        }
        int what = state.beginConnect(now());
        if (what == PlayBillingState.CONNECT_NOT_NEEDED) return;
        if (what == PlayBillingState.CONNECT_RESTART) {
            Log.w(TAG, "billing connection attempt never answered; starting again on a new client");
            client.endConnection();
            client = buildClient();   // an ended client answers SERVICE_DISCONNECTED for ever
        }
        // Not ready, so no connection is live: drop what the last one left (a
        // disconnect callback may still be queued behind this call).
        onConnectionLost();
        final int generation = state.connectGeneration();
        client.startConnection(new BillingClientStateListener() {
            // Callbacks of an attempt that was restarted, or of a connection
            // that has since dropped, are stale and say nothing about the
            // client in use now.
            @Override public void onBillingSetupFinished(BillingResult br) {
                onUi(() -> {
                    if (shutDown || !state.isCurrentConnect(generation)) return;
                    onSetupFinished(br);
                });
            }
            @Override public void onBillingServiceDisconnected() {
                onUi(() -> {
                    if (shutDown || !state.isCurrentConnect(generation)) return;
                    Log.w(TAG, "billing service disconnected; reconnecting");
                    state.endConnect();
                    onConnectionLost();
                    scheduleReconnect();
                });
            }
        });
    }

    // The Play connection is gone. Play drops what was in flight, so nothing
    // waits on a callback of that connection: product details are asked for
    // again, queries sent again, acknowledgements retried, and the app's
    // products count as loaded only once the next connection says so.
    private void onConnectionLost() {
        Map<String, String> lostAcks = state.onDisconnected();
        if (gate != null) applyGate(gate.setConnected(false, now()));
        for (Map.Entry<String, String> ack : lostAcks.entrySet()) {
            Log.w(TAG, "acknowledgement of " + ack.getValue() + " lost with the connection; retrying");
            onAckResult(ack.getKey(), ack.getValue(),
                    BillingClient.BillingResponseCode.SERVICE_DISCONNECTED);
        }
    }

    private void onSetupFinished(BillingResult br) {
        state.endConnect();
        if (br.getResponseCode() != BillingClient.BillingResponseCode.OK) {
            Log.e(TAG, "billing setup failed: " + describe(br));
            if (gate != null) applyGate(gate.failUnsent("billing unavailable: " + describe(br)));
            scheduleReconnect();
            return;
        }
        Log.i(TAG, "billing connected: " + describe(br));
        reconnectDelayMs = RECONNECT_FIRST_MS;
        productRetryDelayMs = PRODUCTS_RETRY_FIRST_MS;
        // A new connection: fetch every product again, not just the missing
        // ones, because loaded-ness is learned per connection.
        refetchProducts(true);
        if (gate != null) {
            applyGate(gate.setConnected(true, now()));
            if (state.catalogueLoaded()) applyGate(gate.setCatalogueLoaded(now()));
        }
        nativeOnBillingReady();   // reconciles (coalesces with a query already waiting)
    }

    private void scheduleReconnect() {
        if (shutDown) return;
        long delay = reconnectDelayMs;
        reconnectDelayMs = Math.min(reconnectDelayMs * 2, RECONNECT_MAX_MS);
        ui.postDelayed(this::connect, delay);
    }

    private void onResumed() {
        productRetryDelayMs = PRODUCTS_RETRY_FIRST_MS;
        if (!client.isReady()) {
            reconnectDelayMs = RECONNECT_FIRST_MS;
            connect();
        } else {
            refetchProducts(false);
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
            state.setReservedCatalogue(allReserved);
            if (allReserved && gate != null) applyGate(gate.setCatalogueLoaded(now()));
            if (client.isReady()) fetchProducts(skus, subscriptionFlags);
            else Log.i(TAG, "product details query waits for the billing connection (" + skus.length + " products)");
        });
    }

    // Ask Play for the catalogue's products: those not fetched yet, or, on a
    // new connection and while the app's products are not known to be loaded,
    // all of them (PlayBillingState.productsToFetch).
    private void refetchProducts(boolean all) {
        if (catalogueSkus == null || !client.isReady()) return;
        if (state.fetchInFlight()) return;
        int[] wanted = state.productsToFetch(catalogueSkus, productsBySku.keySet(), all);
        if (wanted.length == 0) return;
        String[] skus = new String[wanted.length];
        boolean[] flags = new boolean[wanted.length];
        for (int i = 0; i < wanted.length; i++) {
            skus[i] = catalogueSkus[wanted[i]];
            flags[i] = catalogueSubs[wanted[i]];
        }
        fetchProducts(skus, flags);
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
        final int generation = state.beginFetch();
        client.queryProductDetailsAsync(params, (br, result) -> onUi(() -> {
            // An answer from a connection that has since dropped says nothing
            // about this one; a newer fetch owns the state.
            if (shutDown || !state.finishFetch(generation)) return;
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
            // Loaded means this connection returned details, not that some
            // earlier one did.
            if (!fetched.isEmpty() && state.markCatalogueLoaded()) {
                Log.i(TAG, "Play has loaded this app's products; purchases queries are authoritative");
                if (gate != null) applyGate(gate.setCatalogueLoaded(now()));
                // Reconcile now with an authoritative query (coalesces with one
                // just sent; follows one sent before the products arrived).
                if (client.isReady()) nativeOnBillingReady();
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
            if (!state.isResumed()) {
                Log.i(TAG, "product details retry deferred until resume");
                return;
            }
            if (client.isReady()) refetchProducts(false); else connect();
        }, delay);
    }

    // ── Entitlement query ──────────────────────────────────────────────

    public void timeBuyCheck(long op, int timeoutMs) {
        ui.postDelayed(() -> {
            if (!shutDown) nativeOnBuyDeadline(op);
        }, timeoutMs);
    }

    public void queryPurchases(long qid, int timeoutMs) {
        onUi(() -> {
            if (gate == null) {
                gate = new PlayQueryGate(timeoutMs);
                if (client.isReady()) gate.setConnected(true, now());
                if (state.catalogueLoaded()) gate.setCatalogueLoaded(now());
            }
            List<PlayQueryGate.Action> actions = gate.request(qid, now());
            if (!gate.isSent(qid) && gate.isOpen(qid)) {
                if (client.isReady()) {
                    Log.i(TAG, "purchases query " + qid + " waits up to " + PlayQueryGate.HOLD_MS
                            + " ms for Play to load the app's products");
                    refetchProducts(false);
                } else {
                    Log.i(TAG, "purchases query " + qid + " waits for the billing connection");
                    connect();
                }
            }
            applyGate(actions);
        });
    }

    private static long now() { return android.os.SystemClock.uptimeMillis(); }

    // Carry out what the gate decided, then wake when it next may decide.
    private void applyGate(List<PlayQueryGate.Action> actions) {
        for (PlayQueryGate.Action a : actions) {
            if (a.send) {
                if (!a.authoritative) {
                    Log.w(TAG, "purchases query " + a.qid + " sent before Play loaded the app's "
                            + "products: checking purchases without catalogue confirmation");
                }
                runQuery(a.qid, a.attempt, a.authoritative);
            } else {
                Log.w(TAG, "purchases query " + a.qid + " failed: " + a.error);
                nativeOnQueryFinished(a.qid, false, a.error, false);
            }
        }
        ui.removeCallbacks(gatePoll);
        if (gate == null || shutDown) return;
        long wake = gate.nextWake();
        if (wake >= 0) ui.postDelayed(gatePoll, Math.max(0, wake - now()));
    }

    private void pollGate() {
        if (gate != null) applyGate(gate.poll(now()));
    }

    private void runQuery(long qid, int attempt, boolean authoritative) {
        QueryPurchasesParams params = QueryPurchasesParams.newBuilder()
                .setProductType(BillingClient.ProductType.INAPP)
                .build();
        client.queryPurchasesAsync(params, (br, reported) -> onUi(() -> {
            if (shutDown) return;
            List<Purchase> purchases = reported;
            // Only the attempt that is current may answer: a callback from
            // before a disconnect or a reissue is ignored, errors included.
            if (gate == null || !gate.accepts(qid, attempt)) return;
            if (br.getResponseCode() != BillingClient.BillingResponseCode.OK) {
                finishQuery(qid, false, "queryPurchases failed: " + describe(br), authoritative);
                return;
            }
            if (simulatingUnloadedPlay()) {
                Log.w(TAG, "SIMULATED: Play has not loaded this app; purchases query " + qid
                        + " answers OK with no purchases (Play said " + purchases.size() + ")");
                purchases = Collections.emptyList();
            }
            Log.i(TAG, "purchases query " + qid + ": " + describe(br) + ", "
                    + purchases.size() + " purchase(s)"
                    + (authoritative ? "" : " (not authoritative: products not loaded)"));
            for (Purchase p : purchases) {
                Log.i(TAG, "purchases query " + qid + " found " + p.getProducts()
                        + " " + purchaseStateName(p.getPurchaseState())
                        + (p.isAcknowledged() ? " acknowledged" : " unacknowledged"));
                // A PENDING purchase is not an entitlement yet; it arrives
                // through onPurchasesUpdated or a later query when it clears.
                for (String sku : p.getProducts()) nativeOnQueryPurchase(qid, sku, p.getPurchaseState());
                offerAck(p);
            }
            finishQuery(qid, true, "", authoritative);
        }));
    }

    // Each query answers native exactly once, whichever comes first.
    private void finishQuery(long qid, boolean ok, String error, boolean authoritative) {
        if (gate == null || !gate.finished(qid)) return;
        nativeOnQueryFinished(qid, ok, error, authoritative);
        applyGate(java.util.Collections.emptyList());   // re-arm for any other open query
    }

    // ── Purchase ───────────────────────────────────────────────────────

    public void launchPurchase(long op, String sku) {
        onUi(() -> {
            if (!state.isResumed() || shutDown) {
                nativeOnPurchaseFailed(op, sku, "ownershipUnconfirmed");
                return;
            }
            ProductDetails pd = productsBySku.get(sku);
            if (pd == null) {
                nativeOnPurchaseFailed(op, sku, client.isReady()
                        ? "product not yet fetched from store"
                        : "store not connected");
                if (client.isReady()) refetchProducts(false); else connect();
                return;
            }
            // Native admits one buy at a time (EntitlementLedger::beginBuy), so
            // a launch that reaches here means any flow still recorded has been
            // settled there: its callback was lost, or it ended unheard. It
            // must not turn away this buy, so it is replaced.
            PlayBillingState.Flow replaced = state.beginFlow(op, sku);
            if (replaced != null) {
                Log.w(TAG, "launch for " + sku + " replaces flow " + replaced.op + " for "
                        + replaced.sku + ", which never ended");
            }
            BillingFlowParams.ProductDetailsParams pdp =
                    BillingFlowParams.ProductDetailsParams.newBuilder()
                            .setProductDetails(pd)
                            .build();
            BillingFlowParams flow = BillingFlowParams.newBuilder()
                    .setProductDetailsParamsList(Collections.singletonList(pdp))
                    .build();
            BillingResult br = client.launchBillingFlow((Activity) state.activity(), flow);
            Log.i(TAG, "launch purchase for " + sku + ": " + describe(br));
            if (br.getResponseCode() != BillingClient.BillingResponseCode.OK) {
                state.abandonFlow(op);
                nativeOnPurchaseResult(op, sku, br.getResponseCode(),
                        Purchase.PurchaseState.UNSPECIFIED_STATE, br.getDebugMessage());
            }
        });
    }

    @Override
    public void onPurchasesUpdated(BillingResult br, List<Purchase> purchases) {
        onUi(() -> {
            if (shutDown) return;
            Log.i(TAG, "purchase update: " + describe(br));
            int code = br.getResponseCode();
            if (code != BillingClient.BillingResponseCode.OK
                    || purchases == null || purchases.isEmpty()) {
                // USER_CANCELED, ITEM_ALREADY_OWNED and every other non-success
                // end the open flow; native decides what the buy hears.
                PlayBillingState.Flow open = state.takeFlow();
                if (open == null) {
                    Log.w(TAG, "purchase update with no flow open: " + describe(br));
                    return;
                }
                long op = open.op;
                String sku = open.sku;
                Log.i(TAG, "purchase flow for " + sku + " ended: " + describe(br));
                nativeOnPurchaseResult(op, sku, code,
                        Purchase.PurchaseState.UNSPECIFIED_STATE, br.getDebugMessage());
                return;
            }
            for (Purchase p : purchases) {
                // Play enforces the signature before delivering a Purchase.
                for (String sku : p.getProducts()) {
                    long op = state.takeOpFor(sku);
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
        final int generation = state.beginAck(token, what);
        client.acknowledgePurchase(ack, br -> onUi(() -> {
            // An answer from a connection that has since dropped was already
            // retried when it dropped.
            if (state.finishAck(token, generation)) onAckResult(token, what, br.getResponseCode());
        }));
    }

    private void onAckResult(String token, String what, int code) {
        if (shutDown) return;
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
            application.unregisterActivityLifecycleCallbacks(lifecycle);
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
    private static native void nativeOnBuyDeadline(long op);
    private static native void nativeOnProductFetched(
            String sku, String title, String description, String price, String currency);
    private static native void nativeOnPurchaseResult(
            long op, String sku, int responseCode, int purchaseState, String debugMessage);
    private static native void nativeOnPurchaseFailed(long op, String sku, String error);
    private static native void nativeOnQueryPurchase(long qid, String sku, int state);
    private static native void nativeOnQueryFinished(long qid, boolean ok, String error,
                                                     boolean authoritative);
    private static native boolean nativeAckBegin(String token);
    private static native long nativeAckResult(String token, int responseCode);
}
