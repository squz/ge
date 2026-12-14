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
            check(sends(g.poll(10_000), 7, false), "sent without details");
            check(g.accepts(7, false), "provisional answer accepted before details");
            check(sends(g.setCatalogueLoaded(29_000), 7, true), "details at 29 s: reissued");
            check(!g.accepts(7, false), "late provisional callback cannot finish the replacement");
            check(g.poll(40_000).isEmpty(), "provisional timeout cannot finish the replacement");
            check(g.nextWake() == 59_000, "details reset the deadline");
            check(g.accepts(7, true) && g.finished(7), "authoritative answer delivered");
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
        System.out.println("PlayQueryGateTest: " + checks + " checks passed");
    }
}
