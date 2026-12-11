#!/usr/bin/env python3
"""stream-matrix.py — the four-game sokol command-stream device matrix (🎯T204.8).

One command, `make stream-matrix`, runs every game × device cell and writes a
dated per-cell table. The workflow lives in tools/stream-matrix.cv and runs as
one detached cv job:

  * the four game servers build first (`make ge/server` in each game);
  * each game × device cell is its own recipe holding the machine-wide `lab`
    pool, so cells from this matrix and other lab users never overlap;
  * the report step writes table.md / table.json and fails if any cell did.

A cell (`stream-matrix.py cell <game> <cell> --out DIR`) does, under a spyder
reservation held for the whole cell:

  1. start the game's stream server against spyder's relay (GE_SERVER) under a
     unique name, and wait for it to register;
  2. `spyder launch-player` on the device — spyder gives the player a relay
     address it can reach (adb reverse / usbmux, spyder 🎯T257);
  3. require `transport=cmdstream` in the server log and no H.264 fallback;
  4. after a warm-up, read the player's own `PlayerFPS` lines for 30 s and
     require a mean presented rate >= 55 fps with every second on cmdstream;
  5. tap the device and require the server to log the press (ge's
     "glass press #N reached server" line);
  6. the parity oracle (🎯T204.7): server render vs the player's replay of frame PARITY_SEQ;
  7. on any exit: terminate the player (spyder drops its relay forward), stop
     the server's process group, release the reservation.

The cell always writes its JSON and exits 0, so one failing cell does not stop
the rest of the matrix; the report step carries the verdict.

Cells: iphone, ipad, android-phone, android-tablet, fold-emu-folded,
fold-emu-unfolded, fold-real. Devices default to the lab's aliases and can be
overridden with STREAM_MATRIX_DEVICE_<CELL> (upper-case, '-' → '_'). The
real-Fold cell runs only when STREAM_MATRIX_REAL_FOLD=1 *and* spyder reports
the device connected; otherwise it is skipped with the reason in the table.

Game checkouts default to ~/work/github.com/squz/<game> (tiltbuggy: this ge
tree's sample) and can be overridden with STREAM_MATRIX_DIR_<GAME>.
"""

from __future__ import annotations

import argparse
import datetime as dt
import glob
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import time
import urllib.request
from dataclasses import dataclass
from pathlib import Path

GE_ROOT = Path(__file__).resolve().parent.parent
RELAY = os.environ.get("STREAM_MATRIX_RELAY", "127.0.0.1:3030")
OWNER = os.environ.get("STREAM_MATRIX_OWNER", "stream-matrix")

FPS_MIN = 55.0
MEASURE_S = 30.0
WARMUP_S = 8.0
REGISTER_TIMEOUT_S = 90.0
TRANSPORT_TIMEOUT_S = 120.0
FIRST_STEADY_TIMEOUT_S = 180.0
TOUCH_TIMEOUT_S = 10.0
RESERVE_TTL_S = 1200

FOLD_AVD = os.environ.get("STREAM_MATRIX_FOLD_AVD", "spyder_fold")

# The parity oracle (🎯T204.7) compares the server's own render of one frame
# (GE_PARITY_OUT_DIR / GE_PARITY_FRAME_SEQ → server_<seq>.png) with the
# player's replay of it. spyder ≥ v0.124.0 carries the request to a device:
# launch_player parity_seq=N makes the player save that frame in its own
# container, and pull_parity_frame copies it to the host.
PARITY_SEQ = int(os.environ.get("STREAM_MATRIX_PARITY_SEQ", "240"))
PARITY_ORACLE = GE_ROOT / "tools" / "parity-oracle.py"
# Player sokol backend (server log "backend=N(name)") → oracle tolerance class.
PARITY_BACKEND = {"metal_macos": "metal", "metal_ios": "metal", "metal_simulator": "metal",
                  "vulkan": "vulkan", "gles3": "gles3"}

GAMES = {
    "tiltbuggy": GE_ROOT / "sample" / "tiltbuggy",
    "yourworld2": Path.home() / "work/github.com/squz/yourworld2",
    "multimaze2": Path.home() / "work/github.com/squz/multimaze2",
    "esfera2": Path.home() / "work/github.com/squz/esfera2",
}
# STREAM_MATRIX_DIR_<GAME>=<checkout> runs a game from another checkout (a
# worktree at the app's released pin) instead of its primary working copy,
# which may be on someone else's branch.
for _g in list(GAMES):
    if _d := os.environ.get(f"STREAM_MATRIX_DIR_{_g.upper()}"):
        GAMES[_g] = Path(_d)


@dataclass(frozen=True)
class Cell:
    name: str
    kind: str  # "device" | "fold-emu" | "fold-real"
    device: str = ""  # spyder alias (kind == device / fold-real)
    posture: str = ""  # "fold" | "unfold" (fold-emu)


CELLS = {
    "iphone": Cell("iphone", "device", device="Minicades Test iPhone"),
    "ipad": Cell("ipad", "device", device="Jevons"),
    "android-phone": Cell("android-phone", "device", device="S24"),
    "android-tablet": Cell("android-tablet", "device", device="Pixel"),
    "fold-emu-folded": Cell("fold-emu-folded", "fold-emu", posture="fold"),
    "fold-emu-unfolded": Cell("fold-emu-unfolded", "fold-emu", posture="unfold"),
    "fold-real": Cell("fold-real", "fold-real", device="Fold"),
}


def env_key(prefix: str, name: str) -> str:
    return prefix + name.upper().replace("-", "_")


def game_dir(game: str) -> Path:
    return Path(os.environ.get(env_key("STREAM_MATRIX_DIR_", game), str(GAMES[game]))).resolve()


def cell_device(cell: Cell) -> str:
    return os.environ.get(env_key("STREAM_MATRIX_DEVICE_", cell.name), cell.device)


def log(msg: str) -> None:
    print(f"[{dt.datetime.now().strftime('%H:%M:%S')}] {msg}", flush=True)


def run(cmd: list[str], timeout: float = 120.0, check: bool = False, **kw) -> subprocess.CompletedProcess:
    log("$ " + " ".join(cmd))
    cp = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout, **kw)
    if check and cp.returncode != 0:
        raise RuntimeError(f"{' '.join(cmd)} exited {cp.returncode}: {cp.stderr.strip() or cp.stdout.strip()}")
    return cp


def spyder(*args: str, timeout: float = 180.0, check: bool = True) -> subprocess.CompletedProcess:
    return run(["spyder", *args], timeout=timeout, check=check)


def spyder_json(*args: str, timeout: float = 180.0):
    cp = spyder(*args, timeout=timeout)
    return json.loads(cp.stdout)


def spyder_rest(tool: str, body: dict, timeout: float = 300.0) -> dict:
    """POST a spyder verb the CLI has no flag for (launch_player parity_seq,
    pull_parity_frame) to the daemon's REST API and return its JSON result."""
    req = urllib.request.Request(f"http://{RELAY}/api/v1/{tool}", data=json.dumps(body).encode(),
                                 headers={"Content-Type": "application/json"}, method="POST")
    with urllib.request.urlopen(req, timeout=timeout) as r:
        data = json.load(r)
    if isinstance(data, dict) and data.get("isError"):
        raise RuntimeError(f"spyder {tool}: {data.get('content')}")
    if isinstance(data, dict) and "content" in data:
        text = "".join(c.get("text", "") for c in data["content"] if isinstance(c, dict))
        try:
            return json.loads(text)
        except ValueError:
            raise RuntimeError(f"spyder {tool}: {text[:300]}")
    return data


def relay_servers() -> list[str]:
    try:
        with urllib.request.urlopen(f"http://{RELAY}/stream/servers", timeout=5) as r:
            data = json.load(r)
    except (OSError, ValueError):
        return []
    rows = data.get("servers", data) if isinstance(data, dict) else data
    return [s.get("name", "") for s in rows if isinstance(s, dict)]


def wait_for(pred, timeout: float, step: float = 0.5):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        v = pred()
        if v:
            return v
        time.sleep(step)
    return None


# ── server build ────────────────────────────────────────────────────────────

def cmd_build_server(game: str) -> int:
    d = game_dir(game)
    app_name = run(["make", "-s", "-C", str(d), "ge/print-APP_NAME"], check=True).stdout.strip()
    # `ge/server`, not `server`: esfera2's own `server:` builds its Go backend.
    cp = subprocess.run(["make", "-C", str(d), "ge/server"])
    if cp.returncode != 0:
        print(f"make ge/server failed in {d}", file=sys.stderr)
        return cp.returncode
    binary = d / "bin" / f"{app_name}-server"
    if not binary.exists():
        print(f"{binary} missing after make ge/server", file=sys.stderr)
        return 1
    head = run(["git", "-C", str(d), "rev-parse", "--short", "HEAD"]).stdout.strip()
    ge_head = run(["git", "-C", str(d / "ge" if (d / "ge").exists() else GE_ROOT), "rev-parse", "--short", "HEAD"]).stdout.strip()
    print(json.dumps({"game": game, "dir": str(d), "binary": str(binary), "commit": head, "ge": ge_head}))
    return 0


def parity_check(device: str, bundle: str | None, parity_dir: Path, backend: str | None,
                 out: Path, stem: str) -> dict:
    """🎯T204.7 on a device: the server's server_<seq>.png against the player's
    player_<seq>.png pulled from its container, at the player backend's tolerance."""
    server_png = parity_dir / f"server_{PARITY_SEQ}.png"
    player_png = parity_dir / f"player_{PARITY_SEQ}.png"
    tol = PARITY_BACKEND.get(backend or "")
    if tol is None:
        return {"pass": False, "error": f"no parity tolerance for player backend {backend!r}"}
    if not wait_for(server_png.exists, 30):
        return {"pass": False, "error": f"server wrote no {server_png.name} (frame {PARITY_SEQ} never rendered?)"}
    body = {"device": device, "seq": PARITY_SEQ, "out": str(player_png), "owner": OWNER}
    if bundle:
        body["bundle_id"] = bundle
    # The player saves the PNG only once it has drawn that frame, and a pull
    # can land mid-write: retry until the copy is a whole PNG (its IEND chunk
    # is the last thing written).
    pulled, err = None, ""
    deadline = time.monotonic() + 120
    while time.monotonic() < deadline:
        try:
            pulled = spyder_rest("pull_parity_frame", body, timeout=120)
            if player_png.exists() and player_png.read_bytes()[-12:][4:8] == b"IEND":
                break
            err = "pulled a partial PNG (player still writing)"
        except (OSError, RuntimeError, ValueError) as e:
            err = str(e)
        pulled = None
        time.sleep(2)
    if pulled is None:
        return {"pass": False, "error": f"pull_parity_frame: {err}"}
    if not player_png.exists():
        return {"pass": False, "error": f"pull_parity_frame wrote nothing at {player_png}", "pulled": pulled}
    cp = run([sys.executable, str(PARITY_ORACLE), "--server", str(server_png), "--player", str(player_png),
              "--backend", tol, "--json", "--diff-out", str(out / f"{stem}.parity-diff.png")])
    try:
        verdict = json.loads(cp.stdout)
    except ValueError:
        return {"pass": False, "error": f"parity oracle gave no JSON (exit {cp.returncode}): {cp.stderr[-300:]}"}
    return {"pass": cp.returncode == 0, "seq": PARITY_SEQ, "backend": tol,
            **{k: verdict.get(k) for k in ("psnr_db", "mean_diff", "pct_over_tol", "reason") if k in verdict}}


# ── one cell ────────────────────────────────────────────────────────────────

class Server:
    def __init__(self, info: dict, name: str, log_path: Path, parity_dir: Path | None = None):
        env = os.environ.copy()
        env.update({"GE_SERVER": RELAY, "GE_SERVER_NAME": name})
        if parity_dir is not None:
            parity_dir.mkdir(parents=True, exist_ok=True)
            env.update({"GE_PARITY_OUT_DIR": str(parity_dir), "GE_PARITY_FRAME_SEQ": str(PARITY_SEQ)})
        # No GE_CMDSTREAM_STRICT: the check is that negotiation chooses the
        # command stream and never falls back, as a user would run it.
        self.log_path = log_path
        self.fh = open(log_path, "w")
        log(f"starting {info['binary']} as {name}")
        self.proc = subprocess.Popen([info["binary"]], cwd=info["dir"], env=env, stdout=self.fh,
                                     stderr=subprocess.STDOUT, start_new_session=True)

    def text(self) -> str:
        if not self.fh.closed:  # stop() closes it; the cleanup path still reads the log
            self.fh.flush()
        return self.log_path.read_text(errors="replace")

    def stop(self) -> None:
        for sig, wait in ((signal.SIGINT, 5), (signal.SIGKILL, 3)):
            if self.proc.poll() is not None:
                break
            try:
                os.killpg(self.proc.pid, sig)
            except ProcessLookupError:
                break
            try:
                self.proc.wait(timeout=wait)
            except subprocess.TimeoutExpired:
                pass
        self.fh.close()


class LogFollow:
    """`spyder log <dev> --follow --regex R` into a file for a window."""

    def __init__(self, device: str, regex: str, path: Path):
        self.path = path
        self.fh = open(path, "w")
        self.proc = subprocess.Popen(["spyder", "log", device, "--follow", "--regex", regex],
                                     stdout=self.fh, stderr=subprocess.STDOUT, start_new_session=True)

    def stop(self) -> str:
        try:
            os.killpg(self.proc.pid, signal.SIGTERM)
            self.proc.wait(timeout=5)
        except (ProcessLookupError, subprocess.TimeoutExpired):
            pass
        self.fh.close()
        return self.path.read_text(errors="replace")


PLAYERFPS_RE = re.compile(r"PlayerFPS: ([0-9.]+) fps over ([0-9.]+)s .*?cmdstream=(\d)")


def ios_player_fps_lines(serial: str, bundle: str, start: dt.datetime, end: dt.datetime, dest: Path) -> str:
    """The iOS player logs to Documents/player.log, not the unified log that
    `spyder log` follows: copy it off and keep the PlayerFPS lines whose own
    timestamp falls inside the measurement window."""
    cp = run(["xcrun", "devicectl", "device", "copy", "from", "--device", serial,
              "--domain-type", "appDataContainer", "--domain-identifier", bundle,
              "--source", "Documents/player.log", "--destination", str(dest)], timeout=120)
    if cp.returncode != 0 or not dest.exists():
        return ""
    return fps_in_window(dest.read_text(errors="replace"), start, end)


SPDLOG_TS_RE = re.compile(r"\[(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d+)\]")


def fps_in_window(text: str, start: dt.datetime, end: dt.datetime) -> str:
    """PlayerFPS lines whose own spdlog timestamp (the player's local time)
    falls in [start, end]. `spyder log --follow` replays earlier history
    first, and a previous session's seconds must not count."""
    keep = []
    for line in text.splitlines():
        if "PlayerFPS" not in line:
            continue
        m = SPDLOG_TS_RE.search(line)
        if not m:
            continue
        t = dt.datetime.strptime(m.group(1), "%Y-%m-%d %H:%M:%S.%f")
        if start <= t <= end:
            keep.append(line)
    return "\n".join(keep)


def mobilecli() -> str | None:
    if p := os.environ.get("STREAM_MATRIX_MOBILECLI"):
        return p
    if p := shutil.which("mobilecli"):
        return p
    hits = sorted(glob.glob(str(Path.home() / ".npm/_npx/*/node_modules/.bin/mobilecli")))
    return hits[-1] if hits else None


def tap_device(platform: str, serial: str, device: str) -> str:
    """Tap near the middle of the screen. Returns how, or raises."""
    if platform == "android":
        out = run(["adb", "-s", serial, "shell", "wm", "size"], check=True).stdout
        sizes = re.findall(r"(\d+)x(\d+)", out)
        w, h = (int(v) for v in sizes[-1])  # an override size, when set, is listed last
        spyder("input-tap", device, "--x", str(w // 2), "--y", str(h // 2), "--as", OWNER)
        return f"spyder input-tap {w // 2},{h // 2}"
    m = mobilecli()
    if not m:
        raise RuntimeError("no iOS tap injector: mobilecli not found (set STREAM_MATRIX_MOBILECLI)")
    info = json.loads(run([m, "device", "info", "--device", serial], check=True, timeout=60).stdout)
    scr = (info.get("data") or info).get("device", info).get("screenSize") or {}
    w, h = int(scr.get("width", 300)), int(scr.get("height", 600))
    run([m, "io", "tap", f"{w // 2},{h // 2}", "--device", serial], check=True, timeout=60)
    return f"mobilecli io tap {w // 2},{h // 2}"


def device_row(device: str) -> dict | None:
    rows = spyder_json("devices", "--json")
    rows = rows.get("devices", rows) if isinstance(rows, dict) else rows
    for r in rows:
        if device in (r.get("alias"), r.get("name"), r.get("uuid"), r.get("serial"), r.get("id")):
            return r
    return None


def fold_emulator_serial() -> str | None:
    out = run(["adb", "devices"]).stdout
    for serial in re.findall(r"^(emulator-\d+)\s+device$", out, re.M):
        name = run(["adb", "-s", serial, "emu", "avd", "name"]).stdout.split()
        if name and name[0] == FOLD_AVD:
            return serial
    return None


def ensure_fold_emulator(out_dir: Path) -> str:
    serial = fold_emulator_serial()
    if serial:
        return serial
    log(f"booting {FOLD_AVD} through spyder")
    spyder("emu", "boot", FOLD_AVD, "--as", OWNER, timeout=300)
    (out_dir / "fold-emu-booted-by-matrix").write_text(FOLD_AVD + "\n")
    serial = wait_for(fold_emulator_serial, 300, step=5)
    if not serial:
        raise RuntimeError(f"{FOLD_AVD} did not come up in adb within 300 s")
    wait_for(lambda: run(["adb", "-s", serial, "shell", "getprop", "sys.boot_completed"]).stdout.strip() == "1",
             300, step=5)
    wait_for(lambda: device_row(serial) is not None, 120, step=5)
    return serial


def parse_server_log(text: str) -> dict:
    r: dict = {}
    if m := re.search(r"transport=(cmdstream|h264) \(has_caps=\w+ backend=(\S+)", text):
        r["transport"], r["backend"] = m.group(1), m.group(2)
    r["h264_fallback"] = bool(re.search(r"falling back from cmdstream to H\.264|cannot fall back to H\.264", text))
    if m := re.search(r"SP2S COLD frame seq=\d+ wire=(\d+)B", text):
        r["cold_bytes"] = int(m.group(1))
    rates = [float(x) for x in re.findall(r"SP2S steady seq=\d+ frames=\d+ rate=([0-9.]+)KB/s", text)]
    if rates:
        r["steady_kbps_windows"] = rates
    unsup = re.findall(r"SP2S steady .*unsupported=(\d+)", text)
    if unsup:
        r["unsupported"] = int(unsup[-1])
    r["presses"] = len(re.findall(r"glass press #\d+ reached server", text))
    return r


def cmd_cell(game: str, cell_name: str, out: Path) -> int:
    cell = CELLS[cell_name]
    out.mkdir(parents=True, exist_ok=True)
    stem = f"{game}.{cell_name}"
    result: dict = {"game": game, "cell": cell_name, "status": "FAIL", "checks": {}, "notes": [],
                    "started": dt.datetime.now().astimezone().isoformat(timespec="seconds")}
    checks = result["checks"]
    server = follow = None
    device = reserved = bundle = None
    try:
        info = json.loads((out / f"{game}.server.txt").read_text().strip().splitlines()[-1])
        result["server_build"] = {k: info[k] for k in ("commit", "ge")}

        # Which device?
        if cell.kind == "fold-real":
            if os.environ.get("STREAM_MATRIX_REAL_FOLD") != "1":
                result["status"] = "SKIP"
                result["notes"].append("real Pixel 11 Pro Fold: not authorised for this run "
                                       "(the owner's personal phone; set STREAM_MATRIX_REAL_FOLD=1 to include it)")
                return 0
            if device_row(cell_device(cell)) is None:
                result["status"] = "SKIP"
                result["notes"].append(f"real Fold ('{cell_device(cell)}') not connected according to spyder")
                return 0
            device = cell_device(cell)
        elif cell.kind == "fold-emu":
            device = ensure_fold_emulator(out)
        else:
            device = cell_device(cell)
        row = device_row(device)
        if row is None:
            raise RuntimeError(f"spyder does not list device '{device}'")
        platform = row.get("platform", "")
        serial = row.get("uuid") or row.get("serial") or device
        result.update(device=device, model=row.get("model"), os=row.get("os"), platform=platform)

        spyder("reserve", device, "--as", OWNER, "--ttl", str(RESERVE_TTL_S),
               "--note", f"ge stream-matrix {stem} (🎯T204.8)")
        reserved = device
        if cell.kind == "fold-emu":
            run(["adb", "-s", serial, "emu", cell.posture], check=True)
            time.sleep(3)  # let the display settle before the player sizes itself
            result["notes"].append(f"posture: adb emu {cell.posture}")

        name = f"sm-{game}-{cell_name}-{os.getpid()}"
        parity_dir = out / f"{stem}.parity"
        server = Server(info, name, out / f"{stem}.server.log", parity_dir)
        if not wait_for(lambda: name in relay_servers() or server.proc.poll() is not None, REGISTER_TIMEOUT_S):
            raise RuntimeError(f"server {name} did not register with the relay at {RELAY}")
        if server.proc.poll() is not None:
            raise RuntimeError(f"server exited {server.proc.returncode} before registering")

        lp_body = {"device": device, "server": name, "owner": OWNER, "parity_seq": PARITY_SEQ}
        # STREAM_MATRIX_PLAYER_<ANDROID|IOS>=<apk or .app> runs an unreleased
        # player build instead of the one the daemon bundles.
        if override := os.environ.get(f"STREAM_MATRIX_PLAYER_{platform.upper()}"):
            lp_body["path"] = override
            result["notes"].append(f"player: {Path(override).name}")
        lp = spyder_rest("launch_player", lp_body)
        bundle = lp.get("bundle_id")
        result["player"] = {k: lp.get(k) for k in ("stream_addr", "bundle_id", "variant", "pid")}

        if not wait_for(lambda: "transport=" in server.text(), TRANSPORT_TIMEOUT_S):
            raise RuntimeError("no transport negotiated (no DeviceInfo/PlayerCapabilities reached the server)")
        if not wait_for(lambda: "SP2S steady" in server.text() or "falling back" in server.text(),
                        FIRST_STEADY_TIMEOUT_S):
            result["notes"].append("no steady command-stream window logged")
        time.sleep(WARMUP_S)
        # Parity first: saving its parity frame stalls the Android player for
        # many seconds (seen 17 s on the Pixel Tablet, spyder v0.124.0), so it
        # must happen before the fps window, not inside it.
        checks["parity"] = parity_check(device, bundle, parity_dir,
                                        parse_server_log(server.text()).get("backend"), out, stem)
        time.sleep(2)

        if platform == "ios":
            win_start = dt.datetime.now()
            time.sleep(MEASURE_S)
            fps_text = ios_player_fps_lines(serial, bundle or "com.spyder.player", win_start,
                                            dt.datetime.now(), out / f"{stem}.player.log")
            (out / f"{stem}.playerfps.log").write_text(fps_text + "\n")
        else:
            follow = LogFollow(device, "PlayerFPS: ", out / f"{stem}.playerfps.log")
            win_start = dt.datetime.now()
            time.sleep(MEASURE_S)
            fps_text = fps_in_window(follow.stop(), win_start, dt.datetime.now())
            follow = None

        try:
            how = tap_device(platform, serial, device)
            result["notes"].append(f"tap: {how}")
            touched = wait_for(lambda: "reached server" in server.text(), TOUCH_TIMEOUT_S)
            checks["touch"] = {"pass": bool(touched), "how": how}
        except (RuntimeError, OSError, ValueError, subprocess.SubprocessError) as e:
            checks["touch"] = {"pass": False, "error": str(e)}

        srv = parse_server_log(server.text())
        result["server"] = srv
        checks["cmdstream"] = {"pass": srv.get("transport") == "cmdstream" and not srv["h264_fallback"],
                               "transport": srv.get("transport"), "h264_fallback": srv["h264_fallback"]}
        secs = [(float(f), float(over), c == "1") for f, over, c in PLAYERFPS_RE.findall(fps_text)]
        if secs:
            frames = sum(f * over for f, over, _ in secs)
            span = sum(over for _, over, _ in secs)
            mean = frames / span if span else 0.0
            checks["fps"] = {"pass": span >= MEASURE_S * 0.9 and mean >= FPS_MIN and all(c for *_, c in secs),
                             "presented_mean": round(mean, 1), "min_second": round(min(f for f, *_ in secs), 1),
                             "seconds": round(span, 1), "all_cmdstream": all(c for *_, c in secs)}
        else:
            checks["fps"] = {"pass": False, "error": "no PlayerFPS lines from the player during the 30 s window"}

        result["status"] = "PASS" if all(c.get("pass") for c in checks.values()) else "FAIL"
    except Exception as e:  # noqa: BLE001 — a cell records its own failure, the matrix goes on
        result["status"] = "ERROR" if result["status"] != "SKIP" else "SKIP"
        result["notes"].append(f"{type(e).__name__}: {e}")
    finally:
        if follow:
            follow.stop()
        if bundle and device:
            spyder("terminate-app", device, bundle, "--as", OWNER, check=False)
        if server:
            server.stop()
            result.setdefault("server", parse_server_log(server.text() if server.log_path.exists() else ""))
        if reserved:
            spyder("release", reserved, "--as", OWNER, check=False)
        result["finished"] = dt.datetime.now().astimezone().isoformat(timespec="seconds")
        (out / f"{stem}.json").write_text(json.dumps(result, indent=1) + "\n")
        log(f"{stem}: {result['status']}")
    return 0


# ── report ──────────────────────────────────────────────────────────────────

def fmt_bytes(n) -> str:
    if n is None:
        return "–"
    return f"{n / 1e6:.2f} MB" if n >= 1e6 else f"{n / 1e3:.1f} KB"


def mark(check: dict | None) -> str:
    if not check:
        return "–"
    if check.get("blocked"):
        return "blocked"
    return "✓" if check.get("pass") else "✗"


def cmd_report(out: Path) -> int:
    rows = [json.loads(p.read_text()) for p in sorted(out.glob("*.json")) if p.name != "table.json"]
    lines = [
        f"# Stream matrix — {out.name}",
        "",
        f"ge {run(['git', '-C', str(GE_ROOT), 'rev-parse', '--short', 'HEAD']).stdout.strip()}, "
        f"relay {RELAY}, thresholds: presented ≥ {FPS_MIN:g} fps over {MEASURE_S:g} s.",
        "",
        "| game | cell | device | result | transport | backend | fps (mean / min s) | touch | parity "
        "| cold connect | steady | notes |",
        "|---|---|---|---|---|---|---|---|---|---|---|---|",
    ]
    for r in rows:
        c = r.get("checks", {})
        srv = r.get("server", {})
        fps = c.get("fps", {})
        fps_s = (f"{fps['presented_mean']} / {fps['min_second']}" if "presented_mean" in fps else "–")
        steady = srv.get("steady_kbps_windows")
        steady_s = f"{sum(steady) / len(steady) / 1024:.2f} MB/s" if steady else "–"
        dev = r.get("device") or "–"
        if r.get("model"):
            dev += f" ({r['model']}, {r.get('os', '')})"
        notes = "; ".join(r.get("notes", []))
        if c.get("touch", {}).get("error"):
            notes += f"; touch: {c['touch']['error']}"
        if fps.get("error"):
            notes += f"; fps: {fps['error']}"
        transport = srv.get("transport", "–") + (" (H.264 fallback)" if srv.get("h264_fallback") else "")
        lines.append(
            f"| {r['game']} | {r['cell']} | {dev} | **{r['status']}** | {transport} | {srv.get('backend', '–')} "
            f"| {fps_s} | {mark(c.get('touch'))} | {mark(c.get('parity'))} | {fmt_bytes(srv.get('cold_bytes'))} "
            f"| {steady_s} | {notes.strip('; ')} |")
    lines += ["", f"Parity: frame {PARITY_SEQ}, server render vs player replay (tools/parity-oracle.py).", ""]
    (out / "table.md").write_text("\n".join(lines))
    (out / "table.json").write_text(json.dumps(rows, indent=1) + "\n")
    print("\n".join(lines))
    booted = out / "fold-emu-booted-by-matrix"
    if booted.exists():
        spyder("emu", "shutdown", booted.read_text().strip(), "--as", OWNER, check=False)
    bad = [r for r in rows if r["status"] not in ("PASS", "SKIP")]
    print(f"\n{len(rows)} cells: {len(rows) - len(bad)} pass/skip, {len(bad)} fail/error → {out / 'table.md'}")
    return 1 if bad else 0


def cmd_run_workflow(extra: list[str]) -> int:
    stamp = dt.datetime.now().strftime("%Y-%m-%d-%H%M%S")
    out = GE_ROOT / "build" / "stream-matrix" / stamp
    out.mkdir(parents=True, exist_ok=True)
    args = ["cv", "-d", "-wait", "-label", f"stream-matrix {stamp}",
            "-about", "ge 🎯T204.8 four-game sokol-stream device matrix",
            "-f", str(GE_ROOT / "tools" / "stream-matrix.cv"), f"out={out}", *extra, "stream-matrix"]
    log(" ".join(args))
    return subprocess.run(args, cwd=GE_ROOT).returncode


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    b = sub.add_parser("build-server")
    b.add_argument("game", choices=sorted(GAMES))
    c = sub.add_parser("cell", help="cell <game>.<cell> --out DIR")
    c.add_argument("id")
    c.add_argument("--out", type=Path, required=True)
    r = sub.add_parser("report")
    r.add_argument("out", type=Path)
    w = sub.add_parser("run-workflow", help="games=\"…\" cells=\"…\" pass through to the cvfile")
    w.add_argument("extra", nargs="*")
    a = ap.parse_args()
    if a.cmd == "build-server":
        return cmd_build_server(a.game)
    if a.cmd == "cell":
        game, _, cell = a.id.partition(".")
        if game not in GAMES or cell not in CELLS:
            ap.error(f"cell id '{a.id}': want <game>.<cell>, game in {sorted(GAMES)}, cell in {list(CELLS)}")
        return cmd_cell(game, cell, a.out.resolve())
    if a.cmd == "report":
        return cmd_report(a.out.resolve())
    return cmd_run_workflow(a.extra)


if __name__ == "__main__":
    sys.exit(main())
