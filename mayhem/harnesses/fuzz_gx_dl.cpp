// Fuzz the GX display-list reader and optimizer (lib/gx/dl.cpp, aurora::gx::dl::Reader / optimize): the
// game's own display lists, passed to GXCallDisplayList, are walked and rewritten here. The input is a
// small vertex-format header followed by the big-endian display list:
//   u8 nDesc, then nDesc x {u8 attr, u8 type}            -> GXVtxDescList (GX_VA_NULL-terminated)
//   u8 fmtMask; for each set bit f (GX_VTXFMT0..7):
//     u8 nFmt, then nFmt x {u8 attr, u8 cnt, u8 type, u8 frac} -> GXVtxAttrFmtList for format f
//   rest: the display list
// Attribute ids are passed through as is; dl.cpp's compute_layout rejects the ones it does not support.
// Descriptor types outside GXAttrType are rejected with -1 (no caller can produce one). A vertex format
// entry must also be in GXSetVtxAttrFmt's domain, the vertex formats a game can set: lib/gx/attr_fmt.cpp
// (comp_cnt_count / comp_type_size) treats anything else as a programming error and Log.fatal()s.
// See valid_fmt below.
// Each command is decoded the way the renderer consumes it (every indexed attribute of every vertex,
// every prebuilt index), then the list is optimized and the result re-walked.
//
// State: none kept across inputs (the log level is set once, identically for every input).
#include "aurora/dl.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "harness_common.hpp"

using namespace aurora::gx::dl;

static volatile uint32_t g_sink;

// GXSetVtxAttrFmt's domain per attribute, as lib/gx/attr_fmt.cpp accepts it: positions XY/XYZ, normals
// XYZ/NBT/NBT3, colours RGB/RGBA with GX_RGB565..GX_RGBA8, texcoords S/ST; non-colour component types
// GX_U8..GX_F32. Attributes outside POS..TEX7 are left to compute_layout, which rejects them before either
// helper runs.
static bool valid_fmt(uint8_t attr, uint8_t cnt, uint8_t type) {
  if (attr < GX_VA_POS || attr > GX_VA_TEX7) {
    return cnt <= GX_NRM_NBT3 && type <= GX_RGBA8;
  }
  if (attr == GX_VA_CLR0 || attr == GX_VA_CLR1) {
    return cnt <= GX_CLR_RGBA && type <= GX_RGBA8;
  }
  const uint8_t maxCnt = attr == GX_VA_NRM ? GX_NRM_NBT3 : GX_POS_XYZ;
  return cnt <= maxCnt && type <= GX_F32;
}

static void walk(const u8* dl, u32 size, const GXVtxDescList* desc, const VtxFmtLists* fmts) {
  Reader reader{dl, size, desc, fmts};
  uint32_t acc = 0;
  while (const auto cmd = reader.next()) {
    acc += cmd->size;
    if (cmd->kind == Command::Kind::Passthrough) {
      continue;
    }
    const auto& draw = cmd->draw;
    for (u32 v = 0; v < draw.vtxCount; ++v) {
      for (const GXVtxDescList* d = desc; d->attr != GX_VA_NULL; ++d) {
        if (d->attr >= GX_VA_PNMTXIDX && d->attr <= GX_VA_TEX7) {
          acc += draw.attr_idx(v, d->attr);
        }
      }
    }
    if (cmd->kind == Command::Kind::DrawIndexed) {
      for (u32 i = 0; i < draw.indexCount; ++i) {
        acc += draw.index(i);
      }
    } else {
      expand_triangles(draw.prim, draw.vtxCount, [&](u16 a, u16 b, u16 c) { acc += a + b + c; });
    }
  }
  g_sink = acc + reader.pos() + (reader.failed() ? 1 : 0);
}

extern "C" int LLVMFuzzerInitialize(int*, char***) {
  quiet_logs();
  return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  size_t pos = 0;
  if (pos >= size) {
    return -1;
  }
  const size_t nDesc = data[pos++];
  if (nDesc > GX_VA_MAX_ATTR || size - pos < nDesc * 2) {
    return -1;
  }
  std::vector<GXVtxDescList> desc;
  for (size_t i = 0; i < nDesc; ++i, pos += 2) {
    if (data[pos + 1] > GX_INDEX16) {
      return -1;
    }
    desc.push_back({static_cast<GXAttr>(data[pos]), static_cast<GXAttrType>(data[pos + 1])});
  }
  desc.push_back({GX_VA_NULL, GX_NONE});

  if (pos >= size) {
    return -1;
  }
  const uint8_t fmtMask = data[pos++];
  std::array<std::vector<GXVtxAttrFmtList>, GX_MAX_VTXFMT> fmtStore;
  VtxFmtLists fmts{};
  for (u32 f = 0; f < GX_MAX_VTXFMT; ++f) {
    if ((fmtMask & (1u << f)) == 0) {
      continue;
    }
    if (pos >= size) {
      return -1;
    }
    const size_t nFmt = data[pos++];
    if (nFmt > GX_VA_MAX_ATTR || size - pos < nFmt * 4) {
      return -1;
    }
    for (size_t i = 0; i < nFmt; ++i, pos += 4) {
      if (!valid_fmt(data[pos], data[pos + 1], data[pos + 2])) {
        return -1;
      }
      fmtStore[f].push_back({static_cast<GXAttr>(data[pos]), static_cast<GXCompCnt>(data[pos + 1]),
                             static_cast<GXCompType>(data[pos + 2]), data[pos + 3]});
    }
    fmtStore[f].push_back({GX_VA_NULL, GX_POS_XYZ, GX_U8, 0});
    fmts[f] = fmtStore[f].data();
  }

  // Copy the list into an exactly-sized buffer so a read past its end is caught.
  const std::vector<u8> dl(data + pos, data + size);
  const auto dlSize = static_cast<u32>(dl.size());
  walk(dl.data(), dlSize, desc.data(), &fmts);
  if (auto out = optimize(dl.data(), dlSize, desc.data(), &fmts)) {
    walk(out->data(), static_cast<u32>(out->size()), desc.data(), &fmts);
  }
  return 0;
}
