#include "solo_logic.h"
#include <assert.h>
#include <math.h>
#include <string>
#include <vector>

static std::string got;
static void on_text(const char *text, void *) { got += text; }

int main() {
  assert(solo_key_ok("sk-ant-api03-abcdefghijklmnopqrstuvwxyz_0123456789"));
  assert(!solo_key_ok(""));
  assert(!solo_key_ok("short"));
  assert(!solo_key_ok("sk-abcdefghijklmnopqrstuvwxyz\r\nX-Evil: 1"));
  assert(!solo_key_ok(std::string(201, 'a').c_str()));

  // 조용한 소리(잡음 ±20)는 말소리가 아니고, 1초 동안 큰 소리가 섞이면 말소리다
  std::vector<int16_t> pcm(16000 * 3);
  for (size_t i = 0; i < pcm.size(); i++) pcm[i] = (int16_t)((i * 7919 % 41) - 20);
  assert(!solo_has_speech(pcm.data(), pcm.size()));
  for (size_t i = 16000; i < 32000; i++) pcm[i] = (int16_t)(3000 * sin(i * 0.12));
  assert(solo_has_speech(pcm.data(), pcm.size()));

  uint8_t wav[44];
  solo_wav_header(wav, 32000);
  assert(memcmp(wav, "RIFF", 4) == 0 && memcmp(wav + 36, "data", 4) == 0);
  uint32_t n;
  memcpy(&n, wav + 40, 4);
  assert(n == 32000);

  // 조각이 묶음 경계에서 잘려 와도 줄 단위로 푼다
  SoloSse sse;
  sse.on_text = on_text;
  const char *stream =
      "event: content_block_delta\r\ndata: {\"type\":\"content_block_delta\",\"delta\":{\"type\":\"text_delta\",\"text\":\"안녕\"}}\r\n\r\n"
      "data: {\"type\":\"content_block_delta\",\"delta\":{\"type\":\"thinking_delta\",\"thinking\":\"x\"}}\n"
      "data: {\"type\":\"content_block_delta\",\"delta\":{\"type\":\"text_delta\",\"text\":\"하세요\"}}\n"
      "data: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\"}}\n"
      "data: {\"type\":\"message_stop\"}\n";
  for (size_t i = 0; stream[i]; i += 7) sse.feed(stream + i, strnlen(stream + i, 7));
  assert(got == "안녕하세요");
  assert(strcmp(sse.stop, "end_turn") == 0 && sse.stopped && !sse.error[0]);

  SoloSse bad;
  const char *err = "data: {\"type\":\"error\",\"error\":{\"type\":\"overloaded_error\"}}\n";
  bad.feed(err, strlen(err));
  assert(strcmp(bad.error, "overloaded_error") == 0 && !bad.stopped);
  return 0;
}
