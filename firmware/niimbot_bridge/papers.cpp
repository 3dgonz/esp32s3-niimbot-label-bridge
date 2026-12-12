#include "papers.h"

#include <stdio.h>

namespace papers {
namespace {

constexpr int HEAD_PX = 384;  // B1 printhead, 203 dpi

// The catalogue. The first entry is the default for a new bridge.
const Paper PAPERS[] = {
    {
        "t4x20-300-white",
        "NIIMBOT T4*20-300 white (4 x 10 x 20 mm)",
        "精臣 T4*20-300 白色（每排 4 张 10×20 mm）",
        "03252119",
        4,    // labels per row
        80,   // 10 mm across
        160,  // 20 mm along the feed
        0,    // gap between labels in a row
        344,  // 43 mm roll
        1,    // with gaps
        360,  // RFID tag total on a new roll
        "Roll marked T4*20-300, template 300 01. The RFID tag counts printed rows: total 360, used goes up by 1 "
        "per row. Serial on the tag = the batch number printed on the core (e.g. PC0G328315) + a 6-digit roll "
        "number. Checked on a NIIMBOT B1 (firmware 5.14), Dec 2026.",
    },
};

constexpr int N = sizeof(PAPERS) / sizeof(PAPERS[0]);

}  // namespace

int count() { return N; }
const Paper& at(int i) { return PAPERS[(i >= 0 && i < N) ? i : 0]; }
const Paper& defaultPaper() { return PAPERS[0]; }

const Paper* find(const std::string& id) {
  for (const Paper& p : PAPERS) if (id == p.id) return &p;
  return nullptr;
}

const Paper* byBarcode(const std::string& barcode) {
  if (barcode.empty()) return nullptr;
  for (const Paper& p : PAPERS) if (p.barcode[0] && barcode == p.barcode) return &p;
  return nullptr;
}

int groupLeft(const Paper& p) {
  const int width = p.perRow * p.labelW + (p.perRow - 1) * p.gap;
  return (HEAD_PX - width) / 2;
}

int offsetLimit(const Paper& p) {
  const int left = groupLeft(p);
  return left < 64 ? left : 64;
}

std::string sizeText(const Paper& p) {
  auto mm = [](int px) {
    char b[16];
    if (px % 8 == 0) snprintf(b, sizeof b, "%d", px / 8);
    else snprintf(b, sizeof b, "%.1f", px / 8.0);
    return std::string(b);
  };
  return mm(p.labelW) + " x " + mm(p.labelH) + " mm";
}

}  // namespace papers
