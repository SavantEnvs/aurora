// Fuzz the GameCube CARD API over a GCI save folder (lib/card/CardGciFolder.cpp): the input is one
// .gci save file dropped into the card folder. Reaches CardGciFolder::getStatus (fix 1339faa105).
//
// CardGciFolder::open only loads a .gci whose on-disk name equals gci_filename(game, maker, filename)
// built from the file's own 0x40-byte header, so each input is saved under the name its header gives
// (via aurora_card_gci_filename, the library's own naming), the way a real save dropped into the folder
// is named. A header that yields no valid name falls back to a fixed name so the scan still runs.
//
// State kept across inputs: CARDInit is once-only by design; every input first deletes the previous
// input's file (the folder holds exactly one .gci), writes its own, and calls aurora_card_remount(0),
// which rescans the folder, so each run depends only on its own bytes.
#include <aurora/card.h>
#include <dolphin/card.h>

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "harness_common.hpp"

static std::string g_gciDir;
static std::string g_lastPath;

// Header layout (lib/card/File.hpp): game[4] @0, maker[2] @4, filename[0x20] @8 (NUL-terminated).
static std::string gci_name_for(const uint8_t* data, size_t size) {
  if (size >= 0x40) {
    const std::string game(reinterpret_cast<const char*>(data), 4);
    const std::string maker(reinterpret_cast<const char*>(data + 4), 2);
    const char* fn = reinterpret_cast<const char*>(data + 8);
    const std::string fileName(fn, strnlen(fn, CARD_FILENAME_MAX));
    char name[256];
    if (aurora_card_gci_filename(game.c_str(), maker.c_str(), fileName.c_str(), name, sizeof(name)) != 0 &&
        name[0] != '\0') {
      return name;
    }
  }
  return "01-GAFE-fuzz.gci";
}

extern "C" int LLVMFuzzerInitialize(int*, char***) {
  quiet_logs();
  static std::string dir = make_scratch_dir();
  aurora::g_config.userPath = dir.c_str();
  CARDSetLoadType(CARD_GCIFOLDER);
  char buf[4096];
  if (aurora_card_get_path("GAFE", AURORA_CARD_GCI_DIRECTORY, 0, buf, sizeof(buf)) == 0) {
    std::fprintf(stderr, "aurora_card_get_path failed\n");
    std::abort();
  }
  std::filesystem::create_directories(buf);
  CARDInit("GAFE", "01");
  g_gciDir = buf;
  return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  if (!g_lastPath.empty()) {
    std::filesystem::remove(g_lastPath);
  }
  g_lastPath = g_gciDir + "/" + gci_name_for(data, size);
  if (!write_scratch(g_lastPath, data, size)) {
    return 0;
  }
  if (!aurora_card_remount(0)) {
    return 0;
  }
  s32 bytesFree = 0, filesFree = 0;
  CARDFreeBlocks(0, &bytesFree, &filesFree);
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
  }
  return 0;
}
