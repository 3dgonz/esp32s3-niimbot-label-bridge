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

void setError(const String& msg) {
  xSemaphoreTake(gStateMutex, portMAX_DELAY);
  gLastError = msg;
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
    setError("no notify+write characteristic on printer");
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
    setError("printer refused the connect handshake");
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

// Prints `job.pages` pages in one print job. Each page is one row of labels; the printer feeds to
// the next label gap after each page (label type 1).
bool printJob(Job& job) {
  if (!connectPrinter()) return false;

  flushRx();
  sendCmd(niim::CMD_SET_DENSITY, {job.density});
  sendCmd(niim::CMD_SET_LABEL_TYPE, {job.labelType});
  sendFrame(niim::printStartFrame(job.pages));

  for (uint16_t p = 0; p < job.pages; p++) {
    const uint8_t* page = job.bits.data() + static_cast<size_t>(p) * job.rowsPerPage * niim::BYTES_PER_ROW;
    sendCmd(niim::CMD_PAGE_START);
    sendFrame(niim::pageSizeFrame(job.rowsPerPage, niim::PRINT_WIDTH_PX, 1));
    if (!sendRows(page, job.rowsPerPage)) {
      setError("printer link dropped while sending page " + String(p + 1));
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
      setError("printer did not accept page " + String(p + 1));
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
    setError(gConnected ? "timed out waiting for the printer to finish" : "printer link dropped while printing");
    return false;
  }
  sendCmd(niim::CMD_PRINT_END);
  return true;
}

void worker(void*) {
  connectPrinter();  // best effort at boot; every job retries
  for (;;) {
    uint32_t id;
    if (xQueueReceive(gQueue, &id, portMAX_DELAY) != pdTRUE) continue;
    JobPtr job = find(id);
    if (!job) continue;
    job->state = JobState::Printing;
    bool ok;
    if (job->kind == "connect") {
      ok = connectPrinter();
    } else {
      ok = printJob(*job);
    }
    if (!ok) job->error = lastError();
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

String lastError() {
  xSemaphoreTake(gStateMutex, portMAX_DELAY);
  String e = gLastError;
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
