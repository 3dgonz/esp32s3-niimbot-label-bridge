#include "png.h"

#include <string.h>

#include "layout.h"

namespace png {
namespace {

uint32_t crcTable[256];
bool crcReady = false;

uint32_t crc32(const uint8_t* data, size_t len, uint32_t crc = 0xFFFFFFFFu) {
  if (!crcReady) {
    for (uint32_t n = 0; n < 256; n++) {
      uint32_t c = n;
      for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      crcTable[n] = c;
    }
    crcReady = true;
  }
  for (size_t i = 0; i < len; i++) crc = crcTable[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
  return crc;
}

void put32(std::vector<uint8_t>& v, uint32_t x) {
  v.push_back(x >> 24); v.push_back(x >> 16); v.push_back(x >> 8); v.push_back(x);
}

void chunk(std::vector<uint8_t>& out, const char* type, const std::vector<uint8_t>& data) {
  put32(out, data.size());
  size_t start = out.size();
  out.insert(out.end(), type, type + 4);
  out.insert(out.end(), data.begin(), data.end());
  put32(out, crc32(&out[start], out.size() - start) ^ 0xFFFFFFFFu);
}

}  // namespace

std::vector<uint8_t> encodePreview(const papers::Paper& p, const std::vector<uint8_t>& bits, int rows, bool guides,
                                   int offsetPx) {
  using namespace label;
  const int w = HEAD_PX;
  const int stride = w / 4;  // 2 bits per pixel
  // Palette: 0 white, 1 black, 2 label outline, 3 head outside the paper.
  enum { WHITE = 0, BLACK = 1, GUIDE = 2, OFFPAPER = 3 };
  const int paperW = p.rollW;
  const int off = clampOffset(p, offsetPx);
  const int LABEL_H = p.labelH, LABEL_W = p.labelW, pitch = p.labelW + p.gap;
  const int groupW = p.perRow * p.labelW + (p.perRow - 1) * p.gap;
  const int GROUP_LEFT = papers::groupLeft(p);
  const int paperLeft = (HEAD_PX - paperW) / 2 + off;

  std::vector<uint8_t> raw;
  raw.reserve(static_cast<size_t>(rows) * (stride + 1));
  for (int y = 0; y < rows; y++) {
    raw.push_back(0);  // filter: none
    const uint8_t* row = &bits[static_cast<size_t>(y) * BYTES_PER_ROW];
    const int ly = y % LABEL_H;
    for (int xb = 0; xb < stride; xb++) {
      uint8_t packed = 0;
      for (int k = 0; k < 4; k++) {
        const int x = xb * 4 + k;
        int v = WHITE;
        if (guides) {
          if (x < paperLeft || x >= paperLeft + paperW) v = OFFPAPER;
          const int rel = x - (GROUP_LEFT + off);
          const int inCell = rel % pitch;
          const bool inGroup = rel >= 0 && rel < groupW && inCell < LABEL_W;
          const bool edgeX = inGroup && (inCell == 0 || inCell == LABEL_W - 1);
          const bool edgeY = inGroup && (ly == 0 || ly == LABEL_H - 1);
          if ((edgeX && (ly / 3) % 2 == 0) || (edgeY && (rel / 3) % 2 == 0)) v = GUIDE;
        }
        if (row[x / 8] & (0x80 >> (x % 8))) v = BLACK;
        packed |= v << (6 - 2 * k);
      }
      raw.push_back(packed);
    }
  }

  std::vector<uint8_t> out = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
  std::vector<uint8_t> ihdr;
  put32(ihdr, w);
  put32(ihdr, rows);
  ihdr.push_back(2);  // bit depth
  ihdr.push_back(3);  // colour type: palette
  ihdr.push_back(0); ihdr.push_back(0); ihdr.push_back(0);
  chunk(out, "IHDR", ihdr);
  const std::vector<uint8_t> plte = {255, 255, 255, 0, 0, 0, 120, 160, 220, 225, 225, 225};
  chunk(out, "PLTE", plte);

  // zlib stream with stored (uncompressed) deflate blocks.
  std::vector<uint8_t> z = {0x78, 0x01};
  size_t pos = 0;
  uint32_t a = 1, b = 0;
  for (uint8_t c : raw) { a = (a + c) % 65521; b = (b + a) % 65521; }
  do {
    const size_t n = raw.size() - pos > 65535 ? 65535 : raw.size() - pos;
    const bool last = pos + n == raw.size();
    z.push_back(last ? 1 : 0);
    z.push_back(n & 0xFF); z.push_back(n >> 8);
    z.push_back(~n & 0xFF); z.push_back((~n >> 8) & 0xFF);
    z.insert(z.end(), raw.begin() + pos, raw.begin() + pos + n);
    pos += n;
  } while (pos < raw.size());
  put32(z, (b << 16) | a);
  chunk(out, "IDAT", z);
  chunk(out, "IEND", {});
  return out;
}

}  // namespace png
