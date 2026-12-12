#include "niim_protocol.h"

namespace niim {

static uint8_t checksumOf(uint8_t cmd, const uint8_t* data, size_t len) {
  uint8_t cs = cmd ^ static_cast<uint8_t>(len);
  for (size_t i = 0; i < len; i++) cs ^= data[i];
  return cs;
}

std::vector<uint8_t> buildFrame(uint8_t cmd, const uint8_t* data, size_t len, bool connectPrefix) {
  std::vector<uint8_t> f;
  f.reserve(len + 9);
  if (connectPrefix) f.push_back(0x03);
  f.push_back(0x55);
  f.push_back(0x55);
  f.push_back(cmd);
  f.push_back(static_cast<uint8_t>(len));
  for (size_t i = 0; i < len; i++) f.push_back(data[i]);
  f.push_back(checksumOf(cmd, data, len));
  f.push_back(0xAA);
  f.push_back(0xAA);
  return f;
}

bool popFrame(std::vector<uint8_t>& acc, Packet& out) {
  while (true) {
    // Resynchronise on the 55 55 header.
    while (acc.size() >= 2 && !(acc[0] == 0x55 && acc[1] == 0x55)) {
      acc.erase(acc.begin());
    }
    if (acc.size() < 4) return false;

    const size_t len = acc[3];
    const size_t total = len + 7;  // header(2) + cmd + len + data + checksum + tail(2)
    if (acc.size() < total) return false;

    const bool tailOk = acc[total - 2] == 0xAA && acc[total - 1] == 0xAA;
    const uint8_t cmd = acc[2];
    const bool sumOk = tailOk && acc[4 + len] == checksumOf(cmd, &acc[4], len);
    if (!sumOk) {
      acc.erase(acc.begin());  // bad frame: drop one byte and look again
      continue;
    }

    out.cmd = cmd;
    out.data.assign(acc.begin() + 4, acc.begin() + 4 + len);
    acc.erase(acc.begin(), acc.begin() + total);
    return true;
  }
}

std::vector<uint8_t> bitmapRowFrame(uint16_t rowIndex, const uint8_t* row) {
  // The printer expects three 1-byte black-pixel counts: one per third of the row.
  // Mirrors Utils.countPixelsForBitmapPacket in NiimBlueLib for a 384 px head.
  uint8_t counts[3] = {0, 0, 0};
  for (uint16_t i = 0; i < BYTES_PER_ROW; i++) {
    uint8_t b = row[i];
    uint8_t bits = 0;
    while (b) {
      bits += b & 1;
      b >>= 1;
    }
    counts[i / (BYTES_PER_ROW / 3)] += bits;
  }

  std::vector<uint8_t> data;
  data.reserve(6 + BYTES_PER_ROW);
  data.push_back(rowIndex >> 8);
  data.push_back(rowIndex & 0xFF);
  data.push_back(counts[0]);
  data.push_back(counts[1]);
  data.push_back(counts[2]);
  data.push_back(1);  // repeats
  for (uint16_t i = 0; i < BYTES_PER_ROW; i++) data.push_back(row[i]);
  return buildFrame(CMD_BITMAP_ROW, data.data(), data.size());
}

std::vector<uint8_t> emptyRowFrame(uint16_t rowIndex, uint8_t repeats) {
  uint8_t data[3] = {static_cast<uint8_t>(rowIndex >> 8), static_cast<uint8_t>(rowIndex & 0xFF), repeats};
  return buildFrame(CMD_EMPTY_ROW, data, 3);
}

std::vector<uint8_t> pageSizeFrame(uint16_t rows, uint16_t cols, uint16_t copies) {
  uint8_t data[6] = {
      static_cast<uint8_t>(rows >> 8), static_cast<uint8_t>(rows & 0xFF),
      static_cast<uint8_t>(cols >> 8), static_cast<uint8_t>(cols & 0xFF),
      static_cast<uint8_t>(copies >> 8), static_cast<uint8_t>(copies & 0xFF),
  };
  return buildFrame(CMD_SET_PAGE_SIZE, data, 6);
}

std::vector<uint8_t> printStartFrame(uint16_t totalPages) {
  uint8_t data[7] = {
      static_cast<uint8_t>(totalPages >> 8), static_cast<uint8_t>(totalPages & 0xFF),
      0, 0, 0, 0,
      0,  // page colour: single colour
  };
  return buildFrame(CMD_PRINT_START, data, 7);
}

}  // namespace niim
