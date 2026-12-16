#pragma once
// Shared scratch-dir helper for the CARD harnesses. Scratch lives under $TMPDIR (default /tmp).
#include <aurora/aurora.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>
#include <unistd.h>
#include <vector>

namespace aurora {
extern AuroraConfig g_config;
}

// Scratch dirs this process made; removed when it exits, so Mayhem's one-process-per-input triage and replay
// don't pile them up in /tmp (heap-held so no static destructor runs before the atexit handler).
static std::vector<std::string>& scratch_dirs() {
  static auto* dirs = new std::vector<std::string>();
  return *dirs;
}

static void remove_scratch_dirs() {
  for (const auto& d : scratch_dirs()) {
    std::error_code ec;
    std::filesystem::remove_all(d, ec);
  }
}

static std::string make_scratch_dir() {
  const char* tmp = std::getenv("TMPDIR");
  std::string tmpl = std::string(tmp != nullptr && *tmp ? tmp : "/tmp") + "/aurora-fuzz-XXXXXX";
  if (mkdtemp(tmpl.data()) == nullptr) {
    std::perror("mkdtemp");
    std::abort();
  }
  if (scratch_dirs().empty()) {
    std::atexit(remove_scratch_dirs);
  }
  scratch_dirs().push_back(tmpl);
  return tmpl;
}

static bool write_bytes(const std::string& path, const uint8_t* data, size_t size) {
  FILE* f = std::fopen(path.c_str(), "wb");
  if (f == nullptr) {
    return false;
  }
  const bool ok = size == 0 || std::fwrite(data, 1, size, f) == size;
  return std::fclose(f) == 0 && ok;
}

// The scratch writes every input needs. A failure (e.g. a full disk) is the harness's environment, not aurora and
// not the input, so say what failed (and errno) and let the caller skip the input instead of crashing.
static bool write_scratch(const std::string& path, const uint8_t* data, size_t size) {
  if (!write_bytes(path, data, size)) {
    std::perror(("aurora harness: writing " + path + " (input skipped)").c_str());
    return false;
  }
  return true;
}

// Silence aurora's logger (fatal still aborts): the log level is process-global but set once,
// identically for every input.
static void quiet_logs() { aurora::g_config.logLevel = LOG_FATAL; }
