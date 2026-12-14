// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Desktop test for android-shared/src/main/java/ge/PlayQueryGate.java
// (🎯T243). No Android, no JUnit: `make ge/iap-java-test` compiles both files
// with javac and runs this main, which exits non-zero on the first failure.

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

    private static boolean sends(List<PlayQueryGate.Action> a, long qid, boolean authoritative) {
        for (PlayQueryGate.Action x : a) if (x.qid == qid && x.send && x.authoritative == authoritative) return true;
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
            PlayQueryGate g = new PlayQueryGate(T);
            g.setCatalogueLoaded(0);
            check(g.request(1, 0).isEmpty(), "disconnected: parked, nothing sent");
            check(g.poll(28_999).isEmpty(), "still waiting for the connection at 28.999 s");
            check(sends(g.setConnected(true, 29_000), 1, true), "connected at 29 s: sent, authoritative");
            check(g.poll(30_000).isEmpty(), "not timed out at 30 s (it was sent at 29 s)");
            check(g.poll(58_999).isEmpty(), "not timed out at 58.999 s");
            check(g.nextWake() == 59_000, "next wake is 29 s + 30 s");
            check(fails(g.poll(59_000), 1, "timed out waiting for Play"), "times out 30 s after it was sent");
            check(!g.isOpen(1), "a timed-out query is closed");
        }
        // The same when the products are what arrives late.
        {
            PlayQueryGate g = new PlayQueryGate(T);
            g.setConnected(true, 0);
            g.request(2, 0);
            check(g.poll(9_000).isEmpty(), "held for the products before the hold ends");
            check(sends(g.setCatalogueLoaded(9_500), 2, true), "products at 9.5 s: sent, authoritative");
            check(g.poll(39_499).isEmpty(), "full timeout from 9.5 s");
            check(fails(g.poll(39_500), 2, "timed out"), "times out at 39.5 s");
        }
        // The fallback is still in flight at 29 s. Details must start a new
        // query immediately. Neither the old answer nor its timer can win.
        {
            PlayQueryGate g = new PlayQueryGate(T);
            g.setConnected(true, 0);
            g.request(7, 0);
            List<PlayQueryGate.Action> first = g.poll(10_000);
            check(sends(first, 7, false), "sent without details");
            int provisional = attemptOf(first, 7);
            check(g.accepts(7, provisional), "provisional answer accepted before details");
            List<PlayQueryGate.Action> second = g.setCatalogueLoaded(29_000);
            check(sends(second, 7, true), "details at 29 s: reissued");
            check(!g.accepts(7, provisional), "late provisional callback cannot finish the replacement");
            check(g.poll(40_000).isEmpty(), "provisional timeout cannot finish the replacement");
            check(g.nextWake() == 59_000, "details reset the deadline");
            check(g.accepts(7, attemptOf(second, 7)) && g.finished(7), "authoritative answer delivered");
            check(g.poll(59_000).isEmpty(), "no second finish");
        }
        // Review finding 1: products that never load do not keep the query
        // parked until it times out. After the hold it is sent, not
        // authoritative, so a purchase Play lists still counts.
        {
            PlayQueryGate g = new PlayQueryGate(T);
            g.setConnected(true, 0);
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
            PlayQueryGate g = new PlayQueryGate(T);
            g.request(4, 0);
            check(fails(g.poll(30_000), 4, "billing connection"), "fails after 30 s without a connection");
        }
        // A disconnect during the product hold restarts the hold on reconnect.
        {
            PlayQueryGate g = new PlayQueryGate(T);
            g.setConnected(true, 0);
            g.request(5, 0);
            g.setConnected(false, 5_000);
            check(g.setConnected(true, 6_000).isEmpty(), "reconnected at 6 s: held again");
            check(g.poll(15_999).isEmpty(), "hold restarted at 6 s");
            check(sends(g.poll(16_000), 5, false), "sent 10 s after the reconnect");
        }
        // A late answer for a query that already timed out finds it closed.
        {
            PlayQueryGate g = new PlayQueryGate(T);
            g.setConnected(true, 0);
            g.setCatalogueLoaded(0);
            g.request(6, 0);
            g.poll(30_000);
            check(!g.finished(6), "a late answer is not an answer");
        }
        // 🎯T245: a disconnect re-arms a query that was already sent. Play drops
        // the callback of a query in flight when the service dies, so waiting
        // out its timeout (and leaving the reconnect reconcile merged into it)
        // would leave the restore and every buy waiting on it for 30 s.
        {
            PlayQueryGate g = new PlayQueryGate(T);
            g.setConnected(true, 0);
            g.setCatalogueLoaded(0);
            check(sends(g.request(8, 1_000), 8, true), "sent at 1 s");
            check(g.isSent(8), "marked sent");
            check(g.setConnected(false, 5_000).isEmpty(), "disconnect: nothing to do while down");
            check(!g.isSent(8) && g.isOpen(8), "disconnect: the sent query is parked again, not lost");
            check(g.poll(34_999).isEmpty(), "it gets a full timeout to reconnect, from the disconnect");
            check(fails(g.poll(35_000), 8, "billing connection"), "and fails naming the connection if none comes");
        }
        {
            PlayQueryGate g = new PlayQueryGate(T);
            g.setConnected(true, 0);
            g.setCatalogueLoaded(0);
            List<PlayQueryGate.Action> first = g.request(9, 0);
            check(g.accepts(9, attemptOf(first, 9)), "the attempt that is in flight is accepted");
            g.setConnected(false, 5_000);
            check(!g.accepts(9, attemptOf(first, 9)), "once parked again, not even its own attempt is in flight");
            check(g.setConnected(true, 8_000).isEmpty(), "reconnect: held until this connection returns details");
            List<PlayQueryGate.Action> again = g.setCatalogueLoaded(8_500);
            check(g.isSent(9), "details: the query is sent again");
            check(!g.accepts(9, attemptOf(first, 9)),
                  "a callback from before the disconnect cannot answer or fail the resent query");
            check(g.accepts(9, attemptOf(again, 9)), "the resent attempt answers it");
            check(g.nextWake() == 38_500, "the resent query has its own full timeout (from 8.5 s)");
            check(g.finished(9) && g.poll(38_500).isEmpty(), "answered once");
        }
        // 🎯T245: whether Play has loaded the app is a fact about one
        // connection. After a reconnect the old "loaded" must not make the
        // answer authoritative: Play may have restarted and not reloaded the
        // app, and an empty authoritative answer would prune a paid entitlement.
        {
            PlayQueryGate g = new PlayQueryGate(T);
            g.setConnected(true, 0);
            g.setCatalogueLoaded(0);
            check(sends(g.request(10, 0), 10, true), "first connection: loaded, authoritative");
            g.finished(10);
            g.setConnected(false, 60_000);
            g.setConnected(true, 61_000);
            check(g.request(11, 62_000).isEmpty(), "reconnect: held until this connection returns product details");
            check(g.poll(71_999).isEmpty(), "still held at 9.999 s");
            check(sends(g.poll(72_000), 11, false), "no details in 10 s: sent, not authoritative");
        }
        {
            PlayQueryGate g = new PlayQueryGate(T);
            g.setConnected(true, 0);
            g.setCatalogueLoaded(0);
            g.setConnected(false, 10);
            g.setConnected(true, 20);
            g.request(12, 30);
            check(sends(g.setCatalogueLoaded(1_000), 12, true), "details on the new connection: authoritative");
        }
        // Disconnecting when already disconnected changes nothing: a catalogue
        // of Play's reserved test SKUs counts as loaded before the first
        // connection, and a second "disconnected" must not forget that.
        {
            PlayQueryGate g = new PlayQueryGate(T);
            g.setCatalogueLoaded(0);
            g.setConnected(false, 1_000);
            g.setConnected(true, 2_000);
            check(sends(g.request(17, 2_000), 17, true), "loaded before the first connection stays loaded");
        }
        // A query still waiting for products when the connection drops keeps
        // its original clock: the disconnect gives no extra time to a query
        // that was never sent.
        {
            PlayQueryGate g = new PlayQueryGate(T);
            g.setConnected(true, 0);
            g.request(18, 0);                 // held for products, not sent
            g.setConnected(false, 5_000);
            check(g.poll(29_999).isEmpty(), "still waiting at 29.999 s");
            check(fails(g.poll(30_000), 18, "billing connection"), "fails 30 s after it was asked for, not after the disconnect");
        }
        // The lifetime bound closes a query with a failure, exactly at the
        // bound, and the wake time never runs past it.
        {
            PlayQueryGate g = new PlayQueryGate(T);
            g.setConnected(true, 0);
            g.setCatalogueLoaded(0);
            g.request(19, 0);                 // sent at 0, lifetime ends at 120 s
            g.setConnected(false, 90_000);
            g.setConnected(true, 100_000);
            g.setCatalogueLoaded(100_000);    // sent again at 100 s: its own timeout would be 130 s
            check(g.nextWake() == 120_000, "the wake time is the lifetime bound, not the later send timeout");
            check(g.poll(119_999).isEmpty(), "open at 119.999 s");
            check(fails(g.poll(120_000), 19, "timed out waiting for Play"), "closed with a failure at exactly the bound");
            check(!g.isOpen(19), "and gone");
        }
        // failUnsent (billing setup failed) fails what is not sent and leaves
        // what Play already has in flight to answer or time out.
        {
            PlayQueryGate g = new PlayQueryGate(T);
            g.setConnected(true, 0);
            g.setCatalogueLoaded(0);
            g.request(13, 0);                       // sent
            g.setConnected(false, 1_000);           // parked again
            g.request(14, 1_500);                   // never sent
            List<PlayQueryGate.Action> failed = g.failUnsent("billing unavailable");
            check(fails(failed, 13, "billing unavailable") && fails(failed, 14, "billing unavailable"),
                  "setup failure fails every query that is not in flight, including a re-armed one");
            check(!g.isOpen(13) && !g.isOpen(14), "and closes them");
            PlayQueryGate h = new PlayQueryGate(T);
            h.setConnected(true, 0);
            h.setCatalogueLoaded(0);
            h.request(15, 0);                       // sent, connection still up
            check(h.failUnsent("billing unavailable").isEmpty() && h.isSent(15),
                  "a query Play has in flight is left to answer");
        }
        // However the connection flaps, a query closes within a bounded time.
        {
            PlayQueryGate g = new PlayQueryGate(T);
            g.setConnected(true, 0);
            g.setCatalogueLoaded(0);
            g.request(16, 0);
            long t = 0;
            boolean failed = false;
            for (int i = 0; i < 20 && g.isOpen(16); i++) {
                t += 20_000;
                failed |= fails(g.setConnected(false, t), 16, "timed out waiting for Play");
                t += 5_000;
                failed |= fails(g.setConnected(true, t), 16, "timed out waiting for Play");
                failed |= fails(g.setCatalogueLoaded(t), 16, "timed out waiting for Play");   // each reconnect gets its details and sends again
            }
            check(!g.isOpen(16) && failed && t <= PlayQueryGate.MAX_LIFETIME_TIMEOUTS * T + 25_000,
                  "a flapping connection cannot keep a query open past " + PlayQueryGate.MAX_LIFETIME_TIMEOUTS + " timeouts, and the waiter is told");
        }
        System.out.println("PlayQueryGateTest: " + checks + " checks passed");
    }
}
