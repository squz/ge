# 🎯T120 / 🎯T162 Direct-mode iOS defaults: the status bar and the
# orientation an app gets with no plist key or code of its own.
#
#   spyder run_script --path tools/ios-defaults-check.star --params '{...}'
#
# Params:
#   device       an iOS simulator or device.
#   path         the app to deploy (or bundle_id for one already installed).
#   env?         launch environment, "K=V;K=V" (sample/tiltbuggy:
#                TILTBUGGY_IMMERSIVE=0, TILTBUGGY_STATUS_BAR=1,
#                TILTBUGGY_ORIENTATION=free|portrait).
#   status_bar?  "hidden" or "shown": what the app's top safe-area inset must
#                say. Checked only where a status bar is the only thing at
#                the top of the screen (an iPad); on an iPhone the bar sits
#                in the notch / Dynamic Island inset, or iOS hides it in
#                landscape, so the screenshot is the evidence there.
#   rotations?   comma list of spyder rotate targets (portrait,
#                landscape-left, landscape-right, portrait-upside-down),
#                simulator only. After each, the app's surface is checked
#                against `expect`.
#   expect?      "follow": the surface turns with the device (no lock, and the
#                plist allows the orientation); "landscape" / "portrait": the
#                surface keeps that shape (a lock, or a plist that allows only
#                that shape).
#   owner?       reservation owner.
#
# The app must publish ge's "layout" state slice (sample/tiltbuggy does).
# Every failure is collected, then the run fails listing them all.

device = params["device"] if "device" in params else ""
path = params["path"] if "path" in params else ""
bundle = params["bundle_id"] if "bundle_id" in params else ""
owner = params["owner"] if "owner" in params else ""
status_bar = params["status_bar"] if "status_bar" in params else ""
expect = params["expect"] if "expect" in params else ""
rotations = [x for x in (params["rotations"] if "rotations" in params else "").split(",") if x]
env = {}
for kv in (params["env"].split(";") if "env" in params and params["env"] else []):
    k, _, v = kv.partition("=")
    env[k] = v

if not device or not (path or bundle):
    fail("ios-defaults-check: params device and path (or bundle_id) are required")

def field(d, k, default=None):
    if type(d) == "dict" and k in d:
        return d[k]
    return default

if path:
    d = deploy_app(device=device, path=path, owner=owner, env=env)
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
    fail("ios-defaults-check: %s never connected to the app channel (debug build?)" % bundle)

def layout():
    r = app_state(session_id=sid, slice="layout")
    if type(r) == "dict" and "fullPts" not in r:
        for k in ["state", "result", "value", "slice"]:
            if k in r and type(r[k]) == "dict":
                return r[k]
    return r

# Let the launch settle: ge hides the bar shortly after the first frame
# (main-queue kicks), and the safe area follows a frame later.
L = None
for i in range(40):
    L = layout()
    if field(L, "passes", 0) > 0:
        break
    sleep(250)
sleep(2000)
L = layout()

failures = []
steps = []

def top_inset(L):
    full = field(L, "fullPts", [0, 0, 0, 0])
    ui = field(L, "uiSafePts", [0, 0, 0, 0])
    return ui[1] - full[1]

def check_shape(L, label):
    probs = []
    px = field(L, "surfacePx", [0, 0])
    o = field(L, "orientation", 0)
    if px[0] > 0 and px[0] != px[1] and (px[0] > px[1]) != (o in [3, 4]):
        probs.append("%s: orientation %s on a %s surface" % (label, o, px))
    return probs

# 1. Launch state: status bar.
probs = check_shape(L, "launch")
if status_bar and field(L, "deviceClass", 0) == 2:
    inset = top_inset(L)
    if status_bar == "hidden" and inset > 0.5:
        probs.append("status bar should be hidden, but the top safe inset is %s pt" % inset)
    if status_bar == "shown" and inset < 0.5:
        probs.append("status bar should be shown, but the top safe inset is %s pt" % inset)
shot = screenshot(device=device, owner=owner)
steps.append({"step": "launch", "layout": L, "top_inset_pts": top_inset(L),
              "screenshot": field(shot, "path", ""), "problems": probs})
failures.extend(probs)

# 2. Rotations (simulator): does the surface turn with the device?
gen = field(L, "generation", 0)
for to in rotations:
    rotate(device=device, orientation=to, owner=owner)
    tall_device = to.startswith("portrait")
    for i in range(40):
        sleep(250)
        L = layout()
        px = field(L, "surfacePx", [0, 0])
        if expect == "follow" and field(L, "generation", 0) > gen and (px[1] > px[0]) == tall_device:
            break
    sleep(1500)
    L = layout()
    px = field(L, "surfacePx", [0, 0])
    probs = check_shape(L, to)
    if px[0] > 0:
        tall = px[1] > px[0]
        if expect == "follow" and tall != tall_device:
            probs.append("%s: surface %s did not turn with the device" % (to, px))
        if expect == "landscape" and tall:
            probs.append("%s: surface %s is tall, want landscape (lock or plist)" % (to, px))
        if expect == "portrait" and not tall:
            probs.append("%s: surface %s is wide, want portrait (lock or plist)" % (to, px))
    shot = screenshot(device=device, owner=owner)
    steps.append({"step": "rotate=" + to, "layout": L, "top_inset_pts": top_inset(L),
                  "screenshot": field(shot, "path", ""), "problems": probs})
    failures.extend(probs)
    gen = field(L, "generation", gen)

result = {
    "recipe": "ge ios-defaults-check",
    "device": device,
    "bundle_id": bundle,
    "env": env,
    "status_bar": status_bar,
    "expect": expect,
    "steps": steps,
    "failures": failures,
}
emit(result)
if failures:
    fail("ios-defaults-check: %d failure(s): %s" % (len(failures), "; ".join(failures)))
