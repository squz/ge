# 🎯T231 Rotate check for a ge app that keeps one aspect
# (LargeScreenOrientation::Rotate): fold, unfold and turn a foldable with the
# app running, and after every change check that the app was never handed a
# frame in the other aspect, that ge rotated exactly when the screen called
# for it, and that the app's gravity points down its own frame once the
# device is turned to read it.
#
#   spyder run_script --path tools/rotate-check.star --params '{...}'
#
# Params:
#   device, path (or bundle_id), owner?   as fold-check.star.
#   env?        launch environment, "K=V;K=V". The app must run portrait-
#               locked under Rotate and publish ge's "layout" slice and a
#               "scene" slice with gravity in its frame (world y up), as
#               sample/tiltbuggy does with TILTBUGGY_ORIENTATION=portrait,
#               TILTBUGGY_LARGE_SCREEN=rotate.
#   steps?      comma list of postures (folded, unfolded, half_open) and
#               rotate=<portrait|landscape-left|landscape-right|
#               portrait-upside-down>. The run starts unfolded at the
#               device's natural rotation.
#   min_aspect? the app's rotateMinAspect (default 1.25).
#               "hold" checks the device as it is, with no change.
#   attach?     "1": check the app already running (bundle_id), no deploy or
#               launch, for a caller that drives the device between runs
#               (tools/rotate-cell.py).
#   keep_pose?  "1": start as the device is (no initial rotate / unfold), for
#               a caller that turned it itself (`adb emu rotate`: spyder's
#               rotate reads the display to know where the device is, and
#               under Rotate the display is held still).
#   want_sides? "both": fail unless both rotated sides were seen with
#               gravity checked (a screen long enough to rotate).
#               tools/edge-marker-probe.py --want-sides does the same across
#               several runs.
#
# Per step, from the app's "layout" slice (ge::PresentRotation 0 none,
# 1 BottomRight, 2 BottomLeft):
#   - same pid (handled in place);
#   - the frame (fullPts) is portrait, unless the screen is near-square
#     (below min_aspect), where an unrotated landscape frame is allowed;
#   - rotated exactly when the screen is landscape by min_aspect or more;
#   - on a large screen, the surface fills the display (no letterbox);
#   - gravity, on a rotated frame: when the in-plane reading lies within
#     30° of the frame's vertical axis, it must point down the frame (the
#     device has been turned until the frame is upright). A reading across
#     the frame means the player has not turned it yet; nothing to check.
# Each step also records a screenshot and the edge the frame's bottom should
# be on (bottom / right / left); tools/fold-cell.sh probes the app's edge
# marker (TILTBUGGY_EDGE_MARKER) in it.

device = params["device"] if "device" in params else ""
path = params["path"] if "path" in params else ""
bundle = params["bundle_id"] if "bundle_id" in params else ""
owner = params["owner"] if "owner" in params else ""
env = {}
for kv in (params["env"].split(";") if "env" in params and params["env"] else []):
    k, _, v = kv.partition("=")
    env[k] = v
steps_in = [x for x in (params["steps"] if "steps" in params
            else "folded,unfolded,rotate=landscape-left,rotate=landscape-right,rotate=portrait,folded,unfolded").split(",") if x]
min_aspect = float(params["min_aspect"]) if "min_aspect" in params and params["min_aspect"] else 1.25
want_sides = params["want_sides"] if "want_sides" in params else ""
keep_pose = "keep_pose" in params and params["keep_pose"] == "1"
attach = "attach" in params and params["attach"] == "1"

if not device or not (path or bundle):
    fail("rotate-check: params device and path (or bundle_id) are required")

TABLET_DP = 600.0
COS30_SQ = 0.75  # cos²(30°)

def r2(x):
    return int(x * 100) / 100.0

def field(d, k, default=None):
    if type(d) == "dict" and k in d:
        return d[k]
    return default

d = {}
if attach:
    keep_pose = True
elif path:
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
    fail("rotate-check: %s never connected to the app channel (debug build?)" % bundle)

def slice_of(name, key):
    r = app_state(session_id=sid, slice=name)
    if type(r) == "dict" and key not in r:
        for k in ["state", "result", "value", "slice"]:
            if k in r and type(r[k]) == "dict":
                return r[k]
    return r

def pid_now():
    r = is_running(device=device, bundle_id=bundle)
    if r["state"] != "running":
        return 0
    return r["pid"] if "pid" in r else -1

if not keep_pose:
    rotate(device=device, orientation="portrait", owner=owner)
    posture(device=device, state="unfolded", owner=owner)
L = None
for i in range(40):
    L = slice_of("layout", "fullPts")
    if field(L, "passes", 0) > 0:
        break
    sleep(250)
first_pid = pid_now()
if first_pid == 0:
    fail("rotate-check: %s is not running on %s" % (bundle, device))

failures = []
steps = []
sides_checked = {}
current = "unfolded"
for step in steps_in:
    if step == "hold":
        p = posture(device=device)
    elif step.startswith("rotate="):
        rotate(device=device, orientation=step[len("rotate="):], owner=owner)
        p = posture(device=device)
    else:
        p = posture(device=device, state=step, owner=owner)
        current = step
    # Let the layout pass and the gravity picker settle.
    sleep(2500)
    L = slice_of("layout", "fullPts")
    S = slice_of("scene", "gravity")
    shot = screenshot(device=device, owner=owner)
    now = pid_now()
    probs = []

    full = field(L, "fullPts", [0, 0, 0, 0])
    fw = full[2]
    fh = full[3]
    pr = field(L, "presentRotation", 0)
    ppt = field(L, "pixelsPerPt", 1.0)
    cls = field(L, "deviceClass", 0)
    # The physical surface, in points: the frame turned back.
    sw = fh if pr != 0 else fw
    sh = fw if pr != 0 else fh

    if now != first_pid:
        probs.append("pid %s -> %s (restarted, or gone if 0)" % (first_pid, now))
    if fw <= 0 or fh <= 0:
        probs.append("no frame size in the layout slice")
    else:
        surf_aspect = max(sw, sh) / min(sw, sh)
        want_rot = sw > sh and surf_aspect >= min_aspect
        if want_rot and pr == 0:
            probs.append("surface %sx%s pt (aspect %s) is landscape past %s but not rotated" % (int(sw), int(sh), r2(surf_aspect), min_aspect))
        if not want_rot and pr != 0:
            probs.append("rotated (%s) on a %sx%s pt surface that does not call for it" % (pr, int(sw), int(sh)))
        if fw > fh and fw / fh >= min_aspect:
            probs.append("frame %sx%s pt is landscape (aspect %s)" % (int(fw), int(fh), r2(fw / fh)))
        # No letterbox on a large screen: the frame is the whole screen
        # (displayPts, the largest window the platform would give the app,
        # is in the frame's orientation too).
        disp = field(L, "displayPts", [0, 0])
        if cls == 2 and disp[0] > 0 and (abs(disp[0] - fw) > 1 or abs(disp[1] - fh) > 1):
            probs.append("frame %sx%s pt does not fill the %sx%s pt screen (letterboxed)" % (int(fw), int(fh), int(disp[0]), int(disp[1])))

    g = field(S, "gravity", {})
    gx = field(g, "x", 0.0)
    gy = field(g, "y", 0.0)
    gm2 = gx * gx + gy * gy
    gravity_checked = False
    # Judged on rotated frames only: that is ge's turn. An unrotated frame's
    # tilt is the platform's sensor framing, which on a foldable's cover
    # screen is its own question (🎯T232).
    if pr != 0 and gm2 > 1.0 and gy * gy >= COS30_SQ * gm2:
        gravity_checked = True
        if gy > 0:
            probs.append("gravity (%s, %s) points up the frame: the frame is upside down to the player" % (r2(gx), r2(gy)))
        else:
            sides_checked[pr] = True

    edge = "bottom"
    if pr == 1:
        edge = "right"
    elif pr == 2:
        edge = "left"

    steps.append({
        "step": step,
        "posture": field(p, "posture", ""),
        "display": [field(p, "width", 0), field(p, "height", 0)],
        "presentRotation": pr,
        "frame": [fw, fh],
        "gravity": [gx, gy],
        "gravity_checked": gravity_checked,
        "screenshot": shot["path"] if "path" in shot else "",
        "expect_bottom_edge": edge,
        "layout": L,
        "problems": probs,
    })
    for q in probs:
        failures.append("%s: %s" % (step, q))

if want_sides == "both":
    for side in [1, 2]:
        if side not in sides_checked:
            failures.append("never saw rotated side %s with the device turned to read it" % side)

result = {
    "recipe": "ge rotate-check",
    "device": device,
    "bundle_id": bundle,
    "session_id": sid,
    "pid": first_pid,
    "steps": steps,
    "failures": failures,
}
emit(result)
if failures:
    fail("rotate-check: %s problem(s): %s" % (len(failures), "; ".join(failures)))
