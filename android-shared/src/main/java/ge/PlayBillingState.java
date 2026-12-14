// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// The bridge's activity and billing-flow state, owned in one place (🎯T245).
// Plain Java, so tools/PlayBillingStateTest.java pins the rules on a desktop
// JVM; PlayBillingCore holds one and asks it, never keeping a flag of its own.
//
// The rule. The ledger (iap_ledger.h) is the truth about purchases. Anything
// Java remembers about work in flight is a hint for routing Play's callbacks
// back to the ledger, and a hint can be stale, because Play drops callbacks
// when it disconnects and the Activity can be recreated under us. So:
//
//   * Nothing here can refuse new work because of old work. A launch replaces
//     whatever flow was left open (the ledger admits one buy at a time, so a
//     launch that reaches Java means the earlier flow is already settled).
//   * The activity is whichever live activity of the app's own kind is on
//     screen, not the one captured at construction.
//
// Connection state (epochs, product fetches, acknowledgements, whether Play
// has loaded the app) is PlayConnection's; purchases queries are
// PlayQueryGate's.

package ge;

final class PlayBillingState {
    // The billing flow now on screen. Play reports a cancelled or failed flow
    // without naming the product, so this is how the answer finds its op.
    static final class Flow {
        final long op;
        final String sku;
        Flow(long op, String sku) { this.op = op; this.sku = sku; }
    }

    // ── Activity ───────────────────────────────────────────────────────
    private Object activity;
    private boolean resumed = true;

    PlayBillingState(Object activity) { this.activity = activity; }

    Object activity() { return activity; }
    boolean isResumed() { return resumed; }

    // An activity of the app resumed. `sameKind` says it may stand in for the
    // current one: the same Activity class (a recreate after a rotation, a
    // fold or unfold, a dark-mode or font-size change). Anything else (Play's
    // own proxy activity, a settings screen) is not ours. Returns true if this
    // is our activity coming back.
    boolean onResumed(Object a, boolean sameKind) {
        if (a == activity) {
            resumed = true;
            return true;
        }
        if (!sameKind) return false;
        activity = a;
        resumed = true;
        return true;
    }

    void onPaused(Object a) {
        if (a == activity) resumed = false;
    }

    // ── Purchase flow ──────────────────────────────────────────────────
    private Flow flow;

    // A buy is launching. Returns the flow it replaced, if one was left open
    // (its callback was lost, or it ended unheard), so the caller can log it.
    Flow beginFlow(long op, String sku) {
        Flow replaced = flow;
        flow = new Flow(op, sku);
        return replaced;
    }

    // The launch itself failed before Play showed anything.
    void abandonFlow(long op) {
        if (flow != null && flow.op == op) flow = null;
    }

    // Play ended the open flow without a purchase (cancelled, failed, already
    // owned). Null if none is open.
    Flow takeFlow() {
        Flow f = flow;
        flow = null;
        return f;
    }

    // A purchase of `sku` arrived. The op of the flow that asked for it, or 0
    // (a purchase nobody here is waiting for: a pending one that cleared, one
    // made while the app was away). The flow stays open for any other sku.
    long takeOpFor(String sku) {
        if (flow == null || !flow.sku.equals(sku)) return 0;
        long op = flow.op;
        flow = null;
        return op;
    }

    boolean flowOpen() { return flow != null; }
}
