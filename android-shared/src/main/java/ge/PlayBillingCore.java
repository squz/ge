// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// The logic of ge::iap's Play Billing bridge (🎯T65.3, 🎯T241, 🎯T245), with no
// Android in it. IapBridge is the glue: it implements PlayPort over
// BillingClient and JNI, posts every Play callback to the main looper, and
// forwards here. tools/PlayBillingPropertyTest.java drives this class against
// a fake BillingClient under random interleavings.
//
// Native (src/iap_android.cpp) owns purchase state: an entitlement ledger that
// is persisted, reconciled and keyed by request ids. This class talks to Play
// and reports what Play says.
//
// Requests carry ids. launchPurchase(op, sku) answers with op; a purchase Play
// reports with no flow of ours open (a pending purchase that completed, one
// made while the app was away) answers with op 0. queryPurchases(qid, ms)
// answers exactly once with qid: with the result, a failure, or a timeout
// that runs from when the query was sent to Play.
//
// Who owns what:
//
//   * PlayConnection: the live (client, listener) link, connection epochs,
//     product fetches, acknowledgements in flight, and the CatalogueProof
//     that Play has loaded the app's products on this epoch. See its header
//     for Play Billing 8's connection lifecycle and the rule this class keeps:
//     a BillingClient is started once, when new, and replaced to reconnect.
//   * PlayQueryGate: when a purchases query may be sent. It reads
//     PlayConnection and keeps no copy of it. A query is authoritative only
//     when sent with this epoch's proof, and native is told the epoch it was
//     sent on and the epoch of its proof, so native can check them too.
//   * PlayBillingState: the activity on screen and the billing flow open.
//
// Right after a fresh install Play can connect at once yet not have loaded the
// app: product details come back PRODUCT_NOT_FOUND and queryPurchasesAsync
// answers OK with an empty list, though the account owns the product (lab
// ASUS, Play internal vc5, 2026-12-13). So a query waits briefly for the
// products and, if they do not come, is sent without proof: native lets it
// add entitlements but not remove them (🎯T243). Product details retry with
// backoff, and their arrival reports billingReady so native reconciles with an
// authoritative query at once.
//
// Threading: single-threaded. Every method runs on the scheduler's thread.
// Native may call back into this class from inside a native.* call (the
// ledger starts a query when one finishes), so state is consistent before
// every native call.

package ge;

import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.function.BooleanSupplier;

final class PlayBillingCore {
    static final long RECONNECT_FIRST_MS = 1_000;
    static final long RECONNECT_MAX_MS   = 60_000;
    // While up and in the foreground, how often to check that the client is
    // still ready, in case a disconnect callback never arrives: without a
    // look the bridge would believe it up until the next request. (Before
    // clients were single-use, Billing 8 could drop one to DISCONNECTED with
    // no callback at all; see PlayConnection.) isReady() reads fields: no IPC.
    static final long HEALTH_CHECK_MS = 2_000;
    // Product details retry: quickly at first, since a buyer is looking at
    // padlocks until Play loads the app, then slowly in case a product is
    // missing for good (not configured in Play Console).
    static final long PRODUCTS_RETRY_FIRST_MS = 1_000;
    static final long PRODUCTS_RETRY_FAST_MAX_MS = 4_000;
    static final long PRODUCTS_RETRY_FAST_WINDOW_MS = 120_000;
    static final long PRODUCTS_RETRY_SLOW_MS = 60_000;

    private final PlayPort.Clients clients;
    private final PlayPort.Native nat;
    private final PlayPort.Scheduler sched;
    private final PlayPort.Log log;
    private final BooleanSupplier simulateUnloaded;   // debuggable builds' fault injection

    private PlayPort.Client client;   // null until the first connect()
    private final PlayConnection conn = new PlayConnection();
    private final PlayBillingState state;
    // Purchases queries in flight or waiting to be sent (each answers native
    // exactly once). Created by the first query, which brings the timeout.
    private PlayQueryGate gate;

    // Product details per SKU (their handles launch billing flows).
    private final Map<String, PlayPort.Product> productsBySku = new HashMap<>();
    private String[] catalogueSkus;
    private boolean[] catalogueSubs;
    // A fetch was wanted while one was in flight (a catalogue change, say):
    // run it when that one answers.
    private boolean refetchWanted;
    private final java.util.Set<String> fetching = new java.util.HashSet<>();   // the fetch in flight
    private boolean refetchAll;

    private final Runnable gatePoll = this::syncGate;
    private final Runnable reconnectTask = () -> { reconnectAt = -1; connect(); };
    private long reconnectAt = -1;   // when reconnectTask runs, -1 if not scheduled
    private long reconnectDelayMs = RECONNECT_FIRST_MS;
    private final Runnable productRetryTask = this::productRetry;
    private final Runnable healthTask = this::healthCheck;
    private boolean productRetryScheduled;
    private long productRetryDelayMs = PRODUCTS_RETRY_FIRST_MS;
    private long productRetriesSinceMs;
    private final Map<String, Runnable> ackRetries = new HashMap<>();
    private boolean shutDown;

    PlayBillingCore(Object activity, PlayPort.Clients clients, PlayPort.Native nat,
                    PlayPort.Scheduler sched, PlayPort.Log log, BooleanSupplier simulateUnloaded) {
        this.clients = clients;
        this.nat = nat;
        this.sched = sched;
        this.log = log;
        this.simulateUnloaded = simulateUnloaded;
        this.state = new PlayBillingState(activity);
    }

    // For tests and logs.
    PlayConnection connection() { return conn; }
    PlayQueryGate gate() { return gate; }
    PlayBillingState billingState() { return state; }
    PlayPort.Client client() { return client; }
    boolean ackRetryScheduled(String token) { return ackRetries.containsKey(token); }
    boolean hasProduct(String sku) { return productsBySku.containsKey(sku); }

    void start() { connect(); }

    // ── Connection ─────────────────────────────────────────────────────

    // The client's state as the connection logic must see it. CONNECTED
    // without isReady() is a client Billing 8 left connected to nothing (see
    // PlayConnection's header): no callback will ever come for it, so it is
    // reported as CLOSED and replaced.
    private int clientState() {
        int st = client.connectionState();
        if (st == PlayPort.STATE_CONNECTED && !client.isReady()) {
            log.w("billing client reports CONNECTED but is not ready; replacing it");
            return PlayPort.STATE_CLOSED;
        }
        return st;
    }

    private boolean clientReady() {
        return client != null && client.connectionState() == PlayPort.STATE_CONNECTED && client.isReady();
    }

    // The only startConnection in the bridge, on a client made on the line
    // before: each BillingClient is started once and never again
    // (PlayConnection's invariant; attach() refuses a client it has seen).
    private void startNewClient(long now) {
        client = clients.newClient();
        client.startConnection(conn.attach(client, now));
    }

    void connect() {
        if (shutDown) return;
        long now = sched.now();
        int st = client == null ? PlayPort.STATE_DISCONNECTED : clientState();
        List<PlayConnection.Transition> done = new ArrayList<>();
        if (conn.isUp() && st != PlayPort.STATE_CONNECTED) {
            log.w("billing client reports state " + st + " before its disconnect arrived; the connection has ended");
            done.add(conn.clientNotReady(now));
        }
        switch (conn.plan(now, st)) {
            case PlayConnection.NOTHING:
                break;
            case PlayConnection.REPLACE:
                log.w("billing connection " + (st == PlayPort.STATE_CLOSED ? "closed"
                        : st == PlayPort.STATE_DISCONNECTED ? "dropped" : "attempt never answered")
                        + "; starting again on a new client");
                done.add(conn.detach(now));
                // Ended for good: nothing of this client, its binding or its
                // setup tasks can reach the next one.
                client.endConnection();
                startNewClient(now);
                break;
            default:   // START: the first connection
                startNewClient(now);
                break;
        }
        // Side effects last: they may call native, which may call back in.
        // An attempt was started or is waited on; armStaleCheck keeps it live.
        boolean ended = false;
        for (PlayConnection.Transition t : done) ended |= epochEnded(t);
        if (ended) syncGate();
        armStaleCheck();
    }

    // Liveness: while not up, connect() runs again by the time the attempt
    // in progress goes stale, even if no query, buy or resume asks for it.
    private void armStaleCheck() {
        if (shutDown || conn.isUp()) return;
        long at = conn.staleAt();
        if (at < 0) return;
        if (reconnectAt >= 0 && reconnectAt <= at) return;
        schedule(reconnectTask, at);
    }

    private void schedule(Runnable task, long at) {
        sched.remove(task);
        reconnectAt = at;
        sched.postDelayed(task, Math.max(0, at - sched.now()));
    }

    // The live link's (or a stale link's) onBillingSetupFinished.
    void onSetupFinished(PlayConnection.Link link, int code, String debug) {
        if (shutDown) return;
        // An OK is believed only if the client is ready now: Billing 8 can
        // answer OK for a client left connected to nothing, and its executor
        // can post a setup's OK after the disconnect that followed it.
        boolean notReady = code == PlayPort.OK && link == conn.live() && !clientReady();
        PlayConnection.Transition t = conn.onSetupFinished(link, code == PlayPort.OK && !notReady, sched.now());
        if (t.stale) {
            log.i("billing setup result " + PlayPort.codeName(code) + " from " + link + " ignored: not the live listener");
            return;
        }
        epochEnded(t);
        if (notReady) {
            log.w("billing setup answered OK on " + link + " but the client is not ready; reconnecting");
            syncGate();
            connect();
            return;
        }
        if (t.began) {
            log.i("billing connected (" + conn.live() + ", epoch " + conn.upEpoch() + ")");
            sched.remove(reconnectTask);
            reconnectAt = -1;
            reconnectDelayMs = RECONNECT_FIRST_MS;
            productRetryDelayMs = PRODUCTS_RETRY_FIRST_MS;
            refetchWanted = false;
            refetchAll = false;
            // A new epoch: fetch every product again, not just the missing
            // ones, because loaded-ness is learned per epoch.
            refetchProducts(true);
            // Native learns the epoch before anything is sent on it, and
            // reconciles (coalescing with a query already waiting).
            nat.billingReady(conn.upEpoch());
            syncGate();
            armHealthCheck();
            return;
        }
        log.e("billing setup failed: " + PlayPort.codeName(code) + (debug == null || debug.isEmpty() ? "" : " (" + debug + ")"));
        if (gate != null) applyGate(gate.failUnsent(PlayPort.errorCode(code), sched.now()));
        scheduleReconnect();
    }

    // The live link's (or a stale link's) onBillingServiceDisconnected.
    void onServiceDisconnected(PlayConnection.Link link) {
        if (shutDown) return;
        PlayConnection.Transition t = conn.onServiceDisconnected(link, sched.now());
        if (t.stale) {
            log.i("billing disconnect from " + link + " ignored: not the live listener");
            return;
        }
        log.w("billing service disconnected; reconnecting");
        epochEnded(t);
        syncGate();
        scheduleReconnect();
    }

    // An epoch ended: Play drops what was in flight on it, so nothing waits on
    // a callback of it. Acknowledgements are retried; queries are parked again
    // by the gate, which reads the connection. True if an epoch ended.
    private boolean epochEnded(PlayConnection.Transition t) {
        if (!t.ended) return false;
        for (Map.Entry<String, String> ack : t.lostAcks.entrySet()) {
            log.w("acknowledgement of " + ack.getValue() + " lost with the connection; retrying");
            onAckResult(ack.getKey(), ack.getValue(), PlayPort.SERVICE_DISCONNECTED);
        }
        return true;
    }

    private void scheduleReconnect() {
        if (shutDown) return;
        long delay = reconnectDelayMs;
        reconnectDelayMs = Math.min(reconnectDelayMs * 2, RECONNECT_MAX_MS);
        schedule(reconnectTask, sched.now() + delay);
    }

    // ── Activity ───────────────────────────────────────────────────────

    void onActivityResumed(Object a, boolean sameKind) {
        if (shutDown) return;
        Object current = state.activity();
        if (!state.onResumed(a, sameKind)) return;
        if (a != current) log.i("activity recreated; billing flows now use " + a);
        productRetryDelayMs = PRODUCTS_RETRY_FIRST_MS;
        if (!conn.isUp()) reconnectDelayMs = RECONNECT_FIRST_MS;
        connect();
        if (conn.isUp()) refetchProducts(false);
        armHealthCheck();
        nat.foreground();
    }

    // Foreground only: in the background nothing wakes the app to look.
    private void armHealthCheck() {
        cancelHealthCheck();
        if (shutDown || !conn.isUp() || !state.isResumed()) return;
        sched.postDelayed(healthTask, HEALTH_CHECK_MS);
    }

    private void cancelHealthCheck() { sched.remove(healthTask); }

    // The pause already took the timer away; the resumed check says so here too.
    private void healthCheck() {
        if (shutDown || !conn.isUp() || !state.isResumed()) return;
        if (!clientReady()) connect();   // ends the epoch and reconnects
        armHealthCheck();
    }

    void onActivityPaused(Object a) {
        state.onPaused(a);
        if (!state.isResumed()) cancelHealthCheck();
    }

    // ── Products ───────────────────────────────────────────────────────

    void querySkus(String[] skus, boolean[] subscription) {
        if (shutDown) return;
        catalogueSkus = skus;
        catalogueSubs = subscription;
        // Play returns no details for the reserved android.test.* SKUs
        // (GE_IAP_MODE=local), so their absence says nothing about Play.
        boolean allReserved = skus.length > 0;
        for (String s : skus) allReserved &= s.startsWith("android.test.");
        conn.setReservedCatalogue(allReserved);
        if (conn.isUp()) refetchProducts(true);
        else log.i("product details query waits for the billing connection (" + skus.length + " products)");
        syncGate();
    }

    // Ask Play for the catalogue's products (PlayConnection.productsToFetch
    // decides which). One fetch at a time; one wanted meanwhile runs next.
    private void refetchProducts(boolean all) {
        if (catalogueSkus == null || !conn.isUp()) return;
        int[] wanted = conn.productsToFetch(catalogueSkus, productsBySku.keySet(), all);
        if (conn.fetchInFlight()) {
            // Ask again when this one answers, but only for something it is
            // not already asking for (a catalogue change).
            for (int i : wanted) {
                if (!fetching.contains(catalogueSkus[i])) {
                    refetchWanted = true;
                    refetchAll |= all;
                    break;
                }
            }
            return;
        }
        if (wanted.length == 0) return;
        String[] skus = new String[wanted.length];
        boolean[] flags = new boolean[wanted.length];
        for (int i = 0; i < wanted.length; i++) {
            skus[i] = catalogueSkus[wanted[i]];
            flags[i] = catalogueSubs[wanted[i]];
        }
        final long epoch = conn.beginFetch();
        fetching.clear();
        java.util.Collections.addAll(fetching, skus);
        client.queryProductDetails(skus, flags,
                (code, debug, fetched, unfetched) -> onProducts(epoch, skus.length, code, debug, fetched, unfetched));
    }

    private void onProducts(long epoch, int asked, int code, String debug,
                            List<PlayPort.Product> fetched, List<String> unfetched) {
        // An answer from an epoch that has ended says nothing about this one.
        if (shutDown || !conn.finishFetch(epoch)) return;
        boolean again = refetchWanted;
        boolean againAll = refetchAll;
        refetchWanted = false;
        refetchAll = false;
        if (code != PlayPort.OK) {
            log.w("product details query failed: " + PlayPort.codeName(code) + "; retrying");
            scheduleProductRetry();
            if (code == PlayPort.SERVICE_DISCONNECTED) connect();
            if (again) refetchProducts(againAll);
            return;
        }
        // Billing 8: products Play could not fetch (unknown SKU, no offer for
        // this user, or Play has not loaded a just-installed app yet) come
        // back in getUnfetchedProductList().
        List<PlayPort.Product> got = fetched;
        if (simulateUnloaded.getAsBoolean()) {
            log.w("SIMULATED: Play has not loaded this app; " + fetched.size() + " product(s) reported PRODUCT_NOT_FOUND");
            got = Collections.emptyList();
        }
        log.i("product details query: " + got.size() + " fetched, " + (asked - got.size()) + " not fetched");
        for (String u : unfetched) log.w("product not fetched: " + u);
        for (PlayPort.Product p : got) {
            productsBySku.put(p.sku, p);
            nat.productFetched(p.sku, p.title, p.description, p.price, p.currency);
        }
        if (got.size() < asked) scheduleProductRetry();
        else productRetryDelayMs = PRODUCTS_RETRY_FIRST_MS;
        // Loaded means this epoch returned details, not that some earlier one did.
        if (!got.isEmpty() && conn.markCatalogueLoaded(epoch)) {
            log.i("Play has loaded this app's products; purchases queries are authoritative");
            syncGate();
            // Reconcile now with an authoritative query (coalesces with one
            // just sent; follows one sent before the products arrived).
            if (conn.isUp()) nat.billingReady(conn.upEpoch());
        }
        if (again) refetchProducts(againAll);
    }

    // Product details missing: ask again with backoff while the app is in the
    // foreground (resume and reconnect also ask again).
    private void scheduleProductRetry() {
        if (shutDown || productRetryScheduled) return;
        long now = sched.now();
        if (productRetryDelayMs == PRODUCTS_RETRY_FIRST_MS) productRetriesSinceMs = now;
        long delay = productRetryDelayMs;
        productRetryDelayMs = now - productRetriesSinceMs < PRODUCTS_RETRY_FAST_WINDOW_MS
                ? Math.min(productRetryDelayMs * 3 / 2, PRODUCTS_RETRY_FAST_MAX_MS)
                : PRODUCTS_RETRY_SLOW_MS;
        productRetryScheduled = true;
        sched.postDelayed(productRetryTask, delay);
    }

    private void productRetry() {
        productRetryScheduled = false;
        if (shutDown) return;
        if (!state.isResumed()) {
            log.i("product details retry deferred until resume");
            return;
        }
        connect();
        refetchProducts(false);
    }

    // ── Entitlement query ──────────────────────────────────────────────

    void timeBuyCheck(long op, int timeoutMs) {
        sched.postDelayed(() -> { if (!shutDown) nat.buyDeadline(op); }, timeoutMs);
    }

    void queryPurchases(long qid, int timeoutMs) {
        if (shutDown) return;
        if (gate == null) gate = new PlayQueryGate(timeoutMs, conn);
        List<PlayQueryGate.Action> actions = gate.request(qid, sched.now());
        if (!gate.isSent(qid) && gate.isOpen(qid)) {
            if (conn.isUp()) {
                log.i("purchases query " + qid + " waits up to " + PlayQueryGate.HOLD_MS
                        + " ms for Play to load the app's products");
                refetchProducts(false);
            } else {
                log.i("purchases query " + qid + " waits for the billing connection");
                connect();
            }
        }
        applyGate(actions);
    }

    // Carry out what the gate decided, then wake when it next may decide.
    private void applyGate(List<PlayQueryGate.Action> actions) {
        for (PlayQueryGate.Action a : actions) {
            if (a.send) {
                if (!a.authoritative()) {
                    log.w("purchases query " + a.qid + " sent before Play loaded the app's "
                            + "products: checking purchases without catalogue confirmation");
                }
                runQuery(a);
            } else {
                log.w("purchases query " + a.qid + " failed: " + a.error);
                nat.queryFinished(a.qid, false, a.error, 0, 0);
            }
        }
        sched.remove(gatePoll);
        if (gate == null || shutDown) return;
        long wake = gate.nextWake();
        if (wake >= 0) sched.postDelayed(gatePoll, Math.max(0, wake - sched.now()));
    }

    private void syncGate() {
        if (gate != null && !shutDown) applyGate(gate.poll(sched.now()));
    }

    private void runQuery(PlayQueryGate.Action a) {
        final long qid = a.qid;
        final int attempt = a.attempt;
        final long sentEpoch = a.epoch;
        final long catalogueEpoch = a.proof == null ? 0 : a.proof.epoch;
        client.queryPurchases((code, debug, reported) ->
                onPurchasesAnswer(qid, attempt, sentEpoch, catalogueEpoch, code, debug, reported));
    }

    private void onPurchasesAnswer(long qid, int attempt, long sentEpoch, long catalogueEpoch,
                                   int code, String debug, List<PlayPort.Purchase> reported) {
        // Only the attempt that is current, on an epoch still up, may answer:
        // a callback from before a disconnect or a reissue is ignored, errors
        // included.
        if (shutDown || gate == null || !gate.accepts(qid, attempt)) return;
        if (code == PlayPort.SERVICE_DISCONNECTED) {
            // The client may have dropped before its disconnect arrived. If so
            // the epoch ends now and the query is parked for the next one.
            connect();
            if (!gate.accepts(qid, attempt)) return;
        }
        if (code != PlayPort.OK) {
            log.w("queryPurchases failed: " + PlayPort.codeName(code));
            finishQuery(qid, false, PlayPort.errorCode(code), 0, 0);
            return;
        }
        List<PlayPort.Purchase> purchases = reported;
        if (simulateUnloaded.getAsBoolean()) {
            log.w("SIMULATED: Play has not loaded this app; purchases query " + qid
                    + " answers OK with no purchases (Play said " + purchases.size() + ")");
            purchases = Collections.emptyList();
        }
        log.i("purchases query " + qid + ": " + purchases.size() + " purchase(s)"
                + (catalogueEpoch != 0 ? "" : " (not authoritative: products not loaded)"));
        for (PlayPort.Purchase p : purchases) {
            // A PENDING purchase is not an entitlement yet; it arrives through
            // onPurchasesUpdated or a later query when it clears.
            for (String sku : p.products) nat.queryPurchase(qid, sku, p.state);
        }
        for (PlayPort.Purchase p : purchases) offerAck(p);
        finishQuery(qid, true, "", sentEpoch, catalogueEpoch);
    }

    // Each query answers native exactly once, whichever comes first.
    private void finishQuery(long qid, boolean ok, String error, long sentEpoch, long catalogueEpoch) {
        if (gate == null || !gate.finished(qid)) return;
        nat.queryFinished(qid, ok, error, sentEpoch, catalogueEpoch);
        syncGate();   // re-arm for any other open query
    }

    // ── Purchase ───────────────────────────────────────────────────────

    void launchPurchase(long op, String sku) {
        if (shutDown || !state.isResumed()) {
            nat.purchaseFailed(op, sku, "ownershipUnconfirmed");
            return;
        }
        PlayPort.Product pd = productsBySku.get(sku);
        if (pd == null) {
            boolean up = conn.isUp();
            nat.purchaseFailed(op, sku, up ? "productNotFetched" : "serviceUnavailable");
            if (up) refetchProducts(false); else connect();
            return;
        }
        // Native admits one buy at a time (EntitlementLedger::beginBuy), so a
        // launch that reaches here means any flow still recorded has been
        // settled there: its callback was lost, or it ended unheard. It must
        // not turn away this buy, so it is replaced.
        PlayBillingState.Flow replaced = state.beginFlow(op, sku);
        if (replaced != null) {
            log.w("launch for " + sku + " replaces flow " + replaced.op + " for " + replaced.sku + ", which never ended");
        }
        String[] debug = new String[1];
        int code = client.launchBillingFlow(state.activity(), pd.handle, debug);
        log.i("launch purchase for " + sku + ": " + PlayPort.codeName(code));
        if (code != PlayPort.OK) {
            state.abandonFlow(op);
            nat.purchaseResult(op, sku, code, PlayPort.PURCHASE_UNSPECIFIED, debug[0] == null ? "" : debug[0]);
            if (code == PlayPort.SERVICE_DISCONNECTED) connect();
        }
    }

    // From whichever client: a purchase is a purchase, whichever client
    // carried the news, and native dedups.
    void onPurchasesUpdated(int code, String debug, List<PlayPort.Purchase> purchases) {
        if (shutDown) return;
        if (code != PlayPort.OK || purchases == null || purchases.isEmpty()) {
            // USER_CANCELED, ITEM_ALREADY_OWNED and every other non-success
            // end the open flow; native decides what the buy hears.
            PlayBillingState.Flow open = state.takeFlow();
            if (open == null) {
                log.w("purchase update with no flow open: " + PlayPort.codeName(code));
                return;
            }
            log.i("purchase flow for " + open.sku + " ended: " + PlayPort.codeName(code));
            nat.purchaseResult(open.op, open.sku, code, PlayPort.PURCHASE_UNSPECIFIED, debug == null ? "" : debug);
            return;
        }
        for (PlayPort.Purchase p : purchases) {
            // Play enforces the signature before delivering a Purchase.
            for (String sku : p.products) {
                long op = state.takeOpFor(sku);
                nat.purchaseResult(op, sku, PlayPort.OK, p.state, "");
            }
            offerAck(p);
        }
    }

    // ── Acknowledgement ────────────────────────────────────────────────
    // Play refunds a purchase not acknowledged within three days. Native's
    // AckTracker dedups and decides the retry delay; a reconcile offers any
    // still-unacknowledged purchase again.

    private void offerAck(PlayPort.Purchase p) {
        if (p.state != PlayPort.PURCHASE_PURCHASED || p.acknowledged) return;
        if (nat.ackBegin(p.token)) acknowledge(p.token, p.products.toString());
    }

    private void acknowledge(String token, String what) {
        if (shutDown) return;
        if (!conn.isUp()) {
            onAckResult(token, what, PlayPort.SERVICE_DISCONNECTED);
            connect();
            return;
        }
        final long epoch = conn.beginAck(token, what);
        client.acknowledge(token, code -> onAckAnswer(token, what, epoch, code));
    }

    private void onAckAnswer(String token, String what, long epoch, int code) {
        // An answer from an epoch that has ended was already retried when it ended.
        if (shutDown || !conn.finishAck(token, epoch)) return;
        onAckResult(token, what, code);
        if (code == PlayPort.SERVICE_DISCONNECTED) connect();
    }

    private void onAckResult(String token, String what, int code) {
        if (shutDown) return;
        long delay = nat.ackResult(token, code);
        if (delay >= 0) {
            Runnable retry = () -> {
                ackRetries.remove(token);
                acknowledge(token, what);
            };
            Runnable old = ackRetries.put(token, retry);
            if (old != null) sched.remove(old);
            sched.postDelayed(retry, delay);
        } else if (code == PlayPort.OK) {
            log.i("acknowledged " + what);
        }
    }

    // ── Teardown ───────────────────────────────────────────────────────

    void shutdown() {
        if (shutDown) return;
        shutDown = true;
        sched.remove(gatePoll);
        sched.remove(reconnectTask);
        reconnectAt = -1;
        sched.remove(productRetryTask);
        cancelHealthCheck();
        for (Runnable r : ackRetries.values()) sched.remove(r);
        ackRetries.clear();
        conn.detach(sched.now());
        if (client != null) client.endConnection();
    }
}
