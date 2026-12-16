#!/usr/bin/env bash
#
# mayhem/build.sh — build this repo's fuzz harness(es). EDIT per repo.
#
# Runs inside the commit image (mayhem/Dockerfile) as `mayhem` in /mayhem. The base image
# (ghcr.io/savantenvs/base) already exports the build contract — use these, don't redefine:
#   CC, CXX             stock clang / clang++
#   LIB_FUZZING_ENGINE  -fsanitize=fuzzer   (link into each harness that has a LLVMFuzzer entry)
#   SANITIZER_FLAGS     -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
#                       (ASan + UBSan, both set to HALT — so Mayhem catches memory AND UB defects)
#   DEBUG_FLAGS         -g -gdwarf-3   (DWARF debug info — always on for fuzz/standalone builds,
#                       independent of the sanitizer off-switch; DWARF version must be < 4)
#   RUST_DEBUG_FLAGS    -C debuginfo=2 -C force-frame-pointers=yes -C llvm-args=-gdwarf-3
#                       (thread through RUSTFLAGS on every cargo-fuzz build)
#   GO_DEBUG_FLAGS      -gcflags=all=-N -l
#                       (thread through go build / go-fuzz-build so the linked ELF keeps symbols)
#   SRC                 /mayhem (the repo source)
#
# Contract: build EVERYTHING here — one runnable binary per fuzz harness, AND the project's test
# suite (so mayhem/test.sh only has to RUN it, never compile). Keep it ADDITIVE (build upstream as
# upstream documents; don't edit upstream files). IMPORTANT: build the PROJECT ITSELF with
# $SANITIZER_FLAGS and $DEBUG_FLAGS (not just the harness) so the fuzzed code is instrumented
# AND carries DWARF < 4 symbols — otherwise ASan/UBSan only see the harness, not the library
# you're trying to find bugs in, and backtraces won't resolve project source lines. Build the TEST
# suite with the project's NORMAL flags (a clean, independent build) so test.sh stays an honest
# functional oracle and won't false-fail on benign UB. Leave the test binary/runner where test.sh
# expects it.
set -euo pipefail

# clang rejects SOURCE_DATE_EPOCH='' (empty) — it must be unset or a valid integer.
[ -n "${SOURCE_DATE_EPOCH:-}" ] || unset SOURCE_DATE_EPOCH

# Build knobs come from the ENVIRONMENT (overridable), with sane defaults — no if-statements,
# just parameter-expansion fallbacks. Default sanitizers are the base's ASan+UBSan (halting); override
# per build via the Dockerfile's `--build-arg SANITIZER_FLAGS="..."`.
# NB: SANITIZER_FLAGS uses `=` (no colon) on purpose — `=` only fills when the var is UNSET, so an
# explicit EMPTY value (`--build-arg SANITIZER_FLAGS=`) is honored and builds with NO sanitizers
# (useful when you want the program's natural crash / full backtrace, not an ASan report). The other
# knobs use `:=` (default on empty too). MAYHEM_JOBS sets build parallelism (falls back to nproc).
: "${SANITIZER_FLAGS=-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer}"
# DEBUG_FLAGS carries DWARF debug info INDEPENDENTLY of the sanitizer off-switch (so an empty
# SANITIZER_FLAGS still yields DWARF symbols). DWARF MUST be < 4 (Mayhem triage can't read >=4); clang-19's
# plain `-g` emits DWARF-5, so `-gdwarf-3` is explicit. Apply $DEBUG_FLAGS to the fuzz/harness/standalone
# builds (NOT the test/oracle build). Rust/Go carry the same intent via their language flags below.
: "${DEBUG_FLAGS:=-g -gdwarf-3}"
: "${RUST_DEBUG_FLAGS:=-C debuginfo=2 -C force-frame-pointers=yes -C llvm-args=-gdwarf-3}"
: "${GO_DEBUG_FLAGS:=-gcflags=all=-N -l}"
: "${CC:=clang}" ; : "${CXX:=clang++}" ; : "${LIB_FUZZING_ENGINE:=-fsanitize=fuzzer}"
: "${MAYHEM_JOBS:=$(nproc)}"
# COVERAGE_FLAGS: empty by default → no effect on the normal oracle build. Set it via the Dockerfile's
# `--build-arg COVERAGE_FLAGS="-fprofile-instr-generate -fcoverage-mapping"` to instrument the TEST
# build for source-coverage measurement (how much of the project the test suite actually exercises —
# a quality signal for the oracle; complements the anti-reward-hack sabotage check). APPEND it to the
# test build's compile+link flags in step 3 (NOT the fuzz build); after `test.sh` runs, merge with
# `llvm-profdata` and report with `llvm-cov`. Empty value is honored (`=`, not `:=`).
: "${COVERAGE_FLAGS=}"
export SANITIZER_FLAGS DEBUG_FLAGS RUST_DEBUG_FLAGS GO_DEBUG_FLAGS CC CXX LIB_FUZZING_ENGINE MAYHEM_JOBS COVERAGE_FLAGS

cd "$SRC"

# aurora's full CMake build needs Dawn's runtime, imgui, a window, ... (FetchContent). The fuzzed code
# needs much less, so it is compiled directly, the way tests/CMakeLists.txt builds io_tests,
# os_utf_tests and gx_fifo_tests:
#   - CARD layer (lib/card, lib/dolphin/card.cpp) + its I/O (lib/io.cpp), OSUtf, THPDec: SDL3 + fmt
#   - texture decoders (lib/gfx/dds_io.cpp, png_io.cpp, texture_format.cpp): + Dawn headers, libpng
#   - GX display lists (lib/gx/dl.cpp, attr_fmt.cpp): fmt only
#   - input profiles (lib/input/*, lib/gamepad.cpp, lib/device.cpp, lib/dolphin/pad/pad.cpp): + abseil,
#     nlohmann-json
# Every dependency is prebuilt in the image (mayhem/Dockerfile), so this runs offline.
FMT_DIR=/opt/toolchains/deps/fmt-12.1.0
SDL_DIR=/opt/toolchains/deps/sdl3-3.4.20
DAWN_DIR=/opt/toolchains/deps/dawn-v20260807.225922
OUT="$SRC/mayhem/build"
mkdir -p "$OUT/fuzz" "$OUT/tests"
CXXSTD="-std=c++20 -DAURORA -DTARGET_PC=1 -I$SRC/include -I$SRC/lib -I$FMT_DIR/include -I$SDL_DIR/include"
CXXSTD="$CXXSTD -I$DAWN_DIR/include"
SDL_LIBS="$SDL_DIR/lib/libSDL3.a -pthread -lm"
LIBS="$FMT_DIR/lib/libfmt.a $SDL_LIBS"
ABSL_LIBS="$(pkg-config --libs absl_flat_hash_map absl_btree)"

CORE_SRCS="lib/io.cpp lib/logging.cpp mayhem/harnesses/aurora_globals.cpp"
CARD_SRCS="lib/card/BlockAllocationTable.cpp lib/card/CardGciFolder.cpp lib/card/CardRawFile.cpp
  lib/card/Directory.cpp lib/card/DolphinCardPath.cpp lib/card/File.cpp lib/card/FileIO.cpp
  lib/card/SRAM.cpp lib/card/Util.cpp lib/dolphin/card.cpp"
TEX_SRCS="lib/gfx/dds_io.cpp lib/gfx/png_io.cpp lib/gfx/texture_format.cpp"
DL_SRCS="lib/gx/dl.cpp lib/gx/attr_fmt.cpp"
PAD_SRCS="lib/input/profiles.cpp lib/input/port.cpp lib/input/legacy.cpp lib/input/binding.cpp
  lib/input/names.cpp lib/input/capture.cpp lib/input/router.cpp lib/input/source_state.cpp
  lib/gamepad.cpp lib/device.cpp lib/dolphin/pad/pad.cpp mayhem/harnesses/aurora_input_shim.cpp"

# 1) The project's sources, sanitized + DWARF-3.
# SanCov on the project + harness objects (libFuzzer's feedback); the fuzzer runtime is linked below.
COV_FLAGS="-fsanitize=fuzzer-no-link"
FUZZ_CXXFLAGS="$SANITIZER_FLAGS $COV_FLAGS $DEBUG_FLAGS -O1 $CXXSTD"
objs_of() {
  local list="" src
  for src in "$@"; do list="$list $OUT/fuzz/$(echo "$src" | tr '/' '_').o"; done
  echo "$list"
}
# shellcheck disable=SC2086
for src in $CORE_SRCS $CARD_SRCS $TEX_SRCS $DL_SRCS $PAD_SRCS lib/dolphin/os/OSUtf.cpp lib/dolphin/thp/THPDec.cpp; do
  $CXX $FUZZ_CXXFLAGS -c "$SRC/$src" -o "$(objs_of "$src" | tr -d ' ')"
done
# shellcheck disable=SC2086
CORE_OBJS="$(objs_of $CORE_SRCS)"
# shellcheck disable=SC2086
CARD_OBJS="$(objs_of $CARD_SRCS) $CORE_OBJS"
# shellcheck disable=SC2086
TEX_OBJS="$(objs_of $TEX_SRCS) $CORE_OBJS"
# shellcheck disable=SC2086
DL_OBJS="$(objs_of $DL_SRCS) $CORE_OBJS"
# shellcheck disable=SC2086
PAD_OBJS="$(objs_of $PAD_SRCS) $CORE_OBJS"
UTF_OBJ="$(objs_of lib/dolphin/os/OSUtf.cpp)"
THP_OBJS="$(objs_of lib/dolphin/thp/THPDec.cpp) $CORE_OBJS"
$CXX $SANITIZER_FLAGS $DEBUG_FLAGS -c "$SRC/mayhem/lsan_off.cc" -o "$OUT/fuzz/lsan_off.o"
$CC $SANITIZER_FLAGS $DEBUG_FLAGS -c "$STANDALONE_FUZZ_MAIN" -o "$OUT/fuzz/standalone_main.o"

# 2) Harnesses: libFuzzer binary + standalone reproducer each.
# The CARD harnesses embed mayhem/harnesses/card_base.raw (a 6-block card image made once with
# aurora_card_raw_insert, see card_checksums.hpp) as a C byte list, generated here into the build dir.
od -An -v -tx1 "$SRC/mayhem/harnesses/card_base.raw" | sed 's/ *\([0-9a-f][0-9a-f]\)/0x\1,/g' \
  > "$OUT/fuzz/card_base.inc"
for h in fuzz_card_raw fuzz_card_gci fuzz_card_raw_tools fuzz_os_utf fuzz_thp_video fuzz_texture_dds_png \
  fuzz_gx_dl fuzz_input_profiles; do
  $CXX $FUZZ_CXXFLAGS -I"$OUT/fuzz" -c "$SRC/mayhem/harnesses/$h.cpp" -o "$OUT/fuzz/$h.o"
  case "$h" in
    fuzz_os_utf) objs="$UTF_OBJ"; libs="" ;;
    fuzz_thp_video) objs="$THP_OBJS"; libs="$LIBS" ;;
    fuzz_texture_dds_png) objs="$TEX_OBJS"; libs="$LIBS -lpng" ;;
    fuzz_gx_dl) objs="$DL_OBJS"; libs="$LIBS" ;;
    fuzz_input_profiles) objs="$PAD_OBJS"; libs="$LIBS $ABSL_LIBS" ;;
    *) objs="$CARD_OBJS"; libs="$LIBS" ;;
  esac
  # shellcheck disable=SC2086
  $CXX $SANITIZER_FLAGS $DEBUG_FLAGS $LIB_FUZZING_ENGINE "$OUT/fuzz/$h.o" $objs "$OUT/fuzz/lsan_off.o" $libs \
    -o "$SRC/$h"
  # shellcheck disable=SC2086
  $CXX $SANITIZER_FLAGS $COV_FLAGS $DEBUG_FLAGS "$OUT/fuzz/standalone_main.o" "$OUT/fuzz/$h.o" $objs "$OUT/fuzz/lsan_off.o" \
    $libs -o "$SRC/$h-standalone"
done

# 3) Upstream's own unit tests, NORMAL flags (no sanitizers/SanCov), each linked against the system
#    googletest from the same sources tests/CMakeLists.txt gives that executable:
#      io_tests, input_tests, time_tests, os_time_tests, os_utf_tests, os_alloc_tests, lru_cache_tests,
#      gx_fifo_tests (GX FIFO encode/decode round trips + gx_dl_test.cpp, which tests the fuzzed dl.cpp),
#      gx_texture_cache_tests (lib/gx/texture.cpp against upstream's GPU stubs; links the prebuilt Dawn
#      library only because the stubs construct empty wgpu:: handles), render_worker_tests.
#    The other suites link aurora::gx/aurora::vi/aurora::pad/aurora::kpad/aurora::dvd, i.e. the full
#    renderer and the Dawn runtime (see test.sh).
TRACY_DIR=/opt/toolchains/deps/tracy-0.14.1
TEST_CXXFLAGS="-O1 $COVERAGE_FLAGS -std=c++20 -DAURORA -DTARGET_PC=1 -I$SRC/include -I$SRC/lib -I$FMT_DIR/include"
TEST_CXXFLAGS="$TEST_CXXFLAGS -I$SDL_DIR/include"
TESTS_TO_BUILD="${TESTS_TO_BUILD:-io_tests input_tests time_tests os_time_tests os_utf_tests os_alloc_tests lru_cache_tests gx_fifo_tests gx_texture_cache_tests render_worker_tests}"
build_test() {
  local name="$1"; shift
  case " $TESTS_TO_BUILD " in *" $name "*) ;; *) return 0 ;; esac
  # shellcheck disable=SC2086
  $CXX $TEST_CXXFLAGS "$@" -lgtest_main -lgtest -pthread -o "$OUT/tests/$name"
}
build_test io_tests tests/io_test.cpp lib/card/FileIO.cpp lib/io.cpp $SDL_LIBS
build_test input_tests tests/input_binding_test.cpp tests/input_router_test.cpp tests/text_input_test.cpp \
  lib/input/binding.cpp lib/input/names.cpp lib/input/capture.cpp lib/input/router.cpp \
  lib/input/source_state.cpp $SDL_LIBS
build_test time_tests tests/time_test.cpp lib/time.cpp
build_test os_time_tests tests/os_time_test.cpp tests/os_time_test_stubs.cpp lib/time.cpp \
  lib/dolphin/os/OSTime.cpp "$FMT_DIR/lib/libfmt.a"
build_test os_utf_tests tests/os_utf_test.cpp lib/dolphin/os/OSUtf.cpp
build_test os_alloc_tests tests/os_alloc_test.cpp tests/os_test_globals.cpp lib/dolphin/os/OSAlloc.cpp \
  lib/logging.cpp "$FMT_DIR/lib/libfmt.a"
build_test lru_cache_tests tests/lru_cache_test.cpp $ABSL_LIBS
GX_API_SRCS=""
for f in GXBump GXCull GXCpu2Efb GXDispList GXDraw GXExtra GXFifo GXFrameBuffer GXGeometry GXGet GXLighting \
  GXManage GXAurora GXPerf GXPixel GXTev GXTexture GXTransform GXVert; do
  GX_API_SRCS="$GX_API_SRCS lib/dolphin/gx/$f.cpp"
done
# shellcheck disable=SC2086
build_test gx_fifo_tests -I"$SRC/lib/dolphin/gx" -I"$DAWN_DIR/include" -I"$TRACY_DIR/src/public" \
  tests/gx_fifo_test.cpp tests/gx_test_stubs.cpp $GX_API_SRCS lib/gx/fifo.cpp lib/gx/command_processor.cpp \
  lib/gx/readback.cpp lib/gx/regs.cpp lib/gfx/readback/readback.cpp lib/thread.cpp lib/gx/attr_fmt.cpp \
  lib/gx/dl.cpp tests/gx_dl_test.cpp tests/gx_readback_test.cpp "$FMT_DIR/lib/libfmt.a" -lxxhash \
  $ABSL_LIBS $SDL_LIBS
build_test render_worker_tests -I"$TRACY_DIR/src/public" tests/render_worker_test.cpp tests/thread_test.cpp \
  lib/gfx/render_worker.cpp lib/thread.cpp $SDL_LIBS
build_test gx_texture_cache_tests -I"$DAWN_DIR/include" -I"$TRACY_DIR/src/public" tests/gx_texture_cache_test.cpp \
  tests/gx_texture_cache_test_stubs.cpp lib/gx/texture.cpp "$FMT_DIR/lib/libfmt.a" -lxxhash $ABSL_LIBS \
  "$DAWN_DIR/lib/libwebgpu_dawn.a" $SDL_LIBS -ldl
