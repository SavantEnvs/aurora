// Fuzz aurora's input profile loader (lib/input/profiles.cpp, aurora::pad::load_profiles): the input is
// the user's <userPath>/input.json (JSON keyboard/controller bindings, port preferences, device
// settings), which users edit and share. After a successful load the decoded profiles are read back,
// re-encoded with save_profiles() and loaded a second time, the round trip the app does on exit/start.
//
// State: load_profiles itself resets every profile table on each call. The only process-global it can
// leave changed is the device rumble intensity ("device" key), which is restored to its start-up value
// before each input. The log level is set once, identically for every input.
#include <aurora/pad.hpp>

#include "gamepad.hpp"

#include <cstdint>
#include <filesystem>
#include <string>

#include "harness_common.hpp"

static std::filesystem::path g_dir;
static uint16_t g_rumbleLow = 0;
static uint16_t g_rumbleHigh = 0;

extern "C" int LLVMFuzzerInitialize(int*, char***) {
  quiet_logs();
  g_dir = make_scratch_dir();
  aurora::gamepad::get_device_rumble_intensity(&g_rumbleLow, &g_rumbleHigh);
  return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  using namespace aurora;
  gamepad::set_device_rumble_intensity(g_rumbleLow, g_rumbleHigh);
  if (!write_scratch((g_dir / "input.json").string(), data, size)) {
    return 0;
  }
  if (!pad::load_profiles(g_dir)) {
    return 0;
  }
  size_t acc = 0;
  for (uint32_t port = 0; port < 4; ++port) {
    if (const auto* p = pad::profile(pad::ProfileTarget::keyboard(port))) {
      acc += p->bindings.size();
    }
    acc += static_cast<size_t>(pad::port_preference(port).state);
  }
  (void)acc;
  if (pad::save_profiles()) {
    pad::load_profiles(g_dir);
  }
  return 0;
}
