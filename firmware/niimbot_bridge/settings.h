// Settings kept in flash (NVS), so they survive reboots and firmware updates.
#pragma once

#include <Arduino.h>

#include "papers.h"

namespace settings {

struct Settings {
  String ssid;
  String password;
  String name;      // device name; the mDNS host name is derived from it
  String token;     // API and web page access key
  int offsetPx;     // left/right shift of the whole label row, px (8 px = 1 mm)
  int density;      // 1-5
  String paper;     // papers::Paper id of the roll in use
};

void begin();               // loads, filling in defaults on first boot
Settings& get();
void save();
void resetWifiAndToken();   // forget Wi-Fi and make a new token (BOOT button held 5 s)
String hostName();          // "niimbot-bridge" style name for mDNS
String newToken();
// The selected roll (falls back to the default if the saved id is no longer in the catalogue).
const papers::Paper& paper();

}  // namespace settings
