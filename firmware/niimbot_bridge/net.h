// Wi-Fi: joins the saved network, or runs a setup hotspot with a captive page when there is none
// (or when the saved one stays unreachable). Also the BOOT-button reset and mDNS.
#pragma once

#include <Arduino.h>

namespace net {

void begin();
void loop();

bool configured();     // a Wi-Fi network is saved
bool apActive();       // the setup hotspot is on
bool staConnected();
String apName();
String ip();           // address on the saved network, or empty
int rssi();
void restartSoon(uint32_t ms = 800);  // reboot after the current reply is sent

}  // namespace net
