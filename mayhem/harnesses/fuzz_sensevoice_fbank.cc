// Fuzz the llama-funasr-sensevoice CLI front end (funasr-sensevoice/funasr-sensevoice.cpp main,
// `-a <audio>` path): an untrusted audio file (WAV/MP3/FLAC, any rate/channels/bit depth)
// decoded by miniaudio to 16 kHz mono, then compute_fbank() (fbank80 + LFR 7/6 -> T x 560), the
// exact features main() hands to the SAN-M encoder. The encoder + CTC head need a SenseVoice
// GGUF and are not run here; compute_fbank() needs no model.
#define main sensevoice_main
#include "funasr-sensevoice.cpp"
#undef main
#include "fuzz_common.h"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  std::string path = write_scratch(data, size, ".wav");
  std::vector<float> wav;
  bool ok = funasr_load_audio_16k_mono(path.c_str(), wav);
  if (!ok) return 0;  // main() stops here too ("read audio failed")
  // Speed cap (same as the VAD targets): the fbank cost grows linearly with the clip length.
  if (wav.size() > 10 * 16000) wav.resize(10 * 16000);
  int t = 0;
  std::vector<float> fb = compute_fbank(wav, t);
  // main() passes (fb, t) to the encoder as a t x (LFR_M*NMEL) matrix; touch it like the encoder.
  volatile float sink = 0;
  for (size_t i = 0; i < fb.size(); i++) sink = sink + fb[i];
  (void)sink;
  return 0;
}
