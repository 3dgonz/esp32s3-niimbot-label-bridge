# Label rolls

The bridge lays labels out for the roll you pick in the web page (**Paper**) or with
`POST /api/settings {"paper": "<id>"}`. NIIMBOT rolls carry an RFID tag; the printer reads it, and the
bridge matches its barcode against this list, so `GET /api/printer` and the web page can tell you
which roll is loaded and warn when it is not the one selected.

The list lives in [`firmware/niimbot_bridge/papers.cpp`](../firmware/niimbot_bridge/papers.cpp).

## Known rolls

### `t4x20-300-white`: NIIMBOT T4\*20-300, white

| | |
|---|---|
| Printed on the roll | `T4*20-300 白色` (white), template `300 01` |
| Labels | 4 per row, each 10 × 20 mm (80 × 160 px at 8 px/mm), no gap between columns |
| Roll width | 43 mm |
| Label type | 1 (labels with gaps) |
| RFID barcode | `03252119` |
| RFID serial | `PC0G328315002277`: the first 10 characters (`PC0G328315`) are printed on the core, so they look like the batch; the last 6 look like the roll number in that batch |
| RFID count | `total` 360 on a new roll; `used` goes up by 1 for every printed **row** (4 labels) |
| Checked | NIIMBOT B1, firmware 5.14, hardware 5.10, December 2026 |

Not known yet: why the roll says 300 and the tag says 360, and what the template number `300 01` means.
NIIMBOT does not publish what its barcodes stand for; the phone app looks them up on NIIMBOT's servers.

A yellow version is sold as "10\*20/4-300张 黄色 4排" (B1 / B21 / B203 / B3S / B31). Its barcode is not known.

## Adding a roll

1. Load the roll and run `GET /api/printer?connect=true` (or `print_label.py --printer --connect`).
   Note `roll.barcode`, `roll.serial`, `roll.total` and `roll.type`.
2. Measure the labels: width across the printhead, length along the feed, the gap between columns,
   and the roll width. The B1 prints 8 px per mm.
3. Copy the entry in `papers.cpp`, give it a new `id` (lower case, it is saved on the device), and fill
   in the numbers. `perRow` is how many labels sit side by side.
4. Build, flash, pick the new paper in the web page, print a test row, and set the offset.
5. Add a section here with what you checked.

The layout handles any row that fits the 384 px (48 mm) printhead. Labels longer along the feed than
across get their text turned to read along the length; others print upright. Only the
T4\*20-300 roll has been printed on a real printer; other sizes are covered by the host tests.
