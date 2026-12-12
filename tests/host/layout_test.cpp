// Host test for the label layout and PNG preview. Build and run:
//   c++ -std=c++17 -O1 -I firmware/niimbot_bridge tests/host/layout_test.cpp \
//       firmware/niimbot_bridge/layout.cpp firmware/niimbot_bridge/png.cpp -o /tmp/layout_test && /tmp/layout_test OUTDIR
#include <stdio.h>
#include <string>
#include <vector>

#include "layout.h"
#include "png.h"

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("FAIL %s\n", msg); failures++; } else { printf("ok   %s\n", msg); } } while (0)

static void save(const std::string& path, const std::vector<uint8_t>& data) {
  FILE* f = fopen(path.c_str(), "wb");
  fwrite(data.data(), 1, data.size(), f);
  fclose(f);
}

static bool render(const std::vector<std::string>& labels, std::string& err, std::vector<label::Fit>& fits,
                   std::vector<uint8_t>& bits, int offset = label::DEFAULT_OFFSET) {
  return label::renderLabels(labels, offset, bits, fits, err);
}

int main(int argc, char** argv) {
  std::string dir = argc > 1 ? argv[1] : ".";
  std::vector<uint8_t> bits;
  std::vector<label::Fit> fits;
  std::string err;

  CHECK(render({"$2.00", "$2.00", "$2.00", "$2.00"}, err, fits, bits), "four short prices render");
  CHECK(fits[0].px == label::MAX_FONT_PX && fits[0].lines.size() == 1, "short price uses the largest size on one line");
  CHECK(bits.size() == 160u * 48u, "one row is 160 lines of 48 bytes");
  save(dir + "/prices.png", png::encodePreview(bits, 160, true, label::DEFAULT_OFFSET));

  CHECK(!render({"$2.00", "$2.00", "$2.00"}, err, fits, bits), "three labels are refused");
  printf("     -> %s\n", err.c_str());
  CHECK(!render({}, err, fits, bits), "no labels are refused");
  CHECK(!render({"$2.00", "", "$2.00", "$2.00"}, err, fits, bits), "an empty label is refused");
  printf("     -> %s\n", err.c_str());
  CHECK(!render({"$2.00", "   ", "$2.00", "$2.00"}, err, fits, bits), "a blank label is refused");
  CHECK(!render({"$2.00", "价格", "$2.00", "$2.00"}, err, fits, bits), "characters outside the font are refused");
  printf("     -> %s\n", err.c_str());
  CHECK(!render({"$2.00", "$2.00", "$2.00",
                 "This is a very long product description that will never fit on one small sticker at all, no matter how small the text gets on the label"},
                err, fits, bits), "text that cannot fit is refused");
  printf("     -> %s\n", err.c_str());

  CHECK(render({"$129.99", "PLA Black 1kg $24.90", "Kia ora Tāmaki", "Line one\nLine two"}, err, fits, bits),
        "long text wraps");
  for (auto& f : fits) {
    printf("     %d px:", f.px);
    for (auto& l : f.lines) printf(" [%s]", l.c_str());
    printf("\n");
  }
  CHECK(fits[1].lines.size() >= 2, "a long name wraps onto more lines");
  CHECK(fits[3].lines.size() == 2, "a new line in the text starts a new line");
  save(dir + "/long.png", png::encodePreview(bits, 160, true, label::DEFAULT_OFFSET));

  std::vector<std::string> eight(8, "$3.50");
  CHECK(render(eight, err, fits, bits), "eight labels make two rows");
  CHECK(bits.size() == 2u * 160u * 48u, "two rows of bitmap");

  label::renderTestRow(label::DEFAULT_OFFSET, bits);
  save(dir + "/test-row.png", png::encodePreview(bits, 160, true, label::DEFAULT_OFFSET));
  label::renderTestRow(0, bits);
  save(dir + "/test-row-0.png", png::encodePreview(bits, 160, true, 0));

  printf(failures ? "%d FAILED\n" : "all passed\n", failures);
  return failures ? 1 : 0;
}
