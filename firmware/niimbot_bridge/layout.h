// Label layout: text to the printer bitmap for the selected paper (papers.h). Every printed row
// holds exactly paper.perRow labels; nothing is ever left blank.
// Hardware-independent, so it builds and runs on a computer too (tests/host).
//
// Each label's text is laid out upright in a box along the label's long side. On labels that are
// longer along the feed than across (such as 10 x 20 mm), the box is turned 90 degrees
// counter-clockwise so the text reads along the length. Long text gets smaller and wraps onto
// more lines; text that still does not fit is refused, never cut off.

#pragma once

#include <stdint.h>
#include <string>
#include <vector>

#include "papers.h"

namespace label {

constexpr int HEAD_PX = 384;                 // B1 printhead, 203 dpi = 8 px per mm
constexpr int BYTES_PER_ROW = HEAD_PX / 8;
constexpr int PX_PER_MM = 8;
constexpr int DEFAULT_OFFSET = 20;           // +20 px (2.5 mm), found with test prints in Dec 2026
constexpr int MARGIN = 8;                    // px kept clear inside each label
constexpr int MAX_FONT_PX = 31;              // short prices print at this size (same as the Dec 2026 tests)
constexpr int MIN_FONT_PX = 12;              // smallest text that still reads (1.5 mm)
constexpr int MAX_LINES_PER_JOB = 4000;      // bitmap lines in one job (25 rows of 20 mm labels)

// Most printed rows in one job for this paper.
int maxRows(const papers::Paper& p);

struct Fit {
  int px = 0;                       // font size chosen
  std::vector<std::string> lines;   // text as printed, one entry per line
};

// Lays out one label's text. Returns false with `err` set if the text is empty, uses a character
// the font lacks, or does not fit even at MIN_FONT_PX.
bool fitLabel(const papers::Paper& p, const std::string& text, Fit& fit, std::string& err);

// Renders labels.size() / p.perRow rows (labels.size() must be a positive multiple of p.perRow).
// `bits` receives rows * p.labelH lines of BYTES_PER_ROW bytes, MSB = leftmost, 1 = black.
// On failure `err` names the label (1-based) and the reason, and nothing is rendered.
bool renderLabels(const papers::Paper& p, const std::vector<std::string>& labels, int offsetPx,
                  std::vector<uint8_t>& bits, std::vector<Fit>& fits, std::string& err);

// One row of calibration labels: a centre line and 1 mm ticks in each label.
void renderTestRow(const papers::Paper& p, int offsetPx, std::vector<uint8_t>& bits);

// The offset actually used for this paper (the saved one, kept on the printhead).
int clampOffset(const papers::Paper& p, int offsetPx);

}  // namespace label
