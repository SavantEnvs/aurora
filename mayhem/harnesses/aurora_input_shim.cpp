// aurora::input::has_sensor / set_sensor_enabled live in lib/input/sdl_input.cpp, which also pulls in the
// window and imgui layers. The profile loader only reaches them through lib/dolphin/pad/pad.cpp's sensor
// API, and the fuzz process has no SDL devices attached, so they report "no sensor", as sdl_input.cpp does
// for a source it does not know.
#include <aurora/input.hpp>

namespace aurora::input {
bool has_sensor(SourceId, SensorKind) { return false; }
bool set_sensor_enabled(SourceId, SensorKind, bool) { return false; }
} // namespace aurora::input
