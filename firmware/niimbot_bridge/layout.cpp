#include "layout.h"

#include <algorithm>

#include "font.h"
#include "font_data.h"

namespace label {
namespace {

constexpr int BOX_W = LABEL_H;  // upright box: 160 px wide (along the feed)
constexpr int BOX_H = LABEL_W;  // and 80 px tall (across the head)
constexpr int INNER_W = BOX_W - 2 * MARGIN;
constexpr int INNER_H = BOX_H - 2 * MARGIN;

// Decodes UTF-8. Returns false on malformed input.
bool decodeUtf8(const std::string& s, std::vector<uint32_t>& out) {
  out.clear();
  size_t i = 0;
  while (i < s.size()) {
    uint8_t c = static_cast<uint8_t>(s[i]);
    uint32_t cp;
    int extra;
    if (c < 0x80) { cp = c; extra = 0; }
    else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; extra = 1; }
    else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; extra = 2; }
    else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; extra = 3; }
    else return false;
    for (int k = 1; k <= extra; k++) {
      if (i + k >= s.size()) return false;
      uint8_t cc = static_cast<uint8_t>(s[i + k]);
      if ((cc & 0xC0) != 0x80) return false;
      cp = (cp << 6) | (cc & 0x3F);
    }
    out.push_back(cp);
    i += extra + 1;
  }
  return true;
}

std::string encodeUtf8(const std::vector<uint32_t>& cps) {
  std::string s;
  for (uint32_t cp : cps) {
    if (cp < 0x80) s += static_cast<char>(cp);
    else if (cp < 0x800) { s += static_cast<char>(0xC0 | (cp >> 6)); s += static_cast<char>(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) {
      s += static_cast<char>(0xE0 | (cp >> 12));
      s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
      s += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
      s += static_cast<char>(0xF0 | (cp >> 18));
      s += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
      s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
      s += static_cast<char>(0x80 | (cp & 0x3F));
    }
  }
  return s;
}

int glyphIndex(uint32_t cp) {
  const uint32_t* end = FONT_CODEPOINTS + FONT_GLYPHS;
  const uint32_t* it = std::lower_bound(FONT_CODEPOINTS, end, cp);
  return (it != end && *it == cp) ? static_cast<int>(it - FONT_CODEPOINTS) : -1;
}

const FontSize& sizeFor(int px) { return FONT_SIZES[px - FONT_MIN_PX]; }

// Ink extent of a line laid out from pen x = 0: [left, right).
struct Extent { int left; int right; };

Extent measure(const FontSize& fs, const std::vector<int>& glyphs) {
  int pen16 = 0;
  int left = 1 << 30, right = -(1 << 30);
  for (int g : glyphs) {
    const FontGlyph& gl = fs.glyphs[g];
    if (gl.w > 0) {
      int x = (pen16 + 8) / 16 + gl.xoff;
      left = std::min(left, x);
      right = std::max(right, x + gl.w);
    }
    pen16 += gl.adv16;
  }
  if (left > right) return {0, 0};
  return {left, right};
}

int widthOf(const FontSize& fs, const std::vector<int>& glyphs) {
  Extent e = measure(fs, glyphs);
  return e.right - e.left;
}

// Normalised text: paragraphs (split on new lines), each a list of words (glyph indices).
using Word = std::vector<int>;
using Paragraph = std::vector<Word>;

// Greedy wrap at one size. Returns false if a single word is wider than the label.
bool wrap(const FontSize& fs, const std::vector<Paragraph>& paras, int spaceGlyph, std::vector<std::vector<int>>& lines) {
  lines.clear();
  for (const Paragraph& p : paras) {
    std::vector<int> line;
    for (const Word& w : p) {
      if (widthOf(fs, w) > INNER_W) return false;
      std::vector<int> candidate = line;
      if (!candidate.empty()) candidate.push_back(spaceGlyph);
      candidate.insert(candidate.end(), w.begin(), w.end());
      if (line.empty() || widthOf(fs, candidate) <= INNER_W) {
        line.swap(candidate);
      } else {
        lines.push_back(line);
        line = w;
      }
    }
    lines.push_back(line);
  }
  return true;
}

bool parse(const std::string& text, std::vector<Paragraph>& paras, std::string& err) {
  std::vector<uint32_t> cps;
  if (!decodeUtf8(text, cps)) {
    err = "is not valid UTF-8";
    return false;
  }
  std::vector<uint32_t> missing;
  paras.clear();
  paras.emplace_back();
  Word word;
  auto endWord = [&]() {
    if (!word.empty()) paras.back().push_back(word);
    word.clear();
  };
  for (uint32_t cp : cps) {
    if (cp == '\r') continue;
    if (cp == '\n') {
      endWord();
      paras.emplace_back();
      continue;
    }
    if (cp == ' ' || cp == '\t' || cp == 0xA0) {
      endWord();
      continue;
    }
    int g = glyphIndex(cp);
    if (g < 0) {
      if (std::find(missing.begin(), missing.end(), cp) == missing.end()) missing.push_back(cp);
      continue;
    }
    word.push_back(g);
  }
  endWord();
  if (!missing.empty()) {
    err = "has characters the label font does not have: " + encodeUtf8(missing);
    return false;
  }
  // Drop empty paragraphs at the start and end; keep deliberate blank lines in between.
  while (!paras.empty() && paras.front().empty()) paras.erase(paras.begin());
  while (!paras.empty() && paras.back().empty()) paras.pop_back();
  if (paras.empty()) {
    err = "is empty";
    return false;
  }
  return true;
}

struct Laid {
  int px = 0;
  std::vector<std::vector<int>> lines;
};

bool layout(const std::string& text, Laid& out, std::string& err) {
  std::vector<Paragraph> paras;
  if (!parse(text, paras, err)) return false;
  const int space = glyphIndex(' ');
  for (int px = std::min(MAX_FONT_PX, FONT_MAX_PX); px >= MIN_FONT_PX; px--) {
    const FontSize& fs = sizeFor(px);
    std::vector<std::vector<int>> lines;
    if (!wrap(fs, paras, space, lines)) continue;
    const int lineH = fs.ascent + fs.descent;
    if (static_cast<int>(lines.size()) * lineH > INNER_H) continue;
    out.px = px;
    out.lines.swap(lines);
    return true;
  }
  err = "is too long to fit on a 10 x 20 mm label, even at the smallest text size";
  return false;
}

std::string lineText(const std::vector<int>& line) {
  std::vector<uint32_t> cps;
  for (int g : line) cps.push_back(FONT_CODEPOINTS[g]);
  return encodeUtf8(cps);
}

inline void setPixel(std::vector<uint8_t>& bits, int rowBase, int x, int y) {
  if (x < 0 || x >= HEAD_PX || y < 0) return;
  bits[static_cast<size_t>(rowBase + y) * BYTES_PER_ROW + x / 8] |= 0x80 >> (x % 8);
}

// Draws one laid-out label. (ux, uy) in the upright 160 x 80 box maps to head column
// cellLeft + uy and feed row 159 - ux (90 degrees counter-clockwise: text reads bottom to top).
void drawLabel(const Laid& laid, int cellLeft, int rowBase, std::vector<uint8_t>& bits) {
  const FontSize& fs = sizeFor(laid.px);
  const int lineH = fs.ascent + fs.descent;

  // Vertical: centre the ink of the whole block in the box.
  int inkTop = 1 << 30, inkBottom = -(1 << 30);
  for (size_t i = 0; i < laid.lines.size(); i++) {
    int baseline = static_cast<int>(i) * lineH + fs.ascent;
    for (int g : laid.lines[i]) {
      const FontGlyph& gl = fs.glyphs[g];
      if (gl.h == 0) continue;
      inkTop = std::min(inkTop, baseline + gl.yoff);
      inkBottom = std::max(inkBottom, baseline + gl.yoff + gl.h);
    }
  }
  if (inkTop > inkBottom) return;
  const int dy = (BOX_H - (inkBottom - inkTop)) / 2 - inkTop;

  for (size_t i = 0; i < laid.lines.size(); i++) {
    const std::vector<int>& line = laid.lines[i];
    Extent e = measure(fs, line);
    const int dx = (BOX_W - (e.right - e.left)) / 2 - e.left;
    const int baseline = static_cast<int>(i) * lineH + fs.ascent + dy;
    int pen16 = 0;
    for (int g : line) {
      const FontGlyph& gl = fs.glyphs[g];
      const int gx = dx + (pen16 + 8) / 16 + gl.xoff;
      const int gy = baseline + gl.yoff;
      const int stride = (gl.w + 7) / 8;
      for (int y = 0; y < gl.h; y++) {
        const uint8_t* src = FONT_BITMAP + gl.offset + y * stride;
        for (int x = 0; x < gl.w; x++) {
          if (!(src[x / 8] & (0x80 >> (x % 8)))) continue;
          const int ux = gx + x, uy = gy + y;
          if (ux < 0 || ux >= BOX_W || uy < 0 || uy >= BOX_H) continue;
          setPixel(bits, rowBase, cellLeft + uy, (LABEL_H - 1) - ux);
        }
      }
      pen16 += gl.adv16;
    }
  }
}

int clampOffset(int offsetPx) { return std::max(OFFSET_MIN, std::min(OFFSET_MAX, offsetPx)); }

}  // namespace

bool fitLabel(const std::string& text, Fit& fit, std::string& err) {
  Laid laid;
  if (!layout(text, laid, err)) return false;
  fit.px = laid.px;
  fit.lines.clear();
  for (const auto& l : laid.lines) fit.lines.push_back(lineText(l));
  return true;
}

bool renderLabels(const std::vector<std::string>& labels, int offsetPx, std::vector<uint8_t>& bits,
                  std::vector<Fit>& fits, std::string& err) {
  bits.clear();
  fits.clear();
  if (labels.empty() || labels.size() % PER_ROW != 0) {
    const size_t n = labels.size();
    const size_t need = n == 0 ? PER_ROW : (PER_ROW - n % PER_ROW);
    err = "labels must come in fours (one printed row is 4 labels): got " + std::to_string(n) +
          ", add " + std::to_string(need) + " more";
    return false;
  }
  const size_t rows = labels.size() / PER_ROW;
  if (rows > static_cast<size_t>(MAX_ROWS_PER_JOB)) {
    err = "too many labels in one job: the limit is " + std::to_string(MAX_ROWS_PER_JOB * PER_ROW);
    return false;
  }

  std::vector<Laid> laid(labels.size());
  for (size_t i = 0; i < labels.size(); i++) {
    std::string why;
    if (!layout(labels[i], laid[i], why)) {
      err = "label " + std::to_string(i + 1) + " " + why;
      return false;
    }
  }

  const int off = clampOffset(offsetPx);
  bits.assign(rows * LABEL_H * BYTES_PER_ROW, 0);
  for (size_t i = 0; i < labels.size(); i++) {
    const int rowBase = static_cast<int>(i / PER_ROW) * LABEL_H;
    const int cellLeft = GROUP_LEFT + static_cast<int>(i % PER_ROW) * LABEL_W + off;
    drawLabel(laid[i], cellLeft, rowBase, bits);
    Fit f;
    f.px = laid[i].px;
    for (const auto& l : laid[i].lines) f.lines.push_back(lineText(l));
    fits.push_back(f);
  }
  return true;
}

void renderTestRow(int offsetPx, std::vector<uint8_t>& bits) {
  const int off = clampOffset(offsetPx);
  bits.assign(LABEL_H * BYTES_PER_ROW, 0);
  for (int i = 0; i < PER_ROW; i++) {
    const int left = GROUP_LEFT + i * LABEL_W + off;
    const int cx = left + LABEL_W / 2;
    // Centre line, 4 px wide, along the whole label.
    for (int y = 6; y < LABEL_H - 6; y++)
      for (int x = cx - 2; x < cx + 2; x++) setPixel(bits, 0, x, y);
    // Ticks every 1 mm out to 4 mm each side, at both ends; longer at 2 and 4 mm.
    for (int mm = 1; mm <= 4; mm++) {
      const int len = (mm % 2 == 0) ? 28 : 16;
      for (int side = -1; side <= 1; side += 2) {
        const int tx = cx + side * mm * PX_PER_MM;
        for (int y = 6; y < 6 + len; y++)
          for (int x = tx - 1; x < tx + 1; x++) {
            setPixel(bits, 0, x, y);
            setPixel(bits, 0, x, LABEL_H - 1 - y);
          }
      }
    }
    // A bar across the middle, from -4 mm to +4 mm, so the label edges are easy to compare.
    for (int y = LABEL_H / 2 - 2; y < LABEL_H / 2 + 2; y++)
      for (int x = cx - 4 * PX_PER_MM; x <= cx + 4 * PX_PER_MM; x++) setPixel(bits, 0, x, y);
  }
}

}  // namespace label
