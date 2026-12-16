// Fuzz the THP video frame decoder (lib/dolphin/thp/THPDec.cpp: JPEG-style marker parsing, quantization
// and Huffman tables, MCU entropy decode, IDCT) through its public API THPVideoDecode().
//
// THPVideoDecode(file, tileY, tileU, tileV, work) has no length arguments: by its contract the caller
// passes a whole frame and Y/U/V buffers sized from the movie's frame dimensions. The harness honours
// that contract without adding checks the library lacks:
//  * output buffers are sized from the largest SOF0 dimensions present anywhere in the input
//    (a superset of what the decoder can pick), rounded up to whole 8x8 tiles;
//  * the input is followed by padding of 0xFF 0xD9 (EOI) bytes long enough that neither the marker
//    reader (at most one 64 KiB segment past the input) nor the entropy decoder (at most 16+16 bits per
//    coefficient, 64 coefficients, 6 blocks per 16x16 MCU = 1536 bytes per MCU) can run past it.
//    So any out-of-bounds access ASan reports is the decoder's, not the harness's.
// Frames larger than 2048x2048 are rejected (-1) only to keep the harness's buffers bounded.
#include <dolphin/thp.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

extern "C" int LLVMFuzzerInitialize(int*, char***) {
  THPInit();
  return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  size_t maxW = 1, maxH = 1;
  // SOF0 segment: FF C0 <len:2> <precision:1> <height:2> <width:2>
  for (size_t i = 0; i + 9 <= size; ++i) {
    if (data[i] == 0xFF && data[i + 1] == 0xC0) {
      maxH = std::max<size_t>(maxH, (size_t{data[i + 5]} << 8) | data[i + 6]);
      maxW = std::max<size_t>(maxW, (size_t{data[i + 7]} << 8) | data[i + 8]);
    }
  }
  if (maxW > 2048 || maxH > 2048) {
    return -1;
  }
  const size_t tw = (maxW + 15) / 16 * 16, th = (maxH + 15) / 16 * 16;
  const size_t mcus = (tw / 16) * (th / 16);
  const size_t pad = 65540 + mcus * 1536 + 16;

  std::vector<uint8_t> frame(size + pad);
  if (size != 0) std::memcpy(frame.data(), data, size);
  for (size_t i = size; i < frame.size(); i += 2) {
    frame[i] = 0xFF;
    if (i + 1 < frame.size()) frame[i + 1] = 0xD9;
  }
  std::vector<uint8_t> y(tw * th), u((tw / 2) * (th / 2)), v((tw / 2) * (th / 2));
  THPVideoDecode(frame.data(), y.data(), u.data(), v.data(), nullptr);
  return 0;
}
