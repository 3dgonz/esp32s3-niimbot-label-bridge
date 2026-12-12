// Host test for the label layout and PNG preview. Build and run:
//   c++ -std=c++17 -O1 -I firmware/niimbot_bridge tests/host/layout_test.cpp \
//       firmware/niimbot_bridge/layout.cpp firmware/niimbot_bridge/png.cpp firmware/niimbot_bridge/papers.cpp \
//       -o /tmp/layout_test && /tmp/layout_test [OUTDIR]
// With OUTDIR, the preview PNGs are written there.
#include <stdio.h>
#include <string>
#include <vector>

#include "layout.h"
#include "png.h"

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("FAIL %s\n", msg); failures++; } else { printf("ok   %s\n", msg); } } while (0)

static std::string outDir;

static void save(const std::string& name, const std::vector<uint8_t>& data) {
  if (outDir.empty()) return;
  FILE* f = fopen((outDir + "/" + name).c_str(), "wb");
  fwrite(data.data(), 1, data.size(), f);
  fclose(f);
}

static const papers::Paper& P = papers::defaultPaper();

static bool render(const std::vector<std::string>& labels, std::string& err, std::vector<label::Fit>& fits,
                   std::vector<uint8_t>& bits, int offset = label::DEFAULT_OFFSET) {
  return label::renderLabels(P, labels, offset, bits, fits, err);
}

int main(int argc, char** argv) {
  if (argc > 1) outDir = argv[1];
  std::vector<uint8_t> bits;
  std::vector<label::Fit> fits;
  std::string err;

  CHECK(render({"$2.00", "$2.00", "$2.00", "$2.00"}, err, fits, bits), "four short prices render");
  CHECK(fits[0].px == label::MAX_FONT_PX && fits[0].lines.size() == 1, "short price uses the largest size on one line");
  CHECK(bits.size() == 160u * 48u, "one row is 160 lines of 48 bytes");
  save("prices.png", png::encodePreview(P, bits, 160, true, label::DEFAULT_OFFSET));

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
  save("long.png", png::encodePreview(P, bits, 160, true, label::DEFAULT_OFFSET));

  std::vector<std::string> eight(8, "$3.50");
  CHECK(render(eight, err, fits, bits), "eight labels make two rows");
  CHECK(bits.size() == 2u * 160u * 48u, "two rows of bitmap");

  label::renderTestRow(P, label::DEFAULT_OFFSET, bits);
  save("test-row.png", png::encodePreview(P, bits, 160, true, label::DEFAULT_OFFSET));
  label::renderTestRow(P, 0, bits);
  save("test-row-0.png", png::encodePreview(P, bits, 160, true, 0));

  // Paper catalogue.
  CHECK(std::string(P.id) == "t4x20-300-white", "the default paper is the T4*20-300 white roll");
  CHECK(papers::byBarcode("03252119") == &P, "its RFID barcode finds it");
  CHECK(papers::byBarcode("00000000") == nullptr && papers::byBarcode("") == nullptr, "unknown barcodes find nothing");
  CHECK(papers::find("t4x20-300-white") == &P && papers::find("nope") == nullptr, "papers are found by id");
  CHECK(papers::groupLeft(P) == 32 && papers::offsetLimit(P) == 32, "the 4 x 10 mm row is centred with 32 px each side");
  CHECK(papers::sizeText(P) == "10 x 20 mm", "size text");
  CHECK(label::maxRows(P) == 25, "25 rows per job");

  // A made-up paper with two 25 x 15 mm labels and a 2 mm gap, to exercise the general layout:
  // wider than long, so the text is not turned.
  const papers::Paper two = {"test-2x25x15", "test", "test", "", 2, 200, 120, 16, 432, 1, 0, ""};
  CHECK(label::renderLabels(two, {"$4.90", "Kia ora"}, 0, bits, fits, err), "a two-across paper renders");
  CHECK(bits.size() == 120u * 48u, "its row is 120 lines");
  CHECK(!label::renderLabels(two, {"$4.90", "$4.90", "$4.90"}, 0, bits, fits, err), "an odd count is refused");
  printf("     -> %s\n", err.c_str());
  CHECK(err.find("pairs") != std::string::npos, "the message says pairs");
  CHECK(papers::groupLeft(two) == (384 - 416) / 2 && papers::offsetLimit(two) < 0, "a row wider than the head has no room to move");
  const papers::Paper three = {"test-3x12x30", "test", "test", "", 3, 96, 240, 8, 344, 1, 0, ""};
  CHECK(label::renderLabels(three, {"a", "b", "c", "d", "e", "f"}, 0, bits, fits, err), "a three-across paper renders");
  CHECK(bits.size() == 2u * 240u * 48u, "two rows of 240 lines");
  CHECK(label::maxRows(three) == 16, "taller labels allow fewer rows per job");
  save("three.png", png::encodePreview(three, bits, 480, true, 0));

  printf(failures ? "%d FAILED\n" : "all passed\n", failures);
  return failures ? 1 : 0;
}
