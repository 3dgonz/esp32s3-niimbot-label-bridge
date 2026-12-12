// Label rolls the bridge knows how to lay out. Pick one in the web page (Settings > Paper) or with
// POST /api/settings {"paper": "<id>"}; the printer's RFID tag tells us which roll is loaded.
// Hardware-independent, so it builds on a computer too (tests/host).
//
// To add a roll: copy an entry in papers.cpp, measure the labels (8 px = 1 mm on the B1), and read
// its RFID barcode with GET /api/printer?connect=true (roll.barcode). See docs/papers.md.
#pragma once

#include <stdint.h>
#include <string>

namespace papers {

struct Paper {
  const char* id;         // stable key saved on the device and used in the API, e.g. "t4x20-300-white"
  const char* name;       // English name as printed on the roll's box
  const char* nameZh;     // Chinese name as printed on the roll
  const char* barcode;    // RFID tag barcode (roll.barcode); "" if not known yet
  uint8_t perRow;         // labels side by side in one printed row
  uint16_t labelW;        // px across the printhead (8 px = 1 mm)
  uint16_t labelH;        // px along the paper feed: one printed row is this many lines
  uint16_t gap;           // px between labels in a row
  uint16_t rollW;         // px, width of the backing paper (for the preview)
  uint8_t labelType;      // NIIMBOT label type: 1 = labels with gaps
  uint16_t rollRows;      // rows on a new roll, from the RFID tag (0 = unknown)
  const char* notes;      // what we checked, for people reading the API or docs
};

int count();
const Paper& at(int i);
const Paper& defaultPaper();

// nullptr when unknown.
const Paper* find(const std::string& id);
const Paper* byBarcode(const std::string& barcode);

// Where the first label starts on the 384 px head when the offset is 0 (the row is centred).
int groupLeft(const Paper& p);
// How far the row may move each way before it leaves the printhead.
int offsetLimit(const Paper& p);
// "10 x 20 mm"
std::string sizeText(const Paper& p);

}  // namespace papers
