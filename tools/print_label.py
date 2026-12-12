#!/usr/bin/env python3
"""Print on the NIIMBOT label bridge over Wi-Fi.

Labels (4 per row, laid out by the bridge, with the saved paper offset):
  export NIIM_BRIDGE_TOKEN='...'            # the access key (web page > Settings)
  python3 tools/print_label.py --labels '$2.00' '$2.00' '$3.50' '$3.50'
  python3 tools/print_label.py --labels '$2.00' '$2.00' '$3.50' '$3.50' --preview row.png
  python3 tools/print_label.py --test-row               # calibration row (uses 4 labels)
  python3 tools/print_label.py --offset                 # show the saved paper offset
  python3 tools/print_label.py --offset 24              # save a new offset (px, 8 px = 1 mm)
  python3 tools/print_label.py --nudge -4               # move it 0.5 mm the other way
  python3 tools/print_label.py --printer                # battery, lid, paper, label roll

Raw bitmaps (the tool renders, the bridge prints as-is, no offset applied):
  python3 tools/print_label.py label.png
  python3 tools/print_label.py --text "Hello" --size 48
  python3 tools/print_label.py --price '$2.00' --name "Apples 1kg"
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


DEFAULT_BOLD_FONT = "/System/Library/Fonts/Supplemental/Arial Bold.ttf"


def _font(path: str | None, size: int):
    return ImageFont.truetype(path, size) if path else ImageFont.load_default(size)


def fit_font(draw: ImageDraw.ImageDraw, text: str, max_w: int, max_h: int, font_path: str | None):
    """Largest font that fits text inside max_w x max_h. Returns (font, text_w, text_h)."""
    size = max(8, max_h)
    while size > 8:
        font = _font(font_path, size)
        left, top, right, bottom = draw.textbbox((0, 0), text, font=font)
        if right - left <= max_w and bottom - top <= max_h:
            return font, right - left, bottom - top
        size -= 2
    font = _font(font_path, 8)
    left, top, right, bottom = draw.textbbox((0, 0), text, font=font)
    return font, right - left, bottom - top


PRICE_FILL = 0.72  # price uses this share of the label, so it keeps a clear border
REGULAR_FONT = "/System/Library/Fonts/Supplemental/Arial.ttf"  # regular weight, not bold
TALL_PRICE_FILL = 0.55  # smaller price for the 10 x 20 mm tall labels
TALL_TEXT_SHIFT = 20    # px (about 2.5 mm) to move the price inside each tall label; set from the test prints


def render_cell(price: str, name: str | None, w: int, h: int, font_path: str | None,
                fill: float = PRICE_FILL, dy: int = 0) -> Image.Image:
    """One label, upright: optional product name on top, big centred price below."""
    img = Image.new("L", (w, h), 255)
    draw = ImageDraw.Draw(img)
    margin = 8
    top_used = margin

    if name:
        name_font, nw, nh = fit_font(draw, name, w - 2 * margin, int(h * 0.25), font_path)
        draw.text(((w - nw) // 2, top_used), name, fill=0, font=name_font)
        top_used += nh + margin

    avail_h = h - top_used - margin
    price_font, pw, ph = fit_font(draw, price, int((w - 2 * margin) * fill), int(avail_h * fill),
                                  font_path or DEFAULT_BOLD_FONT)
    draw.text(((w - pw) // 2, top_used + (avail_h - ph) // 2 + dy), price, fill=0, font=price_font)
    return img


def render_price(price: str, name: str | None, length: int, font_path: str | None,
                 cells: int = 1, vertical: bool = False) -> Image.Image:
    """Price labels side by side across the 384 px head, each with the same price.

    `cells` splits the 48 mm row into equal labels. `length` is the label size along the paper feed (rows).
    With vertical=True each label is a tall strip and its text is turned 90 degrees, so it reads along the strip.
    """
    cell_w = WIDTH_PX // cells
    img = Image.new("L", (WIDTH_PX, length), 255)
    for c in range(cells):
        x0 = c * cell_w
        if vertical:
            # Draw upright in a landscape box (length x cell_w), then turn it to stand up in its cell.
            upright = render_cell(price, name, length, cell_w, font_path)
            cell = upright.rotate(90, expand=True)  # 90 degrees counter-clockwise: text reads bottom to top
        else:
            cell = render_cell(price, name, cell_w, length, font_path)
        img.paste(cell, (x0, 0))
    return img


PX_PER_MM = 8  # 203 dpi


def render_tall_row(price: str, name: str | None, count: int = 4, shift: int = TALL_TEXT_SHIFT) -> Image.Image:
    """`count` tall labels side by side on one row: each 10 x 20 mm, the group centred on the 43 mm paper.

    Each label is 80 px wide and 160 rows long (20 mm along the feed). The price text is turned
    90 degrees so it reads along the 20 mm length.
    """
    label_w = 10 * PX_PER_MM          # 80 px across the head
    label_h = 20 * PX_PER_MM          # 160 rows along the feed
    group_w = count * label_w         # 320 px = 40 mm
    left = (WIDTH_PX - group_w) // 2  # 32 px each side
    img = Image.new("L", (WIDTH_PX, label_h), 255)
    for i in range(count):
        cell = render_cell(price, name, label_h, label_w, REGULAR_FONT, fill=TALL_PRICE_FILL, dy=shift).rotate(90, expand=True)
        img.paste(cell, (left + i * label_w, 0))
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


def request(bridge: str, token: str, method: str, path: str, body: bytes | dict | None = None, raw: bool = False):
    ctype = "application/octet-stream"
    if isinstance(body, dict):
        body = json.dumps(body).encode("utf-8")
        ctype = "application/json"
    req = urllib.request.Request(
        bridge.rstrip("/") + path,
        data=body,
        method=method,
        headers={"X-Token": token, "Content-Type": ctype},
    )
    try:
        with urllib.request.urlopen(req, timeout=200) as resp:
            data = resp.read()
            return data if raw else json.loads(data.decode("utf-8"))
    except urllib.error.HTTPError as e:
        detail = e.read().decode("utf-8", "replace")
        sys.exit(f"HTTP {e.code}: {detail}")


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("image", nargs="?", help="PNG/JPEG/any Pillow-readable image")
    p.add_argument("--labels", nargs="+", metavar="TEXT",
                   help="label texts, 4 per row (8 for two rows, ...); every label needs text")
    p.add_argument("--test-row", action="store_true", help="print a calibration row with the saved offset")
    p.add_argument("--offset", nargs="?", const="show", metavar="PX",
                   help="show the saved paper offset, or save a new one in px (8 px = 1 mm)")
    p.add_argument("--nudge", type=int, metavar="PX", help="change the saved offset by this many px")
    p.add_argument("--printer", action="store_true",
                   help="show battery, lid, paper and label roll (add --connect to wake the link first)")
    p.add_argument("--text", help="print text instead of an image (\\n for new lines)")
    p.add_argument("--price", help="price label, for example $2.00 (big and centred)")
    p.add_argument("--name", help="optional product name above the price (with --price)")
    p.add_argument("--height", type=int, help="label length along the paper in px (default 120 horizontal, 160 vertical; 8 px = 1 mm)")
    p.add_argument("--cells", type=int, default=1, help="split the 48 mm row into N labels, each with the same price (1, 2 or 4)")
    p.add_argument("--vertical", action="store_true", help="turn each label's text 90 degrees (tall labels side by side)")
    p.add_argument("--tall", type=int, help="N tall labels side by side (10 x 20 mm each, text turned to read along 20 mm); 4 fits 40 mm")
    p.add_argument("--text-shift", type=int, default=TALL_TEXT_SHIFT,
                   help=f"move the price across each tall label, px (default {TALL_TEXT_SHIFT}; negative = other way)")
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

    if args.printer:
        path = "/api/printer?connect=true" if args.connect else "/api/printer"
        result = request(args.bridge, args.token, "GET", path)
        print(json.dumps(result, indent=2))
        for w in result.get("warnings", []):
            print("WARNING: " + w, file=sys.stderr)
        return
    if args.status:
        print(json.dumps(request(args.bridge, args.token, "GET", "/status"), indent=2))
        return
    if args.connect:
        print(json.dumps(request(args.bridge, args.token, "POST", "/connect"), indent=2))
        return
    if args.offset is not None or args.nudge is not None:
        if args.nudge is not None:
            result = request(args.bridge, args.token, "PUT", "/api/offset", {"nudge_px": args.nudge})
        elif args.offset == "show":
            result = request(args.bridge, args.token, "GET", "/api/offset")
        else:
            result = request(args.bridge, args.token, "PUT", "/api/offset", {"offset_px": int(args.offset)})
        print(json.dumps(result, indent=2))
        return
    if args.test_row:
        print(json.dumps(request(args.bridge, args.token, "POST", "/api/test-row", {})))
        return
    if args.labels:
        body = {"labels": args.labels, "density": args.density}
        if args.preview:
            png = request(args.bridge, args.token, "POST", "/api/preview", body, raw=True)
            with open(args.preview, "wb") as f:
                f.write(png)
            print(f"preview saved: {args.preview}")
            return
        print(json.dumps(request(args.bridge, args.token, "POST", "/api/print", body), indent=2))
        return

    if args.price is not None and args.tall:
        # One row of 4 tall 10 x 20 mm labels: one job, the printer stops at its own label gap.
        img = render_tall_row(args.price, args.name, args.tall, args.text_shift)
    elif args.price is not None:
        if args.cells not in (1, 2, 4):
            p.error("--cells must be 1, 2 or 4")
        length = args.height or (160 if args.vertical else 120)
        img = render_price(args.price, args.name, length, args.font, args.cells, args.vertical)
    elif args.text is not None:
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
