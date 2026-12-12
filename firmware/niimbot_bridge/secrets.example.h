// Optional. Without secrets.h the bridge starts its own setup hotspot on first boot and you enter
// Wi-Fi on its web page. With it, these values are loaded on the first boot only (after that the
// settings saved on the board win). secrets.h is git-ignored.
#pragma once

#define WIFI_SSID "your-2.4ghz-network-name"
#define WIFI_PASSWORD "your-wifi-password"

// Access key. Every client sends it as the X-Token header (or ?token=). Leave this line out to get
// a random key on first boot (shown on the setup page).
#define BRIDGE_TOKEN "replace-with-a-long-random-token"
