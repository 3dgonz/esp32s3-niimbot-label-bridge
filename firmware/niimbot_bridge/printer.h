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
  String kind;                  // "labels", "test", "bitmap" or "connect"
  std::vector<uint8_t> bits;    // pages * rowsPerPage lines of 48 bytes
  uint16_t pages = 0;
  uint16_t rowsPerPage = 0;
  uint8_t density = 3;
  uint8_t labelType = 1;
  int offsetPx = 0;             // for reporting; already applied to bits
  uint16_t labels = 0;          // for reporting
  volatile JobState state = JobState::Queued;
  String error;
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

bool connected();
String lastError();
String printerName();
int queued();                   // jobs waiting, not counting the one printing
const char* stateName(JobState s);

}  // namespace printer
