// NIIMBOT B1 wire protocol: framing and bitmap packets.
// Hardware-independent, so it can be read and tested without an ESP32.
//
// Frame layout (NIIMBOT B1, BLE):
//   55 55 | CMD | LEN | DATA[LEN] | CHECKSUM | AA AA
//   CHECKSUM = CMD ^ LEN ^ DATA[0] ^ ... ^ DATA[LEN-1]
// The connect packet (0xC1) is additionally prefixed with a single 0x03 byte.
//
// Reference: NiimBlueLib (MIT), https://github.com/MultiMote/niimbluelib

#pragma once

#include <stddef.h>
#include <stdint.h>
#include <vector>

namespace niim {

constexpr uint16_t PRINT_WIDTH_PX = 384;   // B1 printhead, 203 dpi
constexpr uint16_t BYTES_PER_ROW = 48;     // 384 px / 8 bits
constexpr uint16_t MAX_ROWS = 1500;

// Request command IDs (client -> printer).
enum Cmd : uint8_t {
  CMD_PRINT_START = 0x01,
  CMD_PAGE_START = 0x03,
  CMD_PRINT_CLEAR = 0x20,
  CMD_SET_DENSITY = 0x21,
  CMD_SET_LABEL_TYPE = 0x23,
  CMD_PAGE_END = 0xE3,
  CMD_PRINT_END = 0xF3,
  CMD_SET_PAGE_SIZE = 0x13,
  CMD_EMPTY_ROW = 0x84,
  CMD_BITMAP_ROW = 0x85,
  CMD_CONNECT = 0xC1,
  CMD_PRINT_STATUS = 0xA3,
  CMD_PRINTER_INFO = 0x40,  // data: info key; reply is 0x40 + key
  CMD_HEARTBEAT = 0xDC,
  CMD_RFID_INFO = 0x1A,
  // Responses (printer -> client).
  RSP_CONNECT = 0xC2,
  RSP_PRINT_STATUS = 0xB3,
  RSP_PAGE_END = 0xE4,
  RSP_HEARTBEAT_ADV1 = 0xDD,
  RSP_RFID_INFO = 0x1B,
};

struct Packet {
  uint8_t cmd;
  std::vector<uint8_t> data;
};

// Builds a complete frame. Set connectPrefix for the 0xC1 connect packet.
std::vector<uint8_t> buildFrame(uint8_t cmd, const uint8_t* data, size_t len, bool connectPrefix = false);

// Removes and returns the first complete, checksum-valid frame in `acc`.
// Garbage bytes before a frame are discarded. Returns false when no full frame is buffered yet.
bool popFrame(std::vector<uint8_t>& acc, Packet& out);

// One bitmap row (BYTES_PER_ROW bytes, MSB = leftmost pixel, 1 = black).
std::vector<uint8_t> bitmapRowFrame(uint16_t rowIndex, const uint8_t* row);

// `repeats` blank rows starting at rowIndex.
std::vector<uint8_t> emptyRowFrame(uint16_t rowIndex, uint8_t repeats);

// Page size packet: rows, columns and copies, big-endian.
std::vector<uint8_t> pageSizeFrame(uint16_t rows, uint16_t cols, uint16_t copies);

// Print job header: total pages (big-endian), then 4 reserved bytes and the page colour (0 = single colour).
std::vector<uint8_t> printStartFrame(uint16_t totalPages);

}  // namespace niim
