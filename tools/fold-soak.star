# 🎯T205.1 Fold soak for a ge app: fold and unfold a foldable N times with
# the app running and check the app survives every change in place.
#
#   spyder run_script --path tools/fold-soak.star \
#       --params device=emulator-5554 path=android/app/build/outputs/apk/debug/app-debug.apk
#
# Params:
#   device     a foldable spyder can set the posture of (a foldable Android
#              emulator: spyder_fold, or a pool clone of ge_fold_10pro).
#   path       the app to deploy (or bundle_id for one already installed).
#   cycles?    fold+unfold pairs, default 20 (40 posture changes).
#   env?       launch environment, "K=V;K=V" (e.g. GE_ANDROID_RENDERER=gles).
#   owner?     reservation owner when the device is reserved.
#
# The app must be a debug build on the app channel (ge's engine methods
# gfx_stats and the "layout" state slice, which every ge app publishes once
# it registers it — sample/tiltbuggy and multimaze2 do).
#
# Checks, collected and reported together:
#   - same pid throughout: each change was handled in place, no restart;
#   - after each change a layout pass ran (layout generation advanced) and
#     the app's surface reached the size of the display spyder reports
#     (either orientation; a landscape-locked app letterboxed on a tall
#     inner screen is accepted, as in fold-check.star);
#   - the app drew after each change (sokol's commit count advanced past
#     the count read before the change): no frozen frame;
#   - sokol's live object counts (buffers, images, samplers, views,
#     shaders, pipelines) in each posture equal the counts the first visit
#     to that posture settled at: a surface rebuild leaks nothing.

device = params["device"] if "device" in params else ""
path = params["path"] if "path" in params else ""
bundle = params["bundle_id"] if "bundle_id" in params else ""
owner = params["owner"] if "owner" in params else ""
cycles = int(params["cycles"]) if "cycles" in params and params["cycles"] else 20
env = {}
for kv in (params["env"].split(";") if "env" in params and params["env"] else []):
    k, _, v = kv.partition("=")
    env[k] = v

if not device or not (path or bundle):
    fail("fold-soak: params device and path (or bundle_id) are required")

POOLS = ["buffers", "images", "samplers", "views", "shaders", "pipelines"]

def field(d, k, default=None):
    if type(d) == "dict" and k in d:
        return d[k]
    return default

def unwrap(r, key):
    # app_state / app_call results may come wrapped; find the dict with `key`.
    if type(r) == "dict" and key not in r:
        for k in ["result", "state", "value", "slice"]:
            if k in r and type(r[k]) == "dict":
                return r[k]
    return r

if path:
    d = deploy_app(device=device, path=path, bundle_id=bundle, owner=owner, env=env) if bundle else deploy_app(device=device, path=path, owner=owner, env=env)
    bundle = d["bundle_id"]
else:
    d = launch_app(device=device, bundle_id=bundle, owner=owner, env=env)

sid = field(d, "session_id", "")
for i in range(40):
    if sid:
        break
    for l in app_channel_list()["listeners"]:
        if l["bundle_id"] == bundle and field(l, "device_id", device) == device:
            for s in l["sessions"]:
                sid = s["session_id"]
    sleep(500)
if not sid:
    fail("fold-soak: %s never connected to the app channel (debug build?)" % bundle)

def layout():
    return unwrap(app_state(session_id=sid, slice="layout"), "fullPts")

def gfx():
    return unwrap(app_call(session_id=sid, method="gfx_stats", params={}), "commits")

def counts(g):
    return {p: field(field(g, p, {}), "alive", -1) for p in POOLS}

def pid_now():
    r = is_running(device=device, bundle_id=bundle)
    if r["state"] != "running":
        return 0
    return r["pid"] if "pid" in r else -1

# Start unfolded, held in the natural rotation, and settled.
rotate(device=device, orientation="portrait", owner=owner)
posture(device=device, state="unfolded", owner=owner)
L = None
for i in range(40):
    L = layout()
    if field(L, "passes", 0) > 0:
        break
    sleep(250)
sleep(3000)
first_pid = pid_now()
if first_pid == 0:
    fail("fold-soak: %s is not running on %s" % (bundle, device))

settled = {"unfolded": counts(gfx())}
failures = []
steps = []
gen = field(layout(), "generation", 0)
shots = []

for c in range(cycles):
    for want in ["folded", "unfolded"]:
        before = field(gfx(), "commits", 0)
        p = posture(device=device, state=want, owner=owner)
        dw = field(p, "width", 0)
        dh = field(p, "height", 0)
        caught = False
        for i in range(80):
            L = layout()
            px = field(L, "surfacePx", [0, 0])
            if field(L, "generation", 0) > gen and sorted(px) == sorted([dw, dh]):
                caught = True
                break
            sleep(250)
        # Let the layout pass's settling frames land.
        sleep(1000)
        L = layout()
        g = gfx()
        now = pid_now()
        px = field(L, "surfacePx", [0, 0])
        ppt = field(L, "pixelsPerPt", 1.0)
        disp = field(L, "displayPts", [0, 0])
        probs = []
        if now != first_pid:
            probs.append("pid %s -> %s (restarted, or gone if 0)" % (first_pid, now))
        if field(L, "generation", 0) <= gen:
            probs.append("no layout pass after the change (generation %s)" % gen)
        letterbox = (field(L, "deviceClass", 0) == 2 and px[0] > px[1] and disp[1] > disp[0] and
                     px[0] <= disp[0] * ppt + 2 and px[1] <= disp[1] * ppt + 2)
        if not caught and not letterbox:
            probs.append("surface %s px never matched the %sx%s display" % (px, dw, dh))
        commits = field(g, "commits", 0)
        if commits <= before:
            probs.append("no frame drawn after the change (commits %s -> %s)" % (before, commits))
        cnt = counts(g)
        if want not in settled:
            settled[want] = cnt
        elif cnt != settled[want]:
            diff = ["%s %s->%s" % (k, settled[want][k], cnt[k]) for k in POOLS if cnt[k] != settled[want][k]]
            probs.append("sokol pools changed: %s" % ", ".join(diff))
        shot = ""
        if c == 0 or c == cycles - 1:
            sh = screenshot(device=device, owner=owner)
            shot = sh["path"] if "path" in sh else ""
        steps.append({"cycle": c + 1, "posture": want, "display": [dw, dh], "surfacePx": px,
                      "generation": field(L, "generation", 0), "commits": [before, commits],
                      "pools": cnt, "pid": now, "screenshot": shot, "problems": probs})
        for q in probs:
            failures.append("cycle %d %s: %s" % (c + 1, want, q))
        gen = field(L, "generation", gen)
        if now == 0:
            break
    if pid_now() == 0:
        break

result = {
    "recipe": "ge fold-soak",
    "device": device,
    "bundle_id": bundle,
    "session_id": sid,
    "pid": first_pid,
    "cycles": cycles,
    "changes": len(steps),
    "settled_pools": settled,
    "steps": steps,
    "failures": failures,
}
emit(result)
if failures:
    fail("fold-soak: %s problem(s): %s" % (len(failures), "; ".join(failures[:12])))
