// Label layout for the 43 mm roll: every printed row holds exactly four 10 x 20 mm labels.
// Hardware-independent, so it builds and runs on a computer too (tests/host).
//
// Each label's text is laid out upright in a 160 x 80 px box (20 x 10 mm), then turned 90 degrees
// counter-clockwise so it reads along the 20 mm length. Long text gets smaller and wraps onto
// more lines; text that still does not fit is refused, never cut off.

#pragma once

#include <stdint.h>
#include <string>
#include <vector>

namespace label {

constexpr int HEAD_PX = 384;                 // B1 printhead, 203 dpi = 8 px per mm
constexpr int BYTES_PER_ROW = HEAD_PX / 8;
constexpr int PX_PER_MM = 8;
constexpr int PER_ROW = 4;                   // labels in one printed row
constexpr int LABEL_W = 10 * PX_PER_MM;      // 80 px across the head
constexpr int LABEL_H = 20 * PX_PER_MM;      // 160 px along the paper feed
constexpr int GROUP_LEFT = (HEAD_PX - PER_ROW * LABEL_W) / 2;  // 32 px each side
constexpr int OFFSET_MIN = -GROUP_LEFT;      // the row can move this far before it leaves the head
constexpr int OFFSET_MAX = GROUP_LEFT;
constexpr int DEFAULT_OFFSET = 20;           // +20 px (2.5 mm), found with test prints in Dec 2026
constexpr int MARGIN = 8;                    // px kept clear inside each label
constexpr int MAX_FONT_PX = 31;              // short prices print at this size (same as the Dec 2026 tests)
constexpr int MIN_FONT_PX = 12;              // smallest text that still reads (1.5 mm)
constexpr int MAX_ROWS_PER_JOB = 25;         // 100 labels

struct Fit {
  int px = 0;                       // font size chosen
  std::vector<std::string> lines;   // text as printed, one entry per line
};

// Lays out one label's text. Returns false with `err` set if the text is empty, uses a character
// the font lacks, or does not fit even at MIN_FONT_PX.
bool fitLabel(const std::string& text, Fit& fit, std::string& err);

// Renders labels.size() / 4 rows (labels.size() must be a positive multiple of 4).
// `bits` receives rows * LABEL_H lines of BYTES_PER_ROW bytes, MSB = leftmost, 1 = black.
// On failure `err` names the label (1-based) and the reason, and nothing is rendered.
bool renderLabels(const std::vector<std::string>& labels, int offsetPx, std::vector<uint8_t>& bits,
                  std::vector<Fit>& fits, std::string& err);

// One row of four calibration labels: a centre line and 1 mm ticks in each label.
void renderTestRow(int offsetPx, std::vector<uint8_t>& bits);

}  // namespace label
