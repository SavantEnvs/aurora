// Fuzz aurora's raw-card tooling API (include/aurora/card.h): aurora_card_raw_insert parses the input
// as a GCI save (CardRawFile::insertGci: header, block allocation, directory update) into a copy of a base
// image, then aurora_card_raw_list / aurora_card_raw_extract / aurora_card_raw_delete read the result back.
// A second pass overlays the input onto the base image as raw card metadata (card_checksums.hpp: header,
// directory, BAT, checksums recomputed) for list/extract/delete. Inputs are padded or overlaid because
// Mayhem caps them at 8 KiB, below one GCI block or the 5 metadata blocks of a raw image.
// Each input starts from the same base image bytes (rewritten per input), so nothing carries over between
// runs. The base image was made once through the same API and is embedded in the binary (make_card_base).
#include <aurora/card.h>

#include <cstdint>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "card_checksums.hpp"
#include "harness_common.hpp"

static std::string g_dir;

struct Names {
  std::vector<std::string> names;
};

static void visit(const char* fileName, void* userData) { static_cast<Names*>(userData)->names.emplace_back(fileName); }

static void walk(const std::string& image, const char* game, const char* maker) {
  Names found;
  if (!aurora_card_raw_list(image.c_str(), game, maker, visit, &found)) {
    return;
  }
  std::vector<uint8_t> out(0x40 + 0x2000 * 8);
  for (const auto& name : found.names) {
    aurora_card_raw_extract(image.c_str(), game, maker, name.c_str(), out.data(), out.size());
  }
  if (!found.names.empty()) {
    aurora_card_raw_delete(image.c_str(), game, maker, found.names.front().c_str());
    aurora_card_raw_list(image.c_str(), game, maker, visit, &found);
  }
}

static std::vector<uint8_t> g_base;

extern "C" int LLVMFuzzerInitialize(int*, char***) {
  quiet_logs();
  g_dir = make_scratch_dir();
  g_base = make_card_base();
  return 0;
}

// insertGci takes only 0x40 + k * 0x2000 bytes, and even one block (8256 bytes) is over Mayhem's 8 KiB input
// cap. So a short input is zero-padded to the block count its header declares (File::m_blockCount at 0x38,
// when 1..8), or else to the next whole block.
static std::vector<uint8_t> padded_gci(const uint8_t* data, size_t size) {
  constexpr size_t kHdr = 0x40, kBlock = 0x2000;
  size_t blocks = size > kHdr ? (size - kHdr + kBlock - 1) / kBlock : 1;
  if (size >= kHdr) {
    const size_t declared = (size_t(data[0x38]) << 8) | data[0x39];
    if (declared >= 1 && declared <= 8 && declared > blocks) {
      blocks = declared;
    }
  }
  std::vector<uint8_t> gci(kHdr + std::max<size_t>(blocks, 1) * kBlock, 0);
  std::memcpy(gci.data(), data, size);
  return gci;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  // GCI header: game code at offset 0 (4 bytes), maker at offset 4 (2 bytes) -- File::m_game/m_maker.
  char game[5]{}, maker[3]{};
  if (size >= 6) {
    __builtin_memcpy(game, data, 4);
    __builtin_memcpy(maker, data + 4, 2);
  }

  // Pass 1: input as GCI inserted into a fresh copy of the base image.
  const std::string image = g_dir + "/insert.raw";
  if (!write_scratch(image, g_base.data(), g_base.size())) {
    return 0;
  }
  const std::vector<uint8_t> gci = padded_gci(data, size);
  if (aurora_card_raw_insert(image.c_str(), gci.data(), gci.size(), false)) {
    aurora_card_raw_insert(image.c_str(), gci.data(), gci.size(), true);
    walk(image, game, maker);
  }

  // Pass 2: input as raw card metadata overlaid onto the base image, checksums recomputed (card_checksums.hpp).
  // The game/maker to list come from the image's first directory entry (block 1, File::m_game/m_maker).
  const std::string raw = g_dir + "/input.raw";
  const std::vector<uint8_t> rawImage = card_image_from_input(g_base, data, size);
  if (!write_scratch(raw, rawImage.data(), rawImage.size())) {
    return 0;
  }
  char rawGame[5]{}, rawMaker[3]{};
  std::memcpy(rawGame, &rawImage[0x2000], 4);
  std::memcpy(rawMaker, &rawImage[0x2004], 2);
  walk(raw, rawGame, rawMaker);
  return 0;
}
