// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Desktop test for android-shared/src/main/java/ge/PlayBillingState.java
// (🎯T245): the billing flow and the activity, which must never refuse new
// work because of old work and must follow a recreated activity. Connection
// state is PlayConnectionTest's. `make ge/iap-java-test` compiles and runs it
// with the other Play tests; it exits non-zero on the first failure.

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

        System.out.println("PlayBillingStateTest: " + checks + " checks passed");
    }
}
