#include "printer.h"

#include <BLEAdvertisedDevice.h>
#include <BLEClient.h>
#include <BLEDevice.h>
#include <BLEScan.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>

#include <deque>

#include "niim_protocol.h"

namespace printer {
namespace {

const char* PRINTER_NAME_PREFIX = "B1";
const char* NIIM_SERVICE_UUID = "e7810a71-73ae-499d-8c15-faa9aef0c3f2";
const uint32_t PACKET_GAP_MS = 10;  // NiimBlueLib default packet interval
const int MAX_QUEUE = 8;
const size_t KEEP_JOBS = 20;

BLEClient* gClient = nullptr;
BLERemoteCharacteristic* gChr = nullptr;
volatile bool gConnected = false;
String gName;
std::vector<uint8_t> gRxAcc;        // touched only from the BLE notify callback
std::deque<niim::Packet> gRxQueue;  // guarded by gRxMutex
SemaphoreHandle_t gRxMutex;
SemaphoreHandle_t gStateMutex;      // guards gJobs, gLastError
std::deque<JobPtr> gJobs;           // recent jobs, newest last
QueueHandle_t gQueue;               // job ids waiting to print
uint32_t gNextId = 1;
String gLastError;
String gLastCode;                   // machine-readable reason for gLastError, see printer.h
volatile bool gBusy = false;
Info gInfo;                         // guarded by gStateMutex

void setError(const String& msg, const char* code = "printer_error") {
  xSemaphoreTake(gStateMutex, portMAX_DELAY);
  gLastError = msg;
  gLastCode = msg.length() ? code : "";
  xSemaphoreGive(gStateMutex);
  if (msg.length()) Serial.println("ERR " + msg);
}

void onNotify(BLERemoteCharacteristic*, uint8_t* data, size_t len, bool) {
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
ClientCb gClientCb;

class ScanCb : public BLEAdvertisedDeviceCallbacks {
 public:
  bool found = false;
  BLEAddress addr = BLEAddress("00:00:00:00:00:00");
  String name;
  void onResult(BLEAdvertisedDevice d) override {
    if (found) return;
    bool byName = d.haveName() && String(d.getName().c_str()).startsWith(PRINTER_NAME_PREFIX);
    bool byService = d.haveServiceUUID() && d.isAdvertisingService(BLEUUID(NIIM_SERVICE_UUID));
    if (byName || byService) {
      found = true;
      addr = d.getAddress();
      name = d.haveName() ? String(d.getName().c_str()) : String("NIIMBOT");
      Serial.printf("found %s (%s) rssi=%d\n", name.c_str(), addr.toString().c_str(), d.getRSSI());
    }
  }
};

void flushRx() {
  xSemaphoreTake(gRxMutex, portMAX_DELAY);
  gRxQueue.clear();
  xSemaphoreGive(gRxMutex);
}

bool waitPacket(uint8_t cmd, niim::Packet& out, uint32_t timeoutMs) {
  uint32_t start = millis();
  while (millis() - start < timeoutMs) {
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
    if (!gConnected) return false;
    delay(5);
  }
  return false;
}

bool sendFrame(const std::vector<uint8_t>& frame) {
  if (!gConnected || gChr == nullptr) return false;
  gChr->writeValue(const_cast<uint8_t*>(frame.data()), frame.size(), false);
  delay(PACKET_GAP_MS);
  return gConnected;
}

bool sendCmd(uint8_t cmd, std::vector<uint8_t> data = {1}) {
  return sendFrame(niim::buildFrame(cmd, data.data(), data.size()));
}

bool connectPrinter() {
  if (gConnected) return true;

  Serial.println("scanning for printer...");
  ScanCb cb;
  BLEScan* scan = BLEDevice::getScan();
  scan->setAdvertisedDeviceCallbacks(&cb, false);
  scan->setActiveScan(true);
  scan->start(8, false);
  scan->clearResults();
  if (!cb.found) {
    setError("Printer not found. Turn the printer on (and close the NIIMBOT phone app), then send the job again.",
             "printer_offline");
    return false;
  }

  if (gClient == nullptr) {
    gClient = BLEDevice::createClient();
    gClient->setClientCallbacks(&gClientCb);
  }
  if (!gClient->connect(cb.addr)) {
    setError("Found the printer but could not connect. Turn it off and on again, then send the job again.",
             "printer_connect_failed");
    return false;
  }
  gClient->setMTU(517);

  BLERemoteCharacteristic* chr = nullptr;
  BLERemoteService* svc = gClient->getService(BLEUUID(NIIM_SERVICE_UUID));
  if (svc != nullptr) {
    for (auto& kv : *svc->getCharacteristics()) {
      if (kv.second->canNotify() && kv.second->canWriteNoResponse()) { chr = kv.second; break; }
    }
  }
  if (chr == nullptr) {
    for (auto& s : *gClient->getServices()) {
      for (auto& kv : *s.second->getCharacteristics()) {
        if (kv.second->canNotify() && kv.second->canWriteNoResponse()) { chr = kv.second; break; }
      }
      if (chr != nullptr) break;
    }
  }
  if (chr == nullptr) {
    gClient->disconnect();
    setError("Connected, but this does not look like a NIIMBOT B1.", "printer_connect_failed");
    return false;
  }

  gRxAcc.clear();
  flushRx();
  chr->registerForNotify(onNotify, true);
  gChr = chr;
  gConnected = true;

  niim::Packet rsp;
  const uint8_t connectArg[1] = {1};
  sendFrame(niim::buildFrame(niim::CMD_CONNECT, connectArg, 1, true));
  if (!waitPacket(niim::RSP_CONNECT, rsp, 3000) || rsp.data.empty() || rsp.data[0] == 0 || rsp.data[0] == 90) {
    gClient->disconnect();
    gConnected = false;
    setError("The printer refused the connection. Close the NIIMBOT phone app, turn the printer off and on, then send the job again.",
             "printer_connect_failed");
    return false;
  }
  gName = cb.name;
  Serial.printf("printer ready: %s (connect result %u)\n", gName.c_str(), rsp.data[0]);
  setError("");
  return true;
}

bool sendRows(const uint8_t* bits, uint16_t rows) {
  uint16_t y = 0;
  auto isBlank = [&](uint16_t r) {
    const uint8_t* row = bits + static_cast<size_t>(r) * niim::BYTES_PER_ROW;
    for (uint16_t i = 0; i < niim::BYTES_PER_ROW; i++) if (row[i]) return false;
    return true;
  };
  while (y < rows) {
    if (isBlank(y)) {
      uint16_t run = 1;
      while (y + run < rows && run < 255 && isBlank(y + run)) run++;
      if (!sendFrame(niim::emptyRowFrame(y, static_cast<uint8_t>(run)))) return false;
      y += run;
    } else {
      if (!sendFrame(niim::bitmapRowFrame(y, bits + static_cast<size_t>(y) * niim::BYTES_PER_ROW))) return false;
      y++;
    }
  }
  return true;
}

// Forgets a link that has stopped answering, so the next connect scans again.
void dropLink() {
  if (gClient != nullptr && gClient->isConnected()) gClient->disconnect();
  gConnected = false;
  gChr = nullptr;
}

// ---------- status ----------
// Asks for one PrinterInfo key (0x40); the reply comes back as 0x40 + key.
bool getInfo(uint8_t key, niim::Packet& out) {
  if (!sendCmd(niim::CMD_PRINTER_INFO, {key})) return false;
  return waitPacket(niim::CMD_PRINTER_INFO + key, out, 1000);
}

String version2(const std::vector<uint8_t>& d) {
  if (d.size() != 2) return String("");
  char b[12];
  snprintf(b, sizeof b, "%u.%02u", d[0], d[1]);
  return String(b);
}

String modelName(int id) {
  switch (id) {
    case 4096: return "B1";
    case 256: return "B21";
    case 1024: return "B3S";
    case 2304: return "D11";
    case 2560: return "D110";
    default: return String("");
  }
}

// Reads battery, lid, paper, roll and identity. Needs a live link. Fields the printer does not
// answer keep their previous value, so one dropped reply does not blank the status.
bool readInfo() {
  if (!gConnected) return false;
  Info in = info();
  bool any = false;
  niim::Packet p;

  // Heartbeat: on the B1 it is 13 bytes, lid / battery / paper at the end.
  if (sendCmd(niim::CMD_HEARTBEAT, {1}) && waitPacket(niim::RSP_HEARTBEAT_ADV1, p, 1000)) {
    const auto& d = p.data;
    int base = d.size() == 13 ? 9 : d.size() == 19 ? 15 : d.size() == 10 ? 8 : -1;
    if (base >= 0) {
      in.lidClosed = d[base] == 0 ? 1 : 0;
      int b = d[base + 1];
      in.batteryPercent = b <= 4 ? b * 25 : b;
      if (d.size() >= (size_t)base + 3) in.paperLoaded = d[base + 2] == 0 ? 1 : 0;
      any = true;
    }
  }
  if (in.batteryPercent < 0 && getInfo(10, p) && p.data.size() == 1) {
    in.batteryPercent = p.data[0] <= 4 ? p.data[0] * 25 : p.data[0];
    any = true;
  }
  if (in.modelId < 0 && getInfo(8, p)) {
    if (p.data.size() == 1) in.modelId = p.data[0] << 8;
    else if (p.data.size() == 2) in.modelId = (p.data[0] << 8) | p.data[1];
    in.model = modelName(in.modelId);
    any = true;
  }
  if (!in.serial.length() && getInfo(11, p)) {
    const auto& d = p.data;
    if (d.size() >= 8) in.serial = String(reinterpret_cast<const char*>(d.data()), d.size());
    else if (d.size() >= 4) {
      char b[9];
      snprintf(b, sizeof b, "%02X%02X%02X%02X", d[0], d[1], d[2], d[3]);
      in.serial = b;
    }
  }
  if (!in.firmware.length() && getInfo(9, p)) in.firmware = version2(p.data);
  if (!in.hardware.length() && getInfo(12, p)) in.hardware = version2(p.data);
  if (getInfo(7, p) && p.data.size() == 1) in.autoShutdown = p.data[0];

  // Label roll RFID tag: uuid[8], barcode, serial (length-prefixed), total u16, used u16, type u8.
  if (sendCmd(niim::CMD_RFID_INFO, {1}) && waitPacket(niim::RSP_RFID_INFO, p, 1500)) {
    const auto& d = p.data;
    in.rollTag = false;
    size_t i = 8;
    auto vstr = [&](String& out) {
      if (i >= d.size()) return false;
      size_t n = d[i++];
      if (i + n > d.size()) return false;
      out = String(reinterpret_cast<const char*>(d.data() + i), n);
      i += n;
      return true;
    };
    if (d.size() > 1 && vstr(in.rollBarcode) && vstr(in.rollSerial) && i + 5 <= d.size()) {
      in.rollTotal = (d[i] << 8) | d[i + 1];
      in.rollUsed = (d[i + 2] << 8) | d[i + 3];
      in.rollType = d[i + 4];
      in.rollTag = true;
    }
    any = true;
  }

  in.name = gName;
  if (any) in.checkedAt = millis();
  xSemaphoreTake(gStateMutex, portMAX_DELAY);
  gInfo = in;
  xSemaphoreGive(gStateMutex);
  return any;
}

// Prints `job.pages` pages in one print job. Each page is one row of labels; the printer feeds to
// the next label gap after each page (label type 1).
bool printJob(Job& job) {
  if (!connectPrinter()) return false;

  // Check the printer is really there and ready. The link can look up for a few seconds after
  // the printer is switched off, so a missing answer means: drop it and look again.
  if (!readInfo()) {
    dropLink();
    if (!connectPrinter()) return false;
    if (!readInfo()) {
      dropLink();
      setError("The printer is not answering. Turn it off and on, then send the job again.", "printer_offline");
      return false;
    }
  }
  {
    Info in = info();
    if (in.lidClosed == 0) {
      setError("The printer lid is open. Close it, then send the job again.", "printer_lid_open");
      return false;
    }
    if (in.paperLoaded == 0) {
      setError("There is no label roll in the printer. Load the roll, then send the job again.", "printer_no_paper");
      return false;
    }
  }

  flushRx();
  sendCmd(niim::CMD_SET_DENSITY, {job.density});
  sendCmd(niim::CMD_SET_LABEL_TYPE, {job.labelType});
  sendFrame(niim::printStartFrame(job.pages));

  for (uint16_t p = 0; p < job.pages; p++) {
    const uint8_t* page = job.bits.data() + static_cast<size_t>(p) * job.rowsPerPage * niim::BYTES_PER_ROW;
    sendCmd(niim::CMD_PAGE_START);
    sendFrame(niim::pageSizeFrame(job.rowsPerPage, niim::PRINT_WIDTH_PX, 1));
    if (!sendRows(page, job.rowsPerPage)) {
      setError("The printer disconnected while printing (turned off or out of range?). Check what printed, then send the job again.",
               "printer_disconnected");
      return false;
    }
    // Page end: the printer answers once it has taken the page. It may answer 0 while still busy
    // with the previous one, so retry until it says yes.
    bool accepted = false;
    for (int attempt = 0; attempt < 60 && !accepted; attempt++) {
      sendCmd(niim::CMD_PAGE_END);
      niim::Packet rsp;
      if (waitPacket(niim::RSP_PAGE_END, rsp, 1000)) {
        accepted = rsp.data.empty() || rsp.data[0] != 0;
      } else if (!gConnected) {
        break;
      } else {
        accepted = true;  // no answer: older firmware, carry on as the single-page code did
      }
      if (!accepted) delay(250);
    }
    if (!accepted) {
      setError("The printer did not accept row " + String(p + 1) + ". Check the label roll and lid, then send the job again.",
               "printer_error");
      return false;
    }
  }

  // Wait until the printer reports the last page done (same logic as NiimBlueLib).
  uint32_t deadline = millis() + 20000 + 8000UL * job.pages;
  bool done = false;
  while (millis() < deadline && !done) {
    sendCmd(niim::CMD_PRINT_STATUS);
    niim::Packet st;
    if (waitPacket(niim::RSP_PRINT_STATUS, st, 1000) && st.data.size() >= 2) {
      uint16_t page = (st.data[0] << 8) | st.data[1];
      job.pagesDone = page;
      if (page >= job.pages) done = true;
    }
    if (!gConnected) break;
    if (!done) delay(300);
  }
  if (!done) {
    if (gConnected)
      setError("The printer did not finish. Check the label roll and lid, then send the job again.", "printer_error");
    else
      setError("The printer disconnected while printing (turned off or out of range?). Check what printed, then send the job again.",
               "printer_disconnected");
    return false;
  }
  sendCmd(niim::CMD_PRINT_END);
  return true;
}

void worker(void*) {
  if (connectPrinter()) readInfo();  // best effort at boot (battery, roll); every job retries
  for (;;) {
    uint32_t id;
    if (xQueueReceive(gQueue, &id, portMAX_DELAY) != pdTRUE) continue;
    JobPtr job = find(id);
    if (!job) continue;
    job->state = JobState::Printing;
    gBusy = true;
    bool ok;
    if (job->kind == "connect" || job->kind == "status") {
      ok = connectPrinter() && readInfo();
      if (!ok && gConnected) setError("The printer did not answer. Turn it off and on, then try again.", "printer_error");
    } else {
      ok = printJob(*job);
      if (ok) { setError(""); readInfo(); }  // the link is up anyway: refresh battery and roll
    }
    gBusy = false;
    if (!ok) { job->error = lastError(); job->errorCode = lastErrorCode(); }
    job->finishedAt = millis();
    job->state = ok ? JobState::Done : JobState::Failed;
    if (job->kind != "connect") job->bits.clear();  // free the bitmap; the record stays
    job->bits.shrink_to_fit();
    Serial.printf("job %u %s %s\n", job->id, job->kind.c_str(), ok ? "done" : job->error.c_str());
  }
}

}  // namespace

void begin() {
  gRxMutex = xSemaphoreCreateMutex();
  gStateMutex = xSemaphoreCreateMutex();
  gQueue = xQueueCreate(MAX_QUEUE, sizeof(uint32_t));
  BLEDevice::init("niimbot-bridge");
  xTaskCreatePinnedToCore(worker, "printer", 8192, nullptr, 2, nullptr, 1);
}

uint32_t submit(const JobPtr& job) {
  xSemaphoreTake(gStateMutex, portMAX_DELAY);
  job->id = gNextId++;
  job->queuedAt = millis();
  job->state = JobState::Queued;
  gJobs.push_back(job);
  while (gJobs.size() > KEEP_JOBS && gJobs.front()->state != JobState::Queued &&
         gJobs.front()->state != JobState::Printing) {
    gJobs.pop_front();
  }
  xSemaphoreGive(gStateMutex);
  if (xQueueSend(gQueue, &job->id, 0) != pdTRUE) {
    job->state = JobState::Failed;
    job->error = "queue full";
    return 0;
  }
  return job->id;
}

JobPtr find(uint32_t id) {
  JobPtr out;
  xSemaphoreTake(gStateMutex, portMAX_DELAY);
  for (auto& j : gJobs) if (j->id == id) { out = j; break; }
  xSemaphoreGive(gStateMutex);
  return out;
}

bool waitFor(const JobPtr& job, uint32_t timeoutMs) {
  uint32_t start = millis();
  while (millis() - start < timeoutMs) {
    if (job->state == JobState::Done || job->state == JobState::Failed) return true;
    delay(50);
  }
  return false;
}

bool connected() { return gConnected; }

bool busy() { return gBusy || queued() > 0; }

Info info() {
  xSemaphoreTake(gStateMutex, portMAX_DELAY);
  Info i = gInfo;
  xSemaphoreGive(gStateMutex);
  return i;
}

String lastError() {
  xSemaphoreTake(gStateMutex, portMAX_DELAY);
  String e = gLastError;
  xSemaphoreGive(gStateMutex);
  return e;
}

String lastErrorCode() {
  xSemaphoreTake(gStateMutex, portMAX_DELAY);
  String e = gLastCode;
  xSemaphoreGive(gStateMutex);
  return e;
}

String printerName() { return gConnected ? gName : String(""); }

int queued() { return static_cast<int>(uxQueueMessagesWaiting(gQueue)); }

const char* stateName(JobState s) {
  switch (s) {
    case JobState::Queued: return "queued";
    case JobState::Printing: return "printing";
    case JobState::Done: return "done";
    case JobState::Failed: return "failed";
  }
  return "unknown";
}

}  // namespace printer
