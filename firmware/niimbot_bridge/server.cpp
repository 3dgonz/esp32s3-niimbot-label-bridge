#include "server.h"

#include <ArduinoJson.h>
#include <Update.h>
#include <WiFi.h>
#include <freertos/semphr.h>

#include <vector>

#include "layout.h"
#include "net.h"
#include "niim_protocol.h"
#include "png.h"
#include "printer.h"
#include "settings.h"
#include "version.h"
#include "web_ui.h"

namespace server {
namespace {

const uint16_t HTTP_PORT = 80;
const size_t MAX_BODY = 128 * 1024;
const int MAX_CONNECTIONS = 4;
const uint32_t PRINT_WAIT_MS = 180000;
const int BATTERY_LOW_PERCENT = 25;  // the B1 reports 25 / 50 / 75 / 100

WiFiServer http(HTTP_PORT);
SemaphoreHandle_t gSlots;
SemaphoreHandle_t gSettingsMutex;

struct Request {
  String method;
  String path;
  String query;
  String token;
  String host;
  String contentType;
  size_t contentLength = 0;
  std::vector<uint8_t> body;
};

// ---------- request parsing ----------
bool readHead(WiFiClient& c, String& head) {
  head = "";
  uint32_t t0 = millis();
  while (c.connected() && millis() - t0 < 5000) {
    while (c.available()) {
      head += (char)c.read();
      if (head.endsWith("\r\n\r\n")) return true;
      if (head.length() > 8192) return false;
    }
    delay(1);
  }
  return false;
}

bool parseHead(const String& head, Request& r) {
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
      else if (name == "x-token") r.token = value;
      else if (name == "authorization" && value.startsWith("Bearer ")) r.token = value.substring(7);
      else if (name == "host") r.host = value;
      else if (name == "content-type") r.contentType = value;
    }
    lineStart = lineEnd + 2;
  }
  return true;
}

bool readBody(WiFiClient& c, Request& r) {
  if (r.contentLength > MAX_BODY) return false;
  r.body.reserve(r.contentLength);
  uint32_t t0 = millis();
  uint8_t buf[512];
  while (r.body.size() < r.contentLength && millis() - t0 < 15000) {
    int n = c.available();
    if (n > 0) {
      n = c.read(buf, min((size_t)n, min(sizeof(buf), r.contentLength - r.body.size())));
      if (n > 0) r.body.insert(r.body.end(), buf, buf + n);
    } else {
      if (!c.connected()) break;
      delay(1);
    }
  }
  return r.body.size() == r.contentLength;
}

String urlDecode(const String& s) {
  String out;
  for (size_t i = 0; i < s.length(); i++) {
    char ch = s[i];
    if (ch == '+') out += ' ';
    else if (ch == '%' && i + 2 < s.length()) {
      out += (char)strtol(s.substring(i + 1, i + 3).c_str(), nullptr, 16);
      i += 2;
    } else out += ch;
  }
  return out;
}

String queryParam(const String& query, const char* key) {
  String k = String(key) + "=";
  int start = 0;
  while (start <= (int)query.length()) {
    int amp = query.indexOf('&', start);
    String part = query.substring(start, amp < 0 ? query.length() : amp);
    if (part.startsWith(k)) return urlDecode(part.substring(k.length()));
    if (amp < 0) break;
    start = amp + 1;
  }
  return "";
}

// ---------- responses ----------
const char* statusText(int code) {
  switch (code) {
    case 200: return "OK";
    case 202: return "Accepted";
    case 204: return "No Content";
    case 302: return "Found";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 409: return "Conflict";
    case 413: return "Payload Too Large";
    case 500: return "Internal Server Error";
    case 503: return "Service Unavailable";
  }
  return "OK";
}

void sendHead(WiFiClient& c, int code, const char* type, size_t len, const char* extra = "") {
  c.printf("HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %u\r\n"
           "Access-Control-Allow-Origin: *\r\nCache-Control: no-store\r\nConnection: close\r\n%s\r\n",
           code, statusText(code), type, (unsigned)len, extra);
}

void sendBytes(WiFiClient& c, int code, const char* type, const uint8_t* data, size_t len) {
  sendHead(c, code, type, len);
  size_t sent = 0;
  while (sent < len && c.connected()) {
    size_t n = c.write(data + sent, min((size_t)2048, len - sent));
    if (n == 0) { delay(2); continue; }
    sent += n;
  }
}

void sendJson(WiFiClient& c, int code, const JsonDocument& doc) {
  String s;
  serializeJson(doc, s);
  sendBytes(c, code, "application/json; charset=utf-8", (const uint8_t*)s.c_str(), s.length());
}

void sendError(WiFiClient& c, int code, const String& msg) {
  JsonDocument d;
  d["ok"] = false;
  d["error"] = msg;
  sendJson(c, code, d);
}

void redirect(WiFiClient& c, const String& to) {
  String extra = "Location: " + to + "\r\n";
  sendHead(c, 302, "text/plain", 0, extra.c_str());
}

// ---------- helpers ----------
bool authorized(const Request& r) {
  if (!net::configured()) return true;  // first setup: nothing to protect yet
  String t = r.token.length() ? r.token : queryParam(r.query, "token");
  return t.length() > 0 && t == settings::get().token;
}

float mm(int px) { return px / (float)label::PX_PER_MM; }

const papers::Paper& curPaper() {
  xSemaphoreTake(gSettingsMutex, portMAX_DELAY);
  const papers::Paper& p = settings::paper();
  xSemaphoreGive(gSettingsMutex);
  return p;
}

void paperInto(JsonObject o, const papers::Paper& p) {
  o["id"] = p.id;
  o["name"] = p.name;
  o["name_zh"] = p.nameZh;
  o["labels_per_row"] = p.perRow;
  o["label_mm"] = papers::sizeText(p).c_str();
  o["label_w_px"] = p.labelW;
  o["label_h_px"] = p.labelH;
  o["gap_px"] = p.gap;
  o["roll_mm"] = p.rollW / (float)label::PX_PER_MM;
  o["label_type"] = p.labelType;
  if (p.barcode[0]) o["rfid_barcode"] = p.barcode; else o["rfid_barcode"] = nullptr;
  if (p.rollRows) o["roll_rows"] = p.rollRows; else o["roll_rows"] = nullptr;
  o["max_labels_per_job"] = label::maxRows(p) * p.perRow;
  o["offset_limit_px"] = papers::offsetLimit(p);
  o["notes"] = p.notes;
}

int currentOffset() {
  xSemaphoreTake(gSettingsMutex, portMAX_DELAY);
  int v = settings::get().offsetPx;
  xSemaphoreGive(gSettingsMutex);
  return v;
}

bool parseJsonBody(WiFiClient& c, const Request& r, JsonDocument& doc) {
  if (r.body.empty()) {
    doc.to<JsonObject>();
    return true;
  }
  DeserializationError e = deserializeJson(doc, r.body.data(), r.body.size());
  if (e) {
    sendError(c, 400, String("body is not valid JSON: ") + e.c_str());
    return false;
  }
  if (!doc.is<JsonObject>()) {
    sendError(c, 400, "body must be a JSON object");
    return false;
  }
  return true;
}

// Reads an offset from {"offset_px": n} or {"offset_mm": x}. Returns false (and replies) if out of range.
bool readOffset(WiFiClient& c, JsonVariantConst body, int& offset, bool& given) {
  given = false;
  if (!body["offset_px"].isNull()) {
    if (!body["offset_px"].is<int>()) { sendError(c, 400, "offset_px must be a whole number"); return false; }
    offset = body["offset_px"].as<int>();
    given = true;
  } else if (!body["offset_mm"].isNull()) {
    if (!body["offset_mm"].is<float>()) { sendError(c, 400, "offset_mm must be a number"); return false; }
    offset = (int)lroundf(body["offset_mm"].as<float>() * label::PX_PER_MM);
    given = true;
  }
  const int lim = papers::offsetLimit(curPaper());
  if (given && (offset < -lim || offset > lim)) {
    sendError(c, 400, String("offset must be between ") + -lim + " and " + lim + " px (" + mm(-lim) + " to " +
                          mm(lim) + " mm)");
    return false;
  }
  return true;
}

bool readLabels(WiFiClient& c, JsonVariantConst body, std::vector<std::string>& labels) {
  JsonArrayConst arr = body["labels"].as<JsonArrayConst>();
  if (arr.isNull()) {
    sendError(c, 400, "send {\"labels\": [\"...\", \"...\", \"...\", \"...\"]}: 4 labels per row");
    return false;
  }
  int i = 0;
  for (JsonVariantConst v : arr) {
    i++;
    if (v.is<const char*>()) labels.push_back(v.as<const char*>());
    else if (v["text"].is<const char*>()) labels.push_back(v["text"].as<const char*>());
    else {
      sendError(c, 400, String("label ") + i + " must be a string");
      return false;
    }
  }
  return true;
}

void putJob(JsonVariant out, const printer::JobPtr& j) {
  out["job"] = j->id;
  out["kind"] = j->kind;
  out["state"] = printer::stateName(j->state);
  out["rows"] = j->pages;
  if (j->labels) out["labels"] = j->labels;
  out["offset_px"] = j->offsetPx;
  out["offset_mm"] = mm(j->offsetPx);
  out["density"] = j->density;
  if (j->finishedAt) out["ms"] = j->finishedAt - j->queuedAt;
  if (j->error.length()) out["error"] = j->error;
  if (j->errorCode.length()) out["error_code"] = j->errorCode;
}

// Queues a job; with wait, replies when it is done.
void runJob(WiFiClient& c, const printer::JobPtr& job, bool wait, JsonDocument* extra = nullptr) {
  if (printer::submit(job) == 0) {
    sendError(c, 503, "print queue is full, try again shortly");
    return;
  }
  if (wait) printer::waitFor(job, PRINT_WAIT_MS);
  JsonDocument d;
  if (extra) d.set(*extra);
  const bool failed = job->state == printer::JobState::Failed;
  const bool done = job->state == printer::JobState::Done;
  d["ok"] = !failed;
  putJob(d.as<JsonVariant>(), job);
  sendJson(c, failed ? 503 : (done ? 200 : 202), d);
}

void statusInto(JsonDocument& d) {
  const settings::Settings& s = settings::get();
  d["ok"] = true;
  d["name"] = s.name;
  d["host"] = settings::hostName() + ".local";
  d["version"] = FW_VERSION;
  d["wifi"] = net::ip();
  d["ssid"] = s.ssid;
  d["rssi"] = net::rssi();
  d["setup_hotspot"] = net::apActive() ? net::apName() : String("");
  d["printer_connected"] = printer::connected();
  d["printer"] = printer::printerName();
  {
    printer::Info in = printer::info();
    if (in.batteryPercent >= 0) d["printer_battery_percent"] = in.batteryPercent;
    else d["printer_battery_percent"] = nullptr;
    d["printer_battery_low"] = in.batteryPercent >= 0 && in.batteryPercent <= BATTERY_LOW_PERCENT;
  }
  d["last_error"] = printer::lastError();
  d["last_error_code"] = printer::lastErrorCode();
  d["queued"] = printer::queued();
  d["offset_px"] = s.offsetPx;
  d["offset_mm"] = mm(s.offsetPx);
  const papers::Paper& pp = curPaper();
  d["offset_min_px"] = -papers::offsetLimit(pp);
  d["offset_max_px"] = papers::offsetLimit(pp);
  d["density"] = s.density;
  d["labels_per_row"] = pp.perRow;
  d["label_mm"] = papers::sizeText(pp).c_str();
  d["max_labels_per_job"] = label::maxRows(pp) * pp.perRow;
  paperInto(d["paper"].to<JsonObject>(), pp);
  d["uptime_s"] = millis() / 1000;
  d["free_heap"] = ESP.getFreeHeap();
}

// What the printer last told us, plus plain-language warnings an agent or ERP can pass on.
void printerInto(JsonDocument& d, bool fresh) {
  printer::Info in = printer::info();
  d["ok"] = true;
  d["connected"] = printer::connected();
  d["busy"] = printer::busy();
  d["fresh"] = fresh;
  if (in.checkedAt) d["checked_s_ago"] = (millis() - in.checkedAt) / 1000;
  else d["checked_s_ago"] = nullptr;
  auto str = [&](const char* k, const String& v) { if (v.length()) d[k] = v; else d[k] = nullptr; };
  auto num = [&](const char* k, int v) { if (v >= 0) d[k] = v; else d[k] = nullptr; };
  auto flag = [&](const char* k, int v) { if (v >= 0) d[k] = v == 1; else d[k] = nullptr; };
  str("name", in.name);
  str("model", in.model);
  num("model_id", in.modelId);
  str("serial", in.serial);
  str("firmware", in.firmware);
  str("hardware", in.hardware);
  num("battery_percent", in.batteryPercent);
  if (in.batteryPercent >= 0) d["battery_low"] = in.batteryPercent <= BATTERY_LOW_PERCENT;
  else d["battery_low"] = nullptr;
  flag("lid_closed", in.lidClosed);
  flag("paper_loaded", in.paperLoaded);
  num("auto_shutdown_setting", in.autoShutdown);
  JsonObject roll = d["roll"].to<JsonObject>();
  roll["tag_read"] = in.rollTag;
  if (in.rollTag) {
    roll["barcode"] = in.rollBarcode;
    roll["serial"] = in.rollSerial;
    roll["total"] = in.rollTotal;
    roll["used"] = in.rollUsed;
    roll["remaining"] = in.rollTotal >= in.rollUsed ? in.rollTotal - in.rollUsed : 0;
    roll["type"] = in.rollType;
    const papers::Paper* det = papers::byBarcode(in.rollBarcode.c_str());
    if (det) { roll["paper"] = det->id; roll["paper_name"] = det->name; roll["paper_name_zh"] = det->nameZh; }
    else { roll["paper"] = nullptr; }
  }
  const papers::Paper& sel = curPaper();
  d["paper"] = sel.id;
  JsonArray w = d["warnings"].to<JsonArray>();
  if (in.batteryPercent >= 0 && in.batteryPercent <= BATTERY_LOW_PERCENT)
    w.add("battery low (" + String(in.batteryPercent) + "%): charge the printer");
  if (in.lidClosed == 0) w.add("printer lid is open");
  if (in.rollTag) {
    const papers::Paper* det = papers::byBarcode(in.rollBarcode.c_str());
    if (det && det != &sel)
      w.add(String("the loaded roll is ") + det->name + ", but the selected paper is " + sel.name +
            ": change it in Settings > Paper");
    else if (!det)
      w.add("unknown roll (RFID barcode " + in.rollBarcode + "): check the selected paper matches it");
  }
  if (in.paperLoaded == 0) w.add("no label roll in the printer");
  if (!in.checkedAt) w.add("no status yet: print something or ask with ?connect=true");
  else if (!fresh && !printer::connected()) w.add("printer is asleep or off: these values are from the last time it was connected");
  d["last_error"] = printer::lastError();
  d["last_error_code"] = printer::lastErrorCode();
}

// ---------- routes ----------
void handleOta(WiFiClient& c, Request& r) {
  if (r.contentLength == 0) { sendError(c, 400, "send the firmware .bin as the request body"); return; }
  if (!Update.begin(r.contentLength, U_FLASH)) { sendError(c, 500, String("update: ") + Update.errorString()); return; }
  uint8_t buf[1024];
  size_t got = 0;
  uint32_t last = millis();
  while (got < r.contentLength && millis() - last < 15000) {
    int n = c.available();
    if (n <= 0) {
      if (!c.connected()) break;
      delay(1);
      continue;
    }
    n = c.read(buf, min((size_t)n, min(sizeof(buf), r.contentLength - got)));
    if (n <= 0) continue;
    if (Update.write(buf, n) != (size_t)n) break;
    got += n;
    last = millis();
  }
  if (got != r.contentLength || !Update.end(true)) {
    Update.abort();
    sendError(c, 500, String("update failed: ") + Update.errorString());
    return;
  }
  JsonDocument d;
  d["ok"] = true;
  d["bytes"] = got;
  d["message"] = "firmware updated, restarting";
  sendJson(c, 200, d);
  net::restartSoon(1000);
}

void handle(WiFiClient& c, Request& r) {
  if (r.method == "OPTIONS") {
    sendHead(c, 204, "text/plain", 0,
             "Access-Control-Allow-Methods: GET, POST, PUT, OPTIONS\r\n"
             "Access-Control-Allow-Headers: Content-Type, X-Token, Authorization\r\n");
    return;
  }

  // ----- open routes -----
  if (r.method == "GET" && (r.path == "/" || r.path == "/index.html")) {
    sendBytes(c, 200, "text/html; charset=utf-8", (const uint8_t*)WEB_UI_HTML, strlen(WEB_UI_HTML));
    return;
  }
  if (r.method == "GET" && r.path == "/openapi.json") {
    sendBytes(c, 200, "application/json; charset=utf-8", (const uint8_t*)OPENAPI_JSON, strlen(OPENAPI_JSON));
    return;
  }
  if (r.method == "GET" && r.path == "/api/info") {
    JsonDocument d;
    d["service"] = "niimbot-label-bridge";
    d["name"] = settings::get().name;
    d["version"] = FW_VERSION;
    d["configured"] = net::configured();
    d["setup_hotspot"] = net::apActive();
    d["wifi"] = net::ip();
    d["labels_per_row"] = settings::paper().perRow;
    d["paper"] = settings::paper().id;
    d["docs"] = "/openapi.json";
    sendJson(c, 200, d);
    return;
  }
  if (r.method == "GET" && r.path == "/favicon.ico") {
    sendHead(c, 204, "text/plain", 0);
    return;
  }

  // Captive portal: phones probe odd URLs when they join the hotspot; send them to the setup page.
  if (net::apActive() && r.method == "GET" && !r.path.startsWith("/api/") && r.path != "/status") {
    redirect(c, "http://" + WiFi.softAPIP().toString() + "/");
    return;
  }

  const bool legacy = r.path == "/status" || r.path == "/connect" || r.path == "/print";
  if (!authorized(r)) {
    sendError(c, legacy ? 403 : 401, "missing or wrong token (X-Token header or ?token=)");
    return;
  }

  // ----- status and jobs -----
  if (r.method == "GET" && (r.path == "/api/status" || r.path == "/status")) {
    JsonDocument d;
    statusInto(d);
    sendJson(c, 200, d);
    return;
  }
  if (r.method == "GET" && r.path == "/api/papers") {
    // The catalogue, the selected roll and the one the printer last reported (by RFID barcode).
    JsonDocument d;
    d["ok"] = true;
    d["selected"] = curPaper().id;
    printer::Info in = printer::info();
    const papers::Paper* det = in.rollTag ? papers::byBarcode(in.rollBarcode.c_str()) : nullptr;
    if (det) d["detected"] = det->id; else d["detected"] = nullptr;
    if (in.rollTag) d["detected_barcode"] = in.rollBarcode; else d["detected_barcode"] = nullptr;
    JsonArray a = d["papers"].to<JsonArray>();
    for (int i = 0; i < papers::count(); i++) paperInto(a.add<JsonObject>(), papers::at(i));
    sendJson(c, 200, d);
    return;
  }
  if (r.method == "GET" && r.path == "/api/printer") {
    // Reads live values when the printer is already connected and idle. It only scans and
    // connects when asked (?connect=true), so a status poll never wakes or holds the printer.
    String cp = queryParam(r.query, "connect");
    const bool wantConnect = cp == "1" || cp == "true" || cp == "yes";
    bool fresh = false, failed = false;
    if (!printer::busy() && (printer::connected() || wantConnect)) {
      auto job = std::make_shared<printer::Job>();
      job->kind = "status";
      if (printer::submit(job) != 0) {
        printer::waitFor(job, wantConnect ? 20000 : 8000);
        fresh = job->state == printer::JobState::Done;
        failed = job->state == printer::JobState::Failed;
      }
    }
    JsonDocument d;
    printerInto(d, fresh);
    if (failed && wantConnect) {  // asked to connect and could not: say so with an error status
      d["ok"] = false;
      d["error"] = printer::lastError();
      d["error_code"] = printer::lastErrorCode();
    }
    sendJson(c, failed && wantConnect ? 503 : 200, d);
    return;
  }
  if (r.method == "GET" && r.path.startsWith("/api/jobs/")) {
    printer::JobPtr j = printer::find(r.path.substring(10).toInt());
    if (!j) { sendError(c, 404, "no such job (only the last 20 are kept)"); return; }
    JsonDocument d;
    d["ok"] = j->state != printer::JobState::Failed;
    putJob(d.as<JsonVariant>(), j);
    sendJson(c, 200, d);
    return;
  }

  // ----- printing -----
  if (r.method == "POST" && (r.path == "/api/print" || r.path == "/api/preview")) {
    JsonDocument body;
    if (!parseJsonBody(c, r, body)) return;
    std::vector<std::string> labels;
    if (!readLabels(c, body, labels)) return;
    int offset = currentOffset();
    bool given;
    if (!readOffset(c, body, offset, given)) return;

    const papers::Paper& paper = curPaper();
    std::vector<uint8_t> bits;
    std::vector<label::Fit> fits;
    std::string err;
    if (!label::renderLabels(paper, labels, offset, bits, fits, err)) {
      sendError(c, 400, err.c_str());
      return;
    }
    const int rows = labels.size() / paper.perRow;

    if (r.path == "/api/preview") {
      const bool guides = body["guides"].isNull() ? true : body["guides"].as<bool>();
      std::vector<uint8_t> img = png::encodePreview(paper, bits, rows * paper.labelH, guides, offset);
      sendBytes(c, 200, "image/png", img.data(), img.size());
      return;
    }

    int density = body["density"].isNull() ? settings::get().density : body["density"].as<int>();
    if (density < 1 || density > 5) { sendError(c, 400, "density must be 1-5"); return; }
    auto job = std::make_shared<printer::Job>();
    job->kind = "labels";
    job->bits.swap(bits);
    job->pages = rows;
    job->rowsPerPage = paper.labelH;
    job->labelType = paper.labelType;
    job->density = density;
    job->offsetPx = offset;
    job->labels = labels.size();
    JsonDocument extra;
    extra["paper"] = paper.id;
    JsonArray fa = extra["fits"].to<JsonArray>();
    for (auto& f : fits) {
      JsonObject o = fa.add<JsonObject>();
      o["px"] = f.px;
      JsonArray ls = o["lines"].to<JsonArray>();
      for (auto& l : f.lines) ls.add(l.c_str());
    }
    const bool wait = body["wait"].isNull() ? true : body["wait"].as<bool>();
    runJob(c, job, wait, &extra);
    return;
  }

  if (r.method == "POST" && r.path == "/api/test-row") {
    JsonDocument body;
    if (!parseJsonBody(c, r, body)) return;
    int offset = currentOffset();
    bool given;
    if (!readOffset(c, body, offset, given)) return;
    auto job = std::make_shared<printer::Job>();
    job->kind = "test";
    const papers::Paper& paper = curPaper();
    label::renderTestRow(paper, offset, job->bits);
    job->pages = 1;
    job->rowsPerPage = paper.labelH;
    job->labelType = paper.labelType;
    job->density = settings::get().density;
    job->offsetPx = offset;
    job->labels = paper.perRow;
    const bool wait = body["wait"].isNull() ? true : body["wait"].as<bool>();
    runJob(c, job, wait);
    return;
  }

  if (r.method == "POST" && (r.path == "/api/connect" || r.path == "/connect")) {
    auto job = std::make_shared<printer::Job>();
    job->kind = "connect";
    runJob(c, job, true);
    return;
  }

  // ----- offset -----
  if (r.path == "/api/offset" && (r.method == "GET" || r.method == "PUT" || r.method == "POST")) {
    if (r.method != "GET") {
      JsonDocument body;
      if (!parseJsonBody(c, r, body)) return;
      int offset = currentOffset();
      bool given;
      if (!readOffset(c, body, offset, given)) return;
      if (!given && !body["nudge_px"].isNull()) {
        offset += body["nudge_px"].as<int>();
        const int lim = papers::offsetLimit(curPaper());
        if (offset < -lim || offset > lim) {
          sendError(c, 400, String("offset would leave the range ") + -lim + ".." + lim + " px");
          return;
        }
        given = true;
      }
      if (!given) { sendError(c, 400, "send offset_px, offset_mm or nudge_px"); return; }
      xSemaphoreTake(gSettingsMutex, portMAX_DELAY);
      settings::get().offsetPx = offset;
      settings::save();
      xSemaphoreGive(gSettingsMutex);
    }
    JsonDocument d;
    d["ok"] = true;
    d["offset_px"] = currentOffset();
    d["offset_mm"] = mm(currentOffset());
    d["min_px"] = -papers::offsetLimit(curPaper());
    d["max_px"] = papers::offsetLimit(curPaper());
    d["px_per_mm"] = label::PX_PER_MM;
    sendJson(c, 200, d);
    return;
  }

  // ----- settings -----
  if (r.path == "/api/settings" && r.method == "GET") {
    JsonDocument d;
    statusInto(d);
    d["token"] = settings::get().token;
    sendJson(c, 200, d);
    return;
  }
  if (r.path == "/api/settings" && (r.method == "POST" || r.method == "PUT")) {
    JsonDocument body;
    if (!parseJsonBody(c, r, body)) return;
    xSemaphoreTake(gSettingsMutex, portMAX_DELAY);
    settings::Settings& s = settings::get();
    const settings::Settings backup = s;
    String err;
    bool rename = false;
    if (body["name"].is<const char*>()) {
      String n = body["name"].as<const char*>();
      n.trim();
      if (n.length() == 0 || n.length() > 40) err = "name must be 1-40 characters";
      else { rename = n != s.name; s.name = n; }
    }
    if (!body["density"].isNull()) {
      int dn = body["density"].as<int>();
      if (dn < 1 || dn > 5) err = "density must be 1-5";
      else s.density = dn;
    }
    if (body["token"].is<const char*>()) {
      String t = body["token"].as<const char*>();
      t.trim();
      if (t.length() < 8 || t.length() > 64) err = "token must be 8-64 characters";
      else s.token = t;
    }
    if (body["new_token"].as<bool>()) s.token = settings::newToken();
    if (!body["paper"].isNull()) {
      const char* pid = body["paper"].as<const char*>();
      if (pid == nullptr || papers::find(pid) == nullptr) err = "unknown paper: see GET /api/papers for the ids";
      else s.paper = pid;
    }
    if (body["ssid"].is<const char*>()) {
      String ssid = body["ssid"].as<const char*>();
      if (ssid.length() == 0 || ssid.length() > 32) err = "ssid must be 1-32 characters";
      else {
        s.ssid = ssid;
        s.password = body["password"].is<const char*>() ? body["password"].as<const char*>() : "";
      }
    }
    if (err.length()) {
      s = backup;  // drop the half-applied changes
      xSemaphoreGive(gSettingsMutex);
      sendError(c, 400, err);
      return;
    }
    settings::save();
    xSemaphoreGive(gSettingsMutex);
    JsonDocument d;
    statusInto(d);
    d["token"] = s.token;
    const bool restart = body["ssid"].is<const char*>() || rename;
    d["restarting"] = restart;
    sendJson(c, 200, d);
    if (restart) net::restartSoon(1500);
    return;
  }
  if (r.path == "/api/wifi/scan" && r.method == "GET") {
    int n = WiFi.scanNetworks();
    JsonDocument d;
    d["ok"] = true;
    JsonArray a = d["networks"].to<JsonArray>();
    for (int i = 0; i < n; i++) {
      bool dup = false;
      for (JsonVariant v : a) if (v["ssid"] == WiFi.SSID(i)) dup = true;
      if (dup || WiFi.SSID(i).length() == 0) continue;
      JsonObject o = a.add<JsonObject>();
      o["ssid"] = WiFi.SSID(i);
      o["rssi"] = WiFi.RSSI(i);
      o["open"] = WiFi.encryptionType(i) == WIFI_AUTH_OPEN;
    }
    WiFi.scanDelete();
    sendJson(c, 200, d);
    return;
  }
  if (r.path == "/api/reboot" && r.method == "POST") {
    JsonDocument d;
    d["ok"] = true;
    sendJson(c, 200, d);
    net::restartSoon(800);
    return;
  }

  // ----- raw bitmap (tools/print_label.py image and text modes) -----
  if (r.method == "POST" && r.path == "/print") {
    if (r.body.size() == 0 || r.body.size() % niim::BYTES_PER_ROW != 0) {
      sendError(c, 400, "body must be rows x 48 bytes");
      return;
    }
    uint32_t rows = r.body.size() / niim::BYTES_PER_ROW;
    if (rows > niim::MAX_ROWS) { sendError(c, 400, "too many rows"); return; }
    String rowsParam = queryParam(r.query, "rows");
    if (rowsParam.length() && rowsParam.toInt() != (int)rows) { sendError(c, 400, "rows does not match body length"); return; }
    int density = queryParam(r.query, "density").length() ? queryParam(r.query, "density").toInt() : settings::get().density;
    int lt = queryParam(r.query, "label").length() ? queryParam(r.query, "label").toInt() : 1;
    if (density < 1 || density > 5 || lt < 1 || lt > 6) { sendError(c, 400, "density 1-5, label 1-6"); return; }
    auto job = std::make_shared<printer::Job>();
    job->kind = "bitmap";
    job->bits.swap(r.body);
    job->pages = 1;
    job->rowsPerPage = rows;
    job->density = density;
    job->labelType = lt;
    runJob(c, job, true);
    return;
  }

  sendError(c, 404, "no such route; see /openapi.json");
}

void connectionTask(void* arg) {
  WiFiClient* c = static_cast<WiFiClient*>(arg);
  String head;
  Request r;
  if (readHead(*c, head) && parseHead(head, r)) {
    if (r.method == "POST" && r.path == "/api/ota") {
      if (!authorized(r)) sendError(*c, 401, "missing or wrong token");
      else handleOta(*c, r);
    } else if (r.contentLength > MAX_BODY) {
      sendError(*c, 413, "body too large");
    } else if (readBody(*c, r)) {
      handle(*c, r);
    } else {
      sendError(*c, 400, "incomplete request body");
    }
  }
  c->flush();
  delay(5);
  c->stop();
  delete c;
  xSemaphoreGive(gSlots);
  vTaskDelete(nullptr);
}

}  // namespace

void begin() {
  gSlots = xSemaphoreCreateCounting(MAX_CONNECTIONS, MAX_CONNECTIONS);
  gSettingsMutex = xSemaphoreCreateMutex();
  http.begin();
}

void loop() {
  WiFiClient c = http.accept();
  if (!c) return;
  if (xSemaphoreTake(gSlots, 0) != pdTRUE) {
    sendError(c, 503, "busy, try again");
    c.stop();
    return;
  }
  WiFiClient* owned = new WiFiClient(c);
  if (xTaskCreatePinnedToCore(connectionTask, "http", 12288, owned, 1, nullptr, 0) != pdPASS) {
    sendError(*owned, 503, "busy, try again");
    owned->stop();
    delete owned;
    xSemaphoreGive(gSlots);
  }
}

}  // namespace server
