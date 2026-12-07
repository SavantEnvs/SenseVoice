// Fuzz FSMN-VAD model loading (llama-funasr-vad -m <model.gguf>): the untrusted GGUF file goes
// through ggml's gguf_init_from_file, the vad.* metadata reads, the required-tensor validation
// added in upstream fix 72e7e2b, and the graph built from the file's dims, then runs on a fixed
// 1 s synthetic clip. Seed: the real fsmn-vad.gguf.
#include "funasr_vad.h"
#include "fuzz_common.h"
#include <cmath>
#include <utility>
#include <vector>

static std::vector<float> g_wav;

extern "C" int LLVMFuzzerInitialize(int *, char ***) {
  // Deterministic 1 s "speech-like" clip: amplitude-modulated harmonics plus an LCG noise floor.
  g_wav.resize(16000);
  uint32_t s = 12345;
  for (size_t i = 0; i < g_wav.size(); i++) {
    double t = i / 16000.0;
    double env = 0.5 + 0.5 * sin(2 * M_PI * 3.0 * t);
    double v = env * (0.3 * sin(2 * M_PI * 220 * t) + 0.2 * sin(2 * M_PI * 440 * t) + 0.1 * sin(2 * M_PI * 880 * t));
    s = s * 1103515245u + 12345u;
    v += ((s >> 16) / 65536.0 - 0.5) * 0.02;
    g_wav[i] = (float)v;
  }
  ggml_log_set([](ggml_log_level, const char *, void *) {}, nullptr);
  return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  std::string path = write_scratch(data, size, ".gguf");
  std::vector<std::pair<int, int>> segs;
  funasr_vad_segments(path, g_wav, 30000, segs, 1);
  return 0;
}
