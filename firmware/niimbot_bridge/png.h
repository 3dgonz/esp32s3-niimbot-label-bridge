// Minimal PNG writer for label previews (2-bit palette, uncompressed deflate blocks).
// Hardware-independent.
#pragma once

#include <stdint.h>
#include <vector>

namespace png {

// `bits`: rows x 48 bytes, MSB = leftmost, 1 = black (the same buffer the printer gets).
// With guides, the preview shades the head outside the 43 mm paper and outlines each label,
// both moved by offsetPx like the print. The guides are preview only; they are never printed.
std::vector<uint8_t> encodePreview(const std::vector<uint8_t>& bits, int rows, bool guides, int offsetPx);

}  // namespace png
