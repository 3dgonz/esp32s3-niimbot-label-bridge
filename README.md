# NIIMBOT Label Bridge

Print price labels on a NIIMBOT B1 from any phone, computer, AI agent or ERP on your Wi-Fi. An ESP32-S3 sits between them: it talks to the printer over Bluetooth Low Energy, and everything else talks to it over HTTP.

```
phone / laptop / agent / ERP ──Wi-Fi (web page or JSON API)──> ESP32-S3 ──BLE──> NIIMBOT B1
```

The printer takes one Bluetooth client at a time. The bridge is that client: it queues jobs and serves every device on the network.

It is set up for our roll, the NIIMBOT T4\*20-300: 43 mm wide with **four 10 × 20 mm labels in each row**. You send label texts in full rows (fours on this roll), and the bridge lays them out, turns them to read along the 20 mm side, applies the paper offset and prints. Other rolls can be added to the paper list and picked in the web page (see [Paper](#paper)).

## Status

- Printing on a real B1 (firmware 2.0.0): working. Single rows, two-row jobs, the calibration row, a queued second job and long text that wraps were all printed and checked with a camera.
- Paper offset: measured from camera photos of the test row. At the saved +20 px the row was within 0.1 mm of the paper centre; a +8 px test moved it about 1.2 mm.
- Web page, setup hotspot code and Wi-Fi firmware update (OTA): the page and OTA were used on the board; the hotspot path has not been tried on a fresh board yet.
- Layout, paper list and PNG preview: host test in `tests/host/layout_test.cpp`.

Protocol reference: [NiimBlueLib](https://github.com/MultiMote/niimbluelib) (MIT).

## Hardware

- An ESP32-S3 board with Wi-Fi and BLE, 16 MB flash and PSRAM (tested: YD-ESP32-23 N16R8).
- A NIIMBOT B1 with Bluetooth on. Close the official app first.

## Flash the firmware

Needs the Arduino ESP32 core 3.3.x and the ArduinoJson 7 library:

```bash
arduino-cli lib install ArduinoJson
FQBN='esp32:esp32:esp32s3:USBMode=default,CDCOnBoot=default,FlashSize=16M,PSRAM=opi,PartitionScheme=app3M_fat9M_16MB'
arduino-cli compile -b "$FQBN" --output-dir build firmware/niimbot_bridge
arduino-cli upload  -b "$FQBN" --input-dir build -p /dev/cu.usbserial-XXXX firmware/niimbot_bridge
```

The partition scheme matters: it leaves room for two 3 MB app slots, which over-the-air updates need. After the first USB flash, later updates can go over Wi-Fi (Settings > Firmware update on the web page, or `POST /api/ota`).

## First setup

1. Power the board. With no Wi-Fi saved it starts an open hotspot called `NIIMBOT-Bridge-XXXX`.
2. Join it from a phone. The setup page opens by itself (otherwise go to `http://192.168.4.1/`).
3. Pick your 2.4 GHz network, enter the password, and write down the **access key** shown on the page. The bridge restarts and joins your network.
4. Open `http://niimbot-bridge.local/` (or the board's IP address) and enter the access key once. The browser remembers it.

If Wi-Fi is down for more than 30 s, the hotspot comes back so you can fix it (changing settings then needs the access key). **Hold BOOT for 5 seconds** to forget Wi-Fi, make a new access key and start the hotspot again.

Optional: copy `firmware/niimbot_bridge/secrets.example.h` to `secrets.h` to pre-load Wi-Fi and a key on the first boot.

## Web page

- **Paper offset**: the saved left/right shift for the whole row, with buttons for 0.5 mm and 1 px steps and a test-row button. Check it every time you load a roll.
- **Paper**: pick the roll in use; the page says whether the printer's RFID reading matches it.
- **Print labels**: one box per label in a row (four on the T4\*20-300), "same text across", copy row, add row. The preview is drawn by the bridge, so it is exactly what prints.
- **Settings**: device name, darkness, access key, Wi-Fi, firmware update, restart.
- English and Chinese; it follows the phone's language.

## Paper offset

The roll sits a little left or right each time it is loaded, so the bridge keeps one offset for the whole row (8 px = 1 mm, range ±32 px).

1. Print a test row (web page, `POST /api/test-row`, or `print_label.py --test-row`). Each label gets a centre line and 1 mm ticks.
2. If the centre line is not in the middle of the label, move the offset (0.5 mm = 4 px) and test again.

With a camera over the paper exit, `tools/camera_calibrate.py --print --apply` does both steps: it prints a test row, takes a photo, finds the paper edges and the four centre lines, and saves the corrected offset.

## JSON API

Every `/api` route except `/api/info` needs the access key: `X-Token: KEY` (or `Authorization: Bearer KEY`, or `?token=KEY`). The full description is at `/openapi.json` on the bridge, which agents can read directly.

```bash
curl -X POST http://niimbot-bridge.local/api/print \
  -H 'X-Token: KEY' -H 'Content-Type: application/json' \
  -d '{"labels": ["$2.00", "$2.00", "$3.50", "$3.50"]}'
```

Rules for `labels`:

- Left to right, row after row. The count must be **4, 8, 12, …** (at most 100).
- **Every label needs text.** An empty or blank label refuses the whole job; nothing prints.
- Long text gets smaller (31 px down to 12 px) and wraps at spaces; a new line in the text forces a line break. Text that still does not fit is refused, never cut off.
- Characters: Latin letters, digits, punctuation, Latin-1 and Māori macrons. Others (for example Chinese) are refused with the characters named.

| Route | What it does |
|---|---|
| `GET /api/info` | Name, version, setup state (no key). |
| `GET /api/status` | Printer link, battery, queue, saved offset, darkness. |
| `GET /api/papers` | The rolls the bridge knows, the selected one, and the one the printer reports (by RFID barcode). |
| `GET /api/printer` | Battery, lid, paper, label roll left, model, serial, firmware, plus `warnings`. Add `?connect=true` to wake the link first. |
| `POST /api/print` | `{"labels": [...], "offset_px"?, "density"?, "wait"?}`. Waits until printed (200) unless `"wait": false` (202 with a job id). |
| `POST /api/preview` | Same body; returns a PNG with the paper and label outlines. |
| `POST /api/test-row` | Prints the calibration row. |
| `GET/PUT /api/offset` | Read or save the offset: `{"offset_px": 20}`, `{"offset_mm": 2.5}` or `{"nudge_px": -4}`. |
| `GET /api/jobs/{id}` | State of a recent job: `queued`, `printing`, `done` or `failed`. |
| `POST /api/connect` | Connect to the printer now. |
| `GET/POST /api/settings` | Name, darkness, paper (`paper`: an id from `/api/papers`), key (`new_token: true` makes one), Wi-Fi (`ssid`, `password`; restarts). |
| `GET /api/wifi/scan` | Nearby networks. |
| `POST /api/ota` | Firmware `.bin` as the body; restarts. |
| `POST /api/reboot` | Restart. |

Errors come back as `{"ok": false, "error": "label 2 is empty"}` with status 400 (bad request), 401 (key), or 503 (printer problem). Jobs print one at a time; others wait in a queue of 8.

Printer problems also carry an `error_code`, so a program can tell the user what to do:

| `error_code` | Meaning |
|---|---|
| `printer_offline` | Printer not found: it is off, out of range, or held by the NIIMBOT phone app. Turn it on and send the job again. |
| `printer_connect_failed` | Found but would not connect. Turn it off and on. |
| `printer_disconnected` | Lost the printer mid-job. Check what printed, then send again. |
| `printer_lid_open` | Lid open. Nothing was printed. |
| `printer_no_paper` | No label roll. Nothing was printed. |
| `printer_error` | The printer did not finish. Check the roll and lid. |

When the printer is off, a print request fails after about 8 s (the time it spends looking for it) with 503 and `printer_offline`. Failed jobs are not kept for later: send the job again once the printer is on. Before printing, the bridge checks the printer answers and that the lid is closed and paper loaded. `/api/status` carries `last_error_code`.

Older routes still work for raw bitmaps: `GET /status`, `POST /connect`, and `POST /print?rows=H&density=3&label=1` with an `H × 48`-byte body (1 bit per pixel, MSB leftmost, 1 = black). Raw bitmaps print as sent, without the offset.

### Paper

The bridge knows which roll it is printing on: labels per row, label size and roll width. Pick it in
the web page under **Paper**, or send `POST /api/settings {"paper": "t4x20-300-white"}`. Every print,
preview and test row then follows that paper, and `labels` must come in that many per row.

The printer reads the RFID tag on NIIMBOT rolls. When its barcode is in the list, `GET /api/printer`
names the roll (`roll.paper`), and both it and the web page warn if it is not the selected paper.
Known rolls, what we read from their tags, and how to add one: [docs/papers.md](docs/papers.md).

| id | Roll | Per row | Label | RFID barcode |
|---|---|---|---|---|
| `t4x20-300-white` | NIIMBOT T4\*20-300, white | 4 | 10 × 20 mm | `03252119` |

### Printer status and charge reminders

`GET /api/printer` returns what the printer last reported:

```json
{"connected": true, "fresh": true, "checked_s_ago": 0, "model": "B1", "serial": "G62…", "firmware": "5.14",
 "battery_percent": 75, "battery_low": false, "lid_closed": true, "paper_loaded": true,
 "roll": {"tag_read": true, "total": 360, "used": 21, "remaining": 339}, "warnings": []}
```

- When the printer is connected and idle, the values are read live. When it is asleep or off, you get the last values and `checked_s_ago`; the bridge does not wake it. `?connect=true` scans and connects first (the printer must be on).
- The values are also refreshed after every print, and `/api/status` carries `printer_battery_percent` and `printer_battery_low`.
- The B1 reports battery in four steps: 25, 50, 75 and 100. `battery_low` is true at 25% or less, and `warnings` then says `battery low (25%): charge the printer`. A reminder can simply check `battery_low` or show `warnings`.
- `roll` comes from the RFID tag on NIIMBOT rolls. `total`, `used` and `remaining` count printed rows (each row is 4 labels): on our roll `used` went up by 1 for each row printed.
- `null` means the printer has not reported that value yet.

### From an ERP or order system

Send one HTTP request per print, with the texts in fours. For example, to print six $4.90 labels, send eight labels (two full rows) or round down to four; the bridge will not pad a row for you. Use `"wait": false` if the caller should not wait for the printer, and check `/api/jobs/{id}` later.

## Command-line tool

```bash
pip install -r tools/requirements.txt
export NIIM_BRIDGE_URL='http://niimbot-bridge.local' NIIM_BRIDGE_TOKEN='KEY'

python3 tools/print_label.py --labels '$2.00' '$2.00' '$3.50' '$3.50'
python3 tools/print_label.py --labels '$2.00' '$2.00' '$3.50' '$3.50' --preview row.png
python3 tools/print_label.py --test-row
python3 tools/print_label.py --offset            # show
python3 tools/print_label.py --offset 24         # save
python3 tools/print_label.py --nudge -4          # move 0.5 mm
python3 tools/print_label.py --status
python3 tools/print_label.py --printer           # battery, lid, paper, roll
python3 tools/print_label.py --printer --connect # wake the link first
```

The image, `--text` and older `--price` modes still render a bitmap on your computer and send it to `/print`.

## Development

```bash
# Layout and preview test on a computer
c++ -std=c++17 -I firmware/niimbot_bridge tests/host/layout_test.cpp \
    firmware/niimbot_bridge/layout.cpp firmware/niimbot_bridge/png.cpp firmware/niimbot_bridge/papers.cpp \
    -o /tmp/layout_test && /tmp/layout_test /tmp

python3 tools/embed_web.py                       # after editing web/index.html or web/openapi.json
python3 tools/make_font.py LiberationSans-Regular.ttf   # rebuild the glyph bitmaps
```

| File | Role |
|---|---|
| `firmware/niimbot_bridge/net.*` | Wi-Fi, setup hotspot, BOOT reset, mDNS |
| `firmware/niimbot_bridge/server.*` | HTTP server and API |
| `firmware/niimbot_bridge/printer.*` | BLE link to the B1 and the print queue |
| `firmware/niimbot_bridge/papers.*` | Known label rolls (size, labels per row, RFID barcode) |
| `firmware/niimbot_bridge/layout.*` | Label text to bitmap: fitting, wrapping, offset, test row |
| `firmware/niimbot_bridge/png.*` | Preview images |
| `firmware/niimbot_bridge/settings.*` | Settings saved in flash |
| `firmware/niimbot_bridge/niim_protocol.*` | B1 packets |
| `web/` | Web page and OpenAPI source (embedded into `web_ui.h`) |

## Limits

- Wi-Fi only, no internet needed. Keep the bridge on your own network.
- Plain HTTP: the access key crosses the network unencrypted. Use it only on a network you trust.
- The setup hotspot is open. Before Wi-Fi is first saved, anyone who joins it can set it up.
- One label size (10 × 20 mm, 4 across a 43 mm roll). Other rolls need changes in `layout.h`.

## Licence

MIT. See [LICENSE](LICENSE). The label font is Liberation Sans under the SIL Open Font License 1.1, see [fonts/NOTICE.md](fonts/NOTICE.md). Made by [3DGo](https://3dgo.co.nz) in Auckland, New Zealand.
