#pragma once
// Turn a fuzz input into a raw memory-card image whose metadata checksums are valid, for the CARD harnesses.
//
// Input length: Mayhem hands libFuzzer targets at most 8 KiB (a 73,728-byte seed arrived cut to its first
// 8192 bytes), but a raw image needs 5 blocks (0xA000 bytes) of header, directories and BATs before any file
// data. So the input is not the image itself: it is overlaid, in this compact layout, onto a valid base image
// made once through aurora's own API and embedded (make_card_base), and any input length works:
//   input [0x0000, 0x0200)  -> block 0 (header) +0x0000        (the checksummed part, 0xFE u16s + sums)
//   input [0x0200, 0x1200)  -> blocks 1 and 2 (directories) +0  (the first 64 of 127 directory entries)
//   input [0x1200, 0x1600)  -> blocks 3 and 4 (BATs) +0         (checksums, update counter, free count,
//                                                                last allocated, first 0x1F6 map entries)
//   input [0x1600, ...)     -> block 5 onward (file data); the image grows if the input is longer
// Both directory copies and both BAT copies get the same bytes, so _pumpOpen (CardRawFile.cpp) can't fall back
// to an intact copy. Then the checksums are recomputed with the library's own calculateChecksumBE
// (lib/card/Util.cpp), with the ranges and offsets the library verifies (CardRawFile::getError,
// Directory::valid, BlockAllocationTable::valid):
//   block 0 (header):          0xFE  BE u16s from +0, stored at +0x1FC / +0x1FE
//   blocks 1, 2 (directories): 0xFFE BE u16s from +0, stored at +0x1FFC / +0x1FFE
//   blocks 3, 4 (BATs):        0xFFE BE u16s from +4, stored at +0 / +2
// Without valid checksums a mutated header byte makes the card BROKEN and a mutated directory/BAT is
// replaced, so mutations would never reach the directory and block-map code.
#include <aurora/card.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <vector>

#include "card/Util.hpp"

namespace card_input {
constexpr size_t kBlock = 0x2000;
constexpr size_t kHdrLen = 0x200;
constexpr size_t kDirLen = 0x1000;
constexpr size_t kBatLen = 0x400;
constexpr size_t kBaseBlocks = 6; // header, 2 directories, 2 BATs, one data block
} // namespace card_input

static void be16(uint8_t* p, uint16_t v) {
  p[0] = v >> 8;
  p[1] = v & 0xff;
}

static void fix_card_block(std::vector<uint8_t>& img, size_t block, size_t dataOff, size_t count, size_t sumOff) {
  const size_t base = block * card_input::kBlock;
  if (img.size() < base + card_input::kBlock) {
    return;
  }
  std::vector<uint16_t> words(count);
  std::memcpy(words.data(), img.data() + base + dataOff, count * sizeof(uint16_t));
  uint16_t sum = 0, inv = 0;
  aurora::card::calculateChecksumBE(words.data(), count, &sum, &inv);
  // calculateChecksumBE returns the values already in on-disk (big-endian) byte order.
  std::memcpy(img.data() + base + sumOff, &sum, 2);
  std::memcpy(img.data() + base + sumOff + 2, &inv, 2);
}

// Copy input bytes [*pos, *pos + len) to img at each of dsts (as far as the input reaches); advance *pos by len.
static void overlay(std::vector<uint8_t>& img, const uint8_t* data, size_t size, size_t* pos, size_t len,
                    std::initializer_list<size_t> dsts) {
  const size_t n = *pos < size ? std::min(len, size - *pos) : 0;
  for (size_t dst : dsts) {
    std::memcpy(img.data() + dst, data + *pos, n);
  }
  *pos += len;
}

static std::vector<uint8_t> card_image_from_input(const std::vector<uint8_t>& base, const uint8_t* data,
                                                  size_t size) {
  using namespace card_input;
  std::vector<uint8_t> img(base);
  size_t pos = 0;
  overlay(img, data, size, &pos, kHdrLen, {0});
  overlay(img, data, size, &pos, kDirLen, {1 * kBlock, 2 * kBlock});
  overlay(img, data, size, &pos, kBatLen, {3 * kBlock, 4 * kBlock});
  if (size > pos) {
    const size_t dataLen = size - pos;
    img.resize(std::max(img.size(), 5 * kBlock + dataLen));
    std::memcpy(img.data() + 5 * kBlock, data + pos, dataLen);
  }
  fix_card_block(img, 0, 0, 0xFE, 0x1FC);
  fix_card_block(img, 1, 0, 0xFFE, 0x1FFC);
  fix_card_block(img, 2, 0, 0xFFE, 0x1FFC);
  fix_card_block(img, 3, 4, 0xFFE, 0);
  fix_card_block(img, 4, 4, 0xFFE, 0);
  return img;
}

// A valid base image: the first kBaseBlocks blocks of a card made through aurora's own API. Inserting a
// one-block GCI ("GAFE"/"01", file "base", 5 bytes into block 0x38 = 1 block) into a nonexistent path with
// aurora_card_raw_insert formats a 16 MiB card and writes the file; mayhem/harnesses/card_base.raw is the first
// 6 blocks (header, 2 directories, 2 BATs, the file's block) of that card, made once and committed. build.sh
// turns it into card_base.inc (a byte list), so startup neither formats a card at run time (that needs 16 MiB of
// scratch and failed in a Mayhem run) nor depends on the format's time-based serial: every run starts from the
// same bytes.
static const uint8_t kCardBase[] = {
#include "card_base.inc"
};
static_assert(sizeof(kCardBase) == card_input::kBaseBlocks * card_input::kBlock, "card_base.raw is 6 blocks");

static std::vector<uint8_t> make_card_base() { return std::vector<uint8_t>(kCardBase, kCardBase + sizeof(kCardBase)); }
