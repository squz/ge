# 🎯T227 Fold check for a ge app: fold, unfold and half-open a foldable with
# the app running, and after every change check what the app was told
# against what the device reports. Extends spyder's bundled fold_cycle
# (which checks only that the app survives) with ge's layout contract.
#
#   spyder run_script --path tools/fold-check.star \
#       --params device=emulator-5554 path=android/app/build/outputs/apk/debug/app-debug.apk
#
# Params:
#   device     a foldable spyder can set the posture of (a foldable Android
#              emulator such as spyder_fold).
#   path       the app to deploy (or bundle_id for one already installed).
#   postures?  comma list, default "folded,unfolded,half_open,unfolded"
#              (the run starts unfolded, so each entry is a change).
#              An entry "rotate=<portrait|landscape-left|...>" turns the
#              device instead (spyder rotate) without changing its posture.
#   env?       launch environment, "K=V;K=V" (e.g. TILTBUGGY_LARGE_SCREEN=free).
#   expect_large?  "lock" or "free": what an orientation-locked app's surface
#              should do on a tablet-sized screen after a rotate step — keep
#              its locked shape (lock: Android honours a game's lock), or
#              follow the device (free: largeScreenOrientation Free).
#   owner?     reservation owner when the device is reserved.
#
# The app must publish ge's "layout" state slice (sample/tiltbuggy does):
#   {passes, generation, bits, fullPts, uiSafePts, pixelsPerPt, displayPts, surfacePx,
#    deviceClass, orientation, fold: {state, vertical, separating, boundsPts}}
#
# Checks after each posture change (ge::DeviceClass 1 Phone 2 Tablet;
# ge::FoldState 0 None 1 Flat 2 HalfOpened; ge::ScreenOrientation 1/2
# portrait, 3/4 landscape):
#   - same pid: the change was handled in place, not by a restart;
#   - a new layout pass ran (generation advanced) after the change;
#   - the app's surface fills the display spyder reports (in either
#     orientation: a locked app may rotate);
#   - deviceClass is Tablet on a screen at least 600 dp across, Phone below
#     (the screen, displayPts: a letterboxed app keeps its screen's class);
#   - orientation agrees with the surface's shape;
#   - the fold: Flat with a crease when unfolded, HalfOpened when half open,
#     None when folded onto the cover screen.
# Every failure is collected, then the run fails listing them all.

device = params["device"] if "device" in params else ""
path = params["path"] if "path" in params else ""
bundle = params["bundle_id"] if "bundle_id" in params else ""
owner = params["owner"] if "owner" in params else ""
expect_large = params["expect_large"] if "expect_large" in params else ""
env = {}
for kv in (params["env"].split(";") if "env" in params and params["env"] else []):
    k, _, v = kv.partition("=")
    env[k] = v
postures = [x for x in (params["postures"] if "postures" in params
            else "folded,unfolded,half_open,unfolded").split(",") if x]
# A device spyder cannot fold (the iPhone Duo simulator, a physical
# foldable): postures="" checks the posture it is in, and expect_fold
# names the fold state that posture should report (FoldState number).
expect_fold = int(params["expect_fold"]) if "expect_fold" in params and params["expect_fold"] else -1

if not device or not (path or bundle):
    fail("fold-check: params device and path (or bundle_id) are required")

TABLET_DP = 600.0

def field(d, k, default=None):
    if type(d) == "dict" and k in d:
        return d[k]
    return default

# Deploy (or launch) and find this device's app-channel session. The same
# app may be connected from other devices too, so match the device as well
# as the bundle.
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
    fail("fold-check: %s never connected to the app channel (debug build?)" % bundle)

def layout():
    r = app_state(session_id=sid, slice="layout")
    # app_state returns the slice, possibly wrapped.
    if type(r) == "dict" and "fullPts" not in r:
        for k in ["state", "result", "value", "slice"]:
            if k in r and type(r[k]) == "dict":
                return r[k]
    return r

def pid_now():
    r = is_running(device=device, bundle_id=bundle)
    if r["state"] != "running":
        return 0
    return r["pid"] if "pid" in r else -1

# Start unfolded and settled, so the first change is a real one.
# The device keeps its rotation between runs, and where it is held decides
# what Android does with a locked game on the inner screen (rotate the
# screen, or letterbox the game), so start from its natural rotation.
if postures:
    rotate(device=device, orientation="portrait", owner=owner)
    posture(device=device, state="unfolded", owner=owner)
before = None
for i in range(40):
    before = layout()
    if field(before, "passes", 0) > 0:
        break
    sleep(250)
first_pid = pid_now()
if first_pid == 0:
    fail("fold-check: %s is not running on %s" % (bundle, device))

failures = []
steps = []
gen = field(before, "generation", 0)
current = "unfolded"
for step in postures:
    rotating = step.startswith("rotate=")
    if rotating:
        rotate(device=device, orientation=step[len("rotate="):], owner=owner)
        sleep(1500)
        p = posture(device=device)
        want = current
    else:
        want = step
        p = posture(device=device, state=want, owner=owner)
        current = want
    # Wait for a layout pass that has caught up with the display spyder
    # reports (the app sees the change a few frames after the device does).
    dw = field(p, "width", 0)
    dh = field(p, "height", 0)
    L = None
    for i in range(60):
        L = layout()
        px = field(L, "surfacePx", [0, 0])
        if field(L, "generation", 0) > gen and sorted(px) == sorted([dw, dh]):
            break
        if want == "half_open" and field(field(L, "fold", {}), "state", -1) == 2:
            break
        sleep(250)
    sleep(500)
    L = layout()
    shot = screenshot(device=device, owner=owner)
    now = pid_now()
    px = field(L, "surfacePx", [0, 0])
    ppt = field(L, "pixelsPerPt", 1.0)
    f = field(L, "fold", {})
    fstate = field(f, "state", -1)
    cls = field(L, "deviceClass", 0)
    orient = field(L, "orientation", 0)
    probs = []

    if now != first_pid:
        probs.append("pid %s -> %s (restarted, or gone if 0)" % (first_pid, now))
    if not rotating and want != "half_open" and field(L, "generation", 0) <= gen:
        probs.append("no layout pass after the change (generation %s)" % gen)
    # Android never rotates a large screen for an app. When the screen is
    # held tall and the game's lock is landscape, it honours the lock by
    # letterboxing the game (a wide box on the tall screen) until the user
    # turns the device. That happens after unfolding from a cover screen the
    # lock had turned sideways. Accept exactly that case; once the screen is
    # wide again the game must fill it.
    disp_now = field(L, "displayPts", [0, 0])
    letterbox_ok = (expect_large == "lock" and cls == 2 and px[0] > px[1] and
                    disp_now[1] > disp_now[0] and
                    px[0] <= disp_now[0] * ppt + 2 and px[1] <= disp_now[1] * ppt + 2)
    if dw and dh and sorted(px) != sorted([dw, dh]) and not letterbox_ok:
        probs.append("surface %s px but the display is %sx%s" % (px, dw, dh))
    disp = field(L, "displayPts", [0, 0])
    if ppt > 0 and px[0] > 0:
        # deviceClass follows the screen (displayPts), not the surface: a
        # letterboxed app on a tablet-sized screen is still on a tablet.
        short_dp = min(disp[0], disp[1]) if disp[0] > 0 else min(px[0], px[1]) / ppt
        want_cls = 2 if short_dp >= TABLET_DP else 1
        if cls != want_cls:
            probs.append("deviceClass %s for a %s dp short side (want %s)" % (cls, int(short_dp), want_cls))
    if px[0] > 0 and px[0] != px[1]:
        wide = px[0] > px[1]
        if wide and orient not in [3, 4]:
            probs.append("orientation %s on a wide surface" % orient)
        if not wide and orient not in [1, 2]:
            probs.append("orientation %s on a tall surface" % orient)
    if rotating and cls == 2 and expect_large and px[0] > 0:
        # spyder's posture report keeps the display's natural size; the app's
        # displayPts is the screen as currently rotated.
        surface_wide = px[0] > px[1]
        fills = disp[0] > 0 and abs(px[0] - disp[0] * ppt) <= 2 and abs(px[1] - disp[1] * ppt) <= 2
        if expect_large == "lock" and not surface_wide:
            probs.append("lock ignored on a large screen: surface %s is tall" % px)
        if expect_large == "free" and not fills:
            probs.append("free: surface %s px does not fill the %s pt screen (letterboxed)" % (px, disp))
    want_fold = {"unfolded": 1, "half_open": 2, "folded": 0}[want]
    if fstate != want_fold:
        probs.append("fold state %s, want %s" % (fstate, want_fold))
    if want_fold != 0:
        b = field(f, "boundsPts", [0, 0, 0, 0])
        if not (b[2] > 0 or b[3] > 0):
            probs.append("fold reported without crease bounds")

    steps.append({
        "posture": step,
        "reported": field(p, "posture", ""),
        "display": [dw, dh],
        "layout": L,
        "pid": now,
        "screenshot": shot["path"] if "path" in shot else "",
        "problems": probs,
    })
    for q in probs:
        failures.append("%s: %s" % (step, q))
    gen = field(L, "generation", gen)

if not postures:
    # Check the posture the device is in: the surface fills one of its
    # active displays, deviceClass matches the screen, orientation matches
    # the surface, and the fold is what the caller expects. Screenshot every
    # display.
    p = posture(device=device)
    L = layout()
    px = field(L, "surfacePx", [0, 0])
    ppt = field(L, "pixelsPerPt", 1.0)
    disp = field(L, "displayPts", [0, 0])
    probs = []
    shots = []
    sizes = []
    for dsp in field(p, "displays", []):
        sizes.append(sorted([field(dsp, "width", 0), field(dsp, "height", 0)]))
        sh = screenshot(device=device, display=str(field(dsp, "id", "")), owner=owner)
        shots.append({"display": field(dsp, "id", ""), "path": sh["path"] if "path" in sh else ""})
    if sizes and sorted(px) not in sizes:
        probs.append("surface %s px fills none of the displays %s" % (px, sizes))
    if ppt > 0 and disp[0] > 0:
        want_cls = 2 if min(disp[0], disp[1]) >= TABLET_DP else 1
        if field(L, "deviceClass", 0) != want_cls:
            probs.append("deviceClass %s for a %s pt screen (want %s)" % (field(L, "deviceClass", 0), disp, want_cls))
    if px[0] > 0 and px[0] != px[1]:
        o = field(L, "orientation", 0)
        if (px[0] > px[1]) != (o in [3, 4]):
            probs.append("orientation %s on a %s surface" % (o, px))
    fstate = field(field(L, "fold", {}), "state", -1)
    if expect_fold >= 0 and fstate != expect_fold:
        probs.append("fold state %s, want %s" % (fstate, expect_fold))
    if pid_now() != first_pid:
        probs.append("app not running")
    steps.append({"posture": "(as found)", "displays": field(p, "displays", []),
                  "layout": L, "screenshots": shots, "problems": probs})
    for q in probs:
        failures.append("as found: %s" % q)

result = {
    "recipe": "ge fold-check",
    "device": device,
    "bundle_id": bundle,
    "session_id": sid,
    "pid": first_pid,
    "steps": steps,
    "failures": failures,
}
emit(result)
if failures:
    fail("fold-check: %s problem(s): %s" % (len(failures), "; ".join(failures)))
