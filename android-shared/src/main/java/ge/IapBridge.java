// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Java side of ge::iap's Play Billing 8 backend (🎯T65.3, 🎯T241, 🎯T245).
//
// Glue only. The bridge's logic is PlayBillingCore (plain Java, run on a
// desktop JVM by tools/PlayBillingPropertyTest.java against a fake
// BillingClient). This class implements PlayPort over BillingClient and the
// JNI hooks in src/iap_android.cpp, and forwards activity lifecycle events.
//
// Threading: the core runs on the main looper. Public methods may be called
// from any thread (the game thread calls them through JNI); they run at once
// when already on the main thread and are posted there otherwise. Every Play
// callback is posted to the main looper, always, even when Play calls on the
// main thread: the core relies on Play's callbacks arriving in the order Play
// issued them (see PlayPort), and on none of them running inside one of its
// own calls into BillingClient.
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
import android.os.SystemClock;
import android.util.Log;

import com.android.billingclient.api.AcknowledgePurchaseParams;
import com.android.billingclient.api.BillingClient;
import com.android.billingclient.api.BillingClientStateListener;
import com.android.billingclient.api.BillingFlowParams;
import com.android.billingclient.api.BillingResult;
import com.android.billingclient.api.PendingPurchasesParams;
import com.android.billingclient.api.ProductDetails;
import com.android.billingclient.api.Purchase;
import com.android.billingclient.api.QueryProductDetailsParams;
import com.android.billingclient.api.QueryPurchasesParams;
import com.android.billingclient.api.UnfetchedProduct;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

public class IapBridge {
    private static final String TAG = "ge.iap";

    private final Application application;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final PlayBillingCore core;
    // Debuggable builds only: until this uptime, act as if Play has not loaded
    // the app (see simulateUnloadedPlay).
    private final long simulateUnloadedUntilMs;
    private final Application.ActivityLifecycleCallbacks lifecycle;

    public IapBridge(Activity activity) {
        this.application = activity.getApplication();
        this.simulateUnloadedUntilMs = simulateUnloadedPlay(activity);
        this.core = new PlayBillingCore(activity, this::newClient, new JniNative(), new UiScheduler(),
                new AndroidLog(), () -> simulateUnloadedUntilMs != 0
                        && SystemClock.uptimeMillis() < simulateUnloadedUntilMs);
        lifecycle = new Application.ActivityLifecycleCallbacks() {
            @Override public void onActivityResumed(Activity a) {
                // The same Activity class resuming is our activity coming
                // back, or its recreation after a config change. Play's own
                // proxy activity, which runs in this process during a
                // purchase, is another class and never ours, even when ours
                // has been destroyed behind it.
                Object current = core.billingState().activity();
                core.onActivityResumed(a, current != null && a.getClass() == current.getClass());
            }
            @Override public void onActivityCreated(Activity a, Bundle b) {}
            @Override public void onActivityStarted(Activity a) {}
            @Override public void onActivityPaused(Activity a) { core.onActivityPaused(a); }
            @Override public void onActivityStopped(Activity a) {}
            @Override public void onActivitySaveInstanceState(Activity a, Bundle b) {}
            @Override public void onActivityDestroyed(Activity a) {}
        };
        onUi(() -> {
            application.registerActivityLifecycleCallbacks(lifecycle);
            core.start();
        });
    }

    // ── Entry points (JNI, any thread) ─────────────────────────────────

    public void querySkus(String[] skus, boolean[] subscriptionFlags) {
        onUi(() -> core.querySkus(skus, subscriptionFlags));
    }

    public void timeBuyCheck(long op, int timeoutMs) {
        onUi(() -> core.timeBuyCheck(op, timeoutMs));
    }

    public void queryPurchases(long qid, int timeoutMs) {
        onUi(() -> core.queryPurchases(qid, timeoutMs));
    }

    public void launchPurchase(long op, String sku) {
        onUi(() -> core.launchPurchase(op, sku));
    }

    public void shutdown() {
        onUi(() -> {
            application.unregisterActivityLifecycleCallbacks(lifecycle);
            core.shutdown();
        });
    }

    private void onUi(Runnable r) {
        if (Looper.myLooper() == Looper.getMainLooper()) r.run();
        else ui.post(r);
    }

    // ── PlayPort over BillingClient ────────────────────────────────────

    // The application context: the client outlives any one activity.
    private PlayPort.Client newClient() {
        BillingClient bc = BillingClient.newBuilder(application)
                .setListener((br, purchases) -> {
                    int code = br.getResponseCode();
                    String debug = br.getDebugMessage();
                    List<PlayPort.Purchase> ps = convert(purchases);
                    ui.post(() -> core.onPurchasesUpdated(code, debug, ps));
                })
                .enablePendingPurchases(
                        PendingPurchasesParams.newBuilder()
                                .enableOneTimeProducts()
                                .build())
                .build();
        return new PlayClient(bc);
    }

    private final class PlayClient implements PlayPort.Client {
        private final BillingClient bc;
        PlayClient(BillingClient bc) { this.bc = bc; }

        @Override public int connectionState() { return bc.getConnectionState(); }
        @Override public boolean isReady() { return bc.isReady(); }

        @Override public void startConnection(PlayConnection.Link link) {
            bc.startConnection(new BillingClientStateListener() {
                @Override public void onBillingSetupFinished(BillingResult br) {
                    int code = br.getResponseCode();
                    String debug = br.getDebugMessage();
                    ui.post(() -> core.onSetupFinished(link, code, debug));
                }
                @Override public void onBillingServiceDisconnected() {
                    ui.post(() -> core.onServiceDisconnected(link));
                }
            });
        }

        @Override public void endConnection() { bc.endConnection(); }

        @Override public void queryProductDetails(String[] skus, boolean[] subscription,
                                                  PlayPort.ProductsAnswer answer) {
            List<QueryProductDetailsParams.Product> products = new ArrayList<>();
            for (int i = 0; i < skus.length; i++) {
                products.add(QueryProductDetailsParams.Product.newBuilder()
                        .setProductId(skus[i])
                        .setProductType(subscription[i] ? BillingClient.ProductType.SUBS
                                                        : BillingClient.ProductType.INAPP)
                        .build());
            }
            QueryProductDetailsParams params = QueryProductDetailsParams.newBuilder()
                    .setProductList(products)
                    .build();
            bc.queryProductDetailsAsync(params, (br, result) -> {
                int code = br.getResponseCode();
                String debug = br.getDebugMessage();
                List<PlayPort.Product> fetched = new ArrayList<>();
                List<String> unfetched = new ArrayList<>();
                if (result != null) {
                    for (ProductDetails pd : result.getProductDetailsList()) {
                        String price = "";
                        String currency = "";
                        if (pd.getOneTimePurchaseOfferDetails() != null) {
                            price    = pd.getOneTimePurchaseOfferDetails().getFormattedPrice();
                            currency = pd.getOneTimePurchaseOfferDetails().getPriceCurrencyCode();
                        }
                        fetched.add(new PlayPort.Product(pd.getProductId(), pd.getTitle(),
                                pd.getDescription(), price, currency, pd));
                    }
                    // Billing 8: products Play could not fetch come back here.
                    for (UnfetchedProduct up : result.getUnfetchedProductList()) {
                        unfetched.add(up.getProductId() + " " + unfetchedStatusName(up.getStatusCode()));
                    }
                }
                ui.post(() -> answer.answer(code, debug, fetched, unfetched));
            });
        }

        @Override public void queryPurchases(PlayPort.PurchasesAnswer answer) {
            QueryPurchasesParams params = QueryPurchasesParams.newBuilder()
                    .setProductType(BillingClient.ProductType.INAPP)
                    .build();
            bc.queryPurchasesAsync(params, (br, purchases) -> {
                int code = br.getResponseCode();
                String debug = br.getDebugMessage();
                List<PlayPort.Purchase> ps = convert(purchases);
                ui.post(() -> answer.answer(code, debug, ps));
            });
        }

        @Override public int launchBillingFlow(Object activity, Object productHandle, String[] debugOut) {
            BillingFlowParams.ProductDetailsParams pdp =
                    BillingFlowParams.ProductDetailsParams.newBuilder()
                            .setProductDetails((ProductDetails) productHandle)
                            .build();
            BillingFlowParams flow = BillingFlowParams.newBuilder()
                    .setProductDetailsParamsList(Collections.singletonList(pdp))
                    .build();
            BillingResult br = bc.launchBillingFlow((Activity) activity, flow);
            debugOut[0] = br.getDebugMessage();
            return br.getResponseCode();
        }

        @Override public void acknowledge(String token, PlayPort.AckAnswer answer) {
            AcknowledgePurchaseParams ack = AcknowledgePurchaseParams.newBuilder()
                    .setPurchaseToken(token)
                    .build();
            bc.acknowledgePurchase(ack, br -> {
                int code = br.getResponseCode();
                ui.post(() -> answer.answer(code));
            });
        }
    }

    private static List<PlayPort.Purchase> convert(List<Purchase> purchases) {
        List<PlayPort.Purchase> out = new ArrayList<>();
        if (purchases == null) return out;
        for (Purchase p : purchases) {
            out.add(new PlayPort.Purchase(new ArrayList<>(p.getProducts()), p.getPurchaseState(),
                    p.isAcknowledged(), p.getPurchaseToken()));
        }
        return out;
    }

    private final class UiScheduler implements PlayPort.Scheduler {
        @Override public long now() { return SystemClock.uptimeMillis(); }
        @Override public void postDelayed(Runnable r, long delayMs) { ui.postDelayed(r, delayMs); }
        @Override public void remove(Runnable r) { ui.removeCallbacks(r); }
    }

    private static final class AndroidLog implements PlayPort.Log {
        @Override public void i(String msg) { Log.i(TAG, msg); }
        @Override public void w(String msg) { Log.w(TAG, msg); }
        @Override public void e(String msg) { Log.e(TAG, msg); }
    }

    private static final class JniNative implements PlayPort.Native {
        @Override public void billingReady(long epoch) { nativeOnBillingReady(epoch); }
        @Override public void foreground() { nativeOnForeground(); }
        @Override public void buyDeadline(long op) { nativeOnBuyDeadline(op); }
        @Override public void productFetched(String sku, String title, String description, String price, String currency) {
            nativeOnProductFetched(sku, title, description, price, currency);
        }
        @Override public void purchaseResult(long op, String sku, int code, int purchaseState, String debug) {
            nativeOnPurchaseResult(op, sku, code, purchaseState, debug);
        }
        @Override public void purchaseFailed(long op, String sku, String error) { nativeOnPurchaseFailed(op, sku, error); }
        @Override public void queryPurchase(long qid, String sku, int purchaseState) { nativeOnQueryPurchase(qid, sku, purchaseState); }
        @Override public void queryFinished(long qid, boolean ok, String error, long sentEpoch, long catalogueEpoch) {
            nativeOnQueryFinished(qid, ok, error, sentEpoch, catalogueEpoch);
        }
        @Override public boolean ackBegin(String token) { return nativeAckBegin(token); }
        @Override public long ackResult(String token, int code) { return nativeAckResult(token, code); }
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
        return SystemClock.uptimeMillis() + ms;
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

    // ── JNI hooks — defined in src/iap_android.cpp ─────────────────────
    private static native void nativeOnBillingReady(long epoch);
    private static native void nativeOnForeground();
    private static native void nativeOnBuyDeadline(long op);
    private static native void nativeOnProductFetched(
            String sku, String title, String description, String price, String currency);
    private static native void nativeOnPurchaseResult(
            long op, String sku, int responseCode, int purchaseState, String debugMessage);
    private static native void nativeOnPurchaseFailed(long op, String sku, String error);
    private static native void nativeOnQueryPurchase(long qid, String sku, int state);
    private static native void nativeOnQueryFinished(long qid, boolean ok, String error,
                                                     long sentEpoch, long catalogueEpoch);
    private static native boolean nativeAckBegin(String token);
    private static native long nativeAckResult(String token, int responseCode);
}
