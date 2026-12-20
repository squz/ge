// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// When a Play purchases query may be sent, and when it has waited too long
// (🎯T243). Plain Java with an explicit clock, so tools/PlayQueryGateTest.java
// pins the timing on a desktop JVM; PlayBillingCore owns one and does what it says.
//
// A query native asks for is parked until it can be sent:
//
//   * Not connected: it waits for the connection, up to the query timeout,
//     and then fails ("timed out waiting for the billing connection").
//   * Connected, and Play has returned details for the app's products: it is
//     sent at once and its answer is authoritative.
//   * Connected, but Play has not loaded the app's products yet (right after
//     an install it answers PRODUCT_NOT_FOUND and an empty purchase list):
//     it waits up to HOLD_MS for the products, then is sent anyway, marked
//     not authoritative. Native then lets the answer add entitlements but not
//     remove them (iap_ledger.h, QueryTrust), so "unknown" never wipes a
//     purchase and a listed purchase is never ignored.
//
// The query timeout runs from the moment a query is sent, not from when it
// was parked: a query released at 29 s still gets its full time.
//
// A query's state belongs to the connection epoch it was sent on (🎯T245).
// The gate keeps no copy of the connection: it reads PlayConnection (View) on
// every call, so it cannot disagree with it. A query sent on an epoch that has
// ended is parked again, because its callback may never come, and the next
// epoch sends it afresh with a full timeout. A callback is accepted only for
// the attempt that is current and only while its epoch is, so a dropped
// connection's late callback can neither finish a resent query nor fail it.
// A send is authoritative only with the CatalogueProof of the epoch it is
// sent on: there is no other way to make one. However often the connection
// flaps, a query is closed within MAX_LIFETIME_TIMEOUTS timeouts of being
// requested.

package ge;

import java.util.ArrayList;
import java.util.Iterator;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

final class PlayQueryGate {
    static final long HOLD_MS = 10_000;
    // A query is never open longer than this many timeouts, whatever the
    // connection does in between.
    static final int MAX_LIFETIME_TIMEOUTS = 4;

    // The connection, as the gate sees it. PlayConnection is the only real one.
    interface View {
        long upEpoch();                          // the epoch that is up, 0 when not connected
        long upSince();                          // when that epoch began
        PlayConnection.CatalogueProof proof();   // this epoch's, or null
    }

    static final class Action {
        final long qid;
        final boolean send;           // true: send now; false: fail with `error`
        final long epoch;             // for a send: the epoch it is sent on
        final PlayConnection.CatalogueProof proof;   // for a send: non-null makes it authoritative
        final int attempt;            // for a send: pass it back to accepts()
        final String error;           // for a failure

        private Action(long qid, boolean send, long epoch, PlayConnection.CatalogueProof proof, int attempt, String error) {
            this.qid = qid;
            this.send = send;
            this.epoch = epoch;
            this.proof = proof;
            this.attempt = attempt;
            this.error = error;
        }
        boolean authoritative() { return proof != null; }
        static Action fail(long qid, String error) { return new Action(qid, false, 0, null, 0, error); }
    }

    private static final class Query {
        final long requestedAt;
        long parkedAt;        // when it last began waiting for the connection
        long holdFrom = -1;   // when it began waiting for products while connected
        long holdEpoch;       // the epoch that hold belongs to
        long sentAt = -1;
        long sentEpoch;       // the epoch of the send in flight
        boolean sentWithProof;
        int attempt;          // the number of times it has been sent
        Query(long now) { requestedAt = now; parkedAt = now; }
        long lifetimeEnd(long timeoutMs) { return requestedAt + MAX_LIFETIME_TIMEOUTS * timeoutMs; }
    }

    private final long timeoutMs;
    private final View view;
    private final Map<Long, Query> open = new LinkedHashMap<>();

    PlayQueryGate(long timeoutMs, View view) { this.timeoutMs = timeoutMs; this.view = view; }

    // A callback belongs to the attempt that was sent, on an epoch that is
    // still up. If the query was sent again since (details arrived while a
    // provisional request was in flight, or the epoch ended), the replacement
    // owns this id. Ignore the old callback, including errors.
    boolean accepts(long qid, int attempt) {
        Query q = open.get(qid);
        return q != null && q.sentAt >= 0 && q.attempt == attempt
                && q.sentEpoch != 0 && q.sentEpoch == view.upEpoch();
    }
    boolean isOpen(long qid) { return open.containsKey(qid); }
    boolean isSent(long qid) { Query q = open.get(qid); return q != null && q.sentAt >= 0; }

    // Events. Each returns what to do now; call poll(now) again at nextWake(),
    // and after every change to the connection.
    List<Action> request(long qid, long now) {
        open.put(qid, new Query(now));
        return poll(now);
    }
    // The query answered (or the bridge abandoned it). True if it was open.
    boolean finished(long qid) { return open.remove(qid) != null; }

    // Billing setup failed: queries not yet sent fail now rather than at their
    // timeout, so a restore tapped while Play is unavailable answers promptly.
    List<Action> failUnsent(String error, long now) {
        reconcile(now);
        List<Action> out = new ArrayList<>();
        for (Iterator<Map.Entry<Long, Query>> it = open.entrySet().iterator(); it.hasNext();) {
            Map.Entry<Long, Query> en = it.next();
            if (en.getValue().sentAt >= 0) continue;
            it.remove();
            out.add(Action.fail(en.getKey(), error));
        }
        return out;
    }

    // What the connection's present state means for each query: a send on an
    // epoch that has ended is parked again, a provisional send is replaced
    // once this epoch has its proof, and a hold belongs to one epoch.
    private void reconcile(long now) {
        long epoch = view.upEpoch();
        PlayConnection.CatalogueProof proof = view.proof();
        for (Query q : open.values()) {
            if (q.sentAt >= 0 && q.sentEpoch != epoch) {
                q.sentAt = -1;
                q.parkedAt = now;
            }
            if (q.sentAt >= 0 && !q.sentWithProof && proof != null) q.sentAt = -1;
            if (q.holdFrom >= 0 && q.holdEpoch != epoch) q.holdFrom = -1;
        }
    }

    List<Action> poll(long now) {
        reconcile(now);
        long epoch = view.upEpoch();
        PlayConnection.CatalogueProof proof = view.proof();
        if (proof != null && proof.epoch != epoch) proof = null;   // a proof is good for its own epoch only
        List<Action> out = new ArrayList<>();
        for (Iterator<Map.Entry<Long, Query>> it = open.entrySet().iterator(); it.hasNext();) {
            Map.Entry<Long, Query> en = it.next();
            long qid = en.getKey();
            Query q = en.getValue();
            if (now >= q.lifetimeEnd(timeoutMs)) {
                it.remove();
                out.add(Action.fail(qid, "timed out waiting for Play"));
                continue;
            }
            if (q.sentAt >= 0) {
                if (now - q.sentAt >= timeoutMs) {
                    it.remove();
                    out.add(Action.fail(qid, "timed out waiting for Play"));
                }
                continue;
            }
            if (epoch == 0) {
                if (now - q.parkedAt >= timeoutMs) {
                    it.remove();
                    out.add(Action.fail(qid, "timed out waiting for the billing connection"));
                }
                continue;
            }
            if (proof != null) {
                out.add(send(qid, q, now, epoch, proof));
                continue;
            }
            if (q.holdFrom < 0) {
                // The hold runs from the request or from the epoch's start,
                // whichever is later, however late the gate is polled.
                q.holdFrom = Math.max(q.requestedAt, Math.min(now, view.upSince()));
                q.holdEpoch = epoch;
            }
            if (now - q.holdFrom >= HOLD_MS) out.add(send(qid, q, now, epoch, null));
        }
        return out;
    }

    private static Action send(long qid, Query q, long now, long epoch, PlayConnection.CatalogueProof proof) {
        q.sentAt = now;
        q.sentEpoch = epoch;
        q.sentWithProof = proof != null;
        return new Action(qid, true, epoch, proof, ++q.attempt, null);
    }

    // The next time poll() may have something to do, or -1 for none.
    long nextWake() {
        long epoch = view.upEpoch();
        PlayConnection.CatalogueProof proof = view.proof();
        if (proof != null && proof.epoch != epoch) proof = null;
        long next = -1;
        for (Query q : open.values()) {
            long t;
            boolean sentLive = q.sentAt >= 0 && q.sentEpoch == epoch
                    && (q.sentWithProof || proof == null);
            if (sentLive) t = q.sentAt + timeoutMs;
            else if (q.sentAt >= 0) t = 0;            // due now: its epoch ended, or its proof arrived
            else if (epoch == 0) t = q.parkedAt + timeoutMs;
            else if (proof != null) t = 0;            // due now
            else t = (q.holdFrom < 0 || q.holdEpoch != epoch ? 0 : q.holdFrom + HOLD_MS);
            t = Math.min(t, q.lifetimeEnd(timeoutMs));
            if (next < 0 || t < next) next = t;
        }
        return next;
    }
}
