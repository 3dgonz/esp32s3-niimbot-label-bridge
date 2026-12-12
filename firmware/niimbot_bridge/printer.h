// The NIIMBOT B1 over BLE, and the print queue in front of it.
//
// One FreeRTOS task owns the BLE link and prints jobs one after another. HTTP handlers only
// add jobs and read their state, so a long print never blocks the web page or other clients.
#pragma once

#include <Arduino.h>
#include <memory>
#include <vector>

namespace printer {

enum class JobState { Queued, Printing, Done, Failed };

struct Job {
  uint32_t id = 0;
  String kind;                  // "labels", "test", "bitmap", "connect" or "status"
  std::vector<uint8_t> bits;    // pages * rowsPerPage lines of 48 bytes
  uint16_t pages = 0;
  uint16_t rowsPerPage = 0;
  uint8_t density = 3;
  uint8_t labelType = 1;
  int offsetPx = 0;             // for reporting; already applied to bits
  uint16_t labels = 0;          // for reporting
  volatile JobState state = JobState::Queued;
  String error;
  String errorCode;             // see lastErrorCode()
  uint32_t queuedAt = 0;
  uint32_t finishedAt = 0;
  uint16_t pagesDone = 0;
};

using JobPtr = std::shared_ptr<Job>;

void begin();

// Queues a job and returns its id, or 0 if the queue is full.
uint32_t submit(const JobPtr& job);

// Looks up a recent job (the last 20 are kept). Returns nullptr when unknown.
JobPtr find(uint32_t id);

// Blocks the caller (not the printer) until the job finishes or timeoutMs passes.
bool waitFor(const JobPtr& job, uint32_t timeoutMs);

// What the printer last reported about itself. -1 or an empty string means "not reported".
struct Info {
  uint32_t checkedAt = 0;       // millis() of the last successful read, 0 = never
  String name;                  // Bluetooth name, e.g. B1-G000000000
  String model;                 // from the model id, e.g. "B1"
  int modelId = -1;
  String serial;
  String firmware;
  String hardware;
  int batteryPercent = -1;      // the B1 reports 4 steps: 25, 50, 75, 100
  int lidClosed = -1;           // 1 closed, 0 open
  int paperLoaded = -1;         // 1 yes, 0 no
  int autoShutdown = -1;        // printer setting 1-4 (about 15/30/45/60 min)
  bool rollTag = false;         // the roll's RFID tag was read
  String rollBarcode;
  String rollSerial;
  int rollTotal = -1;           // rows on the roll, as the tag says (1 row = 4 labels)
  int rollUsed = -1;
  int rollType = -1;            // NIIMBOT label type (1 = with gaps)
};

// A copy of the last reported info (thread-safe).
Info info();

// True while a job is printing or waiting.
bool busy();

bool connected();
String lastError();
// Why the last job or connect failed, for programs: "printer_offline" (off, out of range or held by
// the phone app), "printer_connect_failed", "printer_disconnected" (lost mid-job),
// "printer_lid_open", "printer_no_paper" or "printer_error". Empty when the last one worked.
String lastErrorCode();
String printerName();
int queued();                   // jobs waiting, not counting the one printing
const char* stateName(JobState s);

}  // namespace printer
