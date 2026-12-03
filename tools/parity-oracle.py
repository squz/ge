#!/usr/bin/env python3
"""Parity oracle for ge command-stream replay (🎯T204.7).

Compares a server-rendered reference PNG (server_<seq>.png) against the
player's replayed frame of the same sequence number (player_<seq>.png) using
explicit per-backend tolerances:

  metal  (Metal server vs Metal macOS/iOS/Sim player):
      channel_tol=2, max_pct_over_tol=0.10%, max_mean_diff=0.5, min_psnr=45.0 dB
      Rationale: same MSL shader dialect and Apple/Metal rasterizer rules;
      same-GPU Metal-to-Metal replays bit-exact (0.0000 diff), while cross-GPU
      (e.g. M4 Max server vs A15/M1 iPhone/iPad) can differ by 1-2 LSBs in
      filtered texture interpolation and linear/sRGB blend rounding.

  vulkan (Metal server vs Vulkan Android player):
      channel_tol=4, max_pct_over_tol=0.50%, max_mean_diff=1.5, min_psnr=36.0 dB
      Rationale: distinct hardware rasterizer tie-break rules at triangle edges,
      SPIR-V trig/interpolation precision, and ASTC/ETC2 hardware decoder
      rounding (±2-3 LSBs per channel).

  gles3  (Metal server vs GLES3 Android fallback player):
      channel_tol=6, max_pct_over_tol=1.00%, max_mean_diff=2.5, min_psnr=32.0 dB
      Rationale: GLES3 shader precision qualifiers, BGRA<->RGBA upload swizzle,
      and ETC2/RGBA8 fallback texture decoding.
"""

from __future__ import annotations

import argparse
import json
import math
import os
import pathlib
import signal
import subprocess
import sys
import tempfile
import time
from dataclasses import dataclass

import numpy as np
from PIL import Image


@dataclass(frozen=True)
class BackendTolerance:
    name: str
    channel_tol: int
    max_pct_over_tol: float
    max_mean_diff: float
    min_psnr_db: float
    rationale: str


TOLERANCES: dict[str, BackendTolerance] = {
    "metal": BackendTolerance(
        name="metal",
        channel_tol=2,
        max_pct_over_tol=0.10,
        max_mean_diff=0.50,
        min_psnr_db=45.0,
        rationale="Metal-to-Metal MSL replay; ±2 LSB allows cross-GPU (Mac vs iPhone/iPad) filter/blend rounding.",
    ),
    "vulkan": BackendTolerance(
        name="vulkan",
        channel_tol=4,
        max_pct_over_tol=0.50,
        max_mean_diff=1.50,
        min_psnr_db=36.0,
        rationale="Metal-to-Vulkan SPIR-V replay; ±4 LSB allows rasterizer tie-breaks and ASTC/ETC2 HW decode rounding.",
    ),
    "gles3": BackendTolerance(
        name="gles3",
        channel_tol=6,
        max_pct_over_tol=1.00,
        max_mean_diff=2.50,
        min_psnr_db=32.0,
        rationale="Metal-to-GLES3 fallback replay; ±6 LSB allows GLES3 shader precision and ETC2/RGBA8 decode rounding.",
    ),
}


def crop_letterbox(player_img: Image.Image, target_w: int, target_h: int) -> Image.Image:
    """Extract the centered aspect-fitted content rect from a letterboxed player frame."""
    pw, ph = player_img.size
    if pw == target_w and ph == target_h:
        return player_img
    ca = target_w / float(target_h)
    wa = pw / float(ph)
    if abs(ca - wa) <= 0.005:
        return player_img.resize((target_w, target_h), Image.Resampling.BILINEAR)
    if ca > wa:
        ow = pw
        oh = max(1, int(round(pw / ca)))
        ox = 0
        oy = max(0, (ph - oh) // 2)
    else:
        oh = ph
        ow = max(1, int(round(ph * ca)))
        ox = max(0, (pw - ow) // 2)
        oy = 0
    cropped = player_img.crop((ox, oy, ox + ow, oy + oh))
    if cropped.size != (target_w, target_h):
        cropped = cropped.resize((target_w, target_h), Image.Resampling.BILINEAR)
    return cropped


def compare_images(
    server_path: pathlib.Path,
    player_path: pathlib.Path,
    backend: str,
    allow_letterbox: bool = False,
    allow_blank: bool = False,
    diff_out: pathlib.Path | None = None,
) -> dict:
    tol = TOLERANCES[backend]
    srv_im = Image.open(server_path).convert("RGBA")
    ply_im = Image.open(player_path).convert("RGBA")

    size_match = srv_im.size == ply_im.size
    if not size_match:
        if allow_letterbox:
            ply_im = crop_letterbox(ply_im, srv_im.size[0], srv_im.size[1])
        else:
            return {
                "passed": False,
                "reason": f"size mismatch: server={srv_im.size} player={ply_im.size}",
                "backend": backend,
                "server_size": list(srv_im.size),
                "player_size": list(ply_im.size),
            }

    a = np.asarray(srv_im, dtype=np.int16)[:, :, :3]
    b = np.asarray(ply_im, dtype=np.int16)[:, :, :3]

    diff = np.abs(a - b)
    per_px_max = diff.max(axis=2)
    max_diff = int(per_px_max.max())
    mean_diff = float(diff.mean())
    pct_nonzero = float((per_px_max > 0).mean() * 100.0)
    pct_over_tol = float((per_px_max > tol.channel_tol).mean() * 100.0)
    mse = float(((a - b) ** 2).mean())
    psnr_db = 999.0 if mse == 0.0 else float(10.0 * math.log10((255.0 ** 2) / mse))

    nonblack_srv = float((a.max(axis=2) > 5).mean() * 100.0)
    nonblack_ply = float((b.max(axis=2) > 5).mean() * 100.0)

    reasons: list[str] = []
    if not allow_blank:
        if nonblack_srv < 1.0:
            reasons.append(f"server frame blank ({nonblack_srv:.2f}% nonblack)")
        if nonblack_ply < 1.0:
            reasons.append(f"player frame blank ({nonblack_ply:.2f}% nonblack)")
    if pct_over_tol > tol.max_pct_over_tol:
        reasons.append(
            f"pct_over_tol({tol.channel_tol})={pct_over_tol:.4f}% > {tol.max_pct_over_tol:.4f}%"
        )
    if mean_diff > tol.max_mean_diff:
        reasons.append(f"mean_diff={mean_diff:.4f} > {tol.max_mean_diff:.4f}")
    if psnr_db < tol.min_psnr_db:
        reasons.append(f"psnr={psnr_db:.2f}dB < {tol.min_psnr_db:.2f}dB")

    if diff_out is not None:
        vis = np.clip(diff * 8, 0, 255).astype(np.uint8)
        diff_out.parent.mkdir(parents=True, exist_ok=True)
        Image.fromarray(vis, mode="RGB").save(diff_out)

    return {
        "passed": len(reasons) == 0,
        "reason": "; ".join(reasons) if reasons else "ok",
        "backend": backend,
        "server_size": list(srv_im.size),
        "player_size": list(ply_im.size),
        "max_diff": max_diff,
        "mean_diff": round(mean_diff, 4),
        "pct_nonzero": round(pct_nonzero, 4),
        "pct_over_tol": round(pct_over_tol, 4),
        "psnr_db": round(psnr_db, 2),
        "nonblack_server_pct": round(nonblack_srv, 2),
        "nonblack_player_pct": round(nonblack_ply, 2),
        "tolerance": {
            "channel_tol": tol.channel_tol,
            "max_pct_over_tol": tol.max_pct_over_tol,
            "max_mean_diff": tol.max_mean_diff,
            "min_psnr_db": tol.min_psnr_db,
        },
    }


def run_live_case(
    server_bin: pathlib.Path,
    server_cwd: pathlib.Path,
    player_bin: pathlib.Path,
    relay: str,
    seq: int,
    fault: str | None,
    out_dir: pathlib.Path,
    backend: str = "metal",
) -> dict:
    out_dir = out_dir.resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    name = f"parity-oracle-{fault or 'clean'}-{os.getpid()}"
    srv_log = open(out_dir / "server.log", "w")
    ply_log = open(out_dir / "player.log", "w")

    srv_env = os.environ.copy()
    srv_env.update(
        {
            "GE_SERVER": relay,
            "GE_SERVER_NAME": name,
            "GE_CMDSTREAM_STRICT": "1",
            "GE_PARITY_OUT_DIR": str(out_dir),
            "GE_PARITY_FRAME_SEQ": str(seq),
        }
    )
    if fault:
        srv_env["GE_CMDSTREAM_FAULT"] = fault
    else:
        srv_env.pop("GE_CMDSTREAM_FAULT", None)

    ply_env = os.environ.copy()
    ply_env.update(
        {
            "SPYDER_PARITY_OUT_DIR": str(out_dir),
            "SPYDER_PARITY_SEQ": str(seq),
        }
    )

    srv = subprocess.Popen(
        [str(server_bin)],
        cwd=str(server_cwd),
        env=srv_env,
        stdout=srv_log,
        stderr=subprocess.STDOUT,
        start_new_session=True,
    )
    ply = None
    try:
        time.sleep(1.0)
        ply = subprocess.Popen(
            [str(player_bin), "--server", relay, "--name", name],
            env=ply_env,
            stdout=ply_log,
            stderr=subprocess.STDOUT,
            start_new_session=True,
        )
        srv_png = out_dir / f"server_{seq}.png"
        ply_png = out_dir / f"player_{seq}.png"
        deadline = time.monotonic() + 12.0
        while time.monotonic() < deadline:
            if srv_png.exists() and ply_png.exists() and srv_png.stat().st_size > 0 and ply_png.stat().st_size > 0:
                time.sleep(0.25)
                break
            time.sleep(0.15)
    finally:
        for p in (ply, srv):
            if p is None:
                continue
            try:
                os.killpg(p.pid, signal.SIGINT)
            except (ProcessLookupError, PermissionError):
                pass
        time.sleep(0.4)
        for p in (ply, srv):
            if p is None:
                continue
            try:
                os.killpg(p.pid, signal.SIGKILL)
            except (ProcessLookupError, PermissionError):
                pass
            try:
                p.wait(timeout=2)
            except subprocess.TimeoutExpired:
                pass
        srv_log.close()
        ply_log.close()

    srv_png = out_dir / f"server_{seq}.png"
    ply_png = out_dir / f"player_{seq}.png"
    if not srv_png.exists() or not ply_png.exists():
        return {
            "passed": False,
            "reason": f"missing capture (server={srv_png.exists()} player={ply_png.exists()})",
            "fault": fault or "none",
        }
    res = compare_images(srv_png, ply_png, backend=backend)
    res["fault"] = fault or "none"
    return res


def run_synthetic_self_test() -> bool:
    """Offline self-test validating oracle pass + 3 fault rejections."""
    with tempfile.TemporaryDirectory(prefix="ge-parity-selftest-") as td:
        d = pathlib.Path(td)
        w, h = 256, 160
        base = np.zeros((h, w, 4), dtype=np.uint8)
        base[:, :, 3] = 255
        # Background gradient + two sprites
        base[:, :, 0] = np.linspace(20, 100, w, dtype=np.uint8)[None, :]
        base[:, :, 1] = np.linspace(30, 140, h, dtype=np.uint8)[:, None]
        base[:, :, 2] = 90
        base[30:90, 40:120, :3] = [220, 60, 40]   # sprite A
        base[70:130, 140:220, :3] = [40, 200, 90]  # sprite B

        srv_path = d / "server_1.png"
        Image.fromarray(base, mode="RGBA").save(srv_path)

        # 1. Clean (with ±1 LSB Metal rounding) → must PASS
        clean = base.copy()
        clean[::4, ::4, 0] = np.clip(clean[::4, ::4, 0].astype(np.int16) + 1, 0, 255).astype(np.uint8)
        clean_path = d / "player_clean.png"
        Image.fromarray(clean, mode="RGBA").save(clean_path)
        r_clean = compare_images(srv_path, clean_path, "metal")
        assert r_clean["passed"], f"clean failed: {r_clean}"

        # 2. Dropped draw (sprite A missing) → must FAIL
        dropped = base.copy()
        dropped[30:90, 40:120, :3] = [50, 70, 90]
        drop_path = d / "player_drop.png"
        Image.fromarray(dropped, mode="RGBA").save(drop_path)
        r_drop = compare_images(srv_path, drop_path, "metal")
        assert not r_drop["passed"], f"dropped draw falsely passed: {r_drop}"

        # 3. Swapped texture (sprite A and B colours swapped) → must FAIL
        swapped = base.copy()
        swapped[30:90, 40:120, :3] = [40, 200, 90]
        swapped[70:130, 140:220, :3] = [220, 60, 40]
        swap_path = d / "player_swap.png"
        Image.fromarray(swapped, mode="RGBA").save(swap_path)
        r_swap = compare_images(srv_path, swap_path, "metal")
        assert not r_swap["passed"], f"swapped texture falsely passed: {r_swap}"

        # 4. Wrong viewport (drawn into top-left quarter) → must FAIL
        vp = np.zeros_like(base)
        vp[:, :, 3] = 255
        half = np.asarray(Image.fromarray(base, mode="RGBA").resize((w // 2, h // 2)))
        vp[: h // 2, : w // 2] = half
        vp_path = d / "player_vp.png"
        Image.fromarray(vp, mode="RGBA").save(vp_path)
        r_vp = compare_images(srv_path, vp_path, "metal")
        assert not r_vp["passed"], f"wrong viewport falsely passed: {r_vp}"

        print(
            f"✓ parity-oracle synthetic self-test OK "
            f"(clean psnr={r_clean['psnr_db']}dB; "
            f"drop={r_drop['psnr_db']}dB FAIL, "
            f"swap={r_swap['psnr_db']}dB FAIL, "
            f"viewport={r_vp['psnr_db']}dB FAIL)"
        )
        return True


def main() -> int:
    ap = argparse.ArgumentParser(description="ge command-stream parity oracle (🎯T204.7)")
    ap.add_argument("--server", type=pathlib.Path, help="server_<seq>.png")
    ap.add_argument("--player", type=pathlib.Path, help="player_<seq>.png")
    ap.add_argument("--backend", choices=sorted(TOLERANCES.keys()), default="metal")
    ap.add_argument("--allow-letterbox", action="store_true")
    ap.add_argument("--allow-blank", action="store_true")
    ap.add_argument("--diff-out", type=pathlib.Path)
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--self-test", action="store_true", help="Run synthetic fault-injection self-test")
    ap.add_argument("--live-fault-test", action="store_true", help="Run live server+player fault-injection suite")
    ap.add_argument("--server-bin", type=pathlib.Path, default=pathlib.Path("sample/tiltbuggy/bin/tiltbuggy-server"))
    ap.add_argument("--server-cwd", type=pathlib.Path, default=pathlib.Path("sample/tiltbuggy"))
    ap.add_argument("--player-bin", type=pathlib.Path, default=pathlib.Path("/Users/marcelo/work/github.com/marcelocantos/spyder/bin/player"))
    ap.add_argument("--relay", default="127.0.0.1:3030")
    ap.add_argument("--seq", type=int, default=20)
    ap.add_argument("--work-dir", type=pathlib.Path, default=pathlib.Path("build/parity-fault-test"))
    args = ap.parse_args()

    if args.self_test:
        return 0 if run_synthetic_self_test() else 1

    if args.live_fault_test:
        cases = [
            (None, True),
            ("drop_draw", False),
            ("swap_texture", False),
            ("wrong_viewport", False),
        ]
        all_ok = True
        results = []
        for fault, expect_pass in cases:
            case_dir = args.work_dir / (fault or "clean")
            res = run_live_case(
                args.server_bin.resolve(),
                args.server_cwd.resolve(),
                args.player_bin.resolve(),
                args.relay,
                args.seq,
                fault,
                case_dir,
                backend=args.backend,
            )
            ok = (res["passed"] == expect_pass) and not res["reason"].startswith("missing capture")
            res["expected_pass"] = expect_pass
            res["assertion_ok"] = ok
            results.append(res)
            status = "OK" if ok else "FAIL"
            print(
                f"[{status}] fault={res['fault']:14s} passed={str(res['passed']):5s} "
                f"(expect={str(expect_pass):5s}) psnr={res.get('psnr_db', 0):.2f}dB "
                f"mean={res.get('mean_diff', -1):.4f} max={res.get('max_diff', -1)} "
                f"reason={res['reason']}"
            )
            if not ok:
                all_ok = False
        if args.json:
            print(json.dumps(results, indent=2))
        return 0 if all_ok else 1

    if not args.server or not args.player:
        ap.error("--server and --player are required unless --self-test or --live-fault-test is set")

    res = compare_images(
        args.server,
        args.player,
        backend=args.backend,
        allow_letterbox=args.allow_letterbox,
        allow_blank=args.allow_blank,
        diff_out=args.diff_out,
    )
    if args.json:
        print(json.dumps(res, indent=2))
    else:
        tag = "PASS" if res["passed"] else "FAIL"
        print(
            f"[{tag}] backend={res['backend']} size={res['server_size']} "
            f"max_diff={res.get('max_diff', -1)} mean_diff={res.get('mean_diff', -1)} "
            f"pct_over_tol={res.get('pct_over_tol', -1)}% psnr={res.get('psnr_db', 0)}dB "
            f"nonblack=({res.get('nonblack_server_pct', 0)}%, {res.get('nonblack_player_pct', 0)}%) "
            f"reason={res['reason']}"
        )
    return 0 if res["passed"] else 1


if __name__ == "__main__":
    sys.exit(main())
