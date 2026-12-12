#!/usr/bin/env python3
"""Send an image or a line of text to the NIIMBOT label bridge over Wi-Fi.

Examples:
  export NIIM_BRIDGE_TOKEN='...'            # the BRIDGE_TOKEN from secrets.h
  python3 tools/print_label.py label.png
  python3 tools/print_label.py --text "Hello" --size 48
  python3 tools/print_label.py --status
  python3 tools/print_label.py label.png --bridge http://niimbot-bridge.local --density 3

The bridge takes 384-pixel-wide, 1-bit rows (B1 at 203 dpi). Images are resized to 384 px wide,
dithered to black and white (or thresholded with --threshold), then packed with 1 = black.
"""

from __future__ import annotations

import argparse
import json
import os
import sys
import urllib.error
import urllib.request

try:
    from PIL import Image, ImageDraw, ImageFont
except ImportError:  # pragma: no cover
    sys.exit("Pillow is required: pip install -r tools/requirements.txt")

WIDTH_PX = 384


def load_image(path: str) -> Image.Image:
    img = Image.open(path).convert("L")
    if img.width != WIDTH_PX:
        height = max(1, round(img.height * WIDTH_PX / img.width))
        img = img.resize((WIDTH_PX, height), Image.LANCZOS)
    return img


def render_text(text: str, size: int, font_path: str | None) -> Image.Image:
    font = ImageFont.truetype(font_path, size) if font_path else ImageFont.load_default(size)
    lines = text.split("\n")
    line_h = int(size * 1.3)
    img = Image.new("L", (WIDTH_PX, line_h * len(lines) + 16), 255)
    draw = ImageDraw.Draw(img)
    for i, line in enumerate(lines):
        draw.text((8, 8 + i * line_h), line, fill=0, font=font)
    return img


def to_bits(img: Image.Image, threshold: int | None) -> tuple[int, bytes]:
    if threshold is None:
        bw = img.convert("1")                       # Floyd-Steinberg dithering
    else:
        bw = img.point(lambda v: 255 if v >= threshold else 0).convert("1")
    # PIL mode "1": 1 = white. The printer wants 1 = black, so invert every byte.
    packed = bytes(b ^ 0xFF for b in bw.tobytes())
    rows = bw.height
    assert len(packed) == rows * (WIDTH_PX // 8)
    return rows, packed


def request(bridge: str, token: str, method: str, path: str, body: bytes | None = None) -> dict:
    req = urllib.request.Request(
        bridge.rstrip("/") + path,
        data=body,
        method=method,
        headers={"X-Token": token, "Content-Type": "application/octet-stream"},
    )
    try:
        with urllib.request.urlopen(req, timeout=120) as resp:
            return json.loads(resp.read().decode("utf-8"))
    except urllib.error.HTTPError as e:
        detail = e.read().decode("utf-8", "replace")
        sys.exit(f"HTTP {e.code}: {detail}")


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("image", nargs="?", help="PNG/JPEG/any Pillow-readable image")
    p.add_argument("--text", help="print text instead of an image (\\n for new lines)")
    p.add_argument("--size", type=int, default=40, help="text font size in px (default 40)")
    p.add_argument("--font", help="path to a .ttf font for --text")
    p.add_argument("--threshold", type=int, help="black/white threshold 0-255 instead of dithering")
    p.add_argument("--density", type=int, default=3, help="1-5 (default 3)")
    p.add_argument("--label", type=int, default=1, help="label type 1-6 (default 1 = gaps)")
    p.add_argument("--bridge", default=os.environ.get("NIIM_BRIDGE_URL", "http://niimbot-bridge.local"))
    p.add_argument("--token", default=os.environ.get("NIIM_BRIDGE_TOKEN"))
    p.add_argument("--status", action="store_true", help="show printer link state and exit")
    p.add_argument("--connect", action="store_true", help="ask the bridge to connect to the printer and exit")
    p.add_argument("--preview", help="save the 1-bit preview to this PNG instead of printing")
    args = p.parse_args()

    if not args.token:
        sys.exit("Set NIIM_BRIDGE_TOKEN or pass --token")

    if args.status:
        print(json.dumps(request(args.bridge, args.token, "GET", "/status"), indent=2))
        return
    if args.connect:
        print(json.dumps(request(args.bridge, args.token, "POST", "/connect"), indent=2))
        return

    if args.text is not None:
        img = render_text(args.text.replace("\\n", "\n"), args.size, args.font)
    elif args.image:
        img = load_image(args.image)
    else:
        p.error("give an image path or --text")

    rows, packed = to_bits(img, args.threshold)
    if args.preview:
        bw = Image.frombytes("1", (WIDTH_PX, rows), bytes(b ^ 0xFF for b in packed))
        bw.save(args.preview)
        print(f"preview saved: {args.preview} ({WIDTH_PX}x{rows})")
        return

    query = f"/print?rows={rows}&density={args.density}&label={args.label}"
    result = request(args.bridge, args.token, "POST", query, packed)
    print(json.dumps(result))


if __name__ == "__main__":
    main()
