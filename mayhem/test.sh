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

# Runs what mayhem/build.sh built in mayhem/build/test with upstream's normal flags:
#  1. upstream's server-utils-test (ctest `server-utils`): JSON field extraction, base64, escaping,
#     subtitle formatting asserts; passes iff it exits 0 with no "FAIL line" output.
#  2. llama-funasr-vad on upstream's tests/sample.wav vs a golden segment list (mayhem/golden/).
#  3. llama-funasr-vad on a 300-sample clip (shorter than one fbank frame): must succeed with no
#     segments and report "0 segments" (upstream fix 72e7e2b).
#  4. upstream's model-free server contract suite (tests/run_server_contract.sh, which upstream CI runs
#     after ctest): 6 checks of sensevoice-server's CLI (help text, --max-connections parsing and
#     bound 1..128, --max-audio-seconds bound 1..3600); each PASS/FAIL line is counted.
B="$SRC/mayhem/build/test"
VAD_GGUF=/opt/toolchains/deps/fsmn-vad-gguf-6840bae/fsmn-vad.gguf
for f in "$B/tests/server-utils-test" "$B/bin/llama-funasr-vad" "$VAD_GGUF"; do
  [ -e "$f" ] || { echo "missing $f (mayhem/build.sh must build it)" >&2; emit_ctrf "funasr-runtime" 0 1; exit 1; }
done
pass=0; fail=0
ok(){ echo "PASS $1"; pass=$((pass+1)); }
ko(){ echo "FAIL $1"; fail=$((fail+1)); }

out=$("$B/tests/server-utils-test" 2>&1); rc=$?
if [ $rc -eq 0 ] && ! printf "%s" "$out" | grep -q "FAIL line"; then ok server-utils; else ko server-utils; printf '%s\n' "$out"; fi

got=$("$B/bin/llama-funasr-vad" -m "$VAD_GGUF" -a "$SRC/runtime/llama.cpp/tests/sample.wav" 2>/dev/null)
if [ -n "$got" ] && [ "$got" = "$(cat "$SRC/mayhem/golden/vad_sample.txt")" ]; then ok vad-sample
else ko vad-sample; echo "  expected: $(tr '\n' ' ' < "$SRC/mayhem/golden/vad_sample.txt")"; echo "  got: $(printf %s "$got" | tr '\n' ' ')"; fi

err=$("$B/bin/llama-funasr-vad" -m "$VAD_GGUF" -a "$SRC/mayhem/golden/short_300.wav" 2>&1 >/dev/null); rc=$?
if [ $rc -eq 0 ] && printf '%s' "$err" | grep -q "\[vad\] 0 segments"; then ok vad-short-audio; else ko vad-short-audio; printf '%s\n' "$err"; fi

out=$(BIN_DIR="$B/bin" timeout 300 bash "$SRC/runtime/llama.cpp/tests/run_server_contract.sh" 2>&1); rc=$?
printf '%s\n' "$out"
cp=$(printf '%s\n' "$out" | grep -c '^ *PASS ') ; cf=$(printf '%s\n' "$out" | grep -c '^ *FAIL ')
pass=$((pass+cp)); fail=$((fail+cf))
# The suite must have run all 6 checks and agree with its own exit status.
if [ "$cp" -ne 6 ] || [ $rc -ne 0 ]; then [ "$cf" -gt 0 ] || ko "server-contract (rc=$rc, $cp/6 passed)"; fi

emit_ctrf "funasr-runtime" "$pass" "$fail"
