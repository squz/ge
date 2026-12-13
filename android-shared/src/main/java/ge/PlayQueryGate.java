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

package ge;

import java.util.ArrayList;
import java.util.Iterator;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

final class PlayQueryGate {
    static final long HOLD_MS = 10_000;

    static final class Action {
        final long qid;
        final boolean send;           // true: send now; false: fail with `error`
        final boolean authoritative;  // for a send
        final String error;           // for a failure

        private Action(long qid, boolean send, boolean authoritative, String error) {
            this.qid = qid;
            this.send = send;
            this.authoritative = authoritative;
            this.error = error;
        }
        static Action send(long qid, boolean authoritative) { return new Action(qid, true, authoritative, null); }
        static Action fail(long qid, String error) { return new Action(qid, false, false, error); }
    }

    private static final class Query {
        final long parkedAt;
        long holdFrom = -1;   // when it began waiting for products while connected
        long sentAt = -1;
        Query(long parkedAt) { this.parkedAt = parkedAt; }
    }

    private final long timeoutMs;
    private final Map<Long, Query> open = new LinkedHashMap<>();
    private boolean connected;
    private boolean catalogueLoaded;

    PlayQueryGate(long timeoutMs) { this.timeoutMs = timeoutMs; }

    // If details arrived while a provisional request was in flight, the
    // replacement owns this id. Ignore the old callback, including errors.
    boolean accepts(long qid, boolean authoritative) {
        return isSent(qid) && catalogueLoaded == authoritative;
    }
    boolean isOpen(long qid) { return open.containsKey(qid); }
    boolean isSent(long qid) { Query q = open.get(qid); return q != null && q.sentAt >= 0; }

    // Events. Each returns what to do now; call poll(now) again at nextWake().
    List<Action> request(long qid, long now) {
        open.put(qid, new Query(now));
        return poll(now);
    }
    List<Action> setConnected(boolean c, long now) {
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
                out.add(Action.send(qid, true));
                continue;
            }
            if (q.holdFrom < 0) q.holdFrom = now;
            if (now - q.holdFrom >= HOLD_MS) {
                q.sentAt = now;
                out.add(Action.send(qid, false));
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
            if (next < 0 || t < next) next = t;
        }
        return next;
    }
}
