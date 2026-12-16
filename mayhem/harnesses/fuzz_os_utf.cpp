// Fuzz the OS text-encoding converters (lib/dolphin/os/OSUtf.cpp): decode the input as UTF-8 and as
// UTF-16, then re-encode each code point to UTF-8/UTF-16/ANSI/Shift-JIS and decode SJIS/ANSI back.
// OSUTF8to32/OSUTF16to32 take NUL-terminated strings (no length), so the input is copied and
// terminated.
#include <dolphin/os.h>

#include <cstdint>
#include <cstring>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  std::vector<char> s(data, data + size);
  s.push_back('\0');
  const char* p = s.data();
  while (p != nullptr && *p != '\0') {
    u32 cp = 0;
    p = OSUTF8to32(p, &cp);
    if (p == nullptr) break;
    char out8[8]{};
    u16 u16buf[4]{};
    OSUTF32to8(cp, out8);
    OSUTF32to16(cp, u16buf);
    const u8 ansi = OSUTF32toANSI(cp);
    OSANSItoUTF32(ansi);
    const u16 sjis = OSUTF32toSJIS(cp);
    OSSJIStoUTF32(sjis);
  }

  std::vector<u16> w(size / 2 + 1, 0);
  std::memcpy(w.data(), data, (size / 2) * 2);
  const u16* q = w.data();
  while (q != nullptr && *q != 0) {
    u32 cp = 0;
    q = OSUTF16to32(q, &cp);
  }
  for (size_t i = 0; i + 1 < size; i += 2) {
    OSSJIStoUTF32(static_cast<u16>(data[i] << 8 | data[i + 1]));
  }
  return 0;
}
