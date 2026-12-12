#include "net.h"

#include <DNSServer.h>
#include <ESPmDNS.h>
#include <WiFi.h>

#include "settings.h"
#include "version.h"

namespace net {
namespace {

const int BOOT_PIN = 0;                    // the BOOT button on most ESP32-S3 boards
const uint32_t RESET_HOLD_MS = 5000;
const uint32_t STA_GIVE_UP_MS = 30000;     // start the hotspot if Wi-Fi stays down this long
const uint32_t AP_LINGER_MS = 120000;      // keep the hotspot a while after Wi-Fi comes back

DNSServer dns;
bool ap = false;
bool mdnsUp = false;
uint32_t staDownSince = 0;
uint32_t staUpSince = 0;
uint32_t bootPressedAt = 0;
uint32_t restartAt = 0;

void startAp() {
  if (ap) return;
  WiFi.mode(configured() ? WIFI_AP_STA : WIFI_AP);
  WiFi.softAP(apName().c_str());  // open hotspot; changing settings still needs the token once configured
  dns.setErrorReplyCode(DNSReplyCode::NoError);
  dns.start(53, "*", WiFi.softAPIP());
  ap = true;
  Serial.printf("setup hotspot on: %s, open http://%s/\n", apName().c_str(), WiFi.softAPIP().toString().c_str());
}

void stopAp() {
  if (!ap) return;
  dns.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  ap = false;
  Serial.println("setup hotspot off");
}

void startMdns() {
  if (mdnsUp) return;
  if (MDNS.begin(settings::hostName().c_str())) {
    MDNS.addService("http", "tcp", 80);
    MDNS.addServiceTxt("http", "tcp", "path", "/");
    MDNS.addServiceTxt("http", "tcp", "service", "niimbot-label-bridge");
    MDNS.addServiceTxt("http", "tcp", "api", "/openapi.json");
    MDNS.addServiceTxt("http", "tcp", "version", FW_VERSION);
    mdnsUp = true;
  }
}

}  // namespace

bool configured() { return settings::get().ssid.length() > 0; }
bool apActive() { return ap; }
bool staConnected() { return WiFi.status() == WL_CONNECTED; }
String ip() { return staConnected() ? WiFi.localIP().toString() : String(""); }
int rssi() { return staConnected() ? WiFi.RSSI() : 0; }

String apName() {
  uint8_t mac[6];
  WiFi.macAddress(mac);
  char buf[32];
  snprintf(buf, sizeof(buf), "NIIMBOT-Bridge-%02X%02X", mac[4], mac[5]);
  return String(buf);
}

void restartSoon(uint32_t ms) { restartAt = millis() + ms; }

void begin() {
  pinMode(BOOT_PIN, INPUT_PULLUP);
  WiFi.persistent(false);
  WiFi.setHostname(settings::hostName().c_str());
  if (!configured()) {
    startAp();
    return;
  }
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);
  WiFi.begin(settings::get().ssid.c_str(), settings::get().password.c_str());
  Serial.print("wifi");
  uint32_t t0 = millis();
  while (!staConnected() && millis() - t0 < 20000) {
    delay(300);
    Serial.print(".");
  }
  Serial.println();
  if (staConnected()) {
    Serial.printf("BOOT niimbot-bridge ip=%s rssi=%d host=%s.local\n", WiFi.localIP().toString().c_str(), WiFi.RSSI(),
                  settings::hostName().c_str());
    staUpSince = millis();
    startMdns();
  } else {
    Serial.println("wifi not reachable; starting the setup hotspot and retrying in the background");
    staDownSince = millis() - STA_GIVE_UP_MS;
    startAp();
  }
}

void loop() {
  if (ap) dns.processNextRequest();

  // Hold BOOT for 5 s: forget Wi-Fi, make a new token, restart into the setup hotspot.
  if (digitalRead(BOOT_PIN) == LOW) {
    if (bootPressedAt == 0) bootPressedAt = millis();
    if (millis() - bootPressedAt > RESET_HOLD_MS) {
      Serial.println("BOOT held: resetting Wi-Fi and token");
      settings::resetWifiAndToken();
      delay(200);
      ESP.restart();
    }
  } else {
    bootPressedAt = 0;
  }

  if (configured()) {
    if (staConnected()) {
      if (staUpSince == 0) {
        staUpSince = millis();
        Serial.printf("wifi up ip=%s\n", WiFi.localIP().toString().c_str());
      }
      staDownSince = 0;
      startMdns();
      if (ap && millis() - staUpSince > AP_LINGER_MS && WiFi.softAPgetStationNum() == 0) stopAp();
    } else {
      staUpSince = 0;
      if (staDownSince == 0) staDownSince = millis();
      if (!ap && millis() - staDownSince > STA_GIVE_UP_MS) startAp();
    }
  }

  if (restartAt && (int32_t)(millis() - restartAt) >= 0) ESP.restart();
}

}  // namespace net
