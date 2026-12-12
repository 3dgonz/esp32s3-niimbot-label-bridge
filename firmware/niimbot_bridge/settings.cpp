#include "settings.h"

#include <Preferences.h>
#include <esp_random.h>

#include "layout.h"

// Optional first-boot defaults. Copy secrets.example.h to secrets.h to pre-load Wi-Fi and a token;
// without it the board starts its own setup hotspot.
#if __has_include("secrets.h")
#include "secrets.h"
#endif

namespace settings {
namespace {
Preferences prefs;
Settings cur;
const char* NS = "bridge";
}  // namespace

String newToken() {
  const char* hex = "0123456789abcdef";
  String t;
  for (int i = 0; i < 32; i++) t += hex[esp_random() & 0x0F];
  return t;
}

void begin() {
  prefs.begin(NS, false);
  const bool fresh = !prefs.isKey("token");
  if (fresh) {
#ifdef WIFI_SSID
    cur.ssid = WIFI_SSID;
#endif
#ifdef WIFI_PASSWORD
    cur.password = WIFI_PASSWORD;
#endif
#ifdef BRIDGE_TOKEN
    cur.token = BRIDGE_TOKEN;
#else
    cur.token = newToken();
#endif
    cur.name = "NIIMBOT Bridge";
    cur.offsetPx = label::DEFAULT_OFFSET;
    cur.density = 3;
    cur.paper = papers::defaultPaper().id;
    save();
    return;
  }
  cur.ssid = prefs.getString("ssid", "");
  cur.password = prefs.getString("pass", "");
  cur.name = prefs.getString("name", "NIIMBOT Bridge");
  cur.token = prefs.getString("token", "");
  cur.offsetPx = prefs.getInt("offset", label::DEFAULT_OFFSET);
  cur.density = prefs.getInt("density", 3);
  cur.paper = prefs.getString("paper", papers::defaultPaper().id);
  if (cur.token.length() == 0) {
    cur.token = newToken();
    save();
  }
}

Settings& get() { return cur; }

void save() {
  prefs.putString("ssid", cur.ssid);
  prefs.putString("pass", cur.password);
  prefs.putString("name", cur.name);
  prefs.putString("token", cur.token);
  prefs.putInt("offset", cur.offsetPx);
  prefs.putInt("density", cur.density);
  prefs.putString("paper", cur.paper);
}

const papers::Paper& paper() {
  const papers::Paper* p = papers::find(cur.paper.c_str());
  return p ? *p : papers::defaultPaper();
}

void resetWifiAndToken() {
  cur.ssid = "";
  cur.password = "";
  cur.token = newToken();
  save();
}

String hostName() {
  String h;
  for (size_t i = 0; i < cur.name.length(); i++) {
    char c = tolower(cur.name[i]);
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) h += c;
    else if (h.length() && h[h.length() - 1] != '-') h += '-';
  }
  while (h.endsWith("-")) h.remove(h.length() - 1);
  if (h.length() == 0) h = "niimbot-bridge";
  if (h.length() > 30) h = h.substring(0, 30);
  return h;
}

}  // namespace settings
