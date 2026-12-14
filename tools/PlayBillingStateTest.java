// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Desktop test for android-shared/src/main/java/ge/PlayBillingState.java
// (🎯T245): the Java side's in-flight state, which must never refuse new work
// because of old work, must not outlive the Play connection it belongs to, and
// must follow a recreated activity. `make ge/iap-java-test` compiles and runs
// it with PlayQueryGateTest; it exits non-zero on the first failure.

package ge;

public final class PlayBillingStateTest {
    private static int checks = 0;

    private static void check(boolean ok, String what) {
        ++checks;
        if (!ok) {
            System.err.println("FAIL: " + what);
            System.exit(1);
        }
    }

    public static void main(String[] args) {
        // Review note 1: a buy whose callback was lost (the ledger settled it
        // as "interrupted" or by its deadline) must not turn away later buys.
        {
            PlayBillingState s = new PlayBillingState("A");
            check(s.beginFlow(1, "pro") == null, "first launch: nothing to replace");
            // Play's callback for op 1 never comes; the ledger moved on.
            PlayBillingState.Flow replaced = s.beginFlow(2, "pro");
            check(replaced != null && replaced.op == 1, "the next launch replaces the stale flow");
            check(s.takeOpFor("pro") == 2, "and the answer goes to the new buy");
            check(!s.flowOpen(), "an answered flow is closed");
        }
        // A buy for another product replaces it too, and a late purchase of the
        // first product (it did go through) still answers as unsolicited.
        {
            PlayBillingState s = new PlayBillingState("A");
            s.beginFlow(1, "pro");
            s.beginFlow(2, "extra");
            check(s.takeOpFor("pro") == 0, "a purchase for a product with no flow open is op 0 (credited by native)");
            check(s.flowOpen(), "and leaves the open flow for its own product alone");
            check(s.takeOpFor("extra") == 2, "the open flow answers for its own product");
        }
        // A non-purchase answer (cancelled, failed) ends the flow and names its op.
        {
            PlayBillingState s = new PlayBillingState("A");
            check(s.takeFlow() == null, "an update with no flow open");
            s.beginFlow(3, "pro");
            PlayBillingState.Flow f = s.takeFlow();
            check(f != null && f.op == 3 && "pro".equals(f.sku), "a cancel finds its op");
            check(s.takeFlow() == null, "once");
        }
        // A launch Play refused leaves nothing behind, and cannot clear a newer flow.
        {
            PlayBillingState s = new PlayBillingState("A");
            s.beginFlow(4, "pro");
            s.abandonFlow(4);
            check(!s.flowOpen(), "refused launch: no flow left");
            s.beginFlow(5, "pro");
            s.abandonFlow(4);
            check(s.flowOpen(), "a late abandon of an older op leaves the current flow");
        }

        // Review note 2: after an activity recreate the new activity is ours.
        {
            PlayBillingState s = new PlayBillingState("A1");
            check(s.isResumed(), "constructed resumed");
            s.onPaused("A1");
            check(!s.isResumed(), "paused");
            check(s.onResumed("A1", true) && s.isResumed(), "the same activity resuming");
            s.onPaused("A1");
            // Rotation, fold, dark mode: A1 is destroyed, A2 of the same class resumes.
            check(s.onResumed("A2", true), "a recreated activity is ours");
            check(s.activity().equals("A2"), "billing flows now use the live activity");
            check(s.isResumed(), "and purchases are allowed again");
            s.onPaused("A1");
            check(s.isResumed(), "the dead activity's late pause does not clear the live one");
            s.onPaused("A2");
            check(!s.isResumed(), "the live activity's pause does");
        }
        // Play's own proxy activity runs in this process during a purchase; its
        // resume is not our activity coming back.
        {
            PlayBillingState s = new PlayBillingState("A");
            s.onPaused("A");
            check(!s.onResumed("ProxyBillingActivity", false), "another kind of activity is not ours");
            check(!s.isResumed() && s.activity().equals("A"), "state unchanged");
            check(s.onResumed("A", false), "ours returns");
        }

        // The Play connection dropped: a product fetch in flight will probably
        // never answer and must not block the next one.
        {
            PlayBillingState s = new PlayBillingState("A");
            int g1 = s.beginFetch();
            check(s.fetchInFlight(), "fetch in flight");
            s.onDisconnected();
            check(!s.fetchInFlight(), "disconnect: the lost fetch no longer blocks");
            int g2 = s.beginFetch();
            check(!s.finishFetch(g1), "a late answer from the old connection is ignored");
            check(s.fetchInFlight(), "and does not touch the new fetch");
            check(s.finishFetch(g2) && !s.fetchInFlight(), "the new fetch answers");
        }
        // Review note 4: loaded is per connection.
        {
            PlayBillingState s = new PlayBillingState("A");
            check(!s.catalogueLoaded(), "not loaded at first");
            check(s.markCatalogueLoaded() && s.catalogueLoaded(), "details arrive: loaded");
            check(!s.markCatalogueLoaded(), "already loaded: nothing new");
            s.onDisconnected();
            check(!s.catalogueLoaded(), "disconnect: a reconnect must be shown fresh details");
            check(s.markCatalogueLoaded(), "and they make it loaded again");
        }
        // Play returns no details for its reserved test SKUs, so for a catalogue
        // of those it counts as loaded on every connection.
        {
            PlayBillingState s = new PlayBillingState("A");
            s.setReservedCatalogue(true);
            check(s.catalogueLoaded(), "reserved catalogue: loaded");
            s.onDisconnected();
            check(s.catalogueLoaded(), "and still, after a reconnect");
            s.setReservedCatalogue(false);
            s.onDisconnected();
            check(!s.catalogueLoaded(), "a real catalogue replacing it is not");
            // Declaring the catalogue not reserved does not undo what a real
            // fetch on this connection established.
            PlayBillingState t = new PlayBillingState("A");
            t.markCatalogueLoaded();
            t.setReservedCatalogue(false);
            check(t.catalogueLoaded(), "a later setCatalogue of real products leaves a loaded app loaded");
        }
        // A connection attempt that never answers (Play hung) must not block
        // every later attempt for the life of the process.
        {
            PlayBillingState s = new PlayBillingState("A");
            check(s.beginConnect(0) == PlayBillingState.CONNECT_START, "first attempt starts");
            check(s.beginConnect(1_000) == PlayBillingState.CONNECT_NOT_NEEDED, "one in progress: not another");
            check(s.beginConnect(29_999) == PlayBillingState.CONNECT_NOT_NEEDED, "still in progress at 29.999 s");
            check(s.beginConnect(30_000) == PlayBillingState.CONNECT_RESTART, "never answered in 30 s: restart it");
            check(s.beginConnect(31_000) == PlayBillingState.CONNECT_NOT_NEEDED, "the restart is in progress");
            s.endConnect();
            check(s.beginConnect(32_000) == PlayBillingState.CONNECT_START, "an answered attempt frees the next");
        }
        // Review blocker 3: every attempt has a generation, and a listener
        // callback from an older one, or from a connection since dropped, is
        // stale. A restart needs a new client, so the old client's listener
        // must not clear the new attempt's "connecting" or mark the gate down.
        {
            PlayBillingState s = new PlayBillingState("A");
            check(s.beginConnect(0) == PlayBillingState.CONNECT_START, "attempt 1");
            int g1 = s.connectGeneration();
            check(s.isCurrentConnect(g1), "its own callbacks are current");
            check(s.beginConnect(1_000) == PlayBillingState.CONNECT_NOT_NEEDED && s.isCurrentConnect(g1),
                  "no new attempt, no new generation");
            check(s.beginConnect(30_000) == PlayBillingState.CONNECT_RESTART, "attempt 1 hangs: restart");
            int g2 = s.connectGeneration();
            check(g2 != g1 && s.isCurrentConnect(g2) && !s.isCurrentConnect(g1),
                  "the restart's generation is current and the hung attempt's callbacks are stale");
            s.endConnect();    // attempt 2 connected
            s.onDisconnected(); // and later dropped
            check(!s.isCurrentConnect(g2), "a duplicate disconnect or late setup of the dropped connection is stale");
            int before = s.connectGeneration();
            check(s.beginConnect(60_000) == PlayBillingState.CONNECT_START && s.connectGeneration() != before,
                  "the reconnect opens a new generation");
        }
        // Review blocker 2: after a reconnect whose fetch failed or came back
        // empty, the retry must ask for every product again, because the app
        // is not known to be loaded, even though every SKU is already in the map.
        {
            PlayBillingState s = new PlayBillingState("A");
            String[] skus = {"pro", "extra"};
            java.util.Set<String> have = new java.util.HashSet<>();
            check(s.productsToFetch(skus, have, false).length == 2, "first fetch: everything is missing");
            have.add("pro");
            have.add("extra");
            check(s.markCatalogueLoaded(), "details arrive: loaded");
            check(s.productsToFetch(skus, have, false).length == 0, "loaded and all fetched: nothing to ask");
            have.remove("extra");
            int[] missing = s.productsToFetch(skus, have, false);
            check(missing.length == 1 && missing[0] == 1, "loaded: only the missing product is asked for");
            have.add("extra");
            check(s.productsToFetch(skus, have, true).length == 2, "a new connection asks for all of them");
            s.onDisconnected();   // Play restarted: the products are no longer known to be loaded
            check(s.productsToFetch(skus, have, false).length == 2,
                  "not loaded: a retry asks for all of them, though every SKU is in the map");
            check(s.markCatalogueLoaded() && s.productsToFetch(skus, have, false).length == 0,
                  "loaded again: back to fetching only what is missing");
            PlayBillingState r = new PlayBillingState("A");
            r.setReservedCatalogue(true);
            check(r.productsToFetch(new String[] {"android.test.purchased"}, have, false).length == 1,
                  "a reserved catalogue has no details to fetch from the map but counts as loaded");
        }
        // Play refunds a purchase not acknowledged in three days. An
        // acknowledgement whose answer is lost with the connection must be
        // retried; native's AckTracker would otherwise call it in flight forever.
        {
            PlayBillingState s = new PlayBillingState("A");
            int g1 = s.beginAck("tokA", "[pro]");
            s.beginAck("tokB", "[extra]");
            check(s.finishAck("tokB", g1), "an answered acknowledgement is done");
            java.util.Map<String, String> lost = s.onDisconnected();
            check(lost.size() == 1 && "[pro]".equals(lost.get("tokA")),
                  "a disconnect hands back the acknowledgement that was in flight, and only it");
            check(!s.finishAck("tokA", g1), "the old connection's late answer is ignored (it was retried)");
            int g2 = s.beginAck("tokA", "[pro]");
            check(g2 != g1, "the retry belongs to the new connection");
            check(!s.finishAck("tokA", g1) && s.finishAck("tokA", g2), "only the retry's answer counts");
            check(s.onDisconnected().isEmpty(), "nothing in flight, nothing lost");
            // A second disconnect while the retry is waiting out its backoff:
            // the lost acknowledgement was handed back once and forgotten.
            s.beginAck("tokC", "[pro]");
            check(s.onDisconnected().size() == 1, "lost once");
            check(s.onDisconnected().isEmpty(), "and not handed back again by the next disconnect");
            // An answer arriving twice in one generation completes it once.
            int g3 = s.beginAck("tokD", "[pro]");
            check(s.finishAck("tokD", g3), "answered");
            check(!s.finishAck("tokD", g3), "a duplicate answer in the same generation is ignored");
        }
        System.out.println("PlayBillingStateTest: " + checks + " checks passed");
    }
}
