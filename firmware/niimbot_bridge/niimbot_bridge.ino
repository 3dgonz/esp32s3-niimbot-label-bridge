// NIIMBOT label bridge: an ESP32-S3 that prints 10 x 20 mm labels (4 per row, 43 mm roll) on a
// NIIMBOT B1 over BLE, for any phone, computer, agent or ERP on the same Wi-Fi.
//
//   web page   http://niimbot-bridge.local/        print, paper offset, settings
//   JSON API   POST /api/print {"labels": [...]}   see /openapi.json
//   setup      first boot (or BOOT held 5 s): join the "NIIMBOT-Bridge-XXXX" hotspot
//
// Modules: net (Wi-Fi, hotspot, mDNS), server (HTTP), printer (BLE + queue), layout (text to
// bitmap), png (previews), settings (NVS), niim_protocol (B1 packets).

#include "net.h"
#include "printer.h"
#include "server.h"
#include "settings.h"
#include "version.h"

void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.printf("\nniimbot-bridge %s\n", FW_VERSION);
  settings::begin();
  net::begin();
  server::begin();
  printer::begin();
}

void loop() {
  net::loop();
  server::loop();
  delay(2);
}
