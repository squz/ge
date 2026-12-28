// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// What PlayBillingCore needs from Play Billing and from native, as plain Java
// interfaces (🎯T245). IapBridge implements them over BillingClient and JNI;
// tools/PlayBillingSim.java implements them over a fake BillingClient that
// reproduces Play Billing 8's connection lifecycle, so the bridge's logic runs
// on a desktop JVM under random interleavings.
//
// Every callback an implementation delivers to the core must arrive on the
// core's thread, in the order the implementation received it (IapBridge posts
// each to the main looper, which is FIFO). The core relies on that order: a
// Play service restart posts the listener's disconnect before anything the
// restarted service answers, so a request answered by the new service is seen
// after the connection it was sent on has ended.

package ge;

import java.util.List;

final class PlayPort {
    private PlayPort() {}

    // BillingClient.BillingResponseCode values (public, stable constants; the
    // same numbers native's iap_play_billing.h uses).
    static final int SERVICE_TIMEOUT      = -3;
    static final int SERVICE_DISCONNECTED = -1;
    static final int OK                   = 0;
    static final int USER_CANCELED        = 1;
    static final int SERVICE_UNAVAILABLE  = 2;
    static final int BILLING_UNAVAILABLE  = 3;
    static final int ITEM_UNAVAILABLE    = 4;
    static final int DEVELOPER_ERROR      = 5;
    static final int ERROR                = 6;
    static final int ITEM_ALREADY_OWNED   = 7;
    static final int ITEM_NOT_OWNED       = 8;
    static final int NETWORK_ERROR        = 12;

    // Query failures use the same public codes as native checkout.
    static String errorCode(int code) {
        switch (code) {
            case USER_CANCELED: return "userCancelled";
            case SERVICE_TIMEOUT:
            case SERVICE_DISCONNECTED:
            case SERVICE_UNAVAILABLE:
            case NETWORK_ERROR: return "serviceUnavailable";
            case BILLING_UNAVAILABLE: return "billingUnavailable";
            case ITEM_UNAVAILABLE: return "itemUnavailable";
            case DEVELOPER_ERROR: return "developerError";
            default: return "billingError";
        }
    }

    static String codeName(int code) {
        switch (code) {
            case SERVICE_TIMEOUT:      return "SERVICE_TIMEOUT";
            case -2:                   return "FEATURE_NOT_SUPPORTED";
            case SERVICE_DISCONNECTED: return "SERVICE_DISCONNECTED";
            case OK:                   return "OK";
            case USER_CANCELED:        return "USER_CANCELED";
            case SERVICE_UNAVAILABLE:  return "SERVICE_UNAVAILABLE";
            case BILLING_UNAVAILABLE:  return "BILLING_UNAVAILABLE";
            case ITEM_UNAVAILABLE:                    return "ITEM_UNAVAILABLE";
            case DEVELOPER_ERROR:      return "DEVELOPER_ERROR";
            case ERROR:                return "ERROR";
            case ITEM_ALREADY_OWNED:   return "ITEM_ALREADY_OWNED";
            case ITEM_NOT_OWNED:       return "ITEM_NOT_OWNED";
            case NETWORK_ERROR:        return "NETWORK_ERROR";
            default:                   return "code " + code;
        }
    }

    // BillingClient.ConnectionState values.
    static final int STATE_DISCONNECTED = 0;
    static final int STATE_CONNECTING   = 1;
    static final int STATE_CONNECTED    = 2;
    static final int STATE_CLOSED       = 3;

    // Purchase.PurchaseState values.
    static final int PURCHASE_UNSPECIFIED = 0;
    static final int PURCHASE_PURCHASED   = 1;
    static final int PURCHASE_PENDING     = 2;

    // A product Play returned details for. `handle` is the platform's own
    // object (ProductDetails), needed to launch a billing flow.
    static final class Product {
        final String sku, title, description, price, currency;
        final Object handle;
        Product(String sku, String title, String description, String price, String currency, Object handle) {
            this.sku = sku; this.title = title; this.description = description;
            this.price = price; this.currency = currency; this.handle = handle;
        }
    }

    static final class Purchase {
        final List<String> products;
        final int state;
        final boolean acknowledged;
        final String token;
        Purchase(List<String> products, int state, boolean acknowledged, String token) {
            this.products = products; this.state = state; this.acknowledged = acknowledged; this.token = token;
        }
    }

    interface ProductsAnswer {
        // `unfetched` are "sku STATUS" strings, for logs.
        void answer(int code, String debug, List<Product> fetched, List<String> unfetched);
    }
    interface PurchasesAnswer { void answer(int code, String debug, List<Purchase> purchases); }
    interface AckAnswer { void answer(int code); }

    // One BillingClient. Its listener callbacks go to
    // PlayBillingCore.onSetupFinished / onServiceDisconnected with the link
    // passed to startConnection; purchase updates go to onPurchasesUpdated.
    interface Client {
        // getConnectionState(). Billing 8 can report CONNECTED for a client
        // that has no service bound (see PlayConnection), so the core also
        // asks isReady(), which is what every request checks.
        int connectionState();
        boolean isReady();
        // Called once per client, when it is new (PlayConnection: single use).
        void startConnection(PlayConnection.Link link);
        void endConnection();
        void queryProductDetails(String[] skus, boolean[] subscription, ProductsAnswer answer);
        void queryPurchases(PurchasesAnswer answer);
        // Returns the response code and debug message of the launch itself.
        int launchBillingFlow(Object activity, Object productHandle, String[] debugOut);
        void acknowledge(String token, AckAnswer answer);
    }

    interface Clients { Client newClient(); }

    // The native side (src/iap_android.cpp), one call per JNI hook.
    interface Native {
        void billingReady(long epoch);
        void foreground();
        void buyDeadline(long op);
        void productFetched(String sku, String title, String description, String price, String currency);
        void purchaseResult(long op, String sku, int code, int purchaseState, String debug);
        void purchaseFailed(long op, String sku, String error);
        void queryPurchase(long qid, String sku, int purchaseState);
        // sentEpoch: the connection the query was sent on. catalogueEpoch: the
        // connection whose product details made it authoritative, 0 if none.
        void queryFinished(long qid, boolean ok, String error, long sentEpoch, long catalogueEpoch);
        boolean ackBegin(String token);
        long ackResult(String token, int code);
    }

    // The core's thread and clock (the main looper and uptimeMillis on Android).
    interface Scheduler {
        long now();
        void postDelayed(Runnable r, long delayMs);
        void remove(Runnable r);
    }

    interface Log {
        void i(String msg);
        void w(String msg);
        void e(String msg);
    }
}
