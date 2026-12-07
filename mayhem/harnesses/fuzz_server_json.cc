// Fuzz the sensevoice-server WebSocket /v1/realtime message parsing (server_utils.h), as
// RtSession does in sensevoice-server.cpp: json_field(msg,"type"); session -> turn_detection ->
// type; json_field(msg,"audio") -> base64_decode; and json_str/json_escape on the way back out.
#include "server_utils.h"
#include <cstdint>
#include <string>
#include <vector>

using namespace funasr_server;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  std::string msg(reinterpret_cast<const char *>(data), size);
  std::string type = json_field(msg, "type");
  std::string sess = json_field(msg, "session");
  std::string td = json_field(sess, "turn_detection");
  std::string td_type = json_field(td, "type");
  std::string b64 = json_field(msg, "audio");
  std::string raw;
  if (base64_decode(b64, raw)) {
    // Round-trip the decoded bytes back through the JSON writer (used for every response).
    (void)json_str(raw);
  }
  std::vector<TranscriptSegment> segs;
  TranscriptSegment seg{};
  seg.text = type + td_type;
  seg.start_ms = (int)(size * 7);
  seg.end_ms = (int)(size * 13);
  segs.push_back(seg);
  (void)format_verbose_segments(segs);
  (void)format_subtitles(segs, size & 1);
  return 0;
}
