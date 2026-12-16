// Fuzz the GameCube CARD API (lib/dolphin/card.cpp) over a raw memory-card image
// (lib/card/CardRawFile.cpp, Directory, BlockAllocationTable): the input is the card image a game
// would find on disk. Reaches CARDGetStatus -> CardRawFile::getStatus (fix 1339faa105).
// The input is overlaid onto a valid base card image in a compact layout (header, directory, BAT, file data)
// and the header/directory/BAT checksums are recomputed (card_checksums.hpp), so inputs of any length (Mayhem
// caps them at 8 KiB, less than the 5 metadata blocks) reach the directory and block-map code.
//
// State kept across inputs: CARDInit is once-only by design (static Initialized), so the channel
// objects persist; every input rewrites the image file and calls aurora_card_remount(0), which
// closes and re-opens the card from that file, so each run depends only on its own bytes.
#include <aurora/card.h>
#include <dolphin/card.h>

#include <cstdint>
#include <string>
#include <vector>

#include "card_checksums.hpp"
#include "harness_common.hpp"

static std::string g_imagePath;
static std::vector<uint8_t> g_base;

extern "C" int LLVMFuzzerInitialize(int*, char***) {
  quiet_logs();
  static std::string dir = make_scratch_dir();
  aurora::g_config.userPath = dir.c_str();
  g_base = make_card_base();
  CARDSetLoadType(CARD_RAWIMAGE);
  CARDInit("GAFE", "01");
  char buf[4096];
  if (aurora_card_get_path("GAFE", AURORA_CARD_RAW_IMAGE, 0, buf, sizeof(buf)) == 0) {
    std::fprintf(stderr, "aurora_card_get_path failed\n");
    std::abort();
  }
  g_imagePath = buf;
  return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  const std::vector<uint8_t> image = card_image_from_input(g_base, data, size);
  if (!write_scratch(g_imagePath, image.data(), image.size())) {
    return 0;
  }
  if (!aurora_card_remount(0)) {
    return 0;
  }
  // The library's own consistency check; its result is not a precondition of the calls below
  // (CARDGetStatus/CARDFastOpen check only that the card is mounted), so keep going either way.
  CARDCheck(0);
  s32 bytesFree = 0, filesFree = 0;
  CARDFreeBlocks(0, &bytesFree, &filesFree);
  u16 enc = 0, memSize = 0;
  u32 sector = 0;
  CARDGetEncoding(0, &enc);
  CARDGetMemSize(0, &memSize);
  CARDGetSectorSize(0, &sector);

  std::vector<uint8_t> buf(0x2000 * 4);
  for (s32 fileNo = 0; fileNo < CARD_MAX_FILE; ++fileNo) {
    CARDStat stat{};
    if (CARDGetStatus(0, fileNo, &stat) != CARD_RESULT_READY) {
      continue;
    }
    CARDFileInfo info{};
    if (CARDFastOpen(0, fileNo, &info) != CARD_RESULT_READY) {
      continue;
    }
    s32 len = static_cast<s32>(stat.length < buf.size() ? stat.length : buf.size());
    len &= ~(CARD_READ_SIZE - 1);
    if (len > 0) {
      CARDRead(&info, buf.data(), len, 0);
    }
    CARDClose(&info);
    // Open by name too: exercises the directory lookup for this game/maker.
    char name[CARD_FILENAME_MAX + 1]{};
    __builtin_memcpy(name, stat.fileName, CARD_FILENAME_MAX);
    if (CARDOpen(0, name, &info) == CARD_RESULT_READY) {
      CARDClose(&info);
    }
  }
  return 0;
}
