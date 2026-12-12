// NIIMBOT label bridge: ESP32-S3 accepts print jobs over Wi-Fi and prints them on a NIIMBOT B1 over BLE.
//
// HTTP API (port 80, every route needs the token in header X-Token or ?token=):
//   GET  /status                        printer link state
//   POST /connect                       (re)connect to the printer now
//   POST /print?rows=H&density=3&label=1
//        body: H rows x 48 bytes, packed 1 bit per pixel, MSB = leftmost, 1 = black
//        (B1 head is 384 px wide; the host tool tools/print_label.py builds this body)
//
// One print job runs at a time. The printer accepts only one BLE client, so the bridge
// is that client and every Wi-Fi device goes through it.

#include <WiFi.h>
#include <ESPmDNS.h>
#include <BLEDevice.h>
#include <BLEClient.h>
#include <BLEScan.h>
#include <BLEAdvertisedDevice.h>
#include <freertos/semphr.h>
#include <deque>
#include <vector>

#include "secrets.h"        // copy secrets.example.h -> secrets.h and fill in (not committed)
#include "niim_protocol.h"

// Declared before the auto-generated prototypes, so the functions below can take it by reference.
struct HttpRequest {
  String method;
  String path;
  String query;
  String token;
  size_t contentLength = 0;
  std::vector<uint8_t> body;
};

static const char* MDNS_NAME = "niimbot-bridge";
static const char* PRINTER_NAME_PREFIX = "B1";
static const char* NIIM_SERVICE_UUID = "e7810a71-73ae-499d-8c15-faa9aef0c3f2";
static const uint16_t HTTP_PORT = 80;
static const size_t MAX_BODY = 128 * 1024;
static const uint32_t PACKET_GAP_MS = 10;  // NiimBlueLib default packet interval

// ---------- printer link state ----------
static BLEClient* gClient = nullptr;
static BLERemoteCharacteristic* gChr = nullptr;
static volatile bool gConnected = false;
static std::vector<uint8_t> gRxAcc;               // touched only from the BLE notify callback
static std::deque<niim::Packet> gRxQueue;         // guarded by gRxMutex
static SemaphoreHandle_t gRxMutex;
static SemaphoreHandle_t gPrintLock;              // one job or connect at a time
static String gLastError = "";

static void setError(const String& msg) {
  gLastError = msg;
  Serial.println("ERR " + msg);
}

// ---------- BLE callbacks ----------
static void onNotify(BLERemoteCharacteristic*, uint8_t* data, size_t len, bool) {
  gRxAcc.insert(gRxAcc.end(), data, data + len);
  niim::Packet p;
  while (niim::popFrame(gRxAcc, p)) {
    xSemaphoreTake(gRxMutex, portMAX_DELAY);
    gRxQueue.push_back(p);
    xSemaphoreGive(gRxMutex);
  }
}

class ClientCb : public BLEClientCallbacks {
  void onConnect(BLEClient*) override {}
  void onDisconnect(BLEClient*) override {
    gConnected = false;
    gChr = nullptr;
    Serial.println("printer disconnected");
  }
};
static ClientCb gClientCb;

class ScanCb : public BLEAdvertisedDeviceCallbacks {
 public:
  bool found = false;
  BLEAddress addr = BLEAddress("00:00:00:00:00:00");
  void onResult(BLEAdvertisedDevice d) override {
    if (found) return;
    bool byName = d.haveName() && String(d.getName().c_str()).startsWith(PRINTER_NAME_PREFIX);
    bool byService = d.haveServiceUUID() && d.isAdvertisingService(BLEUUID(NIIM_SERVICE_UUID));
    if (byName || byService) {
      found = true;
      addr = d.getAddress();
      Serial.printf("found %s (%s) rssi=%d\n", d.getName().c_str(), addr.toString().c_str(), d.getRSSI());
    }
  }
};

static void flushRx() {
  xSemaphoreTake(gRxMutex, portMAX_DELAY);
  gRxQueue.clear();
  xSemaphoreGive(gRxMutex);
  gRxAcc.clear();
}

static bool waitFor(uint8_t cmd, niim::Packet& out, uint32_t timeoutMs) {
  uint32_t end = millis() + timeoutMs;
  while (millis() < end) {
    xSemaphoreTake(gRxMutex, portMAX_DELAY);
    for (auto it = gRxQueue.begin(); it != gRxQueue.end(); ++it) {
      if (it->cmd == cmd) {
        out = *it;
        gRxQueue.erase(it);
        xSemaphoreGive(gRxMutex);
        return true;
      }
    }
    xSemaphoreGive(gRxMutex);
    delay(5);
  }
  return false;
}

static bool sendFrame(const std::vector<uint8_t>& frame) {
  if (!gConnected || gChr == nullptr) return false;
  gChr->writeValue(const_cast<uint8_t*>(frame.data()), frame.size(), false);
  delay(PACKET_GAP_MS);
  return gConnected;
}

static bool sendCmd(uint8_t cmd, std::vector<uint8_t> data = {1}) {
  return sendFrame(niim::buildFrame(cmd, data.data(), data.size()));
}

// ---------- connect to the printer ----------
static bool connectPrinter() {
  if (gConnected) return true;

  Serial.println("scanning for printer...");
  ScanCb cb;
  BLEScan* scan = BLEDevice::getScan();
  scan->setAdvertisedDeviceCallbacks(&cb, false);
  scan->setActiveScan(true);
  scan->start(8, false);
  scan->clearResults();
  if (!cb.found) {
    setError("printer not found (is it on, and not held by the phone app?)");
    return false;
  }

  if (gClient == nullptr) {
    gClient = BLEDevice::createClient();
    gClient->setClientCallbacks(&gClientCb);
  }
  if (!gClient->connect(cb.addr)) {
    setError("BLE connect failed");
    return false;
  }
  gClient->setMTU(517);
  Serial.printf("connected, MTU=%u\n", gClient->getMTU());

  // Find the characteristic that notifies and accepts writes without response.
  BLERemoteCharacteristic* chr = nullptr;
  BLERemoteService* svc = gClient->getService(BLEUUID(NIIM_SERVICE_UUID));
  if (svc != nullptr) {
    auto* chars = svc->getCharacteristics();
    for (auto& kv : *chars) {
      if (kv.second->canNotify() && kv.second->canWriteNoResponse()) {
        chr = kv.second;
        break;
      }
    }
  }
  if (chr == nullptr) {
    auto* services = gClient->getServices();
    for (auto& s : *services) {
      auto* chars = s.second->getCharacteristics();
      for (auto& kv : *chars) {
        if (kv.second->canNotify() && kv.second->canWriteNoResponse()) {
          chr = kv.second;
          break;
        }
      }
      if (chr != nullptr) break;
    }
  }
  if (chr == nullptr) {
    gClient->disconnect();
    setError("no notify+write characteristic on printer");
    return false;
  }

  flushRx();
  chr->registerForNotify(onNotify, true);
  gChr = chr;
  gConnected = true;

  // Handshake: connect packet (prefixed with 0x03). The reply carries 1/2/3 when accepted.
  niim::Packet rsp;
  const uint8_t connectArg[1] = {1};
  sendFrame(niim::buildFrame(niim::CMD_CONNECT, connectArg, 1, true));
  if (!waitFor(niim::RSP_CONNECT, rsp, 3000) || rsp.data.empty() || rsp.data[0] == 0 || rsp.data[0] == 90) {
    gClient->disconnect();
    gConnected = false;
    setError("printer refused the connect handshake");
    return false;
  }
  Serial.printf("printer ready (connect result %u)\n", rsp.data[0]);
  gLastError = "";
  return true;
}

// ---------- print job ----------
static bool printBitmap(const uint8_t* bits, uint16_t rows, uint8_t density, uint8_t labelType) {
  if (!connectPrinter()) return false;

  flushRx();
  sendCmd(niim::CMD_SET_DENSITY, {density});
  sendCmd(niim::CMD_SET_LABEL_TYPE, {labelType});
  sendFrame(niim::printStartFrame(1));
  sendCmd(niim::CMD_PAGE_START);
  sendFrame(niim::pageSizeFrame(rows, niim::PRINT_WIDTH_PX, 1));

  // Send rows. Runs of blank rows become one EMPTY_ROW packet.
  const uint8_t* rowsData = bits;
  uint16_t y = 0;
  while (y < rows) {
    const uint8_t* row = rowsData + static_cast<size_t>(y) * niim::BYTES_PER_ROW;
    bool blank = true;
    for (uint16_t i = 0; i < niim::BYTES_PER_ROW; i++) {
      if (row[i] != 0) { blank = false; break; }
    }
    if (blank) {
      uint16_t run = 1;
      while (y + run < rows && run < 255) {
        const uint8_t* next = rowsData + static_cast<size_t>(y + run) * niim::BYTES_PER_ROW;
        bool nextBlank = true;
        for (uint16_t i = 0; i < niim::BYTES_PER_ROW; i++) {
          if (next[i] != 0) { nextBlank = false; break; }
        }
        if (!nextBlank) break;
        run++;
      }
      if (!sendFrame(niim::emptyRowFrame(y, static_cast<uint8_t>(run)))) return false;
      y += run;
    } else {
      if (!sendFrame(niim::bitmapRowFrame(y, row))) return false;
      y++;
    }
  }

  sendCmd(niim::CMD_PAGE_END);

  // Poll until the printer reports page 1 done (same logic as NiimBlueLib).
  uint32_t deadline = millis() + 60000;
  bool done = false;
  while (millis() < deadline && !done) {
    sendCmd(niim::CMD_PRINT_STATUS);
    niim::Packet st;
    if (waitFor(niim::RSP_PRINT_STATUS, st, 1000) && st.data.size() >= 2) {
      uint16_t page = (st.data[0] << 8) | st.data[1];
      if (page >= 1) done = true;
    }
    if (!done) delay(300);
  }
  if (!done) {
    setError("timed out waiting for the printer to finish");
    return false;
  }

  sendCmd(niim::CMD_PRINT_END);
  return true;
}

// ---------- tiny HTTP server (binary-safe bodies) ----------
static bool readHead(WiFiClient& c, String& head) {
  head = "";
  uint32_t t0 = millis();
  while (c.connected() && millis() - t0 < 5000) {
    while (c.available()) {
      head += (char)c.read();
      if (head.endsWith("\r\n\r\n")) return true;
      if (head.length() > 4096) return false;
    }
    delay(1);
  }
  return false;
}

static bool readRequest(WiFiClient& c, HttpRequest& r) {
  String head;
  if (!readHead(c, head)) return false;

  int sp1 = head.indexOf(' ');
  int sp2 = head.indexOf(' ', sp1 + 1);
  if (sp1 < 0 || sp2 < 0) return false;
  r.method = head.substring(0, sp1);
  String target = head.substring(sp1 + 1, sp2);
  int q = target.indexOf('?');
  r.path = q < 0 ? target : target.substring(0, q);
  r.query = q < 0 ? "" : target.substring(q + 1);

  int lineStart = head.indexOf("\r\n") + 2;
  while (lineStart < (int)head.length()) {
    int lineEnd = head.indexOf("\r\n", lineStart);
    if (lineEnd < 0 || lineEnd == lineStart) break;
    String line = head.substring(lineStart, lineEnd);
    int colon = line.indexOf(':');
    if (colon > 0) {
      String name = line.substring(0, colon);
      name.toLowerCase();
      String value = line.substring(colon + 1);
      value.trim();
      if (name == "content-length") r.contentLength = value.toInt();
      if (name == "x-token") r.token = value;
    }
    lineStart = lineEnd + 2;
  }

  if (r.contentLength > MAX_BODY) return false;
  r.body.reserve(r.contentLength);
  uint32_t t0 = millis();
  while (r.body.size() < r.contentLength && millis() - t0 < 10000) {
    while (c.available() && r.body.size() < r.contentLength) r.body.push_back(c.read());
    if (!c.connected() && !c.available()) break;
    delay(1);
  }
  return r.body.size() == r.contentLength;
}

static String queryParam(const String& query, const char* key) {
  String k = String(key) + "=";
  int start = 0;
  while (start <= (int)query.length()) {
    int amp = query.indexOf('&', start);
    String part = query.substring(start, amp < 0 ? query.length() : amp);
    if (part.startsWith(k)) return part.substring(k.length());
    if (amp < 0) break;
    start = amp + 1;
  }
  return "";
}

static void reply(WiFiClient& c, int code, const char* status, const String& body) {
  c.printf("HTTP/1.1 %d %s\r\nContent-Type: application/json\r\nContent-Length: %u\r\nConnection: close\r\n\r\n%s",
           code, status, (unsigned)body.length(), body.c_str());
}

static String statusJson() {
  String s = "{\"wifi\":\"";
  s += WiFi.localIP().toString();
  s += "\",\"printer_connected\":";
  s += gConnected ? "true" : "false";
  s += ",\"last_error\":\"";
  s += gLastError;
  s += "\"}";
  return s;
}

static void handle(WiFiClient& c, HttpRequest& r) {
  if (r.path == "/" && r.method == "GET") {
    reply(c, 200, "OK", "{\"service\":\"niimbot-label-bridge\",\"routes\":[\"GET /status\",\"POST /connect\",\"POST /print\"]}");
    return;
  }

  String token = r.token.length() ? r.token : queryParam(r.query, "token");
  if (token != BRIDGE_TOKEN) {
    reply(c, 403, "Forbidden", "{\"ok\":false,\"error\":\"bad token\"}");
    return;
  }

  if (r.path == "/status" && r.method == "GET") {
    reply(c, 200, "OK", statusJson());
    return;
  }

  if (r.path == "/connect" && r.method == "POST") {
    if (xSemaphoreTake(gPrintLock, 0) != pdTRUE) {
      reply(c, 409, "Conflict", "{\"ok\":false,\"error\":\"busy\"}");
      return;
    }
    bool ok = connectPrinter();
    xSemaphoreGive(gPrintLock);
    reply(c, ok ? 200 : 503, ok ? "OK" : "Service Unavailable",
          ok ? String("{\"ok\":true}") : String("{\"ok\":false,\"error\":\"") + gLastError + "\"}");
    return;
  }

  if (r.path == "/print" && r.method == "POST") {
    if (r.body.size() == 0 || r.body.size() % niim::BYTES_PER_ROW != 0) {
      reply(c, 400, "Bad Request", "{\"ok\":false,\"error\":\"body must be rows x 48 bytes\"}");
      return;
    }
    uint32_t rows = r.body.size() / niim::BYTES_PER_ROW;
    if (rows > niim::MAX_ROWS) {
      reply(c, 400, "Bad Request", "{\"ok\":false,\"error\":\"too many rows\"}");
      return;
    }
    String rowsParam = queryParam(r.query, "rows");
    if (rowsParam.length() && rowsParam.toInt() != (int)rows) {
      reply(c, 400, "Bad Request", "{\"ok\":false,\"error\":\"rows does not match body length\"}");
      return;
    }
    int density = queryParam(r.query, "density").length() ? queryParam(r.query, "density").toInt() : 3;
    int label = queryParam(r.query, "label").length() ? queryParam(r.query, "label").toInt() : 1;
    if (density < 1 || density > 5 || label < 1 || label > 6) {
      reply(c, 400, "Bad Request", "{\"ok\":false,\"error\":\"density 1-5, label 1-6\"}");
      return;
    }

    if (xSemaphoreTake(gPrintLock, 0) != pdTRUE) {
      reply(c, 409, "Conflict", "{\"ok\":false,\"error\":\"busy\"}");
      return;
    }
    uint32_t t0 = millis();
    bool ok = printBitmap(r.body.data(), (uint16_t)rows, (uint8_t)density, (uint8_t)label);
    xSemaphoreGive(gPrintLock);

    if (ok) {
      reply(c, 200, "OK", String("{\"ok\":true,\"rows\":") + rows + ",\"ms\":" + (millis() - t0) + "}");
    } else {
      reply(c, 503, "Service Unavailable", String("{\"ok\":false,\"error\":\"") + gLastError + "\"}");
    }
    return;
  }

  reply(c, 404, "Not Found", "{\"ok\":false,\"error\":\"no such route\"}");
}

// ---------- setup / loop ----------
static WiFiServer server(HTTP_PORT);

void setup() {
  Serial.begin(115200);
  gRxMutex = xSemaphoreCreateMutex();
  gPrintLock = xSemaphoreCreateMutex();

  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.print("wifi");
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 30000) {
    delay(300);
    Serial.print(".");
  }
  Serial.println();
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("wifi failed; rebooting");
    delay(2000);
    ESP.restart();
  }
  Serial.printf("BOOT niimbot-bridge ip=%s rssi=%d\n", WiFi.localIP().toString().c_str(), WiFi.RSSI());

  if (MDNS.begin(MDNS_NAME)) {
    MDNS.addService("http", "tcp", HTTP_PORT);
  }
  server.begin();

  BLEDevice::init("niimbot-bridge");
  connectPrinter();  // best effort at boot; /connect or /print retry
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) {
    WiFi.reconnect();
    delay(1000);
    return;
  }

  WiFiClient c = server.available();
  if (c) {
    HttpRequest r;
    if (readRequest(c, r)) {
      handle(c, r);
    } else {
      reply(c, 400, "Bad Request", "{\"ok\":false,\"error\":\"bad request\"}");
    }
    c.stop();
  }
  delay(2);
}
