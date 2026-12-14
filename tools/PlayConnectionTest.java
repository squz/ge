// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Desktop test for android-shared/src/main/java/ge/PlayConnection.java
// (🎯T245): the Play connection's state machine. `make ge/iap-java-test`
// compiles and runs it with the other Play tests; it exits non-zero on the
// first failure. tools/PlayBillingPropertyTest.java drives the same class
// through PlayBillingCore against a fake BillingClient.

package ge;

import java.util.HashSet;
import java.util.Set;

public final class PlayConnectionTest {
    private static int checks = 0;

    private static void check(boolean ok, String what) {
        ++checks;
        if (!ok) {
            System.err.println("FAIL: " + what);
            System.exit(1);
        }
    }

    private static final int DISC = PlayPort.STATE_DISCONNECTED;
    private static final int CONNECTING = PlayPort.STATE_CONNECTING;
    private static final int CONNECTED = PlayPort.STATE_CONNECTED;
    private static final int CLOSED = PlayPort.STATE_CLOSED;

    public static void main(String[] args) {
        // What connect() does, by phase and by the client's own state. A
        // client is started once, when new: whatever state a started client
        // is in, the answer is never to start it again.
        {
            PlayConnection c = new PlayConnection();
            check(c.plan(0, DISC) == PlayConnection.START, "no client yet: start one");
            check(c.plan(0, CLOSED) == PlayConnection.START && c.plan(0, CONNECTED) == PlayConnection.START,
                  "before the first client there is no state to look at");
            PlayConnection.Link l = c.attach("c1", 0);
            check(c.phase() == PlayConnection.Phase.CONNECTING && c.live() == l, "attached: connecting, live");
            check(c.plan(1_000, CONNECTING) == PlayConnection.NOTHING, "an attempt in progress: not another");
            check(c.plan(1_000, CONNECTED) == PlayConnection.NOTHING, "connected, its OK on the way: wait");
            check(c.plan(29_999, CONNECTING) == PlayConnection.NOTHING, "still waiting at 29.999 s");
            check(c.plan(30_000, CONNECTING) == PlayConnection.REPLACE, "never answered in 30 s: a new client");
            check(c.plan(1_000, DISC) == PlayConnection.REPLACE,
                  "the attempt failed at once (its error on the way): a new client, never a second start");
            check(c.plan(1_000, CLOSED) == PlayConnection.REPLACE, "an ended client is never reused");
            c.onSetupFinished(l, true, 2_000);
            check(c.isUp() && c.plan(2_000, CONNECTED) == PlayConnection.NOTHING, "up: nothing to do");
        }
        // Single use (review 5). After the first attach, no phase and no
        // client state makes plan() ask for a start, and attach() refuses a
        // client it has made a link for: connecting, down, or ended.
        {
            PlayConnection c = new PlayConnection();
            Object c1 = new Object();
            PlayConnection.Link l = c.attach(c1, 0);
            int[] states = {DISC, CONNECTING, CONNECTED, CLOSED};
            for (int st : states) check(c.plan(10, st) != PlayConnection.START, "connecting, state " + st + ": no second start");
            boolean threw = false;
            try { c.attach(c1, 20); } catch (IllegalStateException e) { threw = true; }
            check(threw && c.live() == l, "a client that is connecting is not attached again");
            c.onSetupFinished(l, false, 30);
            for (int st : states) check(c.plan(40, st) != PlayConnection.START, "down after a failed setup, state " + st + ": no second start");
            check(c.plan(40, DISC) == PlayConnection.REPLACE, "down and disconnected: replace");
            threw = false;
            try { c.attach(c1, 50); } catch (IllegalStateException e) { threw = true; }
            check(threw, "a client that is down is not attached again");
            c.onSetupFinished(l, true, 60);
            c.onServiceDisconnected(l, 70);
            for (int st : states) check(c.plan(80, st) != PlayConnection.START, "down after a disconnect, state " + st + ": no second start");
            check(c.plan(80, DISC) == PlayConnection.REPLACE, "disconnected and no rebind yet: replace, not restart");
            c.detach(90);
            threw = false;
            try { c.attach(c1, 100); } catch (IllegalStateException e) { threw = true; }
            check(threw, "an ended client is not attached again");
            threw = false;
            try { c.attach(null, 100); } catch (IllegalStateException e) { threw = true; }
            check(threw, "no client, no link");
            PlayConnection.Link m = c.attach(new Object(), 110);
            check(m != l && c.live() == m && c.onSetupFinished(l, true, 120).stale, "a new client attaches; the old link is stale");
        }
        // The live link is the only one whose callbacks count, in any order.
        // Attaching a new link (a new client, or a DISCONNECTED one) makes the
        // old one stale; nothing else does.
        {
            PlayConnection c = new PlayConnection();
            PlayConnection.Link a = c.attach("c1", 0);
            PlayConnection.Link b = c.attach("c2", 30_000);   // a hung attempt replaced
            check(a != b && c.live() == b, "the replacement is live");
            check(c.onSetupFinished(a, true, 30_001).stale, "the hung client's late OK is stale");
            check(!c.isUp() && c.phase() == PlayConnection.Phase.CONNECTING, "and changes nothing");
            check(c.onServiceDisconnected(a, 30_002).stale, "so is its disconnect");
            check(c.phase() == PlayConnection.Phase.CONNECTING, "the new attempt is still connecting");
            check(c.onSetupFinished(null, true, 30_003).stale, "no link, no answer");
            PlayConnection.Transition t = c.onSetupFinished(b, true, 31_000);
            check(!t.stale && t.began && c.isUp() && c.upEpoch() > 0, "the live link's OK: up, a new epoch");
            check(c.onServiceDisconnected(a, 31_001).stale && c.isUp(), "a stale disconnect cannot take it down");
        }
        // Round-2 blocker: Billing 8's onServiceDisconnected does not unbind;
        // Android reconnects the same binding and calls the SAME listener's
        // onBillingSetupFinished. That OK is a reconnect, not stale, and the
        // next real disconnect is heard.
        {
            PlayConnection c = new PlayConnection();
            PlayConnection.Link l = c.attach("c1", 0);
            c.onSetupFinished(l, true, 0);
            long e1 = c.upEpoch();
            PlayConnection.Transition d = c.onServiceDisconnected(l, 1_000);
            check(!d.stale && d.ended && !c.isUp() && c.upEpoch() == 0, "disconnect: the epoch ends");
            check(c.live() == l, "the listener stays live: Android may reconnect it");
            check(c.plan(1_200, CONNECTED) == PlayConnection.NOTHING,
                  "the client reconnected and its OK is on the way: no new listener (it would not be bound)");
            PlayConnection.Transition up = c.onSetupFinished(l, true, 1_300);
            check(!up.stale && up.began && c.isUp(), "the rebind's OK on the same listener: up again");
            check(c.upEpoch() != e1 && c.upEpoch() > e1, "as a new epoch");
            PlayConnection.Transition d2 = c.onServiceDisconnected(l, 5_000);
            check(!d2.stale && d2.ended && !c.isUp(), "and the next disconnect is heard");
            check(c.plan(6_000, DISC) == PlayConnection.REPLACE, "no rebind came: a new client");
        }
        // Review 4 unit gaps: a failed first setup leaves the connection down
        // (and stale-checked), and clientNotReady does nothing unless up.
        {
            PlayConnection c = new PlayConnection();
            PlayConnection.Link l = c.attach("c1", 100);
            check(c.staleAt() == 100 + PlayConnection.CONNECT_STALE_MS, "connecting: stale 30 s after the attempt");
            check(!c.clientNotReady(200).ended && c.phase() == PlayConnection.Phase.CONNECTING,
                  "clientNotReady while connecting changes nothing");
            PlayConnection.Transition t = c.onSetupFinished(l, false, 300);
            check(t.failed && !t.ended && c.phase() == PlayConnection.Phase.DOWN, "a failed setup: down");
            check(c.staleAt() == 300 + PlayConnection.CONNECT_STALE_MS, "down: stale 30 s after it went down");
            c.onSetupFinished(l, true, 400);
            check(c.staleAt() == -1, "up: no stale check");
        }
        // Review 4: not up, and the client is CONNECTED, but the live link's
        // OK never comes (its own setup failed; a late setup on an unbound
        // binding set CONNECTED). Wait OK_GRACE_MS, then replace.
        {
            PlayConnection c = new PlayConnection();
            PlayConnection.Link l = c.attach("c1", 0);
            c.onSetupFinished(l, false, 1_000);
            check(c.plan(1_100, CONNECTED) == PlayConnection.NOTHING, "connected after a failed setup: wait for an OK");
            check(c.staleAt() == 1_100 + PlayConnection.OK_GRACE_MS, "but only OK_GRACE_MS");
            check(c.plan(1_100 + PlayConnection.OK_GRACE_MS - 1, CONNECTED) == PlayConnection.NOTHING, "still waiting");
            check(c.plan(1_100 + PlayConnection.OK_GRACE_MS, CONNECTED) == PlayConnection.REPLACE, "no OK came: replace");
            check(c.plan(5_000, CONNECTING) == PlayConnection.NOTHING && c.staleAt() == 1_000 + PlayConnection.CONNECT_STALE_MS,
                  "a client no longer CONNECTED starts the grace afresh");
        }
        // Review 5 nits: the grace belongs to one sighting of CONNECTED. A
        // setup answer on the live link (OK or an error) and a disconnect
        // both end it, so a later wait for an OK is not cut short by it.
        {
            PlayConnection c = new PlayConnection();
            PlayConnection.Link l = c.attach("c1", 0);
            check(c.plan(1_000, CONNECTED) == PlayConnection.NOTHING && c.staleAt() == 1_000 + PlayConnection.OK_GRACE_MS,
                  "connecting and seen CONNECTED: the grace runs");
            c.onSetupFinished(l, false, 1_500);
            check(c.staleAt() == 1_500 + PlayConnection.CONNECT_STALE_MS, "a setup error ends the grace");
            check(c.plan(1_000 + PlayConnection.OK_GRACE_MS, CONNECTING) == PlayConnection.NOTHING, "and the old sighting replaces nothing");
            check(c.plan(5_000, CONNECTED) == PlayConnection.NOTHING && c.staleAt() == 5_000 + PlayConnection.OK_GRACE_MS,
                  "seen CONNECTED again: a new grace");
            c.onSetupFinished(l, true, 5_100);
            c.onServiceDisconnected(l, 9_000);
            check(c.staleAt() == 9_000 + PlayConnection.CONNECT_STALE_MS, "an OK ended that grace: down later, only the 30 s applies");
            check(c.plan(9_500, CONNECTED) == PlayConnection.NOTHING && c.staleAt() == 9_500 + PlayConnection.OK_GRACE_MS,
                  "the rebind is seen CONNECTED: the grace runs");
            c.onServiceDisconnected(l, 9_505);
            check(c.staleAt() == 9_505 + PlayConnection.CONNECT_STALE_MS, "a disconnect ends the grace");
            check(c.plan(9_500 + PlayConnection.OK_GRACE_MS + 5, CONNECTED) == PlayConnection.NOTHING,
                  "the next rebind's OK gets its own grace, not what was left of the last one");
            check(c.staleAt() == 9_500 + PlayConnection.OK_GRACE_MS + 5 + PlayConnection.OK_GRACE_MS, "counted from when it was seen");
        }
        // A setup error on a rebind, and an OK while already up (a disconnect
        // never heard), both end the epoch.
        {
            PlayConnection c = new PlayConnection();
            PlayConnection.Link l = c.attach("c1", 0);
            c.onSetupFinished(l, true, 0);
            long e1 = c.upEpoch();
            long g = c.beginAck("tok", "[pro]");
            PlayConnection.Transition again = c.onSetupFinished(l, true, 1_000);
            check(again.ended && again.began && c.upEpoch() > e1, "OK while up: the old epoch ends, a new one begins");
            check(again.lostAcks.containsKey("tok") && !c.finishAck("tok", g), "and its acknowledgement is handed back");
            PlayConnection.Transition err = c.onSetupFinished(l, false, 2_000);
            check(err.ended && err.failed && !c.isUp(), "an error while up: down");
            check(c.onSetupFinished(l, false, 3_000).failed && !c.onSetupFinished(l, false, 3_000).ended,
                  "an error while down: still down, no epoch to end");
        }
        // Up, but the client says it is not connected: its disconnect callback
        // is still on its way. The epoch ends now and the link stays live.
        {
            PlayConnection c = new PlayConnection();
            PlayConnection.Link l = c.attach("c1", 0);
            c.onSetupFinished(l, true, 0);
            c.beginAck("tok", "[pro]");
            PlayConnection.Transition t = c.clientNotReady(1_000);
            check(t.ended && t.lostAcks.size() == 1 && !c.isUp() && c.live() == l, "ended, acks handed back, link live");
            check(!c.clientNotReady(1_001).ended, "only once");
            check(!c.onServiceDisconnected(l, 1_002).ended, "its disconnect then arrives: nothing more to end");
            check(c.onSetupFinished(l, true, 1_500).began, "and its reconnect is heard");
        }
        // detach (a client ended, or shutdown) ends the epoch and every link.
        {
            PlayConnection c = new PlayConnection();
            PlayConnection.Link l = c.attach("c1", 0);
            c.onSetupFinished(l, true, 0);
            c.beginAck("tok", "[pro]");
            PlayConnection.Transition t = c.detach(10);
            check(t.ended && t.lostAcks.size() == 1, "detach: epoch ended, ack handed back");
            check(c.live() == null && c.phase() == PlayConnection.Phase.NONE, "no live link");
            check(c.onSetupFinished(l, true, 11).stale, "the ended client's callbacks are stale");
            boolean threw = false;
            PlayConnection.Link m = c.attach("c2", 12);
            c.onSetupFinished(m, true, 12);
            try { c.attach("c3", 13); } catch (IllegalStateException e) { threw = true; }
            check(threw, "attaching while up is a bug: the epoch must end first");
        }
        // Product fetches belong to their epoch: a fetch lost with its
        // connection must not block the next, and its late answer is ignored.
        {
            PlayConnection c = new PlayConnection();
            PlayConnection.Link l = c.attach("c1", 0);
            c.onSetupFinished(l, true, 0);
            long g1 = c.beginFetch();
            check(c.fetchInFlight(), "fetch in flight");
            c.onServiceDisconnected(l, 1);
            check(!c.fetchInFlight(), "disconnect: the lost fetch no longer blocks");
            c.onSetupFinished(l, true, 2);   // rebind
            long g2 = c.beginFetch();
            check(!c.finishFetch(g1), "a late answer from the old epoch is ignored");
            check(c.fetchInFlight(), "and does not touch the new fetch");
            check(!c.markCatalogueLoaded(g1), "nor can it prove the new epoch loaded");
            check(c.finishFetch(g2) && !c.fetchInFlight(), "the new fetch answers");
            check(c.markCatalogueLoaded(g2) && c.proof() != null && c.proof().epoch == c.upEpoch(),
                  "its details prove this epoch loaded");
            check(!c.markCatalogueLoaded(g2), "once");
            c.onServiceDisconnected(l, 3);
            check(c.proof() == null, "a disconnect forgets it");
            check(!c.finishFetch(0), "epoch 0 is never current");
            boolean threw = false;
            try { c.beginFetch(); } catch (IllegalStateException e) { threw = true; }
            check(threw, "no fetch is sent while down");
        }
        // Review blocker 2 (round 1): until this epoch has its proof, every
        // retry asks for all products, though every SKU is already known.
        {
            PlayConnection c = new PlayConnection();
            PlayConnection.Link l = c.attach("c1", 0);
            c.onSetupFinished(l, true, 0);
            String[] skus = {"pro", "extra"};
            Set<String> have = new HashSet<>();
            check(c.productsToFetch(skus, have, false).length == 2, "first fetch: everything is missing");
            have.add("pro");
            have.add("extra");
            long e = c.beginFetch();
            c.finishFetch(e);
            check(c.markCatalogueLoaded(e), "details arrive: loaded");
            check(c.productsToFetch(skus, have, false).length == 0, "loaded and all fetched: nothing to ask");
            have.remove("extra");
            int[] missing = c.productsToFetch(skus, have, false);
            check(missing.length == 1 && missing[0] == 1, "loaded: only the missing product is asked for");
            have.add("extra");
            check(c.productsToFetch(skus, have, true).length == 2, "a new epoch asks for all of them");
            c.onServiceDisconnected(l, 1);
            c.onSetupFinished(l, true, 2);
            check(c.productsToFetch(skus, have, false).length == 2,
                  "not loaded on this epoch: a retry asks for all of them, though every SKU is in the map");
        }
        // Play returns no details for its reserved test SKUs, so for a catalogue
        // of those every epoch counts as loaded; a real catalogue replacing it
        // needs real details.
        {
            PlayConnection c = new PlayConnection();
            check(!c.setReservedCatalogue(true) && c.proof() == null, "reserved, but not connected: no proof yet");
            PlayConnection.Link l = c.attach("c1", 0);
            c.onSetupFinished(l, true, 0);
            check(c.proof() != null && c.proof().epoch == c.upEpoch(), "reserved: loaded on connecting");
            c.onServiceDisconnected(l, 1);
            c.onSetupFinished(l, true, 2);
            check(c.proof() != null && c.proof().epoch == c.upEpoch(), "and on every epoch");
            c.setReservedCatalogue(false);
            check(c.proof() == null, "a real catalogue replacing it is not loaded by the reservation");
            check(c.setReservedCatalogue(true) && c.proof() != null, "reserved again while up: loaded now");
            PlayConnection d = new PlayConnection();
            PlayConnection.Link m = d.attach("c1", 0);
            d.onSetupFinished(m, true, 0);
            long e = d.beginFetch();
            d.finishFetch(e);
            d.markCatalogueLoaded(e);
            d.setReservedCatalogue(false);
            check(d.proof() != null, "a later catalogue of real products leaves a really loaded epoch loaded");
        }
        // Play refunds a purchase not acknowledged in three days. An
        // acknowledgement whose answer is lost with its epoch is handed back.
        {
            PlayConnection c = new PlayConnection();
            PlayConnection.Link l = c.attach("c1", 0);
            c.onSetupFinished(l, true, 0);
            long g1 = c.beginAck("tokA", "[pro]");
            c.beginAck("tokB", "[extra]");
            check(c.ackInFlight("tokA"), "in flight");
            check(c.finishAck("tokB", g1), "an answered acknowledgement is done");
            PlayConnection.Transition t = c.onServiceDisconnected(l, 1);
            check(t.lostAcks.size() == 1 && "[pro]".equals(t.lostAcks.get("tokA")),
                  "a disconnect hands back the acknowledgement that was in flight, and only it");
            check(!c.ackInFlight("tokA"), "and forgets it");
            check(!c.finishAck("tokA", g1), "the old epoch's late answer is ignored (it was retried)");
            c.onSetupFinished(l, true, 2);
            long g2 = c.beginAck("tokA", "[pro]");
            check(g2 != g1, "the retry belongs to the new epoch");
            check(!c.finishAck("tokA", g1) && c.finishAck("tokA", g2), "only the retry's answer counts");
            check(!c.finishAck("tokA", g2), "a duplicate answer in the same epoch is ignored");
            check(c.onServiceDisconnected(l, 3).lostAcks.isEmpty(), "nothing in flight, nothing lost");
            check(c.onServiceDisconnected(l, 4).lostAcks.isEmpty(), "a second disconnect hands back nothing");
            boolean threw = false;
            try { c.beginAck("tokC", "[pro]"); } catch (IllegalStateException e) { threw = true; }
            check(threw, "no acknowledgement is sent while down");
        }
        System.out.println("PlayConnectionTest: " + checks + " checks passed");
    }
}
