// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// A fake Play Billing 8 world for PlayBillingCore (🎯T245): a virtual clock
// and main looper, the Play service, BillingClients that follow Billing 8's
// connection lifecycle, the app's activities, and a fake native side that
// keeps an entitlement set the way iap_ledger.h does. tools/
// PlayBillingPropertyTest.java drives it with seeded random events and checks
// invariants after every event.
//
// Where each behaviour comes from:
//
//   [B8] billing-8.0.0 / 8.3.0 AAR bytecode (javap -c), BillingClientImpl and
//        its ServiceConnection (zzbw in 8.3.0):
//        - startConnection (zzbi in 8.3.0), in order. Offset 8, under the
//          lock: if the client is ready (zzbm: CONNECTED with a binder and a
//          ServiceConnection) the new listener is called with OK at once and
//          the old ServiceConnection, with the old listener, stays bound. On
//          CONNECTING the new listener gets an error ("Client is already in
//          the process of connecting"); on CLOSED, SERVICE_DISCONNECTED
//          ("Client was already closed and can't be reused"). Otherwise
//          (DISCONNECTED, or CONNECTED and not ready) it sets CONNECTING,
//          unbinds the old ServiceConnection (zzbj), drops the lock around
//          queryIntentServices, and then binds a new one with the new
//          listener, unless the state has meanwhile become CONNECTED (offset
//          342): then the new listener gets OK and nothing is bound.
//        - A setup task runs on Billing's executor after every
//          onServiceConnected, and sets CONNECTED (zzam) unless the client
//          is CLOSED, whether or not its ServiceConnection is still bound.
//          So a rebind's task can make a DISCONNECTED client ready between a
//          caller reading its state and startConnection taking the lock
//          (Faults.readyRace: the offset-8 path), and an unbound connection's
//          task can set CONNECTED inside the unlocked window
//          (Faults.rebindRace: the offset-342 path).
//        - onServiceDisconnected: state DISCONNECTED, listener's
//          onBillingServiceDisconnected, no unbind. Android later calls
//          onServiceConnected on the same binding; setup runs again and the
//          same listener gets onBillingSetupFinished.
//        - onBindingDied: unbind, state DISCONNECTED, listener's
//          onBillingServiceDisconnected.
//        - endConnection: unbind, unregister the purchases-updated receiver,
//          state CLOSED for good.
//        - a bind that fails (no Play Store, blocked): state DISCONNECTED,
//          BILLING_UNAVAILABLE to the listener.
//   [AND] Android ServiceConnection contract: onServiceDisconnected when the
//        hosting process dies; the binding stays and onServiceConnected
//        follows when the service restarts. A bind may never connect.
//   [DOC] developer.android.com/google/play/billing/integrate: requests on a
//        client that is not ready answer SERVICE_DISCONNECTED; the app must
//        retry the connection itself after onBillingServiceDisconnected;
//        pending purchases complete later and arrive through
//        PurchasesUpdatedListener or queryPurchasesAsync.
//   [LAB] lab ASUS, Play internal vc5, 2026-12-13 (🎯T243): right after an
//        install Play connects but returns PRODUCT_NOT_FOUND for every
//        product and OK with no purchases. Modelled per Play incarnation:
//        each restart of Play may start unloaded.
//   [ASSUMED] not observed: a request in flight when Play dies answers
//        SERVICE_DISCONNECTED or, at its 30 s timeout, SERVICE_TIMEOUT;
//        acknowledging an acknowledged purchase answers OK. A flow's end is
//        broadcast to the app's package ([B8] ProxyBillingActivity), and a
//        client's receiver is registered when it connects (zzam) and
//        unregistered by endConnection: the client that launched the flow
//        hears it unless ended; then the app's current client may hear it
//        if it has connected, or nobody does (both happen here).
//
// The main looper is FIFO, and every Play callback is posted to it when Play
// issues it (IapBridge does the same), so a callback Play issued after a
// service death is seen after the disconnect it issued for that death.

package ge;

import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.PriorityQueue;
import java.util.Random;
import java.util.Set;

final class PlayBillingSim {
    static final String[] SKUS = {"pro", "extra"};   // non-consumables in the Play catalogue

    static final class Violation extends RuntimeException {
        private static final long serialVersionUID = 1L;
        Violation(String msg) { super(msg); }
    }

    // ── Virtual clock and main looper ──────────────────────────────────
    static final class Sched implements PlayPort.Scheduler {
        private static final class Ev {
            final long t, seq;
            final Runnable r;
            final boolean core;   // scheduled by the bridge itself, not by the world
            Ev(long t, long seq, Runnable r, boolean core) { this.t = t; this.seq = seq; this.r = r; this.core = core; }
        }
        long now;
        private long seq;
        private final PriorityQueue<Ev> q = new PriorityQueue<>(
                (a, b) -> a.t != b.t ? Long.compare(a.t, b.t) : Long.compare(a.seq, b.seq));
        @Override public long now() { return now; }
        @Override public void postDelayed(Runnable r, long delayMs) { add(r, delayMs, false); }
        void add(Runnable r, long delayMs, boolean core) { q.add(new Ev(now + Math.max(0, delayMs), seq++, r, core)); }
        // Timers the bridge has pending: what would wake the app.
        int coreTimers() {
            int n = 0;
            for (Ev e : q) if (e.core) n++;
            return n;
        }
        @Override public void remove(Runnable r) { q.removeIf(e -> e.r == r); }
        void post(Runnable r) { postDelayed(r, 0); }
        private long sameInstant;
        boolean step(long until) {
            Ev e = q.peek();
            if (e == null || e.t > until) return false;
            q.poll();
            sameInstant = e.t > now ? 0 : sameInstant + 1;
            if (sameInstant > 100_000) throw new Violation("livelock: 100000 events at t=" + now);
            now = Math.max(now, e.t);
            e.r.run();
            return true;
        }
    }

    // Fault rates, per seed. All zero for the scripted regressions.
    static final class Faults {
        double bindHang, bindFail, setupError, transientError, ackError, ackEffectThenDrop,
               answerOnDeath,   // a request in flight at Play's death answers SERVICE_DISCONNECTED (else times out)
               readyRace,       // [B8] a rebind's setup finishes just before startConnection takes the lock (offset 8)
               rebindRace,      // [B8] a rebind's setup finishes inside startConnection's unlocked window (offset 342)
               okAfterDisconnect, // [B8] a setup's OK from Billing's executor lands after the disconnect that followed it
               launchError;     // [B8] launchBillingFlow fails (and reports it to onPurchasesUpdated too)
        long latency = 300;   // max Play latency per request, ms
        boolean calm;         // sheets end in a purchase; no faults
        static Faults none() { return new Faults(); }
        static Faults random(Random r) {
            Faults f = new Faults();
            f.bindHang = r.nextDouble() * 0.1;
            f.bindFail = r.nextDouble() * 0.05;
            f.setupError = r.nextDouble() * 0.15;
            f.transientError = r.nextDouble() * 0.2;
            f.ackError = r.nextDouble() * 0.3;
            f.ackEffectThenDrop = r.nextDouble() * 0.2;
            f.answerOnDeath = r.nextDouble();
            f.readyRace = r.nextDouble() * 0.5;
            f.rebindRace = r.nextDouble() * 0.5;
            f.okAfterDisconnect = r.nextDouble() * 0.5;
            f.launchError = r.nextDouble() * 0.1;
            f.latency = 50 + r.nextInt(2000);
            return f;
        }
    }

    final Random rnd;
    Faults faults;
    final Sched sched = new Sched();
    // The bridge's scheduler: the same looper, with its timers marked.
    private final PlayPort.Scheduler coreSched = new PlayPort.Scheduler() {
        @Override public long now() { return sched.now; }
        @Override public void postDelayed(Runnable r, long delayMs) { sched.add(r, delayMs, true); }
        @Override public void remove(Runnable r) { sched.remove(r); }
    };
    // Check the connection's shape (single use, one live client, every epoch
    // on the bound listener) as it happens. A regression that must show what
    // a broken shape leads to turns this off; the other invariants stay.
    // -Dge.sim.lenient=true turns it off for every run, to see what the random
    // walk makes of a bridge that breaks the shape.
    boolean strict = !Boolean.getBoolean("ge.sim.lenient");
    // The bridge's next connect() lands while a rebind's setup is running.
    boolean connectInSetupWindow;
    // Scripted runs: how long the player takes in the purchase sheet (-1:
    // random), and whether the app's current client hears a flow's end when
    // the client that launched it has been ended (-1: either).
    long sheetOpenMs = -1;
    int successorHears = -1;
    final ArrayDeque<String> trace = new ArrayDeque<>();
    final FakeNative nat = new FakeNative();
    final PlayBillingCore core;

    // ── The Play service ───────────────────────────────────────────────
    boolean playAlive = true;
    int incarnation = 1;
    boolean loaded;                       // [LAB] Play has loaded the app, this incarnation
    boolean loseDisconnects;              // fault injection beyond [B8]: a disconnect callback never arrives
    static final class ServerPurchase {
        final String token, sku;
        int state;
        boolean acked;
        ServerPurchase(String token, String sku, int state) { this.token = token; this.sku = sku; this.state = state; }
    }
    final Map<String, ServerPurchase> server = new LinkedHashMap<>();
    int nextToken = 1;
    final List<FakeClient> clients = new ArrayList<>();
    final List<List<String>> fetches = new ArrayList<>();   // every product-details request, in order

    // ── The app's activities ───────────────────────────────────────────
    Object activity = "A1";
    int nextActivity = 2;
    final Set<Object> destroyed = new HashSet<>();
    boolean resumed = true;
    static final Object PROXY = "ProxyBillingActivity";
    Sheet sheet;                          // the billing flow on screen
    static final class Sheet { FakeClient client; String sku; }
    int sheetsOpened;

    PlayBillingSim(long seed, Faults faults) {
        this.rnd = new Random(seed);
        this.faults = faults;
        PlayPort.Log log = new PlayPort.Log() {
            @Override public void i(String m) { note("core: " + m); }
            @Override public void w(String m) { note("core W: " + m); }
            @Override public void e(String m) { note("core E: " + m); }
        };
        core = new PlayBillingCore(activity, this::newClient, nat, coreSched, log, () -> false);
        nat.core = core;
        sched.post(core::start);
        sched.post(() -> core.querySkus(SKUS.clone(), new boolean[SKUS.length]));
    }

    // Every callback Play issues goes through here, in the order Play issues
    // it. A setup OK may lag its client's state change by a moment (Billing
    // 8 sets CONNECTED, then calls the listener on its own thread, so the
    // main looper can run something in between); anything Play issues later
    // still lands after it.
    private final List<Runnable> gap = new ArrayList<>();
    private final Runnable flushGap = this::flushGap;
    private void flushGap() {
        List<Runnable> rs = new ArrayList<>(gap);
        gap.clear();
        sched.remove(flushGap);
        for (Runnable r : rs) sched.post(r);
    }
    void playPost(Runnable r) {
        flushGap();
        sched.post(r);
    }
    private void playPostAfterGap(Runnable r) {
        gap.add(r);
        sched.remove(flushGap);
        sched.postDelayed(flushGap, rnd.nextInt(20));
    }

    void note(String s) {
        trace.addLast("t=" + sched.now + " " + s);
        if (trace.size() > 400) trace.removeFirst();
    }

    void fail(String what) { throw new Violation(what); }

    private boolean chance(double p) { return p > 0 && rnd.nextDouble() < p; }
    private long latency() { return 1 + (long) (rnd.nextDouble() * faults.latency); }

    boolean serverOwns(String sku) {
        for (ServerPurchase p : server.values()) {
            if (p.sku.equals(sku) && p.state == PlayPort.PURCHASE_PURCHASED) return true;
        }
        return false;
    }

    // ── BillingClient ──────────────────────────────────────────────────
    final class Binding {
        final FakeClient client;
        final PlayConnection.Link link;
        boolean bound = true;
        boolean connected;   // onServiceConnected has run (and no death since)
        boolean setupPending; // its setup (isBillingSupported) is running on Billing's executor
        boolean hung;        // [AND] this bind never connects
        int incarnation;
        Binding(FakeClient c, PlayConnection.Link l) { client = c; link = l; }
    }

    private PlayPort.Client newClient() {
        FakeClient c = new FakeClient(clients.size() + 1);
        clients.add(c);
        note("new client " + c.id);
        return c;
    }

    FakeClient current() { return (FakeClient) core.client(); }

    final class FakeClient implements PlayPort.Client {
        final int id;
        int state = PlayPort.STATE_DISCONNECTED;
        Binding binding;
        int starts;          // startConnection calls received
        boolean receiver;    // [B8] the purchases receiver is registered (zzam) and not yet unregistered
        final List<PlayConnection.Link> answeredOk = new ArrayList<>();   // every listener it has answered OK
        FakeClient(int id) { this.id = id; }

        private void connected() { state = PlayPort.STATE_CONNECTED; receiver = true; }

        @Override public int connectionState() { return state; }
        // [B8] zzbm: CONNECTED with a service binder and a ServiceConnection.
        @Override public boolean isReady() {
            return state == PlayPort.STATE_CONNECTED && binding != null && binding.bound && binding.connected;
        }

        private void setup(PlayConnection.Link link, int code) {
            note("client " + id + " posts setup " + code + " to " + link);
            if (code == PlayPort.OK) answeredOk.add(link);
            playPost(() -> core.onSetupFinished(link, code, ""));
        }

        @Override public void startConnection(PlayConnection.Link link) {
            note("client " + id + " startConnection(" + link + ") in state " + state);
            if (++starts > 1 && strict) fail("(s) single use: client " + id + " received startConnection " + starts + " times");
            Binding old = binding;
            // [B8] The caller read DISCONNECTED, but a rebind's setup task is
            // running on Billing's executor and finishes before
            // startConnection takes the lock: the client is ready after all.
            // The task answers its own (old) listener from the executor,
            // before or after what startConnection does next.
            Runnable oldOkAfter = null;
            if (old != null && old.bound && old.connected && old.setupPending
                    && state == PlayPort.STATE_DISCONNECTED && chance(faults.readyRace)) {
                old.setupPending = false;
                connected();
                note("client " + id + " RACE: the rebind's setup finished before startConnection took the lock");
                if (rnd.nextBoolean()) setup(old.link, PlayPort.OK);
                else oldOkAfter = () -> setup(old.link, PlayPort.OK);
            }
            // [B8] offset 8: a ready client answers the new listener OK at
            // once and keeps its ServiceConnection, old listener and all.
            if (isReady()) {
                note("client " + id + " is ready: " + link + " answered OK, " + old.link + " stays bound");
                setup(link, PlayPort.OK);
                if (oldOkAfter != null) oldOkAfter.run();
                return;
            }
            switch (state) {
                case PlayPort.STATE_CONNECTING: setup(link, PlayPort.DEVELOPER_ERROR); return;       // [B8]
                case PlayPort.STATE_CLOSED:     setup(link, PlayPort.SERVICE_DISCONNECTED); return;  // [B8]
                default: break;   // DISCONNECTED, or CONNECTED and not ready
            }
            if (old != null) old.bound = false;   // [B8] zzbj: the old listener hears nothing new
            Binding b = new Binding(this, link);
            binding = b;
            state = PlayPort.STATE_CONNECTING;
            // [B8] startConnection drops its lock around queryIntentServices.
            // A rebind's setup finishing there sets CONNECTED (zzam checks only
            // for CLOSED) and answers the old listener; startConnection then
            // sees CONNECTED (offset 342), skips bindService and answers the
            // new listener OK. The client is CONNECTED with nothing bound:
            // never ready.
            if (old != null && old.setupPending && chance(faults.rebindRace)) {
                old.setupPending = false;
                connected();
                b.bound = false;
                note("client " + id + " RACE: old setup finished inside startConnection; " + link + " answered OK, nothing bound");
                setup(old.link, PlayPort.OK);
                setup(link, PlayPort.OK);
                return;
            }
            if (chance(faults.bindFail)) {                // [B8] bind refused
                b.bound = false;
                binding = null;
                state = PlayPort.STATE_DISCONNECTED;
                setup(link, PlayPort.BILLING_UNAVAILABLE);
                return;
            }
            if (chance(faults.bindHang)) { b.hung = true; note("client " + id + " bind hangs"); return; }
            if (playAlive) sched.postDelayed(() -> serviceConnected(b), latency());
        }

        @Override public void endConnection() {
            note("client " + id + " endConnection");
            if (binding != null) binding.bound = false;
            binding = null;
            receiver = false;
            state = PlayPort.STATE_CLOSED;
        }

        // A request: refused at once with SERVICE_DISCONNECTED when not
        // connected [DOC]; otherwise answered later by the service
        // incarnation it reached. [B8] every async call runs under a 30 s
        // timeout (BillingClientImpl.zzK with a timeout runnable), so one the
        // service never answers (lost with a dying service, or an answer that
        // went missing) answers SERVICE_TIMEOUT. Whichever comes first wins.
        final class Req {
            boolean answered;
            final java.util.function.IntConsumer error;
            Req(java.util.function.IntConsumer error) { this.error = error; }
            void answer(Runnable r) { if (answered) return; answered = true; playPost(r); }
            void fail(int code) { if (answered) return; answered = true; playPost(() -> error.accept(code)); }
        }

        private Req request(java.util.function.IntConsumer error) {
            Req r = new Req(error);
            if (!isReady()) {   // [B8] every request checks zzbm (isReady)
                r.fail(PlayPort.SERVICE_DISCONNECTED);
                return null;
            }
            sched.postDelayed(() -> r.fail(PlayPort.SERVICE_TIMEOUT), 30_000);
            return r;
        }

        private void serve(Req r, Runnable work) {
            final int inc = incarnation;
            sched.postDelayed(() -> {
                if (!playAlive || incarnation != inc) {      // [ASSUMED] lost with the service
                    if (chance(faults.answerOnDeath)) r.fail(PlayPort.SERVICE_DISCONNECTED);
                    return;                                  // else the timeout answers
                }
                work.run();
            }, latency());
        }

        @Override public void queryProductDetails(String[] skus, boolean[] sub, PlayPort.ProductsAnswer a) {
            fetches.add(java.util.Arrays.asList(skus.clone()));
            Req r = request(code -> a.answer(code, "", Collections.emptyList(), Collections.emptyList()));
            if (r == null) return;
            serve(r, () -> {
                if (chance(faults.transientError)) { r.fail(PlayPort.NETWORK_ERROR); return; }
                List<PlayPort.Product> got = new ArrayList<>();
                List<String> not = new ArrayList<>();
                for (String s : skus) {
                    if (loaded) got.add(new PlayPort.Product(s, s, s, "$1", "USD", "details:" + s));
                    else not.add(s + " PRODUCT_NOT_FOUND");   // [LAB]
                }
                r.answer(() -> a.answer(PlayPort.OK, "", got, not));
            });
        }

        @Override public void queryPurchases(PlayPort.PurchasesAnswer a) {
            Req r = request(code -> a.answer(code, "", Collections.emptyList()));
            if (r == null) return;
            serve(r, () -> {
                if (chance(faults.transientError)) { r.fail(PlayPort.SERVICE_UNAVAILABLE); return; }
                List<PlayPort.Purchase> out = new ArrayList<>();
                if (loaded) {   // [LAB] unloaded: OK and empty
                    for (ServerPurchase p : server.values()) out.add(snapshot(p));
                }
                note("Play answers purchases query: " + out.size() + (loaded ? "" : " (unloaded)"));
                final boolean wasLoaded = loaded;
                r.answer(() -> {
                    nat.answerFromUnloadedPlay = !wasLoaded;
                    try { a.answer(PlayPort.OK, "", out); } finally { nat.answerFromUnloadedPlay = false; }
                });
            });
        }

        @Override public int launchBillingFlow(Object act, Object handle, String[] debug) {
            int refused = !isReady() ? PlayPort.SERVICE_DISCONNECTED
                        : chance(faults.launchError) ? PlayPort.ERROR : PlayPort.OK;
            if (refused != PlayPort.OK) {
                // [B8] a failed launch is also reported through
                // onPurchasesUpdated(result, null) (BillingClientImpl.zzn).
                if (state != PlayPort.STATE_CLOSED) playPost(() -> core.onPurchasesUpdated(refused, "", null));
                return refused;
            }
            if (destroyed.contains(act) || act == PROXY) fail("billing flow launched on a dead or foreign activity " + act);
            if (sheet != null) fail("two Play purchase flows open at once");
            String sku = ((String) handle).substring("details:".length());
            Sheet s = new Sheet();
            s.client = this;
            s.sku = sku;
            sheet = s;
            sheetsOpened++;
            note("sheet opens for " + sku + " on client " + id);
            pause();
            sched.post(() -> core.onActivityResumed(PROXY, false));   // Play's proxy activity is in front
            sched.postDelayed(() -> resolveSheet(s), sheetOpenMs >= 0 ? sheetOpenMs : latency() * 3);
            return PlayPort.OK;
        }

        @Override public void acknowledge(String token, PlayPort.AckAnswer a) {
            Req r = request(a::answer);
            if (r == null) return;
            serve(r, () -> {
                ServerPurchase p = server.get(token);
                if (p == null) { r.fail(PlayPort.ITEM_NOT_OWNED); return; }
                if (chance(faults.ackError)) { r.fail(PlayPort.ERROR); return; }
                p.acked = true;   // [ASSUMED] acknowledging again answers OK
                note("Play acknowledged " + token);
                if (chance(faults.ackEffectThenDrop)) return;   // acknowledged, the answer lost: the timeout answers
                r.answer(() -> a.answer(PlayPort.OK));
            });
        }
    }

    private static PlayPort.Purchase snapshot(ServerPurchase p) {
        return new PlayPort.Purchase(Collections.singletonList(p.sku), p.state, p.acked, p.token);
    }

    // [AND] Android connects a binding: setup runs and answers its listener.
    private void serviceConnected(Binding b) {
        if (!b.bound || b.hung || !playAlive || b.client.state == PlayPort.STATE_CLOSED || b.connected) return;
        b.connected = true;
        b.setupPending = true;
        b.incarnation = incarnation;
        note("client " + b.client.id + " service connected (" + b.link + ")");
        if (connectInSetupWindow && b.client == current()) {
            connectInSetupWindow = false;
            note("the bridge's connect() lands while this setup runs");
            sched.post(core::connect);
        }
        sched.postDelayed(() -> {
            // [B8] the setup runs to the end even if its binding has since
            // been unbound; only CLOSED or the service dying stops it.
            if (!b.setupPending || !b.connected || b.incarnation != incarnation
                    || b.client.state == PlayPort.STATE_CLOSED) return;
            b.setupPending = false;
            if (chance(faults.setupError)) {
                b.client.state = PlayPort.STATE_DISCONNECTED;
                b.client.setup(b.link, PlayPort.SERVICE_UNAVAILABLE);
            } else {
                b.client.connected();
                b.client.answeredOk.add(b.link);
                note("client " + b.client.id + " CONNECTED; OK to " + b.link + " follows");
                playPostAfterGap(() -> core.onSetupFinished(b.link, PlayPort.OK, ""));
            }
        }, latency());
    }

    // ── Chaos ──────────────────────────────────────────────────────────

    // [AND][B8] Play's process dies: every connected binding hears
    // onServiceDisconnected; nothing is unbound; requests in flight are lost.
    void playDies() {
        if (!playAlive) return;
        note("Play dies");
        playAlive = false;
        incarnation++;
        loaded = false;
        // [B8] a setup OK still on its way from Billing's executor may land
        // after this disconnect.
        boolean okLate = chance(faults.okAfterDisconnect);
        for (FakeClient c : clients) {
            Binding b = c.binding;
            if (b == null || !b.bound || !b.connected) continue;
            b.connected = false;
            b.setupPending = false;
            if (c.state != PlayPort.STATE_CLOSED) c.state = PlayPort.STATE_DISCONNECTED;
            disconnect(c, b, okLate);
        }
    }

    private void disconnect(FakeClient c, Binding b) { disconnect(c, b, false); }

    private void disconnect(FakeClient c, Binding b, boolean okLate) {
        if (loseDisconnects) { note("client " + c.id + " disconnect to " + b.link + " LOST"); return; }
        note("client " + c.id + " posts disconnect to " + b.link + (okLate && !gap.isEmpty() ? " (ahead of a pending OK)" : ""));
        if (okLate) sched.post(() -> core.onServiceDisconnected(b.link));
        else playPost(() -> core.onServiceDisconnected(b.link));
    }

    // [AND] Play comes back: Android reconnects every binding still bound.
    void playRestarts(boolean loadedAtOnce) {
        if (playAlive) return;
        note("Play restarts" + (loadedAtOnce ? " (loaded)" : " (unloaded)"));
        playAlive = true;
        loaded = loadedAtOnce;
        for (FakeClient c : clients) {
            Binding b = c.binding;
            if (b != null && b.bound && !b.hung && c.state != PlayPort.STATE_CLOSED) {
                sched.postDelayed(() -> serviceConnected(b), latency());
            }
        }
    }

    // [B8] onBindingDied on the current client's binding.
    void bindingDies() {
        FakeClient c = current();
        Binding b = c == null ? null : c.binding;
        if (b == null || !b.bound || !b.connected) return;
        note("binding dies on client " + c.id);
        b.bound = false;
        b.connected = false;
        c.binding = null;
        c.state = PlayPort.STATE_DISCONNECTED;
        disconnect(c, b);
    }

    void appLoads() {
        if (playAlive && !loaded) { note("Play loads the app"); loaded = true; }
    }

    private void pause() {
        if (!resumed) return;
        resumed = false;
        Object a = activity;
        sched.post(() -> core.onActivityPaused(a));
    }

    private void resume() {
        if (resumed || sheet != null) return;
        resumed = true;
        Object a = activity;
        sched.post(() -> core.onActivityResumed(a, true));
    }

    // The player leaves the app, and stays away until toForeground().
    void toBackground() {
        if (sheet != null || !resumed) return;
        note("app to background");
        pause();
    }

    void toForeground() {
        note("app to foreground");
        resume();
    }

    // The player leaves the app and comes back.
    void backgroundCycle() {
        if (sheet != null || !resumed) return;
        note("app to background");
        pause();
        sched.postDelayed(this::resume, latency() * 2);
    }

    // [DOC] a config change (rotation, fold, dark mode) recreates the activity.
    void recreateActivity() {
        Object old = activity;
        activity = "A" + nextActivity++;
        destroyed.add(old);
        note("activity " + old + " recreated as " + activity);
        if (sheet != null) return;   // the new one comes to the front when the sheet closes
        if (resumed) {
            resumed = false;
            sched.post(() -> core.onActivityPaused(old));
        }
        resume();
    }

    private void resolveSheet(Sheet s) {
        if (sheet != s) return;
        sheet = null;
        int code;
        List<PlayPort.Purchase> ps = null;
        double r = faults.calm ? 0 : rnd.nextDouble();
        if (serverOwns(s.sku)) {
            code = PlayPort.ITEM_ALREADY_OWNED;
        } else if (r < 0.5) {
            ServerPurchase p = new ServerPurchase("tok" + nextToken++, s.sku, PlayPort.PURCHASE_PURCHASED);
            server.put(p.token, p);
            code = PlayPort.OK;
            ps = Collections.singletonList(snapshot(p));
        } else if (r < 0.6) {
            ServerPurchase p = new ServerPurchase("tok" + nextToken++, s.sku, PlayPort.PURCHASE_PENDING);
            server.put(p.token, p);
            code = PlayPort.OK;
            ps = Collections.singletonList(snapshot(p));
        } else if (r < 0.9) {
            code = PlayPort.USER_CANCELED;
        } else {
            code = PlayPort.ERROR;
        }
        note("sheet for " + s.sku + " ends: " + code);
        final int fc = code;
        final List<PlayPort.Purchase> fps = ps;
        // [B8][ASSUMED] heard by the client that launched it unless ended;
        // then by the current client if its receiver is registered, or lost.
        Runnable update = () -> {
            boolean heard = s.client.state != PlayPort.STATE_CLOSED
                    || (current() != null && current().receiver
                        && (successorHears < 0 ? rnd.nextBoolean() : successorHears == 1));
            if (heard) playPost(() -> core.onPurchasesUpdated(fc, "", fps));
            else note("the flow's end reaches no client: the one that launched it was ended");
        };
        if (rnd.nextBoolean()) { update.run(); resume(); } else { resume(); update.run(); }
    }

    // [DOC] a pending purchase completes; the update may or may not reach us.
    void pendingClears() {
        for (ServerPurchase p : server.values()) {
            if (p.state != PlayPort.PURCHASE_PENDING) continue;
            p.state = PlayPort.PURCHASE_PURCHASED;
            note("pending " + p.token + " completes");
            FakeClient c = current();
            if (rnd.nextBoolean() && c != null && c.state != PlayPort.STATE_CLOSED) {
                PlayPort.Purchase snap = snapshot(p);
                playPost(() -> core.onPurchasesUpdated(PlayPort.OK, "", Collections.singletonList(snap)));
            }
            return;
        }
    }

    // ── Running and checking ───────────────────────────────────────────

    void run(long ms) {
        long until = sched.now + ms;
        while (sched.step(until)) checkStep();
        sched.now = Math.max(sched.now, until);
    }

    long lagSince = -1;
    long lastEpoch;

    // Invariants that hold between any two events.
    void checkStep() {
        PlayConnection conn = core.connection();
        // (c) The bridge's view of the connection follows the client's within
        // a bound: up exactly when the client is connected on the listener
        // the bridge holds live, and never up on a listener that is not bound.
        // Every Play callback is posted the moment Play issues it, so a
        // correct bridge lags by nothing; a bridge that drops a live callback
        // lags until some later timeout (30 s) rescues it, or for good.
        FakeClient c = current();
        if (c == null) return;   // not started yet
        // (s) Single use. No client is started twice (checked where it would
        // happen, in startConnection); a replaced client is ended, so only
        // the current one can be bound or call back; and every epoch begins
        // on the client whose one ServiceConnection carries the live link.
        if (strict) {
            for (FakeClient k : clients) {
                if (k != c && k.state != PlayPort.STATE_CLOSED) {
                    fail("(s) client " + k.id + " was replaced by client " + c.id + " but never ended (state " + k.state + ")");
                }
            }
            if (conn.isUp() && conn.upEpoch() != lastEpoch && (c.binding == null || c.binding.link != conn.live())) {
                fail("(s) epoch " + conn.upEpoch() + " began on " + conn.live() + " while client " + c.id + " is bound with "
                        + (c.binding == null ? "nothing" : c.binding.link));
            }
        }
        boolean clientUpOnLive = c.isReady();
        // Every epoch begins on a client that is ready: an OK for a client
        // connected to nothing, or one that died meanwhile, is not believed.
        if (conn.isUp() && conn.upEpoch() != lastEpoch && !c.isReady()) {
            fail("(c) epoch " + conn.upEpoch() + " began on client " + c.id + " in state " + c.state + " that is not ready");
        }
        lastEpoch = conn.upEpoch();
        boolean upUnbound = strict && conn.isUp() && (c.binding == null || c.binding.link != conn.live());
        // Up on a client that is no longer ready, with no callback to say so,
        // is noticed by the bridge's foreground health check or by the next
        // request; in the background it may wait for either.
        boolean deadUnnoticed = conn.isUp() && !clientUpOnLive;
        boolean lagging = clientUpOnLive != conn.isUp() || upUnbound;
        if (deadUnnoticed && !resumed) lagging = false;
        if (lagging) {
            if (lagSince < 0) lagSince = sched.now;
            else if (sched.now - lagSince > 5_000) {
                fail("(c) for 5 s the bridge has been " + conn.phase() + " on " + conn.live()
                        + " while client " + c.id + " is in state " + c.state + " bound to "
                        + (c.binding == null ? "nothing" : c.binding.link));
            }
        } else {
            lagSince = -1;
        }
        // (b) No acknowledgement is lost: each one native is tracking is
        // retrying, or in flight on the epoch that is up.
        for (String token : nat.ackAttempts.keySet()) {
            boolean inFlight = conn.ackInFlight(token);
            if (inFlight && !conn.isUp()) fail("acknowledgement of " + token + " in flight on no connection");
            if (!inFlight && !core.ackRetryScheduled(token)) fail("acknowledgement of " + token + " lost: neither in flight nor retrying");
        }
        // Every query native is waiting on is open in the gate, so it will
        // answer (the gate bounds its life).
        if (nat.outstanding != 0 && (core.gate() == null || !core.gate().isOpen(nat.outstanding))) {
            fail("native waits on query " + nat.outstanding + ", which the bridge no longer holds");
        }
    }

    // Stop the chaos and let everything settle, then check that the bridge
    // converged on the truth.
    void calmAndCheck() {
        faults = Faults.none();
        faults.calm = true;
        faults.latency = 300;
        if (!playAlive) playRestarts(true);
        loaded = true;
        run(15 * 60_000);
        if (sheet != null) fail("a sheet never closed");
        // A last trip to the background reconciles (offers any unacknowledged
        // purchase again) the way a real resume does.
        backgroundCycle();
        run(5 * 60_000);
        FakeClient c = current();
        PlayConnection conn = core.connection();
        // (c) The bridge's view converges to the client's.
        if (c.state != PlayPort.STATE_CONNECTED) fail("calm: client never connected again (state " + c.state + ")");
        if (!conn.isUp()) fail("calm: client connected, but the bridge thinks it is " + conn.phase());
        if (c.binding == null || c.binding.link != conn.live()) fail("calm: the live link is not the listener bound to the client");
        if (conn.proof() == null) fail("calm: Play has loaded the app but the bridge never learned it");
        // (b) Every purchase is acknowledged in the end.
        for (ServerPurchase p : server.values()) {
            if (p.state == PlayPort.PURCHASE_PURCHASED && !p.acked) fail("calm: " + p.token + " never acknowledged");
        }
        if (!nat.ackAttempts.isEmpty()) fail("calm: acknowledgements still tracked: " + nat.ackAttempts.keySet());
        // Ownership converged, with a final authoritative answer.
        for (String sku : SKUS) {
            if (serverOwns(sku) != nat.owned.contains(sku)) fail("calm: ownership of " + sku + " is " + nat.owned.contains(sku));
        }
        if (!nat.lastFull) fail("calm: the last purchases query was not authoritative");
        if (nat.outstanding != 0 || nat.buy != null) fail("calm: native still waiting");
        // A buy works.
        for (String sku : SKUS) {
            if (serverOwns(sku)) continue;
            nat.buy(sku);
            run(2 * 60_000);
            if (!nat.owned.contains(sku) || !serverOwns(sku)) fail("calm: a buy of " + sku + " did not go through: " + nat.lastBuyResult);
            run(2 * 60_000);
            for (ServerPurchase p : server.values()) {
                if (p.state == PlayPort.PURCHASE_PURCHASED && !p.acked) fail("calm: the new purchase was never acknowledged");
            }
            break;
        }
    }

    // ── Native: a small model of iap_android.cpp and iap_ledger.h ──────
    final class FakeNative implements PlayPort.Native {
        PlayBillingCore core;
        final Set<String> owned = new HashSet<>();
        long billingEpoch;
        long outstanding;
        long nextQid = 1;
        boolean wantFresh;
        final Set<String> credits = new HashSet<>();
        final Set<String> during = new HashSet<>();
        final Set<Long> finished = new HashSet<>();
        boolean lastFull;
        boolean answerFromUnloadedPlay;   // the answer being delivered came from a Play that had not loaded the app
        int fullAnswers, partialAnswers, failedQueries, prunes;
        final Map<String, Integer> ackAttempts = new HashMap<>();   // AckTracker
        long nextOp = 1;
        Buy buy;
        String lastBuyResult = "";
        final Set<Long> javaAnswered = new HashSet<>();
        int buysOk;

        final class Buy {
            final long op;
            final String sku;
            long checkQid;       // the query that decides whether to launch
            boolean launched;
            long settleQid;      // after the flow ended unheard: settle by ownership after this query
            String settleError = "interrupted";
            Buy(long op, String sku) { this.op = op; this.sku = sku; }
        }

        private void startQuery() {
            long q = nextQid++;
            outstanding = q;
            credits.clear();
            during.clear();
            note("native starts query " + q);
            core.queryPurchases(q, 30_000);
        }

        // ledger.freshQuery: a query that starts now, or after the one in flight.
        private long fresh() {
            if (outstanding == 0) { long q = nextQid; startQuery(); return q; }
            wantFresh = true;
            return nextQid;
        }

        private void answerBuy(boolean ok, String why) {
            lastBuyResult = ok ? "ok" : why;
            note("native answers buy " + buy.op + " (" + buy.sku + "): " + lastBuyResult);
            if (ok) buysOk++;
            buy = null;
        }

        void buy(String sku) {
            if (buy != null || owned.contains(sku)) return;
            buy = new Buy(nextOp++, sku);
            note("game buys " + sku + " as op " + buy.op);
            buy.checkQid = fresh();   // non-consumable: launch only after a confirmed absence
        }

        void restore() { fresh(); }

        @Override public void billingReady(long epoch) {
            billingEpoch = Math.max(billingEpoch, epoch);
            if (outstanding == 0) startQuery();
        }

        @Override public void foreground() {
            if (buy != null && buy.launched && buy.settleQid == 0) buy.settleQid = fresh();
            else fresh();
        }

        @Override public void buyDeadline(long op) {}
        @Override public void productFetched(String sku, String t, String d, String p, String c) {}

        private void javaAnswers(long op) {
            if (op != 0 && !javaAnswered.add(op)) fail("the bridge answered buy " + op + " twice");
        }

        @Override public void purchaseResult(long op, String sku, int code, int state, String debug) {
            javaAnswers(op);
            note("native hears purchase op " + op + " " + sku + " code " + code + " state " + state);
            if (code == PlayPort.OK && state == PlayPort.PURCHASE_PURCHASED) {
                owned.add(sku);
                if (outstanding != 0) during.add(sku);
            }
            if (buy == null || buy.op != op || !buy.launched) return;
            if (code == PlayPort.OK && state == PlayPort.PURCHASE_PURCHASED) answerBuy(true, "");
            else if (code == PlayPort.OK && state == PlayPort.PURCHASE_PENDING) answerBuy(false, "pending");
            else if (code == PlayPort.ITEM_ALREADY_OWNED) { buy.settleError = "alreadyOwned"; buy.settleQid = fresh(); }
            else answerBuy(false, "code " + code);
        }

        @Override public void purchaseFailed(long op, String sku, String error) {
            javaAnswers(op);
            if (buy != null && buy.op == op) answerBuy(false, error);
        }

        @Override public void queryPurchase(long qid, String sku, int state) {
            if (qid == outstanding && state == PlayPort.PURCHASE_PURCHASED) credits.add(sku);
        }

        @Override public void queryFinished(long qid, boolean ok, String error, long sentEpoch, long catalogueEpoch) {
            if (!ok && !List.of("timeout", "serviceUnavailable", "billingUnavailable", "userCancelled",
                                "itemUnavailable", "developerError", "billingError").contains(error))
                fail("unstable query failure: " + error);
            if (!finished.add(qid)) fail("query " + qid + " answered twice");
            if (qid != outstanding) return;
            outstanding = 0;
            boolean full = false;
            if (ok) {
                // playbilling::QueryBasis::catalogueConfirmed
                full = sentEpoch != 0 && catalogueEpoch == sentEpoch && sentEpoch == billingEpoch;
                Set<String> next = new HashSet<>(credits);
                next.addAll(during);
                if (!full) next.addAll(owned);
                for (String s : owned) {
                    if (!next.contains(s) && serverOwns(s)) fail("(a) query " + qid + " pruned paid " + s);
                    if (!next.contains(s)) prunes++;
                }
                owned.clear();
                owned.addAll(next);
                // (f) Authority needs a loaded catalogue: an answer from a
                // Play that has not loaded the app is never taken as complete.
                if (full && answerFromUnloadedPlay) fail("(f) query " + qid + " took an unloaded Play's answer as authoritative");
                if (full) fullAnswers++; else partialAnswers++;
                lastFull = full;
            } else {
                failedQueries++;
                lastFull = false;
            }
            note("native: query " + qid + (ok ? (full ? " full" : " add-only") : " failed: " + error) + ", owned " + owned);
            if (buy != null && !buy.launched && buy.checkQid != 0 && qid >= buy.checkQid) {
                if (owned.contains(buy.sku)) answerBuy(true, "");
                else if (ok && full) {
                    buy.launched = true;
                    note("native launches buy " + buy.op);
                    core.launchPurchase(buy.op, buy.sku);
                } else answerBuy(false, "ownershipUnconfirmed");
            } else if (buy != null && buy.launched && buy.settleQid != 0 && qid >= buy.settleQid) {
                if (owned.contains(buy.sku)) answerBuy(true, "");
                else answerBuy(false, buy.settleError);
            }
            if (wantFresh && outstanding == 0) {
                wantFresh = false;
                startQuery();
            }
        }

        @Override public boolean ackBegin(String token) { return ackAttempts.putIfAbsent(token, 0) == null; }

        // AckTracker::result (iap_play_billing.h).
        @Override public long ackResult(String token, int code) {
            Integer n = ackAttempts.get(token);
            if (n == null) return -1;
            if (code == PlayPort.OK || code == PlayPort.ITEM_NOT_OWNED) { ackAttempts.remove(token); return -1; }
            n++;
            ackAttempts.put(token, n);
            long delay = 1_000;
            for (int i = 1; i < n && delay < 60_000; i++) delay *= 2;
            return Math.min(delay, 60_000);
        }
    }
}
