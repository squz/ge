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
//       and none answers twice;
//   (f) authority needs a loaded catalogue: no answer from a Play that has
//       not loaded the app is taken as complete;
//   (s) a BillingClient's connection is single-use: no client receives
//       startConnection twice, a replaced client is ended, and every epoch
//       begins on the client whose one ServiceConnection carries the live
//       listener.
//
// Random runs: SEEDS seeds from BASE_SEED, STEPS random events each (Play
// dying and restarting fast or slow, loaded or not, a binding dying, a bind
// hanging or refused, setup errors, transient and dropped answers, buys,
// cancels, pending purchases, restores, background trips, activity
// recreation, a repeated catalogue, a connect() at any moment or inside a
// rebind's setup, with Billing 8's two startConnection races armed), then a
// calm spell and the convergence checks. Fault rates are drawn per seed. To
// replay one seed:
//   java -cp <classes> ge.PlayBillingPropertyTest <seed>
// to run the random seeds without the scripted regressions (to see what the
// random walk finds on its own): --random-only
// and to run only the scripted regressions whose name contains a string:
//   java -cp <classes> ge.PlayBillingPropertyTest --only "review 5"
// -Dge.sim.lenient=true drops the (s) checks from every run, to see which of
// the other invariants a bridge that restarts a used client goes on to break.

package ge;

public final class PlayBillingPropertyTest {
    static final long BASE_SEED = 0x7245_2026L;
    static final int SEEDS = 4000;
    static final int STEPS = 400;
    private static int checks = 0;
    private static String only;   // --only: run the regressions whose name contains this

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
    private static int scenarios = 0;
    private static void scenario(String name, PlayBillingSim sim, Scenario s) {
        if (only != null && !name.contains(only)) return;
        ++scenarios;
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
        if (args.length == 2 && args[0].equals("--only")) {
            only = args[1];
            regressions();
            if (scenarios == 0) {
                System.err.println("FAIL: no regression is named like \"" + only + "\"");
                System.exit(1);
            }
            System.out.println("PlayBillingPropertyTest: " + scenarios + " regression(s) named like \"" + only
                    + "\" passed (" + checks + " checks)");
            return;
        }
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
                } else if (a < 44) {
                    sim.core.connect();                  // something wants a connection, at any moment
                } else if (a < 47) {
                    sim.connectInSetupWindow = true;     // and next time, while a rebind's setup is running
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
                check(s, s.clients.size() == 1 && s.current().starts == 1,
                      "r2: no new client was needed, and the client was not started again");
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
        // Review 5 blocker (round 4's review). Play restarts; the bridge's
        // connect() reads the client DISCONNECTED while the rebind's setup is
        // running on Billing's executor, and the setup finishes before
        // startConnection takes Billing's lock. A second startConnection on
        // that client (Billing 8, offset 8) answers the NEW listener OK at
        // once and leaves the OLD ServiceConnection bound: the bridge goes up
        // on a listener that will never hear a disconnect, keeps its
        // catalogue proof through a Play restart it never hears of, and the
        // restarted, unloaded Play's empty answer prunes a paid product.
        // Shape checks are off so that, on a bridge that restarts a used
        // client, the run reaches the pruning; the next regression is the
        // same race with them on.
        {
            PlayBillingSim sim = scripted();
            scenario("review 5 blocker: a paid product survives a restart of a client a rebind made ready", sim, s -> {
                s.strict = false;
                s.faults.calm = true;
                s.run(5_000);
                s.nat.buy("pro");
                s.run(3_000);
                check(s, s.nat.owned.contains("pro") && s.serverOwns("pro"), "r5: pro is bought and paid for");
                s.playDies();
                s.run(50);
                check(s, !s.core.connection().isUp(), "r5: the disconnect is heard");
                s.playRestarts(true);
                for (int i = 0; i < 1000 && !(s.current().binding != null && s.current().binding.setupPending); i++) {
                    s.sched.step(Long.MAX_VALUE);
                }
                check(s, s.current().binding.setupPending && s.current().state == PlayPort.STATE_DISCONNECTED,
                      "r5: the rebind's setup is running, and the client still says DISCONNECTED");
                s.faults.readyRace = 1;
                s.core.connect();   // the reconnect timer, a resume, a query or an acknowledgement
                s.faults.readyRace = 0;
                s.run(3_000);
                check(s, s.core.connection().isUp() && s.core.connection().proof() != null,
                      "r5: the bridge is up again, with Play's products loaded");
                // The app goes to the background (no health check there), and
                // Play restarts without having loaded the app.
                s.toBackground();
                s.run(PlayBillingCore.HEALTH_CHECK_MS + 500);
                s.playDies();
                s.run(200);
                s.playRestarts(false);
                s.run(3_000);
                // The player comes back: the resume reconciles.
                s.toForeground();
                s.run(2 * PlayQueryGate.HOLD_MS + 5_000);
                check(s, s.nat.outstanding == 0 && s.nat.owned.contains("pro"),
                      "r5: the resume reconciled and the paid product is still owned");
                check(s, !s.nat.lastFull, "r5: the unloaded Play's answer was not taken as complete");
                s.appLoads();
                s.strict = true;
                s.calmAndCheck();
            });
        }
        // The same race with the shape checks on: the bridge never starts a
        // used client. Wanting a connection while the client is not
        // connected, it ends that client (fencing the rebind and its setup
        // for good) and connects a new one, whose one listener is the one
        // bound. The next Play restart is therefore heard.
        {
            PlayBillingSim sim = scripted();
            scenario("review 5 blocker: single use, the client is replaced, not restarted", sim, s -> {
                s.faults.calm = true;
                s.run(5_000);
                s.playDies();
                s.run(50);
                s.playRestarts(true);
                for (int i = 0; i < 1000 && !(s.current().binding != null && s.current().binding.setupPending); i++) {
                    s.sched.step(Long.MAX_VALUE);
                }
                PlayBillingSim.FakeClient first = s.current();
                s.faults.readyRace = 1;
                s.faults.rebindRace = 1;
                s.core.connect();
                check(s, first.starts == 1 && first.state == PlayPort.STATE_CLOSED,
                      "single use: the used client was ended, not started again");
                check(s, s.clients.size() == 2 && s.current().starts == 1
                        && s.current().binding != null && s.current().binding.link == s.core.connection().live(),
                      "single use: a new client was started once, and its listener is the live link");
                s.run(2_000);
                s.faults.readyRace = 0;
                s.faults.rebindRace = 0;
                check(s, s.core.connection().isUp() && s.current().isReady()
                        && s.current().binding.link == s.core.connection().live(),
                      "single use: up on the new client, on the listener that is bound");
                long epoch = s.core.connection().upEpoch();
                s.faults.latency = 100;
                s.playDies();
                s.run(50);
                check(s, !s.core.connection().isUp(), "single use: the next Play restart is heard");
                s.playRestarts(false);
                s.run(700);
                check(s, s.clients.size() == 2 && s.core.connection().isUp() && s.core.connection().upEpoch() > epoch
                        && s.core.connection().proof() == null,
                      "single use: a fast rebind reuses the client without a connect(), as a new epoch with no proof");
                s.appLoads();
                s.calmAndCheck();
            });
        }
        // The fake follows Billing 8's startConnection (so the two regressions
        // above mean something): driven directly, a second startConnection on
        // a ready client answers the new listener OK and keeps the old
        // ServiceConnection (offset 8); with a rebind's setup running it does
        // the same once the setup finishes first; and with the setup finishing
        // inside the unlocked window it answers OK with nothing bound (offset
        // 342).
        {
            PlayBillingSim sim = scripted();
            scenario("sim fidelity: a second startConnection on a used client", sim, s -> {
                s.strict = false;
                s.run(5_000);
                PlayBillingSim.FakeClient c = s.current();
                PlayConnection.Link live = s.core.connection().live();
                PlayConnection foreign = new PlayConnection();   // only to make listeners the bridge does not hold
                PlayConnection.Link second = foreign.attach("x", 0);
                c.startConnection(second);
                check(s, c.isReady() && c.binding.link == live && c.answeredOk.contains(second),
                      "offset 8: a ready client answers the new listener OK and stays bound with the old one");
                s.run(100);
                check(s, s.core.connection().isUp() && s.core.connection().live() == live,
                      "offset 8: the bridge ignores a listener it does not hold");
                // With a rebind's setup running.
                s.playDies();
                s.run(50);
                s.playRestarts(true);
                for (int i = 0; i < 1000 && !(c.binding != null && c.binding.setupPending); i++) s.sched.step(Long.MAX_VALUE);
                check(s, c.state == PlayPort.STATE_DISCONNECTED && c.binding.setupPending, "fidelity: a rebind's setup is running");
                PlayConnection.Link third = foreign.attach("y", 0);
                s.faults.readyRace = 1;
                c.startConnection(third);
                s.faults.readyRace = 0;
                check(s, c.isReady() && c.binding.link == live && c.answeredOk.contains(third),
                      "offset 8 race: the setup finished first; the new listener is answered OK, the old one stays bound");
                s.run(100);
                check(s, s.current() == c && s.core.connection().isUp(), "fidelity: the bridge is up on the rebind");
                s.playDies();
                s.run(50);
                s.playRestarts(true);
                for (int i = 0; i < 1000 && !(c.binding != null && c.binding.setupPending); i++) s.sched.step(Long.MAX_VALUE);
                PlayConnection.Link fourth = foreign.attach("z", 0);
                s.faults.rebindRace = 1;
                c.startConnection(fourth);
                s.faults.rebindRace = 0;
                check(s, c.state == PlayPort.STATE_CONNECTED && !c.isReady() && c.answeredOk.contains(fourth),
                      "offset 342: the setup finished in the unlocked window; OK is answered and nothing is bound");
            });
        }
        // Defence in depth (no single-use client gets here by the bytecode
        // read in PlayConnection): the live listener is answered OK for a
        // client that is CONNECTED but bound to nothing, while the bridge is
        // up and with no reconnect pending. The OK is not believed, the epoch
        // ends, and the bridge replaces the client at once by itself.
        {
            PlayBillingSim sim = scripted();
            scenario("CONNECTED but not ready", sim, s -> {
                s.faults.calm = true;
                s.run(5_000);
                s.nat.buy("pro");
                s.run(3_000);
                PlayBillingSim.FakeClient c = s.current();
                c.binding.bound = false;   // connected to nothing: never ready, and no callback will come
                check(s, c.state == PlayPort.STATE_CONNECTED && !c.isReady(), "r4: the client is CONNECTED with nothing bound");
                s.core.onSetupFinished(s.core.connection().live(), PlayPort.OK, "");
                check(s, !s.core.connection().isUp() || s.current() != c,
                      "r4: an OK for a client that is not ready starts no epoch on it");
                s.run(PlayBillingCore.RECONNECT_FIRST_MS - 100);
                check(s, s.clients.size() == 2 && s.clients.get(0).state == PlayPort.STATE_CLOSED,
                      "r4: the broken client was replaced at once, with no timer or request to prompt it");
                check(s, s.core.connection().isUp() && s.current().isReady(), "r4: and the bridge is up on the new one");
                s.nat.restore();
                s.run(3_000);
                check(s, s.nat.lastFull && s.nat.owned.contains("pro"), "r4: queries work again");
                s.calmAndCheck();
            });
        }
        // An epoch that ends unheard (its client stopped being ready, and the
        // live listener's next OK is what says so) parks a query in flight
        // again at that moment: with no connection to be had, the query fails
        // one timeout later, not two.
        {
            PlayBillingSim sim = scripted();
            scenario("a query in flight when its epoch ends unheard", sim, s -> {
                s.run(5_000);
                int failed = s.nat.failedQueries;
                s.nat.restore();
                check(s, s.nat.outstanding != 0 && s.core.gate().isSent(s.nat.outstanding), "unheard: a query is in flight");
                long sentAt = s.sched.now;
                s.loseDisconnects = true;
                s.playDies();              // Play stays down, and its disconnect never arrives
                s.loseDisconnects = false;
                s.run(100);
                check(s, s.core.connection().isUp(), "unheard: the bridge has not heard");
                s.core.onSetupFinished(s.core.connection().live(), PlayPort.OK, "");   // a late OK finds the client not ready
                long parkedAt = s.sched.now;
                check(s, !s.core.connection().isUp() && s.nat.outstanding != 0, "unheard: the epoch ended; the query waits");
                s.run(sentAt + 30_000 + 50 - s.sched.now);
                check(s, s.nat.outstanding != 0, "unheard: still waiting one timeout after it was first sent");
                s.run(parkedAt + 30_000 + 50 - s.sched.now);
                check(s, s.nat.outstanding == 0 && s.nat.failedQueries == failed + 1,
                      "unheard: it failed one timeout after its epoch ended");
                s.playRestarts(true);
                s.calmAndCheck();
            });
        }
        // The purchase sheet is up when the connection drops, and the bridge
        // reconnects by replacing the client, which unregisters the receiver
        // the flow's result was to come through. Whether the new client hears
        // the result or nobody does, the resume reconcile settles the buy:
        // owned, answered once, acknowledged.
        for (int hears = 0; hears <= 1; hears++) {
            final int successorHears = hears;
            PlayBillingSim sim = scripted();
            scenario("client replaced while the purchase sheet is up (" + (hears == 1 ? "the new client hears the result" : "the result is lost") + ")", sim, s -> {
                s.faults.calm = true;
                s.successorHears = successorHears;
                s.sheetOpenMs = 10_000;   // the player takes a while in the sheet
                s.run(5_000);
                s.nat.buy("pro");
                for (int i = 0; i < 10_000 && s.sheet == null; i++) s.sched.step(Long.MAX_VALUE);
                check(s, s.sheet != null, "sheet: the sheet is up");
                PlayBillingSim.FakeClient launcher = s.sheet.client;
                s.faults.latency = 100;
                s.bindingDies();
                s.run(PlayBillingCore.RECONNECT_FIRST_MS + 500);
                check(s, s.sheet != null && launcher.state == PlayPort.STATE_CLOSED && s.current() != launcher
                        && s.core.connection().isUp(),
                      "sheet: the client that launched the flow was replaced while the sheet is still up");
                s.run(20_000);
                check(s, s.sheet == null && s.serverOwns("pro"), "sheet: the player paid");
                check(s, s.nat.buy == null && s.nat.owned.contains("pro") && "ok".equals(s.nat.lastBuyResult),
                      "sheet: the buy settled as bought");
                s.calmAndCheck();
            });
        }
        // Review 5 nits: the foreground health check. It is armed again when
        // the app comes back (a client that drops silently after a trip to
        // the background is noticed), and nothing is left armed in the
        // background: not by the pause, and not by a connection that comes up
        // there.
        {
            PlayBillingSim sim = scripted();
            scenario("health check follows the foreground", sim, s -> {
                s.run(5_000);
                s.toBackground();
                s.run(50);
                check(s, s.sched.coreTimers() == 0, "health: going to the background leaves no timer armed");
                s.playDies();
                s.run(100);
                s.playRestarts(true);
                for (int i = 0; i < 1000 && !s.core.connection().isUp(); i++) s.sched.step(Long.MAX_VALUE);
                s.run(1_000);
                check(s, s.core.connection().isUp() && s.clients.size() == 1 && s.nat.outstanding == 0,
                      "health: Play restarted behind the app and the rebind brought the bridge up");
                check(s, s.sched.coreTimers() == 0, "health: a connection that comes up in the background arms no timer");
                s.run(PlayBillingCore.HEALTH_CHECK_MS * 2);
                s.toForeground();
                s.run(1_000);
                s.current().state = PlayPort.STATE_DISCONNECTED;   // dropped, with no callback
                s.run(PlayBillingCore.HEALTH_CHECK_MS + 1_500);
                check(s, s.core.connection().isUp() && s.current().isReady() && s.clients.size() == 2,
                      "health: back in the foreground, a silent drop is noticed and the client replaced");
            });
        }
        // Review 4, found by the random walk: the live listener's setup fails,
        // and a late setup of the old (unbound) binding then leaves the client
        // CONNECTED and ready. No OK will come to the live listener; the
        // bridge replaces the client after OK_GRACE_MS, not 30 s.
        {
            PlayBillingSim sim = scripted();
            scenario("connected after a failed setup", sim, s -> {
                s.run(5_000);
                PlayConnection.Link live = s.core.connection().live();
                // The client stays CONNECTED and ready; its live listener hears a failure.
                s.core.onSetupFinished(live, PlayPort.SERVICE_UNAVAILABLE, "");
                check(s, !s.core.connection().isUp() && s.current().isReady(), "failed: down, though the client is ready");
                s.run(PlayConnection.OK_GRACE_MS + 1_500);
                check(s, s.clients.size() == 2 && s.core.connection().isUp(),
                      "replaced after the grace and up on the new client");
            });
        }
        // Review 4: Billing drops the client to DISCONNECTED with no callback
        // to the live listener (an old binding's late setup failing). In the
        // foreground the bridge notices within its health check, not at the
        // next request.
        {
            PlayBillingSim sim = scripted();
            scenario("silent drop while up", sim, s -> {
                s.run(5_000);
                s.current().state = PlayPort.STATE_DISCONNECTED;   // zzal(0) from another binding's setup
                s.run(PlayBillingCore.HEALTH_CHECK_MS + 1_500);
                check(s, s.core.connection().isUp() && s.current().isReady(), "silent drop: noticed and reconnected");
            });
        }
        // Review 4: a setup's OK, posted from Billing's executor, lands after
        // the disconnect that followed it. It must not bring the bridge up on
        // a dead client.
        {
            PlayBillingSim sim = scripted();
            scenario("OK after its disconnect", sim, s -> {
                s.run(5_000);
                s.playDies();
                s.run(50);
                s.playRestarts(true);
                for (int i = 0; i < 1000 && s.current().state != PlayPort.STATE_CONNECTED; i++) s.sched.step(Long.MAX_VALUE);
                check(s, s.current().state == PlayPort.STATE_CONNECTED && !s.core.connection().isUp(),
                      "late OK: connected, the OK still on its way");
                s.faults.okAfterDisconnect = 1;
                s.playDies();       // its disconnect is posted ahead of the pending OK
                s.faults.okAfterDisconnect = 0;
                s.run(100);
                check(s, !s.core.connection().isUp(), "late OK: the OK of a dead connection does not bring the bridge up");
                s.playRestarts(true);
                s.calmAndCheck();
            });
        }
        // Review 4: a failed launch is reported twice by Billing 8 (the launch
        // result and onPurchasesUpdated(result, null)); the buy is answered once.
        {
            PlayBillingSim sim = scripted();
            scenario("failed launch reported twice", sim, s -> {
                s.run(5_000);
                s.faults.launchError = 1;
                s.nat.buy("pro");
                s.run(3_000);
                s.faults.launchError = 0;
                check(s, s.nat.buy == null && !"ok".equals(s.nat.lastBuyResult), "launch error: the buy failed, once");
                s.faults.calm = true;
                s.nat.buy("pro");
                s.run(5_000);
                check(s, "ok".equals(s.nat.lastBuyResult), "launch error: the next buy goes through");
            });
        }
        // Review 4 nit (K12): Play loads the app after a provisional query
        // has already finished. The arrival of the products must reconcile
        // authoritatively by itself, with no trip to the background.
        {
            PlayBillingSim sim = new PlayBillingSim(1, PlayBillingSim.Faults.none());
            scenario("products arrive after a provisional reconcile", sim, s -> {
                s.run(15_000);
                check(s, s.nat.outstanding == 0 && !s.nat.lastFull && s.nat.partialAnswers > 0,
                      "k12: the launch reconcile was provisional");
                int full = s.nat.fullAnswers;
                s.appLoads();
                s.run(8_000);
                check(s, s.nat.fullAnswers > full && s.nat.lastFull, "k12: the products' arrival reconciled authoritatively");
            });
        }
        // Review 4 nit: a product fetch answered SERVICE_DISCONNECTED notices
        // a client that dropped before its disconnect arrived.
        {
            PlayBillingSim sim = scripted();
            scenario("fetch notices a dead client", sim, s -> {
                s.run(5_000);
                s.loseDisconnects = true;
                s.bindingDies();
                s.loseDisconnects = false;
                s.core.querySkus(PlayBillingSim.SKUS.clone(), new boolean[PlayBillingSim.SKUS.length]);
                s.run(PlayBillingCore.HEALTH_CHECK_MS / 2);   // before the health check could notice
                check(s, s.core.connection().isUp() && s.current().isReady(), "fetch: the bridge reconnected");
            });
        }
        // Review 4 nit: on a reconnect to Play that has not loaded the app, the
        // epoch's full fetch is not followed by a second, immediate one (the
        // reconcile's own fetch request is covered by the one in flight).
        {
            PlayBillingSim sim = scripted();
            scenario("one fetch per reconnect", sim, s -> {
                s.run(5_000);
                s.playDies();
                s.run(50);
                s.playRestarts(false);
                for (int i = 0; i < 1000 && !s.core.connection().isUp(); i++) s.sched.step(Long.MAX_VALUE);
                int n = s.fetches.size();
                s.run(900);   // the product retry is at 1 s
                check(s, s.fetches.size() == n, "one fetch: no second fetch before the retry");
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
