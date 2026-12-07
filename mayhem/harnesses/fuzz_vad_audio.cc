// Fuzz the llama-funasr-vad pipeline (funasr-vad/funasr-vad.cpp main): an untrusted audio file
// (WAV/MP3/FLAC, any rate/channels/bit depth) decoded by miniaudio to 16 kHz mono, then fbank80 +
// LFR + CMVN + the FSMN encoder graph + the E2EVadModel state machine in funasr_vad.h, run
// against the real fsmn-vad.gguf. The input's last byte picks max_seg_ms (VAD_MAXSEG). Reaches upstream fix 72e7e2b (empty fbank for short audio).
#define FUNASR_AUDIO_IMPLEMENTATION
#include "funasr_audio.h"
#include "funasr_vad.h"
#include "fuzz_common.h"
#include <utility>
#include <vector>

static std::string g_model;

extern "C" int LLVMFuzzerInitialize(int *, char ***) {
  g_model = vad_model_path();
  ggml_log_set([](ggml_log_level, const char *, void *) {}, nullptr);  // quiet; same for every input
  return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  if (size == 0) return 0;  // no audio file and no max_seg byte (an empty file never decodes)
  std::string path = write_scratch(data, size, ".wav");
  std::vector<float> wav;
  bool ok = funasr_load_audio_16k_mono(path.c_str(), wav);
  if (!ok) return 0;  // the CLI stops here too ("read audio failed")
  // Speed cap: 61 s of decoded audio, just past the VAD's 60 s silence-schedule step
  // (t%CHUNK==0, CHUNK = 6000 frames, needs >= 960400 samples), so every branch of the state
  // machine is reachable. The graph cost grows linearly with the clip (61 s: about 2 s/exec), so
  // the cap only bounds the cost of the rare inputs that decode that long (a compressed or 8 kHz
  // file of a few hundred KB).
  const size_t kMaxSamples = 61 * 16000;
  if (wav.size() > kMaxSamples) wav.resize(kMaxSamples);
  // max_seg_ms (VAD_MAXSEG) from the last byte. That byte is also the file's last byte; the
  // decoders stop at the data chunk's end, so existing seeds and corpus stay valid audio.
  int max_seg_ms = max_seg_ms_from(data[size - 1]);
  std::vector<std::pair<int, int>> segs;
  funasr_vad_segments(g_model, wav, max_seg_ms, segs, 1);
  return 0;
}
