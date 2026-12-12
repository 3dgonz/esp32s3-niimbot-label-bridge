// Settings kept in flash (NVS), so they survive reboots and firmware updates.
#pragma once

#include <Arduino.h>

namespace settings {

struct Settings {
  String ssid;
  String password;
  String name;      // device name; the mDNS host name is derived from it
  String token;     // API and web page access key
  int offsetPx;     // left/right shift of the whole label row, px (8 px = 1 mm)
  int density;      // 1-5
};

void begin();               // loads, filling in defaults on first boot
Settings& get();
void save();
void resetWifiAndToken();   // forget Wi-Fi and make a new token (BOOT button held 5 s)
String hostName();          // "niimbot-bridge" style name for mDNS
String newToken();

}  // namespace settings
