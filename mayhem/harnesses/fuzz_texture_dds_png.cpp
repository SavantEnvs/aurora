// Fuzz the texture-replacement image decoders (lib/gfx/dds_io.cpp, lib/gfx/png_io.cpp): the input is a
// replacement texture file from a texture pack. Each input goes through the same calls
// texture_replacement.cpp makes on a pack file's bytes:
//   - VirtualTextureSource::decode -> dds::parse_dds_bytes / png::parse_png_bytes
//   - thumbnail load -> dds::parse_dds_mip_tail(bytes, gx::texture::ReplacementThumbnailDim)
//   - validate_texture_size -> gfx::is_block_aligned / format_info (fix 1ebb33f112)
//   - remove_mipmaps / mip blob assembly -> gfx::calc_texture_size on the decoded header
// The decoded pixel buffer is read end to end so a size mismatch shows up under ASan.
//
// State: none kept across inputs (the log level is set once, identically for every input).
#include "gfx/dds_io.hpp"
#include "gfx/png_io.hpp"
#include "gfx/texture.hpp"
#include "gx/texture.hpp"

#include <cstddef>
#include <cstdint>

#include "harness_common.hpp"

using namespace aurora::gfx;

static volatile uint8_t g_sink;

static void consume(const ConvertedTexture& tex) {
  uint8_t acc = 0;
  for (size_t i = 0; i < tex.data.size(); ++i) {
    acc ^= tex.data.data()[i];
  }
  g_sink = acc;
  if (is_block_aligned(tex.format, tex.width, tex.height)) {
    (void)format_info(tex.format);
    const uint64_t base = calc_texture_size(tex.format, tex.width, tex.height, 1);
    const uint64_t all = calc_texture_size(tex.format, tex.width, tex.height, tex.mips);
    g_sink = static_cast<uint8_t>(base ^ all);
  }
}

extern "C" int LLVMFuzzerInitialize(int*, char***) {
  quiet_logs();
  return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  const aurora::ArrayRef<uint8_t> bytes{data, size};
  if (auto dds = dds::parse_dds_bytes(bytes)) {
    consume(*dds);
  }
  if (auto tail = dds::parse_dds_mip_tail(bytes, aurora::gx::texture::ReplacementThumbnailDim)) {
    consume(tail->texture);
  }
  if (auto png = png::parse_png_bytes(bytes)) {
    consume(*png);
  }
  return 0;
}
