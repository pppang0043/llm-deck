// 기기 단독 질문(solo.cpp)의 Arduino 없는 부분: 키 검사, 말소리 확인, WAV 머리, Claude 흐름(SSE) 풀기.
// 기기 없이 firmware/tests/solo_logic_test.cpp 로 시험한다. S31 idf/deck/main/claude_logic.h 를 옮겼다.
#pragma once

#include <ArduinoJson.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

// HTTP 머리글에 그대로 들어가므로 줄바꿈 같은 글자를 막는다 (영문, 숫자, -_ 로 된 20~200자). 빈 글은 지우기라 따로 본다
inline bool solo_key_ok(const char *key) {
  size_t n = key ? strlen(key) : 0;
  if (n < 20 || n > 200) return false;
  for (size_t i = 0; i < n; i++) {
    char c = key[i];
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) return false;
  }
  return true;
}

// 20ms(320샘플) 묶음의 RMS 가 바닥의 3배(최소 60)를 0.16초 이어서 넘으면 말소리가 있다 (S31 SpeechEnd 의 시작 판단과 같은 값).
// 말소리 없는 녹음은 받아쓰기에 올리지 않는다 (돈이 들고, 받아쓰기가 아무 말이나 지어낸다)
inline bool solo_has_speech(const int16_t *pcm, size_t samples) {
  float floor = -1;
  int frames = 0, run = 0;
  for (size_t at = 0; at + 320 <= samples; at += 320) {
    double sum = 0;
    for (size_t i = 0; i < 320; i++) sum += (double)pcm[at + i] * pcm[at + i];
    double mean = sum / 320, r = mean;
    for (int k = 0; k < 20 && mean > 0; k++) r = 0.5 * (r + mean / r);  // sqrt 없이
    float lvl = (float)r;
    if (++frames <= 10) {  // 듣자마자 말할 수 있어 첫 바닥값에 한도를 둔다
      if (lvl > 100) lvl = 100;
      floor = floor < 0 || lvl < floor ? lvl : floor;
      continue;
    }
    floor = floor * 1.002f < lvl ? floor * 1.002f : lvl;
    float need = floor * 3 > 60 ? floor * 3 : 60;
    run = lvl > need ? run + 1 : 0;
    if (run >= 8) return true;
  }
  return false;
}

// 16kHz 16bit 모노 PCM 앞에 붙이는 WAV 머리 44바이트 (리틀 엔디언 기기 기준)
inline void solo_wav_header(uint8_t out[44], uint32_t bytes) {
  const uint32_t riff = 36 + bytes, fmt_len = 16, rate = 16000, byte_rate = 32000;
  const uint16_t pcm = 1, ch = 1, align = 2, bits = 16;
  memcpy(out, "RIFF", 4);
  memcpy(out + 4, &riff, 4);
  memcpy(out + 8, "WAVEfmt ", 8);
  memcpy(out + 16, &fmt_len, 4);
  memcpy(out + 20, &pcm, 2);
  memcpy(out + 22, &ch, 2);
  memcpy(out + 24, &rate, 4);
  memcpy(out + 28, &byte_rate, 4);
  memcpy(out + 32, &align, 2);
  memcpy(out + 34, &bits, 2);
  memcpy(out + 36, "data", 4);
  memcpy(out + 40, &bytes, 4);
}

// 받은 바이트를 줄로 모아 "data:" 줄의 JSON 을 푼다. 글 조각은 on_text 로, 끝 이유와 오류는 칸에 남긴다
struct SoloSse {
  void (*on_text)(const char *text, void *ctx) = nullptr;
  void *ctx = nullptr;
  char line[2048];
  size_t len = 0;
  bool overflow = false;  // 너무 긴 줄은 버린다 (쓰는 이벤트는 1KB 아래다)
  char stop[24] = "";     // message_delta 의 stop_reason
  char error[48] = "";    // 흐름 안의 error 이벤트 종류 (overloaded_error 등)
  bool stopped = false;   // message_stop 을 받았다

  void data(const char *json) {
    JsonDocument doc;
    if (deserializeJson(doc, json)) return;
    const char *type = doc["type"] | "";
    if (strcmp(type, "content_block_delta") == 0) {
      const char *text = doc["delta"]["text"];
      if (text && strcmp(doc["delta"]["type"] | "", "text_delta") == 0 && on_text) on_text(text, ctx);
    } else if (strcmp(type, "message_delta") == 0) {
      const char *reason = doc["delta"]["stop_reason"];
      if (reason) snprintf(stop, sizeof(stop), "%s", reason);
    } else if (strcmp(type, "message_stop") == 0) {
      stopped = true;
    } else if (strcmp(type, "error") == 0) {
      snprintf(error, sizeof(error), "%s", doc["error"]["type"] | "error");
    }
  }

  void feed(const char *bytes, size_t n) {
    for (size_t i = 0; i < n; i++) {
      char c = bytes[i];
      if (c == '\n') {
        line[len] = 0;
        if (len && line[len - 1] == '\r') line[len - 1] = 0;
        if (!overflow && strncmp(line, "data:", 5) == 0) data(line + 5);
        len = 0;
        overflow = false;
      } else if (len + 1 < sizeof(line)) {
        line[len++] = c;
      } else {
        overflow = true;
      }
    }
  }
};
