// aurora::g_config and aurora::g_gameName are defined in lib/aurora.cpp, which also pulls in the
// window, imgui and WebGPU runtime. The CARD code only reads these two globals, so the harnesses
// define them here (zero-initialised, as aurora.cpp does before aurora_initialize()).
#include <aurora/aurora.h>

namespace aurora {
AuroraConfig g_config;
char g_gameName[4];
} // namespace aurora
