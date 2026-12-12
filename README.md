# NIIMBOT Label Bridge

Print labels on a NIIMBOT B1 from any device on your Wi-Fi. An ESP32-S3 sits between them: it talks to the printer over Bluetooth Low Energy, and every other device talks to it over HTTP.

```
phone / laptop / script ──Wi-Fi (HTTP + token)──> ESP32-S3 ──BLE──> NIIMBOT B1
```

The printer accepts only one Bluetooth client at a time. The bridge is that client, so it queues jobs and serves all the Wi-Fi devices.

## Status

- Protocol framing and bitmap packets: unit-checked on the host (`firmware/niimbot_bridge/niim_protocol.cpp`).
- Firmware: compiles for ESP32-S3 with the Arduino ESP32 core 3.3.12.
- Printing on a real B1: not yet tested. Treat the first run as a test.

Protocol reference: [NiimBlueLib](https://github.com/MultiMote/niimbluelib) (MIT).

## Hardware

- An ESP32-S3 board with Wi-Fi and BLE (tested target: YD-ESP32-23 N16R8).
- A NIIMBOT B1 with the Bluetooth switched on. Close the official app first.

## Firmware

1. Copy the secrets template and fill it in:
   ```bash
   cp firmware/niimbot_bridge/secrets.example.h firmware/niimbot_bridge/secrets.h
   ```
   Use a 2.4 GHz Wi-Fi network and a long random `BRIDGE_TOKEN`. `secrets.h` is git-ignored.
2. Build and flash:
   ```bash
   arduino-cli compile -b esp32:esp32:esp32s3:USBMode=default,CDCOnBoot=default,FlashSize=16M,PSRAM=opi firmware/niimbot_bridge
   arduino-cli upload  -p /dev/cu.usbserial-XXXX -b esp32:esp32:esp32s3:USBMode=default,CDCOnBoot=default,FlashSize=16M,PSRAM=opi firmware/niimbot_bridge
   ```
3. Open the serial monitor at 115200. You should see `BOOT niimbot-bridge ip=... `. The board is also advertised as `niimbot-bridge.local` over mDNS.

## HTTP API

Every route except `GET /` needs the token in the `X-Token` header or as `?token=`. A wrong token gets `403`.

| Route | What it does |
|---|---|
| `GET /` | Lists the routes (no token needed). |
| `GET /status` | Wi-Fi IP, printer link state, last error. |
| `POST /connect` | Scan for the printer and connect now. |
| `POST /print?rows=H&density=3&label=1` | Print one label. Body: `H × 48` bytes, 1 bit per pixel, MSB leftmost, `1` = black. |

`density` is 1–5 (default 3). `label` is 1–6 (default 1, labels with gaps). Maximum height is 1500 rows.

Only one job runs at a time. A second request gets `409 Conflict` while the first is printing.

## Host tool

```bash
pip install -r tools/requirements.txt
export NIIM_BRIDGE_TOKEN='your-token'
export NIIM_BRIDGE_URL='http://niimbot-bridge.local'   # or the board's IP address

python3 tools/print_label.py --status
python3 tools/print_label.py label.png                 # resized to 384 px, dithered
python3 tools/print_label.py --text "Hello\nKia ora" --size 48
python3 tools/print_label.py label.png --preview preview.png   # check the 1-bit result without printing
```

## Limits

- Wi-Fi only, no internet access needed. Keep the board on your own network.
- The B1 is 384 px wide. Images are resized to fit that width.
- The token is sent in plain HTTP. Use it only on a network you trust.

## Licence

MIT. See [LICENSE](LICENSE). Made by [3DGo](https://3dgo.co.nz) in Auckland, New Zealand.
