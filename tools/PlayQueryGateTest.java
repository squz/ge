// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Desktop test for android-shared/src/main/java/ge/PlayQueryGate.java
// (🎯T243, 🎯T245). No Android, no JUnit: `make ge/iap-java-test` compiles the
// Play classes with javac and runs this main, which exits non-zero on the
// first failure. The gate reads a real PlayConnection, driven here through its
// own API: the connection is up after the live link's setup OK, down after
// its disconnect, and loaded after a product fetch of the epoch answers.

package ge;

import java.util.List;

public final class PlayQueryGateTest {
    private static final long T = 30_000;   // kQueryTimeoutMs
    private static int checks = 0;

    private static void check(boolean ok, String what) {
        ++checks;
        if (!ok) {
            System.err.println("FAIL: " + what);
            System.exit(1);
        }
    }

    // A PlayConnection and the gate that reads it.
    private static final class Rig {
        final PlayConnection c = new PlayConnection();
        final PlayQueryGate g = new PlayQueryGate(T, c);
        PlayConnection.Link link;
        List<PlayQueryGate.Action> up(long now) {
            if (link == null) link = c.attach("client", now);
            c.onSetupFinished(link, true, now);   // the same link: first setup, or Android's rebind
            return g.poll(now);
        }
        List<PlayQueryGate.Action> down(long now) {
            if (link != null) c.onServiceDisconnected(link, now);
            return g.poll(now);
        }
        List<PlayQueryGate.Action> loaded(long now) {
            long e = c.upEpoch();
            c.beginFetch();
            c.finishFetch(e);
            c.markCatalogueLoaded(e);
            return g.poll(now);
        }
        List<PlayQueryGate.Action> upLoaded(long now) {
            up(now);
            return loaded(now);
        }
    }

    private static boolean sends(List<PlayQueryGate.Action> a, long qid, boolean authoritative) {
        for (PlayQueryGate.Action x : a) if (x.qid == qid && x.send && x.authoritative() == authoritative) return true;
        return false;
    }

    private static int attemptOf(List<PlayQueryGate.Action> a, long qid) {
        for (PlayQueryGate.Action x : a) if (x.qid == qid && x.send) return x.attempt;
        return -1;
    }

    private static boolean fails(List<PlayQueryGate.Action> a, long qid, String contains) {
        for (PlayQueryGate.Action x : a) if (x.qid == qid && !x.send && x.error.contains(contains)) return true;
        return false;
    }

    public static void main(String[] args) {
        // Review finding 2: a query released at 29 s gets its full timeout from
        // the moment it is sent, not what is left of the parked time.
        {
            Rig r = new Rig();
            PlayQueryGate g = r.g;
            check(g.request(1, 0).isEmpty(), "disconnected: parked, nothing sent");
            check(g.poll(28_999).isEmpty(), "still waiting for the connection at 28.999 s");
            check(sends(r.upLoaded(29_000), 1, true), "connected and loaded at 29 s: sent, authoritative");
            check(g.poll(30_000).isEmpty(), "not timed out at 30 s (it was sent at 29 s)");
            check(g.poll(58_999).isEmpty(), "not timed out at 58.999 s");
            check(g.nextWake() == 59_000, "next wake is 29 s + 30 s");
            check(fails(g.poll(59_000), 1, "timed out waiting for Play"), "times out 30 s after it was sent");
            check(!g.isOpen(1), "a timed-out query is closed");
        }
        // The same when the products are what arrives late.
        {
            Rig r = new Rig();
            PlayQueryGate g = r.g;
            r.up(0);
            g.request(2, 0);
            check(g.poll(9_000).isEmpty(), "held for the products before the hold ends");
            check(sends(r.loaded(9_500), 2, true), "products at 9.5 s: sent, authoritative");
            check(g.poll(39_499).isEmpty(), "full timeout from 9.5 s");
            check(fails(g.poll(39_500), 2, "timed out"), "times out at 39.5 s");
        }
        // The fallback is still in flight at 29 s. Details must start a new
        // query immediately. Neither the old answer nor its timer can win.
        {
            Rig r = new Rig();
            PlayQueryGate g = r.g;
            r.up(0);
            g.request(7, 0);
            List<PlayQueryGate.Action> first = g.poll(10_000);
            check(sends(first, 7, false), "sent without details");
            int provisional = attemptOf(first, 7);
            check(g.accepts(7, provisional), "provisional answer accepted before details");
            List<PlayQueryGate.Action> second = r.loaded(29_000);
            check(sends(second, 7, true), "details at 29 s: reissued");
            check(!g.accepts(7, provisional), "late provisional callback cannot finish the replacement");
            check(g.poll(40_000).isEmpty(), "provisional timeout cannot finish the replacement");
            check(g.nextWake() == 59_000, "details reset the deadline");
            check(g.accepts(7, attemptOf(second, 7)) && g.finished(7), "authoritative answer delivered");
            check(g.poll(59_000).isEmpty(), "no second finish");
        }
        // Details that arrive between polls make the provisional send due at
        // once, before the gate has been polled: nextWake says so.
        {
            Rig r = new Rig();
            PlayQueryGate g = r.g;
            r.up(0);
            g.request(20, 0);
            check(sends(g.poll(10_000), 20, false), "provisional send at 10 s");
            long e = r.c.upEpoch();
            r.c.beginFetch();
            r.c.finishFetch(e);
            r.c.markCatalogueLoaded(e);   // no poll yet
            check(g.nextWake() == 0, "the proof makes the reissue due now");
        }
        // Review finding 1: products that never load do not keep the query
        // parked until it times out. After the hold it is sent, not
        // authoritative, so a purchase Play lists still counts.
        {
            Rig r = new Rig();
            PlayQueryGate g = r.g;
            r.up(0);
            check(g.request(3, 1_000).isEmpty(), "held: Play has not loaded the products");
            check(g.nextWake() == 11_000, "the hold runs 10 s from the request");
            check(g.poll(10_999).isEmpty(), "still held at 10.999 s");
            check(sends(g.poll(11_000), 3, false), "sent at 11 s, not authoritative");
            check(g.isSent(3), "marked sent");
            check(g.poll(40_999).isEmpty(), "full timeout from 11 s");
            check(g.finished(3), "an answer closes it");
            check(g.poll(41_000).isEmpty(), "an answered query never times out");
        }
        // Disconnected for the whole timeout: fails, naming the connection.
        {
            Rig r = new Rig();
            r.g.request(4, 0);
            check(fails(r.g.poll(30_000), 4, "billing connection"), "fails after 30 s without a connection");
        }
        // A disconnect during the product hold restarts the hold on reconnect.
        {
            Rig r = new Rig();
            PlayQueryGate g = r.g;
            r.up(0);
            g.request(5, 0);
            r.down(5_000);
            check(r.up(6_000).isEmpty(), "reconnected at 6 s: held again");
            check(g.poll(15_999).isEmpty(), "hold restarted at 6 s");
            check(sends(g.poll(16_000), 5, false), "sent 10 s after the reconnect");
        }
        // The hold belongs to its epoch even when nobody polled while down
        // (Android's rebind of the same listener, between two polls).
        {
            Rig r = new Rig();
            PlayQueryGate g = r.g;
            r.up(0);
            g.request(21, 0);
            r.c.onServiceDisconnected(r.link, 5_000);
            r.c.onSetupFinished(r.link, true, 6_000);   // no poll in between
            check(g.poll(9_999).isEmpty() && g.poll(15_999).isEmpty(), "the hold restarted with the new epoch");
            check(sends(g.poll(16_000), 21, false), "sent 10 s into the new epoch");
        }
        // A late answer for a query that already timed out finds it closed.
        {
            Rig r = new Rig();
            r.upLoaded(0);
            r.g.request(6, 0);
            r.g.poll(30_000);
            check(!r.g.finished(6), "a late answer is not an answer");
        }
        // 🎯T245: a disconnect re-arms a query that was already sent. Play drops
        // the callback of a query in flight when the service dies, so waiting
        // out its timeout (and leaving the reconnect reconcile merged into it)
        // would leave the restore and every buy waiting on it for 30 s.
        {
            Rig r = new Rig();
            PlayQueryGate g = r.g;
            r.upLoaded(0);
            check(sends(g.request(8, 1_000), 8, true), "sent at 1 s");
            check(g.isSent(8), "marked sent");
            check(r.down(5_000).isEmpty(), "disconnect: nothing to do while down");
            check(!g.isSent(8) && g.isOpen(8), "disconnect: the sent query is parked again, not lost");
            check(g.poll(34_999).isEmpty(), "it gets a full timeout to reconnect, from the disconnect");
            check(fails(g.poll(35_000), 8, "billing connection"), "and fails naming the connection if none comes");
        }
        {
            Rig r = new Rig();
            PlayQueryGate g = r.g;
            r.upLoaded(0);
            List<PlayQueryGate.Action> first = g.request(9, 0);
            check(g.accepts(9, attemptOf(first, 9)), "the attempt that is in flight is accepted");
            r.c.onServiceDisconnected(r.link, 5_000);
            check(!g.accepts(9, attemptOf(first, 9)),
                  "once its epoch has ended, not even its own attempt is accepted, before any poll");
            g.poll(5_000);
            check(r.up(8_000).isEmpty(), "reconnect: held until this connection returns details");
            List<PlayQueryGate.Action> again = r.loaded(8_500);
            check(g.isSent(9), "details: the query is sent again");
            check(!g.accepts(9, attemptOf(first, 9)),
                  "a callback from before the disconnect cannot answer or fail the resent query");
            check(g.accepts(9, attemptOf(again, 9)), "the resent attempt answers it");
            check(g.nextWake() == 38_500, "the resent query has its own full timeout (from 8.5 s)");
            check(g.finished(9) && g.poll(38_500).isEmpty(), "answered once");
        }
        // Round-2 blocker: Android reconnects the same listener after a
        // disconnect. That OK is a new epoch: the parked query is sent on it,
        // and the epoch's own details are needed before it is authoritative.
        {
            Rig r = new Rig();
            PlayQueryGate g = r.g;
            r.upLoaded(0);
            g.request(22, 0);
            r.down(1_000);
            check(r.up(1_500).isEmpty(), "the rebind's OK on the same listener: held for this epoch's details");
            check(sends(r.loaded(2_000), 22, true), "and sent once they arrive");
        }
        // 🎯T245: whether Play has loaded the app is a fact about one
        // connection. After a reconnect the old "loaded" must not make the
        // answer authoritative: Play may have restarted and not reloaded the
        // app, and an empty authoritative answer would prune a paid entitlement.
        {
            Rig r = new Rig();
            PlayQueryGate g = r.g;
            r.upLoaded(0);
            check(sends(g.request(10, 0), 10, true), "first connection: loaded, authoritative");
            g.finished(10);
            r.down(60_000);
            r.up(61_000);
            check(g.request(11, 62_000).isEmpty(), "reconnect: held until this connection returns product details");
            check(g.poll(71_999).isEmpty(), "still held at 9.999 s");
            check(sends(g.poll(72_000), 11, false), "no details in 10 s: sent, not authoritative");
        }
        {
            Rig r = new Rig();
            PlayQueryGate g = r.g;
            r.upLoaded(0);
            r.down(10);
            r.up(20);
            g.request(12, 30);
            check(sends(r.loaded(1_000), 12, true), "details on the new connection: authoritative");
        }
        // A catalogue of Play's reserved test SKUs counts as loaded on every
        // epoch, and a second disconnect changes nothing.
        {
            Rig r = new Rig();
            PlayQueryGate g = r.g;
            r.c.setReservedCatalogue(true);
            r.down(1_000);
            r.up(2_000);
            check(sends(g.request(17, 2_000), 17, true), "reserved catalogue: authoritative on the first epoch");
            g.finished(17);
            r.down(3_000);
            r.down(3_500);
            r.up(4_000);
            check(sends(g.request(23, 4_000), 23, true), "and on the next");
        }
        // A query still waiting for products when the connection drops keeps
        // its original clock: the disconnect gives no extra time to a query
        // that was never sent.
        {
            Rig r = new Rig();
            PlayQueryGate g = r.g;
            r.up(0);
            g.request(18, 0);                 // held for products, not sent
            r.down(5_000);
            check(g.poll(29_999).isEmpty(), "still waiting at 29.999 s");
            check(fails(g.poll(30_000), 18, "billing connection"), "fails 30 s after it was asked for, not after the disconnect");
        }
        // The lifetime bound closes a query with a failure, exactly at the
        // bound, and the wake time never runs past it.
        {
            Rig r = new Rig();
            PlayQueryGate g = r.g;
            r.upLoaded(0);
            g.request(19, 0);                 // sent at 0, lifetime ends at 120 s
            r.down(90_000);
            r.upLoaded(100_000);              // sent again at 100 s: its own timeout would be 130 s
            check(g.nextWake() == 120_000, "the wake time is the lifetime bound, not the later send timeout");
            check(g.poll(119_999).isEmpty(), "open at 119.999 s");
            check(fails(g.poll(120_000), 19, "timed out waiting for Play"), "closed with a failure at exactly the bound");
            check(!g.isOpen(19), "and gone");
        }
        // failUnsent (billing setup failed) fails what is not sent and leaves
        // what Play already has in flight to answer or time out.
        {
            Rig r = new Rig();
            PlayQueryGate g = r.g;
            r.upLoaded(0);
            g.request(13, 0);                       // sent
            r.down(1_000);                          // parked again
            g.request(14, 1_500);                   // never sent
            List<PlayQueryGate.Action> failed = g.failUnsent("billing unavailable", 2_000);
            check(fails(failed, 13, "billing unavailable") && fails(failed, 14, "billing unavailable"),
                  "setup failure fails every query that is not in flight, including a re-armed one");
            check(!g.isOpen(13) && !g.isOpen(14), "and closes them");
            Rig h = new Rig();
            h.upLoaded(0);
            h.g.request(15, 0);                     // sent, connection still up
            check(h.g.failUnsent("billing unavailable", 1).isEmpty() && h.g.isSent(15),
                  "a query Play has in flight is left to answer");
            // A send whose epoch ended without a poll is not in flight.
            Rig k = new Rig();
            k.upLoaded(0);
            k.g.request(24, 0);
            k.c.onServiceDisconnected(k.link, 1_000);
            check(fails(k.g.failUnsent("billing unavailable", 1_000), 24, "billing unavailable"),
                  "failUnsent reads the connection: a send on an ended epoch fails too");
        }
        // However the connection flaps, a query closes within a bounded time.
        {
            Rig r = new Rig();
            PlayQueryGate g = r.g;
            r.upLoaded(0);
            g.request(16, 0);
            long t = 0;
            boolean failed = false;
            for (int i = 0; i < 20 && g.isOpen(16); i++) {
                t += 20_000;
                failed |= fails(r.down(t), 16, "timed out waiting for Play");
                t += 5_000;
                failed |= fails(r.up(t), 16, "timed out waiting for Play");
                failed |= fails(r.loaded(t), 16, "timed out waiting for Play");   // each reconnect gets its details and sends again
            }
            check(!g.isOpen(16) && failed && t <= PlayQueryGate.MAX_LIFETIME_TIMEOUTS * T + 25_000,
                  "a flapping connection cannot keep a query open past " + PlayQueryGate.MAX_LIFETIME_TIMEOUTS + " timeouts, and the waiter is told");
        }
        // An authoritative send carries the proof of the epoch it is sent on.
        {
            Rig r = new Rig();
            r.upLoaded(0);
            List<PlayQueryGate.Action> a = r.g.request(25, 0);
            PlayQueryGate.Action x = a.get(0);
            check(x.send && x.proof != null && x.proof.epoch == x.epoch && x.epoch == r.c.upEpoch(),
                  "the proof names the send's own epoch");
        }
        // Defence in depth: a view that offers a proof from another epoch
        // (PlayConnection never does) does not make a send authoritative.
        {
            Rig r = new Rig();
            r.upLoaded(0);
            final PlayConnection.CatalogueProof old = r.c.proof();
            PlayQueryGate g = new PlayQueryGate(T, new PlayQueryGate.View() {
                @Override public long upEpoch() { return old.epoch + 1; }
                @Override public PlayConnection.CatalogueProof proof() { return old; }
                @Override public long upSince() { return 0; }
            });
            check(g.request(26, 0).isEmpty(), "a proof of another epoch is no proof: held");
            check(g.nextWake() == PlayQueryGate.HOLD_MS, "and the wake is the end of the hold, not now");
            check(sends(g.poll(10_000), 26, false), "and sent without authority after the hold");
        }
        System.out.println("PlayQueryGateTest: " + checks + " checks passed");
    }
}
