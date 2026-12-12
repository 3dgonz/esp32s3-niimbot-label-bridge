// Glyph tables for the built-in label font (generated into font_data.h by tools/make_font.py).
#pragma once

#include <stdint.h>

struct FontGlyph {
  uint32_t offset;  // first byte of this glyph's bitmap in FONT_BITMAP
  uint16_t adv16;   // advance width in 1/16 px
  int8_t xoff;      // ink left edge relative to the pen position
  int8_t yoff;      // ink top relative to the baseline (negative = above it)
  uint8_t w;        // ink width in px (each bitmap row is (w + 7) / 8 bytes, MSB = leftmost)
  uint8_t h;        // ink height in px
};

struct FontSize {
  uint8_t px;
  uint8_t ascent;
  uint8_t descent;
  const FontGlyph* glyphs;  // FONT_GLYPHS entries, in FONT_CODEPOINTS order
};
