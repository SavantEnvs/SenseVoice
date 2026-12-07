#!/usr/bin/env bash
# mayhem/build.sh — build the SenseVoice ggml runtime (runtime/llama.cpp) fuzz harnesses and its
# test binaries. Runs in the commit image as `mayhem` in /mayhem; re-runnable and offline: the
# pinned llama.cpp (ggml + gguf) that upstream's CMake would FetchContent, and the fsmn-vad.gguf
# model, are baked into /opt/toolchains/deps by mayhem/Dockerfile.
set -euo pipefail
[ -n "${SOURCE_DATE_EPOCH:-}" ] || unset SOURCE_DATE_EPOCH

: "${SANITIZER_FLAGS=-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer}"
: "${DEBUG_FLAGS:=-g -gdwarf-3}"
: "${CC:=clang}" ; : "${CXX:=clang++}" ; : "${LIB_FUZZING_ENGINE:=-fsanitize=fuzzer}"
: "${MAYHEM_JOBS:=$(nproc)}"
: "${COVERAGE_FLAGS=}"
: "${SRC:=/mayhem}"
: "${STANDALONE_FUZZ_MAIN:=/opt/mayhem/StandaloneFuzzTargetMain.c}"
export SANITIZER_FLAGS DEBUG_FLAGS CC CXX LIB_FUZZING_ENGINE MAYHEM_JOBS COVERAGE_FLAGS

LLAMA_SRC=/opt/toolchains/deps/llama.cpp-8086439/src
RT="$SRC/runtime/llama.cpp"
OUT="$SRC/mayhem/build"          # gitignored (upstream .gitignore: `build`)
cd "$SRC"

# Common CMake options: offline FetchContent from the baked llama.cpp, portable CPU code
# (GGML_NATIVE=OFF: no -march=native, the fuzz hosts differ from the build host), no OpenMP.
CMAKE_COMMON=(-DFETCHCONTENT_SOURCE_DIR_LLAMA="$LLAMA_SRC" -DFETCHCONTENT_FULLY_DISCONNECTED=ON
  -DGGML_NATIVE=OFF -DGGML_OPENMP=OFF -DLLAMA_BUILD_COMMON=OFF -DLLAMA_CURL=OFF)

# 1) Sanitized + coverage-instrumented ggml (the gguf parser and graph ops are fuzzed code).
# Two UBSan checks are relaxed for the ggml library only (ASan and the rest of UBSan stay on and
# halting, and the funasr code compiled into the harness keeps every check):
#  - pointer-overflow: ggml.c incr_ptr_aligned() offsets a NULL base in no_alloc contexts on EVERY
#    graph build (ggml.c:7106), so the VAD target would abort on every valid input;
#  - enum: gguf.cpp reads the on-disk type tag straight into `enum gguf_type` and validates it after
#    (gguf.cpp:571), so nearly every mutated GGUF aborts before the parser's own check;
#  - function: ggml-cpu calls its vec_dot kernels through a pointer of a different (const-qualified)
#    function type (ggml-cpu.c:1234) on every matmul.
FZ_FLAGS="$SANITIZER_FLAGS $DEBUG_FLAGS -fsanitize=fuzzer-no-link -fno-sanitize=pointer-overflow,enum,function"
cmake -S "$RT" -B "$OUT/fuzz" -DCMAKE_BUILD_TYPE=RelWithDebInfo "${CMAKE_COMMON[@]}" \
  -DCMAKE_C_FLAGS="$FZ_FLAGS" -DCMAKE_CXX_FLAGS="$FZ_FLAGS" \
  -DCMAKE_C_FLAGS_RELWITHDEBINFO="-O1" -DCMAKE_CXX_FLAGS_RELWITHDEBINFO="-O1"
cmake --build "$OUT/fuzz" -j"$MAYHEM_JOBS" --target ggml ggml-base ggml-cpu
GGML_LIBS=()
for l in ggml ggml-cpu ggml-base; do
  GGML_LIBS+=("$(find "$OUT/fuzz" -name "lib$l.a" -print -quit)")
done
INC=(-I"$RT/funasr-common" -I"$RT/sensevoice-server" -I"$RT/funasr-sensevoice" -I"$LLAMA_SRC/ggml/include" -I"$SRC/mayhem/harnesses")

# 2) Harnesses: libFuzzer binary + run-once standalone reproducer each.
CXXF=(-std=c++17 -O1 $SANITIZER_FLAGS $DEBUG_FLAGS)
$CXX "${CXXF[@]}" -c "$SRC/mayhem/lsan_off.cc" -o "$OUT/lsan_off.o"
$CC $SANITIZER_FLAGS $DEBUG_FLAGS -c "$STANDALONE_FUZZ_MAIN" -o "$OUT/standalone_main.o"
for h in fuzz_vad_audio fuzz_vad_gguf fuzz_server_json fuzz_vad_stream fuzz_sensevoice_fbank; do
  libs=()
  case "$h" in fuzz_vad_*|fuzz_sensevoice_*) libs=(-Wl,--start-group "${GGML_LIBS[@]}" -Wl,--end-group) ;; esac
  $CXX "${CXXF[@]}" -fsanitize=fuzzer-no-link "${INC[@]}" -c "$SRC/mayhem/harnesses/$h.cc" -o "$OUT/$h.o"
  $CXX "${CXXF[@]}" $LIB_FUZZING_ENGINE "$OUT/$h.o" "$OUT/lsan_off.o" "${libs[@]}" -lpthread -lm -ldl -o "$SRC/$h"
  $CXX "${CXXF[@]}" "$OUT/standalone_main.o" "$OUT/$h.o" "$OUT/lsan_off.o" "${libs[@]}" -lpthread -lm -ldl \
    -o "$SRC/$h-standalone"
done

# 3) Upstream's own build with NORMAL flags for the functional suite (test.sh only runs it).
cmake -S "$RT" -B "$OUT/test" -DCMAKE_BUILD_TYPE=Release "${CMAKE_COMMON[@]}" \
  -DCMAKE_C_FLAGS="$COVERAGE_FLAGS" -DCMAKE_CXX_FLAGS="$COVERAGE_FLAGS"
cmake --build "$OUT/test" -j"$MAYHEM_JOBS" --target llama-funasr-vad server-utils-test sensevoice-server
