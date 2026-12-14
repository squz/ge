// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// When a Play purchases query may be sent, and when it has waited too long
// (🎯T243). Plain Java with an explicit clock, so tools/PlayQueryGateTest.java
// pins the timing on a desktop JVM; IapBridge owns one and does what it says.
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
// A query's state belongs to the connection it was sent on (🎯T245). When Play
// disconnects, every query already sent is parked again, because its callback
// may never come; the reconnect sends it afresh with a full timeout. Whether
// Play has loaded the app is also a fact about one connection, so a disconnect
// forgets it and the reconnect needs fresh product details before its answers
// are authoritative. Each send carries an attempt number and a callback is
// accepted only for the attempt that is current, so the dropped callback of an
// earlier connection can neither finish a resent query nor fail it. However
// often the connection flaps, a query is closed within MAX_LIFETIME_TIMEOUTS
// timeouts of being requested.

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

    static final class Action {
        final long qid;
        final boolean send;           // true: send now; false: fail with `error`
        final boolean authoritative;  // for a send
        final int attempt;            // for a send: pass it back to accepts()
        final String error;           // for a failure

        private Action(long qid, boolean send, boolean authoritative, int attempt, String error) {
            this.qid = qid;
            this.send = send;
            this.authoritative = authoritative;
            this.attempt = attempt;
            this.error = error;
        }
        static Action send(long qid, boolean authoritative, int attempt) {
            return new Action(qid, true, authoritative, attempt, null);
        }
        static Action fail(long qid, String error) { return new Action(qid, false, false, 0, error); }
    }

    private static final class Query {
        final long requestedAt;
        long parkedAt;        // when it last began waiting for the connection
        long holdFrom = -1;   // when it began waiting for products while connected
        long sentAt = -1;
        int attempt;          // the number of times it has been sent
        Query(long now) { requestedAt = now; parkedAt = now; }
        long lifetimeEnd(long timeoutMs) { return requestedAt + MAX_LIFETIME_TIMEOUTS * timeoutMs; }
    }

    private final long timeoutMs;
    private final Map<Long, Query> open = new LinkedHashMap<>();
    private boolean connected;
    private boolean catalogueLoaded;

    PlayQueryGate(long timeoutMs) { this.timeoutMs = timeoutMs; }

    // A callback belongs to the attempt that was sent. If the query was sent
    // again since (details arrived while a provisional request was in flight,
    // or the connection dropped), the replacement owns this id. Ignore the old
    // callback, including errors.
    boolean accepts(long qid, int attempt) {
        Query q = open.get(qid);
        return q != null && q.sentAt >= 0 && q.attempt == attempt;
    }
    boolean isOpen(long qid) { return open.containsKey(qid); }
    boolean isSent(long qid) { Query q = open.get(qid); return q != null && q.sentAt >= 0; }

    // Events. Each returns what to do now; call poll(now) again at nextWake().
    List<Action> request(long qid, long now) {
        open.put(qid, new Query(now));
        return poll(now);
    }
    List<Action> setConnected(boolean c, long now) {
        if (!c && connected) {
            // What the old connection promised dies with it: a sent query's
            // callback may never come, and the app's products are no longer
            // known to be loaded.
            for (Query q : open.values()) {
                if (q.sentAt >= 0) q.parkedAt = now;
                q.sentAt = -1;
                q.holdFrom = -1;
            }
            catalogueLoaded = false;
        }
        connected = c;
        return poll(now);
    }
    List<Action> setCatalogueLoaded(long now) {
        if (!catalogueLoaded) {
            // Native coalesces storeReady with the outstanding query. Reissue
            // that query here, keeping the Restore waiter and a fresh deadline.
            for (Query q : open.values()) q.sentAt = -1;
            catalogueLoaded = true;
        }
        return poll(now);
    }
    // The query answered (or the bridge abandoned it). True if it was open.
    boolean finished(long qid) { return open.remove(qid) != null; }

    // Billing setup failed: queries not yet sent fail now rather than at their
    // timeout, so a restore tapped while Play is unavailable answers promptly.
    List<Action> failUnsent(String error) {
        List<Action> out = new ArrayList<>();
        for (Iterator<Map.Entry<Long, Query>> it = open.entrySet().iterator(); it.hasNext();) {
            Map.Entry<Long, Query> en = it.next();
            if (en.getValue().sentAt >= 0) continue;
            it.remove();
            out.add(Action.fail(en.getKey(), error));
        }
        return out;
    }

    List<Action> poll(long now) {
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
            if (!connected) {
                q.holdFrom = -1;
                if (now - q.parkedAt >= timeoutMs) {
                    it.remove();
                    out.add(Action.fail(qid, "timed out waiting for the billing connection"));
                }
                continue;
            }
            if (catalogueLoaded) {
                q.sentAt = now;
                out.add(Action.send(qid, true, ++q.attempt));
                continue;
            }
            if (q.holdFrom < 0) q.holdFrom = now;
            if (now - q.holdFrom >= HOLD_MS) {
                q.sentAt = now;
                out.add(Action.send(qid, false, ++q.attempt));
            }
        }
        return out;
    }

    // The next time poll() may have something to do, or -1 for none.
    long nextWake() {
        long next = -1;
        for (Query q : open.values()) {
            long t;
            if (q.sentAt >= 0) t = q.sentAt + timeoutMs;
            else if (!connected) t = q.parkedAt + timeoutMs;
            else if (catalogueLoaded) t = 0;   // due now
            else t = (q.holdFrom < 0 ? 0 : q.holdFrom + HOLD_MS);
            t = Math.min(t, q.lifetimeEnd(timeoutMs));
            if (next < 0 || t < next) next = t;
        }
        return next;
    }
}
