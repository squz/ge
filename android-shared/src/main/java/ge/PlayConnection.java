// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// The Play Billing connection, as one state machine with one owner (🎯T245).
// Plain Java, so tools/PlayConnectionTest.java and the property tests in
// tools/PlayBillingPropertyTest.java run it on a desktop JVM.
//
// THE INVARIANT: a BillingClient's connection lifecycle is single-use. Each
// client gets exactly one startConnection, with one listener (its Link), when
// it is new; it is never started again. To connect again the client is ended
// (endConnection) and a new one is made. PlayBillingCore has one
// startConnection call, on the line after it makes the client, and attach()
// below refuses a client it has already made a link for.
//
// Why that rule, and not a narrower one. Play Billing 8 (billing-8.0.0 and
// 8.3.0, read from the AAR's bytecode: BillingClientImpl.startConnection is
// zzbi in 8.3.0, its ServiceConnection is zzbw) keeps a client's state in
// three fields: the state (zzb), the service binder (zzi) and the bound
// ServiceConnection with its listener (zzj). They are written by three
// parties: the caller's thread, Android's ServiceConnection callbacks, and a
// setup task that every onServiceConnected submits to Billing's executor. A
// second startConnection on a used client reads those fields while the first
// connection's callbacks and setup tasks can still write them, so what it
// does depends on where they are:
//
//   * offset 8, under the lock: the client is ready (CONNECTED with a binder
//     and a ServiceConnection). The NEW listener is called with OK at once,
//     synchronously, and the OLD ServiceConnection, with the old listener,
//     stays bound. Every later disconnect and reconnect goes to the old
//     listener. A rebind's setup task makes a DISCONNECTED client ready
//     without the caller's thread doing anything, so reading the state first
//     cannot rule this out (review round 5: the bridge went up on the new
//     listener, kept a catalogue proof through a Play restart it never
//     heard of, and an unloaded Play's empty answer pruned a paid product).
//   * CONNECTING: the new listener gets an error; the attempt in progress
//     answers the old one.
//   * otherwise it unbinds the old ServiceConnection, drops the lock around
//     queryIntentServices, and binds the new one unless the state has become
//     CONNECTED meanwhile (offset 342). A setup task of the old, now unbound
//     connection can do that (zzam checks only for CLOSED): the new listener
//     gets OK and nothing is bound at all, so no callback ever comes (review
//     round 4). The same late task can fail instead and set DISCONNECTED
//     (zzal) under a connection that is up, with no callback to anyone.
//
// Rounds 3, 4 and 5 were that one race entered at three points. Each is a
// first connection's leftovers meeting a second startConnection, and no check
// made before the call can close them, because Billing's own threads run
// between the check and the call. With one startConnection per client there
// are no leftovers:
//
//   * A new client has no binder, no ServiceConnection and no task on any
//     thread, so its startConnection takes the plain path: bind the one
//     ServiceConnection the client will ever have, carrying the one listener.
//     Client, ServiceConnection and Link are then one-to-one for good.
//   * So "the client is ready" means ready on that ServiceConnection, and a
//     callback from the live link comes from the connection the current
//     client is bound with. Every death of that connection is reported to
//     the live link, so an epoch (and its CatalogueProof) cannot outlive it.
//   * endConnection sets CLOSED for good. A CLOSED client's
//     ServiceConnection callbacks and setup tasks return without touching
//     state or calling the listener (zzbw.onServiceConnected,
//     onServiceDisconnected, zza and zzg all check for CLOSED first), and a
//     callback already on its way arrives on a link that is no longer live.
//     Nothing of a replaced client can reach its successor.
//
// What a single-use client still does by itself, and what it means here:
//
//   * onServiceDisconnected (Play's process died or restarted) sets the
//     client DISCONNECTED and calls the listener's
//     onBillingServiceDisconnected, but does not unbind. When Play comes back
//     Android reconnects that same ServiceConnection: setup runs again and
//     the SAME listener gets onBillingSetupFinished (OK, or an error). The
//     link stays live across this, and nothing here calls startConnection
//     for it: the live link's own OK starts the next epoch.
//   * onBindingDied unbinds, sets DISCONNECTED and calls the listener's
//     onBillingServiceDisconnected; no reconnect follows.
//   * The setup task calls the listener from Billing's executor, so a
//     setup's OK can arrive after the disconnect that followed it. An OK is
//     believed only if the client is ready when it is handled.
//
// The rules:
//
//   * A listener callback counts only if it comes from the live link,
//     whatever order it arrives in. Only replacing the client makes a link
//     stale. A disconnect does not: Android may reconnect the live link.
//   * The live link answering OK starts a connection epoch, whether it was
//     connecting, or down after a disconnect (Android's rebind), or already
//     up (a disconnect we never heard: the old epoch ends first). Each epoch
//     is a full reconnect: products fetched in full, queries sent afresh.
//   * Everything a request learns belongs to the epoch it was sent in: a
//     product fetch, an acknowledgement, a purchases query, and whether Play
//     has loaded the app's products (a CatalogueProof). When the epoch ends,
//     acknowledgements in flight are handed back to be retried, and a fetch
//     in flight stops blocking the next.
//   * When the caller wants a connection and the client is not connected or
//     connecting (DISCONNECTED or CLOSED), or its attempt has not answered in
//     CONNECT_STALE_MS, the client is replaced. Replacing is always safe; it
//     costs a bind. A rebind in progress is abandoned with its client.
//
// Kept although a single-use client cannot get there by the bytecode read
// above: a CONNECTED client that is not ready is replaced; a client seen
// CONNECTED for OK_GRACE_MS with no OK to the live link is replaced; and
// PlayBillingCore looks at the client every HEALTH_CHECK_MS while up in the
// foreground. They cover a lost callback and Billing versions not read.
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
    static final int START   = 1;   // no client has been started yet: make one and start it
    static final int REPLACE = 2;   // endConnection on this client, then make one and start it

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
    // getConnectionState() (ignored before the first client exists). Call
    // clientNotReady first if up and the client is not CONNECTED.
    int plan(long now, int clientState) {
        switch (phase) {
            case UP:
                return NOTHING;
            case NONE:
                return START;
            default:   // CONNECTING, DOWN
                // A started client is never started again (single use). One
                // that is not connected or connecting is replaced, whatever
                // may be on its way: the attempt failed, or the connection
                // dropped and no rebind has brought it back yet.
                if (clientState == PlayPort.STATE_CLOSED || clientState == PlayPort.STATE_DISCONNECTED) return REPLACE;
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

    // The listener for a new `client`, which the caller passes to its one
    // startConnection. It becomes the live link; every older link is stale.
    Link attach(Object client, long now) {
        if (phase == Phase.UP) throw new IllegalStateException("attach while up: end the epoch first");
        if (client == null || client == this.client) {
            throw new IllegalStateException("single use: this client has had its startConnection");
        }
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
        connectedSince = -1;   // CONNECTED was seen on the connection that just dropped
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
