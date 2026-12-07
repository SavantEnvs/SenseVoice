// Shared helpers for the SenseVoice FSMN-VAD harnesses.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <sys/mman.h>
#include <unistd.h>

// The real FunAudioLLM/fsmn-vad-GGUF model, baked into the image read-only by mayhem/Dockerfile.
// SENSEVOICE_VAD_GGUF overrides it (e.g. to run a -standalone reproducer outside the image).
static inline std::string vad_model_path() {
  const char *p = getenv("SENSEVOICE_VAD_GGUF");
  return p && *p ? p : "/opt/toolchains/deps/fsmn-vad-gguf-6840bae/fsmn-vad.gguf";
}

// funasr_audio.h / funasr_vad_segments() only read from a file path, so the input is staged in
// one memfd per process (memfd_create), rewritten in place on every input and opened by the code
// under test through /proc/self/fd/<n>. Nothing is left on disk: an input that aborts the process
// (a GGML_ABORT, a sanitizer report) cannot leave a scratch file behind to fill $TMPDIR, and no
// state outlives the input except the memfd's (truncated) contents. The suffix is unused: miniaudio
// and gguf both probe the content, not the name.
static inline std::string write_scratch(const uint8_t *data, size_t size, const char *suffix) {
  (void)suffix;
  static int fd = -1;
  if (fd < 0) {
    fd = memfd_create("sensevoice-fuzz", 0);
    if (fd < 0) { perror("memfd_create"); abort(); }
  }
  if (ftruncate(fd, 0) != 0) { perror("ftruncate"); abort(); }
  size_t off = 0;
  while (off < size) {
    ssize_t w = pwrite(fd, data + off, size - off, (off_t)off);
    if (w <= 0) { perror("pwrite"); abort(); }
    off += (size_t)w;
  }
  return "/proc/self/fd/" + std::to_string(fd);
}

// max_seg_ms (VAD_MAXSEG for llama-funasr-vad, --vad-maxseg for sensevoice-server) chosen by the
// input's last byte, so the forced-split branches (segment longer than max_seg frames) are reachable
// within a short clip. Both callers take the value through atoi() unchecked; 0 selects the model
// default (60000 ms), 255 the CLI/server default (30000 ms), anything else b*20 ms (20..5080 ms).
static inline int max_seg_ms_from(uint8_t b) {
  if (b == 0) return 0;
  if (b == 255) return 30000;
  return (int)b * 20;
}

