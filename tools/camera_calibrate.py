#!/usr/bin/env python3
"""Set the paper offset from a camera photo of a test row.

Point a camera at the printer's paper exit. This script asks the bridge for a test row, takes a
photo, finds the paper edges and the four centre lines of the test labels, and works out how far the
row is from the middle of the paper. With --apply it saves the corrected offset on the bridge.

  export NIIM_BRIDGE_URL=http://niimbot-bridge.local NIIM_BRIDGE_TOKEN=...
  python3 tools/camera_calibrate.py --print --apply            # test row, photo, measure, save
  python3 tools/camera_calibrate.py --photo shot.jpg           # measure an existing photo only

The photo command defaults to `camsnap snap -o {out}` (a macOS camera tool); use --snap-cmd for
another camera, for example `ffmpeg -y -f v4l2 -i /dev/video0 -frames:v 1 {out}` on Linux.

The newest test row is the one nearest the paper exit. The script uses the bottom-most test row in
the photo (paper coming out towards the top); pass --pick top if your camera sees it the other way.
If the camera is mirrored or looks from behind the printer, pass --flip.
"""

from __future__ import annotations

import argparse
import json
import os
import shlex
import subprocess
import sys
import tempfile
import time
import urllib.request

from PIL import Image

PAPER_MM = 43.0
LABEL_MM = 10.0
PX_PER_MM = 8  # printer pixels


def api(bridge: str, token: str, method: str, path: str, body: dict | None = None) -> dict:
    req = urllib.request.Request(bridge.rstrip("/") + path, method=method,
                                 data=json.dumps(body).encode() if body is not None else None,
                                 headers={"X-Token": token, "Content-Type": "application/json"})
    with urllib.request.urlopen(req, timeout=120) as r:
        return json.loads(r.read().decode())


def bright_runs(row: list[int], bright: int, min_w: int = 80) -> list[tuple[int, int]]:
    """Runs of bright pixels at least min_w wide (thin dark marks inside a run are allowed)."""
    runs, start, dark = [], None, 0
    for i, v in enumerate(row + [0] * 8):
        if v > bright:
            if start is None:
                start = i
            dark = 0
        elif start is not None:
            dark += 1
            if dark > 5:
                if i - dark - start >= min_w:
                    runs.append((start, i - dark))
                start, dark = None, 0
    return runs


def centre_lines(row: list[int], a: int, b: int, pxmm: float) -> list[int] | None:
    """Four dark lines about 10 mm apart inside the paper, or None."""
    inner = list(range(a + 3, b - 2))
    picks: list[int] = []
    for i in sorted(inner, key=lambda i: row[i]):
        if row[i] > 140:
            break
        if all(abs(i - j) > 0.7 * LABEL_MM * pxmm for j in picks):
            picks.append(i)
        if len(picks) == 4:
            break
    if len(picks) != 4:
        return None
    picks.sort()
    gaps = [(q - p) / pxmm for p, q in zip(picks, picks[1:])]
    if any(abs(g - LABEL_MM) > 1.5 for g in gaps):
        return None
    return picks


def measure(path: str, pick: str) -> dict:
    im = Image.open(path).convert("L")
    w, h = im.size
    px = im.load()
    bright = 170
    hits = []  # (y, paper_left, paper_right, lines)
    for y in range(h):
        row = [px[x, y] for x in range(w)]
        for run in bright_runs(row, bright):
            pxmm = (run[1] - run[0]) / PAPER_MM
            lines = centre_lines(row, run[0], run[1], pxmm)
            if lines:
                hits.append((y, run[0], run[1], lines))
                break
    if not hits:
        raise SystemExit("no test row found in the photo: is the camera pointing at the paper and the row out?")
    # Group rows into bands (one band per visible test row).
    bands: list[list[tuple]] = [[hits[0]]]
    for hit in hits[1:]:
        if hit[0] - bands[-1][-1][0] <= 6:
            bands[-1].append(hit)
        else:
            bands.append([hit])
    bands = [b for b in bands if len(b) >= 3]
    if not bands:
        raise SystemExit("test row too faint or too small in the photo")
    band = bands[-1] if pick == "bottom" else bands[0]
    offs, scale = [], []
    for _, a, b, lines in band:
        pxmm = (b - a) / PAPER_MM
        offs.append(((sum(lines) / 4) - (a + b) / 2) / pxmm)
        scale.append(pxmm)
    offs.sort()
    off_mm = offs[len(offs) // 2]  # median
    return {"rows_in_photo": f"{band[0][0]}-{band[-1][0]}", "bands": len(bands),
            "camera_px_per_mm": round(sum(scale) / len(scale), 2), "row_off_centre_mm": round(off_mm, 2)}


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--bridge", default=os.environ.get("NIIM_BRIDGE_URL", "http://niimbot-bridge.local"))
    p.add_argument("--token", default=os.environ.get("NIIM_BRIDGE_TOKEN"))
    p.add_argument("--print", action="store_true", help="print a test row first (uses 4 labels)")
    p.add_argument("--photo", help="measure this photo instead of taking one")
    p.add_argument("--snap-cmd", default="camsnap snap -o {out}", help="command that saves a photo to {out}")
    p.add_argument("--pick", choices=["bottom", "top"], default="bottom", help="which test row in the photo is the newest")
    p.add_argument("--flip", action="store_true", help="the camera sees left and right swapped")
    p.add_argument("--apply", action="store_true", help="save the corrected offset on the bridge")
    p.add_argument("--tolerance", type=float, default=0.25, help="mm; smaller errors are left alone (default 0.25)")
    a = p.parse_args()

    needs_bridge = a.print or a.apply or not a.photo
    if needs_bridge and not a.token:
        sys.exit("Set NIIM_BRIDGE_TOKEN or pass --token")

    current = api(a.bridge, a.token, "GET", "/api/offset")["offset_px"] if needs_bridge else None
    if a.print:
        job = api(a.bridge, a.token, "POST", "/api/test-row", {})
        if not job.get("ok"):
            sys.exit(f"test row failed: {job.get('error')}")
        time.sleep(1)
    photo = a.photo
    if not photo:
        photo = os.path.join(tempfile.mkdtemp(), "test-row.jpg")
        subprocess.run(shlex.split(a.snap_cmd.format(out=photo)), check=True, stdout=subprocess.DEVNULL)

    m = measure(photo, a.pick)
    off = -m["row_off_centre_mm"] if a.flip else m["row_off_centre_mm"]
    correction_px = -round(off * PX_PER_MM)
    m.update({"photo": photo, "saved_offset_px": current, "correction_px": correction_px})
    if current is not None:
        m["suggested_offset_px"] = current + correction_px
    if abs(off) <= a.tolerance:
        m["result"] = "centred: no change needed"
    elif a.apply:
        r = api(a.bridge, a.token, "PUT", "/api/offset", {"nudge_px": correction_px})
        m["result"] = f"saved new offset {r['offset_px']} px ({r['offset_mm']} mm); print another test row to check"
    else:
        m["result"] = "run again with --apply to save the suggested offset"
    print(json.dumps(m, indent=2))


if __name__ == "__main__":
    main()
