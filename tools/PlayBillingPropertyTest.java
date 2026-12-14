// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Property and regression tests for PlayBillingCore (🎯T245), against the fake
// Play Billing 8 world in tools/PlayBillingSim.java. `make ge/iap-java-test`
// runs it; it exits non-zero on the first failure, printing the seed and the
// tail of the event trace.
//
// Invariants, checked after every event (PlayBillingSim.checkStep) or at the
// moment they could break:
//   (a) a paid non-consumable is never pruned: no query answer native takes
//       as authoritative removes a product Play says the account owns;
//   (b) no acknowledgement is lost: each one native tracks is in flight on
//       the epoch that is up, or has a retry scheduled; and after a calm
//       spell every purchase is acknowledged;
//   (c) the bridge converges on the client: after a calm spell the client is
//       connected, the bridge is up on the listener actually bound to it, and
//       Play's loaded state is known;
//   (d) at most one Play purchase flow is open, flows launch only on a live
//       activity of ours, and the bridge answers no buy twice;
//   (e) every query native waits on is held by the bridge (so it answers),
//       and none answers twice.
//
// Random runs: SEEDS seeds from BASE_SEED, STEPS random events each (Play
// dying and restarting fast or slow, loaded or not, a binding dying, a bind
// hanging or refused, setup errors, transient and dropped answers, buys,
// cancels, pending purchases, restores, background trips, activity
// recreation, a repeated catalogue), then a calm spell and the convergence
// checks. Fault rates are drawn per seed. To replay one seed:
//   java -cp <classes> ge.PlayBillingPropertyTest <seed>
// and to run the random seeds without the scripted regressions (to see what
// the random walk finds on its own): --random-only

package ge;

public final class PlayBillingPropertyTest {
    static final long BASE_SEED = 0x7245_2026L;
    static final int SEEDS = 4000;
    static final int STEPS = 400;
    private static int checks = 0;

    private static void check(PlayBillingSim sim, boolean ok, String what) {
        ++checks;
        if (!ok) {
            System.err.println("FAIL: " + what);
            dump(sim);
            System.exit(1);
        }
    }

    private static void dump(PlayBillingSim sim) {
        if (sim == null) return;
        System.err.println("--- last events ---");
        int skip = Math.max(0, sim.trace.size() - 80);
        for (String line : sim.trace) if (skip-- <= 0) System.err.println(line);
    }

    private static PlayBillingSim scripted() {
        PlayBillingSim sim = new PlayBillingSim(1, PlayBillingSim.Faults.none());
        sim.loaded = true;
        return sim;
    }

    // Run a scenario; a Violation fails the test with its trace.
    private interface Scenario { void run(PlayBillingSim sim); }
    private static void scenario(String name, PlayBillingSim sim, Scenario s) {
        try {
            s.run(sim);
        } catch (PlayBillingSim.Violation v) {
            System.err.println("FAIL in " + name + ": " + v.getMessage());
            dump(sim);
            System.exit(1);
        }
    }

    public static void main(String[] args) {
        boolean randomOnly = args.length == 1 && args[0].equals("--random-only");
        if (args.length == 1 && !randomOnly) {
            long seed = Long.parseLong(args[0]);
            randomRun(seed);
            System.out.println("seed " + seed + ": ok");
            return;
        }
        if (!randomOnly) regressions();
        int full = 0, partial = 0, buys = 0, prunes = 0, flows = 0, clientsMade = 0;
        for (int i = 0; i < SEEDS; i++) {
            PlayBillingSim sim = randomRun(BASE_SEED + i);
            full += sim.nat.fullAnswers;
            partial += sim.nat.partialAnswers;
            buys += sim.nat.buysOk;
            prunes += sim.nat.prunes;
            flows += sim.sheetsOpened;
            clientsMade += sim.clients.size();
        }
        System.out.println("PlayBillingPropertyTest: " + checks + " checks passed; " + SEEDS + " seeds x " + STEPS
                + " steps from seed " + BASE_SEED + " (" + full + " authoritative and " + partial
                + " add-only answers, " + flows + " purchase flows, " + buys + " buys completed, "
                + clientsMade + " BillingClients, " + prunes + " justified prunes)");
    }

    static PlayBillingSim randomRun(long seed) {
        java.util.Random pick = new java.util.Random(seed ^ 0x5DEECE66DL);
        PlayBillingSim sim = new PlayBillingSim(seed, PlayBillingSim.Faults.random(pick));
        try {
            for (int i = 0; i < STEPS; i++) {
                int a = pick.nextInt(100);
                if (a < 6) {
                    sim.playDies();
                    boolean fast = pick.nextBoolean();   // before or after the bridge's 1 s reconnect
                    long back = fast ? pick.nextInt(900) : 1_000 + pick.nextInt(20_000);
                    boolean loadedNow = pick.nextInt(3) == 0;
                    sim.sched.postDelayed(() -> sim.playRestarts(loadedNow), back);
                } else if (a < 8) {
                    sim.bindingDies();
                } else if (a < 16) {
                    sim.appLoads();
                } else if (a < 26) {
                    sim.nat.buy(PlayBillingSim.SKUS[pick.nextInt(PlayBillingSim.SKUS.length)]);
                } else if (a < 30) {
                    sim.backgroundCycle();
                } else if (a < 32) {
                    sim.recreateActivity();
                } else if (a < 37) {
                    sim.nat.restore();
                } else if (a < 40) {
                    sim.pendingClears();
                } else if (a < 41) {
                    sim.core.querySkus(PlayBillingSim.SKUS.clone(), new boolean[PlayBillingSim.SKUS.length]);
                }
                sim.run(pick.nextInt(3_000));
            }
            sim.calmAndCheck();
            ++checks;
        } catch (PlayBillingSim.Violation v) {
            System.err.println("FAIL: seed " + seed + ": " + v.getMessage());
            System.err.println("replay: java -cp <classes> ge.PlayBillingPropertyTest " + seed);
            dump(sim);
            System.exit(1);
        }
        return sim;
    }

    // ── Regressions: every blocker of both reviews, as an event sequence ──
    static void regressions() {
        // Baseline: connect, load, reconcile, buy, acknowledge.
        {
            PlayBillingSim sim = scripted();
            scenario("baseline", sim, s -> {
                s.run(5_000);
                check(s, s.core.connection().isUp() && s.core.connection().proof() != null, "baseline: up and loaded");
                s.nat.buy("pro");
                s.faults.calm = true;
                s.run(10_000);
                check(s, s.nat.owned.contains("pro") && "ok".equals(s.nat.lastBuyResult), "baseline: bought");
                check(s, s.server.values().iterator().next().acked, "baseline: acknowledged");
            });
        }
        // Review 2, blocker: Play restarts and Android reconnects the SAME
        // listener before the bridge's own 1 s reconnect. That OK must count;
        // the next disconnect must be heard; acks in flight are drained; and
        // the rebind (Play not yet loaded) must not prune.
        {
            PlayBillingSim sim = scripted();
            scenario("review 2 blocker: auto-rebind on the same listener", sim, s -> {
                s.faults.calm = true;
                s.run(5_000);
                s.nat.buy("pro");
                s.run(3_000);
                check(s, s.nat.owned.contains("pro"), "r2: bought");
                PlayConnection.Link before = s.core.connection().live();
                long epochBefore = s.core.connection().upEpoch();
                // An acknowledgement in flight when Play dies, never answered.
                s.server.values().iterator().next().acked = false;
                s.nat.restore();                       // the reconcile offers the ack again
                s.faults.latency = 2_000;              // keep it in flight
                s.run(1_600);
                s.playDies();
                s.run(50);
                check(s, !s.core.connection().isUp(), "r2: the disconnect is heard");
                s.faults.latency = 100;
                s.playRestarts(false);                 // back within the 1 s reconnect, not loaded
                s.run(400);
                check(s, s.clients.size() == 1, "r2: no new client was needed");
                check(s, s.core.connection().live() == before, "r2: no new listener was attached");
                check(s, s.core.connection().isUp() && s.core.connection().upEpoch() > epochBefore,
                      "r2: the rebind's OK on the same listener is a reconnect, a new epoch");
                check(s, s.core.connection().proof() == null, "r2: Play not loaded: no proof on the new epoch");
                s.run(12_000);   // the reconcile on the rebind is not authoritative: nothing pruned
                check(s, s.nat.owned.contains("pro"), "r2: the paid product is still owned");
                // The next disconnect is heard: the listener is still live.
                s.playDies();
                s.run(50);
                check(s, !s.core.connection().isUp(), "r2: a second disconnect is heard");
                s.playRestarts(true);
                s.calmAndCheck();
            });
        }
        // Review 2, N10 (as it applies now): with the client already
        // reconnected and its OK on the way, a connect() must not hand the
        // client a new listener (Billing 8 would answer it OK and keep the
        // old one bound, so the next disconnect would go to a stale listener).
        {
            PlayBillingSim sim = scripted();
            scenario("connect while the rebind's OK is queued", sim, s -> {
                s.run(5_000);
                PlayConnection.Link before = s.core.connection().live();
                s.playDies();
                s.run(50);
                s.playRestarts(true);
                // Step until the client is CONNECTED; its OK is then queued.
                for (int i = 0; i < 1000 && s.current().state != PlayPort.STATE_CONNECTED; i++) s.sched.step(Long.MAX_VALUE);
                check(s, s.current().state == PlayPort.STATE_CONNECTED && !s.core.connection().isUp(),
                      "n10: connected, OK not yet delivered");
                s.core.connect();
                check(s, s.core.connection().live() == before && s.current().binding.link == before,
                      "n10: no new listener while the client is connected");
                s.run(500);
                check(s, s.core.connection().isUp(), "n10: the queued OK brings it up");
                s.playDies();
                s.run(50);
                check(s, !s.core.connection().isUp(), "n10: and the next disconnect is heard");
            });
        }
        // Review 1, blocker 1: an attempt that never answers is restarted on
        // a NEW client (an ended one answers SERVICE_DISCONNECTED for ever),
        // with no other event needed to notice.
        {
            PlayBillingSim sim = scripted();
            scenario("review 1 blocker 1: hung attempt", sim, s -> {
                s.faults.bindHang = 1;
                s.run(10);
                s.faults.bindHang = 0;
                s.run(29_000);
                check(s, s.clients.size() == 1 && !s.core.connection().isUp(), "r1b1: still waiting at 29 s");
                s.run(3_000);
                check(s, s.clients.size() == 2 && s.clients.get(0).state == PlayPort.STATE_CLOSED,
                      "r1b1: replaced by a new client at 30 s");
                check(s, s.core.connection().isUp(), "r1b1: and connected on it");
                s.calmAndCheck();
            });
        }
        // Review 1, blocker 2: after a reconnect whose product fetch comes
        // back empty, the retries must fetch every product again, so the
        // epoch loads once Play does and buys work.
        {
            PlayBillingSim sim = scripted();
            scenario("review 1 blocker 2: empty fetch after reconnect", sim, s -> {
                s.run(5_000);
                check(s, s.core.connection().proof() != null, "r1b2: loaded");
                s.playDies();
                s.run(50);
                s.playRestarts(false);
                s.run(5_000);
                check(s, s.core.connection().isUp() && s.core.connection().proof() == null, "r1b2: up, not loaded");
                s.appLoads();
                s.run(8_000);
                check(s, s.core.connection().proof() != null, "r1b2: the retries fetched everything and loaded");
                s.faults.calm = true;
                s.nat.buy("extra");
                s.run(10_000);
                check(s, "ok".equals(s.nat.lastBuyResult), "r1b2: a buy works");
            });
        }
        // Review 1, blocker 3: listener callbacks of a replaced attempt are
        // stale: the old client's late OK cannot mark the new attempt
        // connected, and its late disconnect cannot take the new one down.
        {
            PlayBillingSim sim = scripted();
            scenario("review 1 blocker 3: stale listener callbacks", sim, s -> {
                s.faults.bindHang = 1;
                s.run(10);
                PlayConnection.Link old = s.core.connection().live();
                s.faults.bindHang = 0;
                s.faults.latency = 5_000;
                s.run(30_100);   // replaced; the new attempt is slow
                check(s, s.clients.size() == 2 && !s.core.connection().isUp(), "r1b3: replaced, connecting");
                s.core.onSetupFinished(old, PlayPort.OK, "");
                check(s, !s.core.connection().isUp(), "r1b3: the old attempt's OK is ignored");
                s.faults.latency = 100;
                s.run(15_000);
                check(s, s.core.connection().isUp(), "r1b3: the new attempt connects");
                s.core.onServiceDisconnected(old);
                check(s, s.core.connection().isUp(), "r1b3: the old attempt's disconnect is ignored");
                s.nat.restore();
                s.run(2_000);
                check(s, s.nat.lastFull, "r1b3: queries still go out and are authoritative");
                s.calmAndCheck();
            });
        }
        // 🎯T245 itself: a flow whose callbacks were lost does not refuse the
        // next buy, and a recreated activity is the one flows launch on.
        {
            PlayBillingSim sim = scripted();
            scenario("T245: stale flow and recreated activity", sim, s -> {
                s.run(5_000);
                s.nat.buy("pro");
                for (int i = 0; i < 1000 && s.sheet == null; i++) s.sched.step(Long.MAX_VALUE);
                check(s, s.sheet != null, "t245: the sheet is up");
                s.sheet = null;               // Play loses the flow's callbacks
                s.recreateActivity();         // and the activity is recreated on the way back
                s.run(5_000);
                check(s, s.nat.buy == null && "interrupted".equals(s.nat.lastBuyResult), "t245: the lost buy settled");
                s.faults.calm = true;
                s.nat.buy("pro");
                s.run(10_000);
                check(s, s.nat.owned.contains("pro") && "ok".equals(s.nat.lastBuyResult),
                      "t245: the next buy launches (on the new activity) and goes through");
            });
        }
        // Beyond what Billing 8 does: a binding dies and its disconnect
        // callback never arrives. The client says DISCONNECTED; the next
        // request that needs Play must notice, end the epoch and reconnect,
        // not fail every query against a dead connection for good.
        {
            PlayBillingSim sim = scripted();
            scenario("lost disconnect callback", sim, s -> {
                s.run(5_000);
                s.loseDisconnects = true;
                s.bindingDies();
                s.loseDisconnects = false;
                s.run(1_000);
                check(s, s.core.connection().isUp(), "lost: the bridge has not heard");
                int failedBefore = s.nat.failedQueries;
                s.nat.restore();
                s.run(3_000);
                check(s, s.current().state == PlayPort.STATE_CONNECTED && s.core.connection().isUp(),
                      "lost: the restore's query noticed, and the bridge reconnected");
                check(s, s.nat.failedQueries == failedBefore && s.nat.lastFull,
                      "lost: the restore was answered, authoritatively, not failed");
                s.calmAndCheck();
            });
        }
        // A catalogue change while a product fetch is in flight is fetched
        // when that fetch answers, not dropped.
        {
            PlayBillingSim sim = scripted();
            scenario("catalogue change during a fetch", sim, s -> {
                s.run(5_000);
                s.core.querySkus(new String[] {"pro"}, new boolean[1]);   // fetches "pro" afresh
                check(s, s.core.connection().fetchInFlight(), "catalogue: a fetch is in flight");
                int before = s.fetches.size();
                s.core.querySkus(PlayBillingSim.SKUS.clone(), new boolean[PlayBillingSim.SKUS.length]);
                check(s, s.fetches.size() == before, "catalogue: one fetch at a time");
                s.run(2_000);
                check(s, s.fetches.size() > before && s.fetches.get(s.fetches.size() - 1).contains("extra"),
                      "catalogue: once it answers, the catalogue change is fetched");
            });
        }
        // A setup error on a rebind fails waiting queries at once and the
        // bridge reconnects on its own.
        {
            PlayBillingSim sim = scripted();
            scenario("setup error on rebind", sim, s -> {
                s.run(5_000);
                s.playDies();
                s.run(50);
                s.nat.restore();
                s.faults.setupError = 1;
                s.playRestarts(true);
                s.run(300);
                check(s, !s.core.connection().isUp() && s.nat.outstanding == 0 && s.nat.failedQueries > 0,
                      "setup error: the waiting query failed promptly");
                s.faults.setupError = 0;
                s.calmAndCheck();
            });
        }
    }
}
