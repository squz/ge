// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// The Play Billing connection, as one state machine with one owner (🎯T245).
// Plain Java, so tools/PlayConnectionTest.java and the property tests in
// tools/PlayBillingPropertyTest.java run it on a desktop JVM.
//
// How Play Billing 8 behaves (billing-8.0.0 and 8.3.0, read from the AAR's
// bytecode; BillingClientImpl.startConnection and its ServiceConnection, zzbw
// in 8.3.0):
//
//   * startConnection(listener) answers by the client's state. CONNECTED: the
//     new listener gets OK at once, but the old listener stays bound and keeps
//     receiving the connection's later callbacks. CONNECTING: the new listener
//     gets an error and the attempt in progress carries on. CLOSED (after
//     endConnection): SERVICE_DISCONNECTED, for ever. DISCONNECTED: the old
//     binding is unbound, so the old listener hears nothing new, and the new
//     listener is bound.
//   * onServiceDisconnected (Play's process died or restarted) sets the client
//     DISCONNECTED and calls the bound listener's onBillingServiceDisconnected,
//     but does not unbind. When Play comes back Android reconnects that same
//     binding: setup runs again and the SAME listener gets
//     onBillingSetupFinished (OK, or an error).
//   * onBindingDied unbinds, sets DISCONNECTED and calls the listener's
//     onBillingServiceDisconnected; no reconnect follows.
//   * An ended client never connects again.
//   * A setup that finishes on a binding already unbound still sets the
//     client CONNECTED (zzam checks only for CLOSED) and answers its old
//     listener. If that lands while startConnection is between unbinding
//     and binding (it drops the lock around queryIntentServices),
//     startConnection then sees CONNECTED, skips bindService and answers
//     the new listener OK: the client says CONNECTED, isReady() is false,
//     and nothing is bound, so no callback will ever come (review round 4).
//     A CONNECTED client that is not ready is therefore treated as broken
//     and replaced, and an OK is believed only if the client is ready when
//     it is handled (which also covers an OK posted from Billing's
//     executor after the disconnect that followed it).
//   * The same late setup can leave a client CONNECTED and ready after the
//     live listener's own setup failed: nothing will answer the live
//     listener OK. Billing posts a listener's OK the moment it sets
//     CONNECTED, so a client seen CONNECTED for OK_GRACE_MS without the
//     live listener's OK is replaced too.
//
// So the identity that matters is the listener registered with the current
// client: the live link. The rules:
//
//   * A listener callback counts only if it comes from the live link,
//     whatever order it arrives in. Replacing the link (startConnection on a
//     DISCONNECTED client, or a new client) is the only thing that makes an
//     older link's callbacks stale. A disconnect does not: the live link may
//     be reconnected by Android.
//   * The live link answering OK starts a connection epoch, whether it was
//     connecting, or down after a disconnect (Android's rebind), or already
//     up (a disconnect we never heard: the old epoch ends first). Each epoch
//     is a full reconnect: products fetched in full, queries sent afresh.
//   * Everything a request learns belongs to the epoch it was sent in: a
//     product fetch, an acknowledgement, a purchases query, and whether Play
//     has loaded the app's products (a CatalogueProof). When the epoch ends,
//     acknowledgements in flight are handed back to be retried, and a fetch
//     in flight stops blocking the next.
//   * startConnection is called only on a DISCONNECTED client, so the link it
//     registers is the one that is bound. A CLOSED client, or an attempt that
//     has not answered in CONNECT_STALE_MS, is replaced with a new client.
//
// Callbacks must arrive in the order Play posted them (see PlayPort).

package ge;

import java.util.HashMap;
import java.util.Map;

final class PlayConnection implements PlayQueryGate.View {
    static final long CONNECT_STALE_MS = 30_000;
    static final long OK_GRACE_MS = 3_000;

    // A listener handed to one client's startConnection. Only this class makes
    // them, and only the latest is live.
    static final class Link {
        final int id;
        final Object client;
        private Link(int id, Object client) { this.id = id; this.client = client; }
        @Override public String toString() { return "link " + id; }
    }

    // Evidence that Play returned this app's product details on connection
    // `epoch` (or that the catalogue is Play's reserved test SKUs, which have
    // none). A purchases query is authoritative only when sent with the proof
    // of the epoch it is sent on. Only this class makes them.
    static final class CatalogueProof {
        final long epoch;
        final boolean reserved;
        private CatalogueProof(long epoch, boolean reserved) { this.epoch = epoch; this.reserved = reserved; }
    }

    enum Phase { NONE, CONNECTING, UP, DOWN }

    // What connect() must do.
    static final int NOTHING = 0;
    static final int START   = 1;   // startConnection(attach(...)) on the current client
    static final int REPLACE = 2;   // endConnection, a new client, then START on it

    // What a listener callback or an observation did. `ended` means an epoch
    // ended: `lostAcks` must be retried. `began` means a new epoch is up.
    static final class Transition {
        boolean stale;
        boolean ended;
        boolean began;
        boolean failed;   // setup answered an error on the live link
        Map<String, String> lostAcks = new HashMap<>();
    }

    private Object client;
    private Link live;
    private int nextLinkId = 1;
    private Phase phase = Phase.NONE;
    private long since;            // when the phase began (staleness of CONNECTING / DOWN)
    private long connectedSince = -1;   // not up, yet the client was seen CONNECTED from then
    private long epochCounter;
    private CatalogueProof proof;  // only while UP, for the current epoch
    private boolean reservedCatalogue;
    private boolean fetchInFlight;
    private final Map<String, String> acksInFlight = new HashMap<>();   // token -> what, for logs

    Phase phase() { return phase; }
    // When connect() must look again even if nothing else asks: an attempt
    // in progress goes stale then. -1 when up or before the first attempt.
    long staleAt() {
        if (phase != Phase.CONNECTING && phase != Phase.DOWN) return -1;
        long at = since + CONNECT_STALE_MS;
        return connectedSince >= 0 ? Math.min(at, connectedSince + OK_GRACE_MS) : at;
    }
    Link live() { return live; }
    boolean isUp() { return phase == Phase.UP; }

    // ── PlayQueryGate.View ─────────────────────────────────────────────
    @Override public long upEpoch() { return phase == Phase.UP ? epochCounter : 0; }
    @Override public CatalogueProof proof() { return proof; }
    @Override public long upSince() { return phase == Phase.UP ? since : 0; }

    // ── Connecting ─────────────────────────────────────────────────────

    // The caller wants a connection; `clientState` is the current client's
    // getConnectionState(). Call clientNotReady first if up and the client is
    // not CONNECTED.
    int plan(long now, int clientState) {
        switch (phase) {
            case UP:
                return NOTHING;
            case NONE:
                return clientState == PlayPort.STATE_DISCONNECTED ? START : REPLACE;
            default:   // CONNECTING, DOWN
                if (clientState == PlayPort.STATE_CLOSED) return REPLACE;
                if (clientState == PlayPort.STATE_DISCONNECTED) { connectedSince = -1; return START; }
                if (clientState == PlayPort.STATE_CONNECTED) {
                    // The live link's OK should be right behind; if it has
                    // not come in OK_GRACE_MS, none is coming.
                    if (connectedSince < 0) connectedSince = now;
                    if (now - connectedSince >= OK_GRACE_MS) return REPLACE;
                } else {
                    connectedSince = -1;
                }
                // CONNECTING (setup in progress), or CONNECTED with the live
                // link's OK still on its way: wait for it, but not for ever.
                return now - since >= CONNECT_STALE_MS ? REPLACE : NOTHING;
        }
    }

    // A new listener for `client`, which the caller passes to its
    // startConnection. It becomes the live link; every older link is stale.
    Link attach(Object client, long now) {
        if (phase == Phase.UP) throw new IllegalStateException("attach while up: end the epoch first");
        this.client = client;
        live = new Link(nextLinkId++, client);
        phase = Phase.CONNECTING;
        since = now;
        connectedSince = -1;
        return live;
    }

    // The current client is being ended (replaced, or shut down). Its links
    // are stale from now on.
    Transition detach(long now) {
        Transition t = new Transition();
        endEpoch(t);
        live = null;
        phase = Phase.NONE;
        since = now;
        connectedSince = -1;
        return t;
    }

    // The live link's onBillingSetupFinished.
    Transition onSetupFinished(Link l, boolean ok, long now) {
        Transition t = new Transition();
        if (l == null || l != live) { t.stale = true; return t; }
        endEpoch(t);   // OK while up: a disconnect we never heard; an error while up: the same
        if (ok) {
            phase = Phase.UP;
            epochCounter++;
            t.began = true;
            if (reservedCatalogue) proof = new CatalogueProof(epochCounter, true);
        } else {
            phase = Phase.DOWN;
            t.failed = true;
        }
        since = now;
        connectedSince = -1;
        return t;
    }

    // The live link's onBillingServiceDisconnected. The link stays live:
    // Android may reconnect it, and its OK then starts a new epoch.
    Transition onServiceDisconnected(Link l, long now) {
        Transition t = new Transition();
        if (l == null || l != live) { t.stale = true; return t; }
        endEpoch(t);
        phase = Phase.DOWN;
        since = now;
        return t;
    }

    // Up, but the client says it is not connected: its disconnect callback is
    // still on its way (or was lost). End the epoch now; the live link stays
    // live, so its reconnect is still heard.
    Transition clientNotReady(long now) {
        Transition t = new Transition();
        if (phase != Phase.UP) return t;
        endEpoch(t);
        phase = Phase.DOWN;
        since = now;
        return t;
    }

    private void endEpoch(Transition t) {
        if (phase != Phase.UP) return;
        t.ended = true;
        proof = null;
        fetchInFlight = false;
        t.lostAcks.putAll(acksInFlight);
        acksInFlight.clear();
        phase = Phase.DOWN;
    }

    // ── Product details ────────────────────────────────────────────────

    boolean fetchInFlight() { return fetchInFlight; }

    // A product-details request is being sent on the current epoch. Returns
    // the epoch, to pass to finishFetch.
    long beginFetch() {
        if (phase != Phase.UP) throw new IllegalStateException("fetch while not up");
        fetchInFlight = true;
        return epochCounter;
    }

    // Its answer arrived. False if its epoch has ended: the answer says
    // nothing about the connection now.
    boolean finishFetch(long epoch) {
        if (epoch == 0 || epoch != upEpoch()) return false;
        fetchInFlight = false;
        return true;
    }

    // Play returned details for a catalogue product, in an answer of `epoch`.
    // True the first time on this epoch: queries become authoritative.
    boolean markCatalogueLoaded(long epoch) {
        if (epoch == 0 || epoch != upEpoch() || proof != null) return false;
        proof = new CatalogueProof(epoch, false);
        return true;
    }

    // The catalogue holds only Play's reserved android.test.* SKUs, for which
    // Play never returns details: their absence says nothing about Play, so
    // every epoch counts as loaded. True if that made the current epoch loaded.
    boolean setReservedCatalogue(boolean reserved) {
        reservedCatalogue = reserved;
        if (!reserved) {
            // A proof that came only from the reservation is no proof for a
            // real catalogue.
            if (proof != null && proof.reserved) proof = null;
            return false;
        }
        if (phase != Phase.UP || proof != null) return false;
        proof = new CatalogueProof(epochCounter, true);
        return true;
    }

    // Which of `skus` to ask Play for: those not fetched yet, or all of them
    // when asked to (a new epoch) or while this epoch has no proof. Without
    // the second rule a fetch that failed or came back empty finds every
    // product "already fetched" on the retry, and the epoch never loads.
    int[] productsToFetch(String[] skus, java.util.Set<String> fetched, boolean all) {
        boolean everything = all || proof == null;
        int[] out = new int[skus.length];
        int n = 0;
        for (int i = 0; i < skus.length; i++) {
            if (everything || !fetched.contains(skus[i])) out[n++] = i;
        }
        return java.util.Arrays.copyOf(out, n);
    }

    // ── Acknowledgements ───────────────────────────────────────────────
    // Play refunds a purchase not acknowledged within three days, so an
    // acknowledgement whose answer is lost with its epoch is handed back (in
    // Transition.lostAcks) to be retried, and its late answer is ignored.

    long beginAck(String token, String what) {
        if (phase != Phase.UP) throw new IllegalStateException("ack while not up");
        acksInFlight.put(token, what);
        return epochCounter;
    }

    boolean finishAck(String token, long epoch) {
        if (epoch == 0 || epoch != upEpoch()) return false;
        return acksInFlight.remove(token) != null;
    }

    boolean ackInFlight(String token) { return acksInFlight.containsKey(token); }
}
