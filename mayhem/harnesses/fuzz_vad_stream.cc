// Fuzz the sensevoice-server WebSocket /v1/realtime streaming VAD (VadStream in
// sensevoice-server.cpp, a separate incremental copy of the FSMN-VAD pipeline): PCM16 audio arrives
// in client-chosen chunk sizes and the session interleaves step_all / trim_after_segment /
// open_window / finalize+clear, as WsSession does. Runs against the real fsmn-vad.gguf.
//
// Input: the last byte picks max_seg_ms (--vad-maxseg, fuzz_common.h); the bytes before it are
// a sequence of commands, one opcode byte each:
//   op%4 == 0: append (next byte + 1) * 32 PCM16 samples taken from the following bytes
//              (input_audio_buffer.append; WsSession feeds samples to the VAD as they arrive)
//   op%4 == 1: step_all(), then trim_after_segment() after each VAD_SEGMENT event
//              (WsSession::on_audio)
//   op%4 == 2: open_window() while in speech (partial-transcript window)
//   op%4 == 3: the next byte picks a session event, as WsSession handles it:
//              %3 == 0 commit (finalize() + trim_after_segment()), %3 == 1 clear (clear()),
//              %3 == 2 idle-slot timeout (finalize() + clear())
// The stream is finalized at the end (finalize_all).
//
// The model is loaded once in LLVMFuzzerInitialize (the weights are read-only after load). Every
// input starts from a freshly-loaded state: clear() resets the audio/feature caches and the state
// machine, and recompute() restores the acc-derived end-silence thresholds that load() computes.
#define main sensevoice_server_main
#include "sensevoice-server.cpp"
#undef main
#include "fuzz_common.h"

static VadStream *g_vad;

extern "C" int LLVMFuzzerInitialize(int *, char ***) {
  ggml_log_set([](ggml_log_level, const char *, void *) {}, nullptr);
  g_vad = new VadStream;
  g_vad->nthreads = 1;
  g_vad->max_seg_ms = 30000;  // the server's --vad-maxseg default; set per input below
  if (!g_vad->load(vad_model_path().c_str())) abort();  // the baked-in model must load
  return 0;
}

static void step_and_trim(VadStream &v) {
  for (auto &e : v.step_all())
    if (e.type == VAD_SEGMENT) (void)v.trim_after_segment();
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  if (size == 0) return 0;
  VadStream &v = *g_vad;
  // --vad-maxseg from the last byte; max_seg is derived from it the way load() does
  // (sensevoice-server.cpp: (ms>0?ms:60000)/FR, min 1), since load() is the only place that does.
  v.max_seg_ms = max_seg_ms_from(data[--size]);
  v.max_seg = (v.max_seg_ms > 0 ? v.max_seg_ms : 60000) / v.FR;
  if (v.max_seg < 1) v.max_seg = 1;
  v.clear();
  v.recompute();
  size_t pos = 0, total = 0;
  // Speed cap: at most 10 s of audio per input (raw PCM16 costs 2 bytes a sample, so 10 s is
  // already a 320 KB input). It leaves one branch unreached: the 60 s silence-schedule step
  // (t%CHUNK==0, CHUNK = 6000 frames) in step_all() and the recompute() tiers above acc<=10000.
  // Forced splits stay reachable through the input-chosen max_seg_ms. An input-driven repeat
  // opcode that reached 60 s cut throughput 16x (libFuzzer learns the opcode, then most inputs
  // are 61 s streams), so it was not kept.
  const size_t kMaxSamples = 10 * 16000;
  std::vector<float> chunk;
  while (pos < size) {
    uint8_t op = data[pos++];
    switch (op % 4) {
      case 0: {
        if (pos >= size) break;
        size_t n = ((size_t)data[pos++] + 1) * 32;
        n = std::min(n, (size - pos) / 2);
        n = std::min(n, kMaxSamples - total);
        chunk.resize(n);
        for (size_t i = 0; i < n; i++) {
          int16_t s = (int16_t)(data[pos + 2 * i] | (data[pos + 2 * i + 1] << 8));
          chunk[i] = s / 32768.0f;
        }
        pos += 2 * n;
        total += n;
        if (n) v.feed(chunk.data(), n);
        break;
      }
      case 1:
        step_and_trim(v);
        break;
      case 2:
        if (v.in_speech()) { int s = 0, e = 0; v.open_window(s, e); }
        break;
      case 3: {
        if (pos >= size) break;
        uint8_t ev = data[pos++] % 3;
        if (ev == 1) { v.clear(); break; }
        (void)v.finalize();
        if (ev == 0) (void)v.trim_after_segment();
        else v.clear();
        break;
      }
    }
  }
  (void)v.finalize();
  (void)v.trim_after_segment();
  return 0;
}
