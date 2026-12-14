// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// The Java side's in-flight state, owned in one place (🎯T245). Plain Java, so
// tools/PlayBillingStateTest.java pins the rules on a desktop JVM; IapBridge
// holds one and asks it, never keeping a flag of its own.
//
// The rule. The ledger (iap_ledger.h) is the truth about purchases. Anything
// Java remembers about work in flight is a hint for routing Play's callbacks
// back to the ledger, and a hint can be stale, because Play drops callbacks
// when it disconnects and the Activity can be recreated under us. So:
//
//   * Nothing here can refuse new work because of old work. A launch replaces
//     whatever flow was left open (the ledger admits one buy at a time, so a
//     launch that reaches Java means the earlier flow is already settled).
//   * A request whose callback may never come is tied to a generation. A
//     disconnect closes the generation: the request is considered lost, can be
//     started again, and a late callback from the old generation is ignored.
//   * Facts about the Play connection (the app's products are loaded) are
//     forgotten when the connection goes, and re-learned on the next.
//   * The activity is whichever live activity of the app's own kind is on
//     screen, not the one captured at construction.
//   * A connection attempt that never answers is restarted by the next event
//     that needs the connection, not waited on for the life of the process.
//     A restart needs a new BillingClient (an ended one cannot be reused), so
//     every attempt has a generation and a listener callback from an older
//     attempt, or from a connection since dropped, is ignored.
//   * Whether the app's products are loaded decides what is fetched: until
//     they are, every product is asked for again, not only the missing ones.
//
// PlayQueryGate applies the same rule to purchases queries.

package ge;

import java.util.HashMap;
import java.util.Map;

final class PlayBillingState {
    // The billing flow now on screen. Play reports a cancelled or failed flow
    // without naming the product, so this is how the answer finds its op.
    static final class Flow {
        final long op;
        final String sku;
        Flow(long op, String sku) { this.op = op; this.sku = sku; }
    }

    // ── Activity ───────────────────────────────────────────────────────
    private Object activity;
    private boolean resumed = true;

    PlayBillingState(Object activity) { this.activity = activity; }

    Object activity() { return activity; }
    boolean isResumed() { return resumed; }

    // An activity of the app resumed. `sameKind` says it may stand in for the
    // current one: the same Activity class (a recreate after a rotation, a
    // fold or unfold, a dark-mode or font-size change), or the current one is
    // gone. Anything else (Play's own proxy activity, a settings screen) is
    // not ours. Returns true if this is our activity coming back.
    boolean onResumed(Object a, boolean sameKind) {
        if (a == activity) {
            resumed = true;
            return true;
        }
        if (!sameKind) return false;
        activity = a;
        resumed = true;
        return true;
    }

    void onPaused(Object a) {
        if (a == activity) resumed = false;
    }

    // ── Purchase flow ──────────────────────────────────────────────────
    private Flow flow;

    // A buy is launching. Returns the flow it replaced, if one was left open
    // (its callback was lost, or it ended unheard), so the caller can log it.
    Flow beginFlow(long op, String sku) {
        Flow replaced = flow;
        flow = new Flow(op, sku);
        return replaced;
    }

    // The launch itself failed before Play showed anything.
    void abandonFlow(long op) {
        if (flow != null && flow.op == op) flow = null;
    }

    // Play ended the open flow without a purchase (cancelled, failed, already
    // owned). Null if none is open.
    Flow takeFlow() {
        Flow f = flow;
        flow = null;
        return f;
    }

    // A purchase of `sku` arrived. The op of the flow that asked for it, or 0
    // (a purchase nobody here is waiting for: a pending one that cleared, one
    // made while the app was away). The flow stays open for any other sku.
    long takeOpFor(String sku) {
        if (flow == null || !flow.sku.equals(sku)) return 0;
        long op = flow.op;
        flow = null;
        return op;
    }

    boolean flowOpen() { return flow != null; }

    // ── Connecting ─────────────────────────────────────────────────────
    static final int CONNECT_NOT_NEEDED = 0;   // an attempt is in progress
    static final int CONNECT_START = 1;
    static final int CONNECT_RESTART = 2;      // the attempt in progress never answered: end it first
    static final long CONNECT_STALE_MS = 30_000;
    private boolean connecting;
    private long connectingSince;
    private int connectGeneration;

    // The caller wants a connection and is not connected. What to do. A start
    // or restart opens a new generation: take connectGeneration() for the
    // listener, which must be dropped if its generation is no longer current.
    int beginConnect(long now) {
        if (connecting) {
            if (now - connectingSince < CONNECT_STALE_MS) return CONNECT_NOT_NEEDED;
            connectingSince = now;
            connectGeneration++;
            return CONNECT_RESTART;
        }
        connecting = true;
        connectingSince = now;
        connectGeneration++;
        return CONNECT_START;
    }

    int connectGeneration() { return connectGeneration; }

    // False for a callback from an attempt that was restarted, or from a
    // connection that has since dropped: it says nothing about the present.
    boolean isCurrentConnect(int generation) { return generation == connectGeneration; }

    // The attempt answered (connected or failed).
    void endConnect() { connecting = false; }

    // ── Acknowledgements ───────────────────────────────────────────────
    // Play refunds a purchase not acknowledged within three days, so an
    // acknowledgement sent to Play and not answered must not be forgotten: the
    // native AckTracker would call it still in flight and never offer it
    // again. A disconnect hands back every one in flight so each can be
    // retried, and the old connection's late answer is ignored.
    private final Map<String, String> acksInFlight = new HashMap<>();   // token -> what, for logs

    // About to send an acknowledgement. Returns its connection generation.
    int beginAck(String token, String what) {
        acksInFlight.put(token, what);
        return fetchGeneration;
    }

    // Its answer arrived. False if the connection that carried it is gone.
    boolean finishAck(String token, int generation) {
        if (generation != fetchGeneration) return false;
        return acksInFlight.remove(token) != null;
    }

    // ── Product details ────────────────────────────────────────────────
    // The app's products, fetched on this connection. An answer for a fetch
    // that began on an earlier connection says nothing about this one.
    private boolean catalogueLoaded;
    private boolean reservedCatalogue;
    private boolean fetchInFlight;
    private int fetchGeneration;

    boolean catalogueLoaded() { return catalogueLoaded; }

    // The catalogue holds only Play's reserved android.test.* SKUs, for which
    // Play never returns details: their absence says nothing about Play, so
    // Play counts as loaded on every connection.
    void setReservedCatalogue(boolean reserved) {
        reservedCatalogue = reserved;
        if (reserved) catalogueLoaded = true;
    }

    // Play returned details for a catalogue product on this connection. True
    // the first time, when queries become authoritative.
    boolean markCatalogueLoaded() {
        if (catalogueLoaded) return false;
        catalogueLoaded = true;
        return true;
    }

    boolean fetchInFlight() { return fetchInFlight; }

    // Which of `skus` to ask Play for: those not fetched yet, or all of them
    // when asked to (a new connection) or while the app's products are not
    // known to be loaded. Without the second rule a fetch that failed or came
    // back empty after a reconnect finds every product "already fetched" on the
    // retry, asks for none, and the app never counts as loaded again.
    int[] productsToFetch(String[] skus, java.util.Set<String> fetched, boolean all) {
        boolean everything = all || !catalogueLoaded;
        int[] out = new int[skus.length];
        int n = 0;
        for (int i = 0; i < skus.length; i++) {
            if (everything || !fetched.contains(skus[i])) out[n++] = i;
        }
        return java.util.Arrays.copyOf(out, n);
    }

    // A product-details request is being sent. Returns its generation.
    int beginFetch() {
        fetchInFlight = true;
        return fetchGeneration;
    }

    // Its answer arrived. False if the connection that carried it is gone, in
    // which case the answer is ignored and a newer fetch owns the state.
    boolean finishFetch(int generation) {
        if (generation != fetchGeneration) return false;
        fetchInFlight = false;
        return true;
    }

    // The Play connection dropped. A fetch in flight will probably never
    // answer, so it must not block the next one; and the app's products are no
    // longer known to be loaded.
    //
    // Returns the acknowledgements that were in flight: their answers will
    // probably never come, so each must be retried.
    Map<String, String> onDisconnected() {
        fetchGeneration++;
        connectGeneration++;   // a duplicate or late callback of the dropped connection is stale
        fetchInFlight = false;
        catalogueLoaded = reservedCatalogue;
        Map<String, String> lost = new HashMap<>(acksInFlight);
        acksInFlight.clear();
        return lost;
    }
}
