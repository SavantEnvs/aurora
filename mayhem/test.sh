#!/usr/bin/env bash
#
# mayhem/test.sh — RUN this repo's OWN functional test suite (already built by mayhem/build.sh).
# exit 0 = pass. EDIT per repo. PATCH-grade oracle: after an agent patches the source, the grader
# rebuilds (build.sh) then runs this. DELETE this file if the repo has no meaningful tests.
#
# IMPORTANT:
#  * Must assert BEHAVIOR/OUTPUT, not just exit status. The oracle has to check asserted values /
#    golden-output diffs / known-answer results — so a PATCH that "fixes" a bug by making the program
#    exit(0) (or any no-op) FAILS here. Running inputs and checking only "exit 0 / didn't crash" is
#    NOT a functional test (it's trivially reward-hackable) — use the project's real assertion suite.
#  * Do NOT build here — mayhem/build.sh already compiled the test suite (with the project's normal
#    flags). This script only RUNS the pre-built tests and reports counts. If the test runner is
#    missing, that's a build.sh bug — fail loudly rather than silently rebuilding.
#  * REQUIRED OUTPUT — a CTRF (https://ctrf.io) summary so Mayhem/the PATCH grader reads the counts:
#      - writes a CTRF JSON report to ${CTRF_REPORT:-$SRC/ctrf-report.json}, and
#      - prints a one-line `CTRF {...}` marker to stdout (same JSON, compact).
#    Only `results.summary` (with tests/passed/failed/pending/skipped/other) is required.
#    Use the emit_ctrf helper below; it computes tests = passed+failed+skipped and sets the exit
#    code (0 iff failed==0). Map your framework's output to passed/failed/skipped.
set -uo pipefail
[ -n "${SOURCE_DATE_EPOCH:-}" ] || unset SOURCE_DATE_EPOCH
: "${MAYHEM_JOBS:=$(nproc)}"   # build parallelism; env-overridable, falls back to nproc (use -j"$MAYHEM_JOBS")
cd "$SRC"

# emit_ctrf <tool> <passed> <failed> [skipped] [pending] [other]
# Writes a CTRF report (file + stdout `CTRF {...}` marker) and returns non-zero iff failed>0.
emit_ctrf() {
  local tool="$1" passed="$2" failed="$3" skipped="${4:-0}" pending="${5:-0}" other="${6:-0}"
  local tests=$(( passed + failed + skipped + pending + other ))
  cat > "${CTRF_REPORT:-$SRC/ctrf-report.json}" <<JSON
{
  "results": {
    "tool": { "name": "$tool" },
    "summary": {
      "tests": $tests,
      "passed": $passed,
      "failed": $failed,
      "pending": $pending,
      "skipped": $skipped,
      "other": $other
    }
  }
}
JSON
  printf 'CTRF {"results":{"tool":{"name":"%s"},"summary":{"tests":%d,"passed":%d,"failed":%d,"pending":%d,"skipped":%d,"other":%d}}}\n' \
    "$tool" "$tests" "$passed" "$failed" "$pending" "$skipped" "$other"
  [ "$failed" -eq 0 ]
}

# Runs upstream's gtest suites built by build.sh: every executable in tests/CMakeLists.txt that builds
# from its own sources. Not run, because each links the full renderer (aurora::gx + aurora::vi, i.e. the
# Dawn runtime, imgui and a window) or another full library target this build doesn't make:
#   pad_adapter_tests, input_profile_tests (aurora::pad/aurora::si + gx/vi), wpad_tests, wpad_pad_tests
#   (aurora::kpad + gx/vi), texture_replacement_streaming_tests, gfx_recording_tests, gfx_readback_tests,
#   present_target_tests, imgui_input_tests (aurora::gx + aurora::vi), dvd_tests (aurora::dvd, the Rust
#   nod library).
passed=0; failed=0; skipped=0
for t in io_tests input_tests time_tests os_time_tests os_utf_tests os_alloc_tests lru_cache_tests gx_fifo_tests gx_texture_cache_tests render_worker_tests; do
  bin="$SRC/mayhem/build/tests/$t"
  if [ ! -x "$bin" ]; then
    echo "missing $bin (run mayhem/build.sh)" >&2; failed=$((failed+1)); continue
  fi
  log=$(mktemp)
  (cd "$(mktemp -d)" && "$bin" --gtest_brief=0) >"$log" 2>&1
  rc=$?
  cat "$log"
  p=$(grep -c '^\[       OK \]' "$log" || true)
  # inline result lines end in "(<n> ms)"; the summary repeats names without it
  f=$(grep -cE '^\[  FAILED  \] .* \([0-9]+ ms\)$' "$log" || true)
  s=$(grep -cE '^\[  SKIPPED \] .* \([0-9]+ ms\)$' "$log" || true)
  if [ "$rc" -ne 0 ] && [ "$f" -eq 0 ]; then f=1; fi
  if [ "$p" -eq 0 ] && [ "$f" -eq 0 ]; then f=1; fi
  passed=$((passed+p)); failed=$((failed+f)); skipped=$((skipped+s))
  rm -f "$log"
done
emit_ctrf "gtest" "$passed" "$failed" "$skipped"
