#include "solo.h"

#include <ArduinoJson.h>
#include <NetworkClientSecure.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_heap_caps.h>

#include "camera.h"
#include "link.h"
#include "mic.h"
#include "psram_json.h"
#include "solo_logic.h"

// S31 idf/deck/main/claude.cpp 와 같은 모델·설정 (companion/openai_stt.py 의 받아쓰기 모델도 같다)
#define CLAUDE_HOST "api.anthropic.com"
#define CLAUDE_MODEL "claude-sonnet-5-5"
#define MAX_TOKENS 300  // 짧은 답만. 화면과 비용을 작게
#define STT_HOST "api.openai.com"
#define STT_MODEL "gpt-4o-transcribe"
#define STT_BOUNDARY "llmdecks3sttboundary"
#define TIMEOUT_MS 15000      // 한 번 읽기를 기다리는 시간
#define DEADLINE_MS 40000     // Claude 답 하나 전체
// shortcut: 녹음은 20초까지 (PSRAM 640KB). 더 긴 질문이 필요하면 늘린다
#define RECORD_SAMPLES (MIC_SAMPLE_RATE * 20)
#define MIN_SAMPLES (MIC_SAMPLE_RATE / 2)  // 0.5초보다 짧은 녹음은 버린다

static Preferences prefs;
// 키는 부팅·저장 때(loop 태스크) NVS 에서 읽어 RAM 에 둔다. solo 태스크는 스택이 PSRAM 이라 플래시(NVS)를 읽으면
// cache_utils assert 로 죽는다 (2026-12-13 실물에서 한 번)
static char keys[2][208];
#define have_claude (keys[SOLO_CLAUDE][0] != 0)
#define have_openai (keys[SOLO_OPENAI][0] != 0)

struct Job {
  int16_t *pcm;  // nullptr 이면 녹음하거나(record_ms) 마지막 녹음을 다시 묻는다
  size_t samples;
  uint32_t release_ms;  // 녹음을 끝낸 때. 측정 기준
  int record_ms;
};
static QueueHandle_t jobs;
static volatile bool busy, recording;
static int16_t *rec;  // 녹음 중인 버퍼 (loop 태스크만 만진다)

static SemaphoreHandle_t view_lock;
static SoloView view;
static uint32_t view_version, view_seen;

static void show(const char *state, const char *q, const char *a, bool done) {
  xSemaphoreTake(view_lock, portMAX_DELAY);
  strlcpy(view.state, state, sizeof(view.state));
  if (q) strlcpy(view.q, q, sizeof(view.q));
  if (a) strlcpy(view.a, a, sizeof(view.a));
  view.done = done;
  view_version++;
  xSemaphoreGive(view_lock);
}

bool solo_poll(SoloView *out) {
  if (!view_lock || view_version == view_seen) return false;
  xSemaphoreTake(view_lock, portMAX_DELAY);
  *out = view;
  view_seen = view_version;
  xSemaphoreGive(view_lock);
  return true;
}

static void read_key(SoloKey which, char *out, size_t size) { strlcpy(out, keys[which], size); }

bool solo_set_key(SoloKey which, const char *key) {
  bool erase = !key[0];
  if (!erase && !solo_key_ok(key)) {
    Serial.printf("[solo] %s key rejected (format)\n", which == SOLO_CLAUDE ? "claude" : "openai");
    return false;
  }
  const char *name = which == SOLO_CLAUDE ? "claude" : "openai";
  bool ok = erase ? (prefs.remove(name) || !prefs.isKey(name)) : prefs.putString(name, key) == strlen(key);
  if (ok) strlcpy(keys[which], erase ? "" : key, sizeof(keys[which]));
  Serial.printf("[solo] %s key %s: %s\n", name, erase ? "erased" : "saved", ok ? "ok" : "failed");  // 값은 찍지 않는다
  return ok;
}

bool solo_ready() {
  return !link_pc_connected() && WiFi.status() == WL_CONNECTED && have_claude && have_openai && mic_present();
}

bool solo_recording() { return recording; }

// ---- 측정 ----
struct Mem {
  size_t internal, psram;
};
static Mem mem_now() { return {heap_caps_get_free_size(MALLOC_CAP_INTERNAL), heap_caps_get_free_size(MALLOC_CAP_SPIRAM)}; }
static void mem_low(Mem &low) {
  Mem m = mem_now();
  if (m.internal < low.internal) low.internal = m.internal;
  if (m.psram < low.psram) low.psram = m.psram;
}

// ---- HTTPS: 요청마다 연결 하나 (HTTP/1.0 이라 몸통이 조각(chunked)으로 오지 않고 서버가 닫을 때 끝난다) ----

static bool connect(NetworkClientSecure &c, const char *host) {
  c.useBuiltinCACertBundle();
  c.setHandshakeTimeout(TIMEOUT_MS / 1000);
  c.setTimeout(TIMEOUT_MS);
  IPAddress ip;
  uint32_t start = millis();
  bool resolved = WiFi.hostByName(host, ip);
  uint32_t dns_ms = millis() - start;
  if (resolved && c.connect(ip, 443, host, nullptr, nullptr, nullptr)) return true;
  Serial.printf("[solo] connect %s failed: dns %s %s in %u ms, total %u ms, internal free %u largest %u\n", host, resolved ? "ok" : "failed",
                ip.toString().c_str(), (unsigned)dns_ms, (unsigned)(millis() - start), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
  return false;
}

static bool send_all(NetworkClientSecure &c, const void *data, size_t len) { return c.write((const uint8_t *)data, len) == len; }

// 상태 줄과 머리글을 읽고 상태 코드를 돌려준다 (못 읽으면 0)
static int read_head(NetworkClientSecure &c) {
  String line = c.readStringUntil('\n');  // HTTP/1.1 200 OK
  int status = line.length() >= 12 ? line.substring(9, 12).toInt() : 0;
  for (;;) {
    String h = c.readStringUntil('\n');
    if (h.length() <= 1) break;
  }
  return status;
}

// 몸통을 서버가 닫을 때까지 읽어 feed 에 넘긴다. feed 가 false 면 그만 읽는다. 시간을 넘기면 false
template <class F>
static bool read_body(NetworkClientSecure &c, uint32_t deadline, F feed) {
  static char buf[1024];  // solo 태스크만 쓴다
  while ((int32_t)(deadline - millis()) > 0) {
    int a = c.available();
    if (a > 0) {
      int n = c.read((uint8_t *)buf, a < (int)sizeof(buf) ? a : sizeof(buf));
      if (n > 0 && !feed(buf, n)) return true;
    } else if (!c.connected()) {
      return true;
    } else {
      delay(10);
    }
  }
  return false;
}

// OpenAI 받아쓰기. 녹음은 PSRAM 에서 그대로 보낸다 (WAV 머리 44바이트만 붙인다)
static bool stt(const int16_t *pcm, size_t samples, char *text, size_t size, char *why, size_t why_size, uint32_t *upload_ms, Mem &low) {
  static const char head[] = "--" STT_BOUNDARY "\r\nContent-Disposition: form-data; name=\"model\"\r\n\r\n" STT_MODEL "\r\n"
                             "--" STT_BOUNDARY "\r\nContent-Disposition: form-data; name=\"language\"\r\n\r\nko\r\n"
                             "--" STT_BOUNDARY "\r\nContent-Disposition: form-data; name=\"response_format\"\r\n\r\njson\r\n"
                             "--" STT_BOUNDARY "\r\nContent-Disposition: form-data; name=\"file\"; filename=\"audio.wav\"\r\nContent-Type: audio/wav\r\n\r\n";
  static const char tail[] = "\r\n--" STT_BOUNDARY "--\r\n";
  uint8_t wav[44];
  solo_wav_header(wav, samples * 2);
  size_t total = sizeof(head) - 1 + sizeof(wav) + samples * 2 + sizeof(tail) - 1;
  char key[208];
  read_key(SOLO_OPENAI, key, sizeof(key));
  if (!key[0]) return snprintf(why, why_size, "no_key"), false;
  NetworkClientSecure c;
  bool ok = false;
  if (!connect(c, STT_HOST)) {
    snprintf(why, why_size, "connect");
  } else {
    mem_low(low);
    c.print("POST /v1/audio/transcriptions HTTP/1.0\r\nHost: " STT_HOST "\r\nAuthorization: Bearer ");
    c.print(key);  // 머리글을 나눠 써서 키가 다른 버퍼에 복사되지 않게 한다
    c.printf("\r\nContent-Type: multipart/form-data; boundary=" STT_BOUNDARY "\r\nContent-Length: %u\r\nConnection: close\r\n\r\n", (unsigned)total);
    if (!send_all(c, head, sizeof(head) - 1) || !send_all(c, wav, sizeof(wav)) || !send_all(c, pcm, samples * 2) || !send_all(c, tail, sizeof(tail) - 1)) {
      snprintf(why, why_size, "send");
    } else {
      *upload_ms = millis();
      mem_low(low);
      int status = read_head(c);
      static char body[2048];
      size_t got = 0;
      read_body(c, millis() + TIMEOUT_MS, [&](const char *data, int n) {
        size_t take = got + n < sizeof(body) - 1 ? n : sizeof(body) - 1 - got;
        memcpy(body + got, data, take);
        got += take;
        return got < sizeof(body) - 1;
      });
      body[got] = 0;
      JsonDocument doc(PSRAM_JSON);
      const char *heard = deserializeJson(doc, body) ? nullptr : doc["text"].as<const char *>();
      if (status == 200 && heard) {
        strlcpy(text, heard, size);
        ok = true;
      } else {
        snprintf(why, why_size, "http_%d %s", status, doc["error"]["type"] | "");
      }
    }
  }
  memset(key, 0, sizeof(key));
  c.stop();
  return ok;
}

#define ANSWER_MAX sizeof(SoloView::a)

struct Ask {
  char *answer;
  size_t len;
  uint32_t first_ms;
  const char *question;
  Mem *low;
};

static void on_text(const char *text, void *ctx) {
  Ask &ask = *(Ask *)ctx;
  if (!ask.first_ms) ask.first_ms = millis();
  size_t n = strlen(text);
  if (ask.len + n < ANSWER_MAX) {  // 조각을 통째로만 붙여 UTF-8 글자가 잘리지 않는다
    memcpy(ask.answer + ask.len, text, n);
    ask.len += n;
    ask.answer[ask.len] = 0;
  }
  mem_low(*ask.low);
  show("thinking", nullptr, ask.answer, false);
}

// Claude 에 묻고 답을 ask.answer 에 모은다. 실패 이유는 why
static void claude(Ask &ask, char *why, size_t why_size, uint32_t *tls_ms) {
  JsonDocument req(PSRAM_JSON);
  req["model"] = CLAUDE_MODEL;
  req["max_tokens"] = MAX_TOKENS;
  req["stream"] = true;
  req["thinking"]["type"] = "between_tools";  // 첫 글자를 앞당긴다
  req["output_config"]["effort"] = "low";
  req["fallbacks"] = "default";
  req["system"] = "작은 탁상 기기의 화면에 뜨는 답이다. 한국어로 한두 문장으로 짧게, 표나 기호 없이 답한다.";
  JsonObject message = req["messages"].add<JsonObject>();
  message["role"] = "user";
  message["content"] = ask.question;
  String body;
  serializeJson(req, body);
  char key[208];
  read_key(SOLO_CLAUDE, key, sizeof(key));
  if (!key[0]) return (void)snprintf(why, why_size, "no_key");
  NetworkClientSecure c;
  bool connected = connect(c, CLAUDE_HOST);
  *tls_ms = millis();
  mem_low(*ask.low);
  if (connected) {
    c.print("POST /v1/messages HTTP/1.0\r\nHost: " CLAUDE_HOST "\r\nx-api-key: ");
    c.print(key);
    c.printf("\r\nanthropic-version: 2026-10-21\r\nanthropic-beta: server-side-fallback-2026-07-01\r\ncontent-type: application/json\r\n"
             "Content-Length: %u\r\nConnection: close\r\n\r\n", (unsigned)body.length());
  }
  memset(key, 0, sizeof(key));
  if (!connected) return (void)snprintf(why, why_size, "connect");
  if (!send_all(c, body.c_str(), body.length())) return (void)snprintf(why, why_size, "send");
  int status = read_head(c);
  static SoloSse sse;  // 2KB 줄 버퍼. solo 태스크만 쓴다
  sse = SoloSse();
  sse.on_text = on_text;
  sse.ctx = &ask;
  if (status != 200) {
    static char err[1024];
    size_t got = 0;
    read_body(c, millis() + TIMEOUT_MS, [&](const char *data, int n) {
      size_t take = got + n < sizeof(err) - 1 ? n : sizeof(err) - 1 - got;
      memcpy(err + got, data, take);
      got += take;
      return got < sizeof(err) - 1;
    });
    err[got] = 0;
    JsonDocument doc(PSRAM_JSON);
    deserializeJson(doc, err);
    snprintf(why, why_size, "http_%d %s", status, doc["error"]["type"] | "");
    return;
  }
  bool in_time = read_body(c, millis() + DEADLINE_MS, [&](const char *data, int n) {
    sse.feed(data, n);
    return !sse.stopped && !sse.error[0];
  });
  if (sse.error[0]) snprintf(why, why_size, "stream %s", sse.error);
  else if (!in_time) snprintf(why, why_size, "timeout");
  else if (!sse.stopped) snprintf(why, why_size, "cut");
  c.stop();
}

static void run(const int16_t *pcm, size_t samples, uint32_t release_ms) {
  Mem before = mem_now(), low = before;
  size_t boot_min = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
  char why[64] = "";
  static char question[sizeof(SoloView::q)];
  question[0] = 0;
  show("thinking", "", "받아 적는 중...", false);
  if (!solo_has_speech(pcm, samples)) {
    Serial.println("[solo] no speech, not uploading");
    return show("error", "", "말소리가 들리지 않았습니다\n다시 눌러 주세요", true);
  }
  // 암호화 통신의 나머지(드라이버 등)가 내부 RAM 을 조금 쓰므로, 카메라용으로 잡아 둔 자리를 잠깐 빌린다 (cloud.cpp 와 같다)
  camera_lend_reserve(true);
  uint32_t upload_ms = 0, heard_ms = 0, tls_ms = 0;
  Ask ask = {};
  bool heard = stt(pcm, samples, question, sizeof(question), why, sizeof(why), &upload_ms, low);
  heard_ms = millis();
  if (!heard) {
    Serial.printf("[solo] stt failed: %s\n", why);
    char msg[96];
    snprintf(msg, sizeof(msg), "받아쓰기 실패\n%s", why);
    show("error", "", msg, true);
  } else if (!question[0]) {
    show("error", "", "말소리를 알아듣지 못했습니다\n다시 눌러 주세요", true);
  } else {
    show("thinking", question, "", false);
    ask.answer = (char *)heap_caps_calloc(1, ANSWER_MAX, MALLOC_CAP_SPIRAM);
    ask.question = question;
    ask.low = &low;
    if (!ask.answer) {
      snprintf(why, sizeof(why), "no_mem");
    } else {
      claude(ask, why, sizeof(why), &tls_ms);
    }
    if (why[0] || !ask.len) {
      char msg[112];
      snprintf(msg, sizeof(msg), "Claude 답을 받지 못했습니다\n%s", why[0] ? why : "빈 답");
      show("error", question, msg, true);
    } else {
      show("done", question, ask.answer, true);
    }
  }
  camera_lend_reserve(false);
  uint32_t end_ms = millis();
  mem_low(low);
  auto ms = [&](uint32_t t) { return t ? (int)(t - release_ms) : -1; };
  Serial.printf("[solo] %s from release: upload %d ms, question %d ms, claude tls %d ms, first text %d ms, answer %d ms, %u bytes audio, %u bytes answer\n",
                why[0] ? why : "ok", ms(upload_ms), ms(heard_ms), ms(tls_ms), ms(ask.first_ms), ms(end_ms), (unsigned)(samples * 2), (unsigned)ask.len);
  Serial.printf("[solo] mem internal %u -> min %u (boot min %u -> %u), psram %u -> min %u, camera %d\n", (unsigned)before.internal,
                (unsigned)low.internal, (unsigned)boot_min, (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL), (unsigned)before.psram,
                (unsigned)low.psram, camera_running());
  Serial.printf("[solo] q: %s\n", question);
  heap_caps_free(ask.answer);
}

static void solo_task(void *) {
  int16_t *last = nullptr;  // 마지막 녹음 (진단 solo_test 0 이 다시 묻는다)
  size_t last_samples = 0;
  for (;;) {
    Job job;
    xQueueReceive(jobs, &job, portMAX_DELAY);
    busy = true;
    if (job.record_ms > 0) {  // 진단: 여기서 녹음한다
      int16_t *buf = (int16_t *)heap_caps_malloc(RECORD_SAMPLES * 2, MALLOC_CAP_SPIRAM);
      if (buf) {
        show("listening", nullptr, nullptr, false);
        mic_set_ask(true);
        mic_capture_begin(buf, RECORD_SAMPLES);
        vTaskDelay(pdMS_TO_TICKS(job.record_ms));
        job.samples = mic_capture_end();
        mic_set_ask(false);
        job.pcm = buf;
        job.release_ms = millis();
        Serial.printf("[solo] test recorded %u samples\n", (unsigned)job.samples);
      }
    }
    if (job.pcm) {
      heap_caps_free(last);
      last = (int16_t *)heap_caps_realloc(job.pcm, job.samples ? job.samples * 2 : 2, MALLOC_CAP_SPIRAM);  // 20초 버퍼를 녹음 길이로 줄인다
      if (!last) last = job.pcm;
      last_samples = job.samples;
    } else {
      job.release_ms = millis();
    }
    if (!last || last_samples < MIN_SAMPLES) {
      show("error", nullptr, "말이 너무 짧습니다\n다시 눌러 주세요", true);
    } else {
      run(last, last_samples, job.release_ms);
    }
    busy = false;
  }
}

void solo_init() {
  prefs.begin("solo");
  prefs.getString("claude", keys[SOLO_CLAUDE], sizeof(keys[SOLO_CLAUDE]));
  prefs.getString("openai", keys[SOLO_OPENAI], sizeof(keys[SOLO_OPENAI]));
  Serial.printf("[solo] keys: claude %s, openai %s\n", have_claude ? "stored" : "none", have_openai ? "stored" : "none");
  view_lock = xSemaphoreCreateMutex();
  jobs = xQueueCreate(1, sizeof(Job));
  // 암호화 통신(TLS)이 스택을 많이 써서 넉넉히 주되, 큰 메모리(PSRAM)에 둔다 (cloud.cpp 와 같다. 플래시에 쓰지 않는다)
  if (!view_lock || !jobs || xTaskCreatePinnedToCoreWithCaps(solo_task, "solo", 12288, NULL, 1, NULL, 1, MALLOC_CAP_SPIRAM) != pdPASS) {
    Serial.println("[solo] no task");
    jobs = nullptr;
  }
}

const char *solo_start() {
  if (!jobs) return "기기 단독 질문을 쓸 수 없습니다";
  if (busy || recording) return "앞 질문을 처리하는 중입니다";
  if (camera_running()) return "카메라를 쓰는 중입니다\n카메라를 끈 뒤 눌러 주세요";
  rec = (int16_t *)heap_caps_malloc(RECORD_SAMPLES * 2, MALLOC_CAP_SPIRAM);
  if (!rec) return "메모리가 모자랍니다";
  mic_set_ask(true);
  mic_capture_begin(rec, RECORD_SAMPLES);
  recording = true;
  return nullptr;
}

void solo_stop(bool cancel) {
  if (!recording) return;
  recording = false;
  Job job = {rec, mic_capture_end(), millis(), 0};
  mic_set_ask(false);
  rec = nullptr;
  Serial.printf("[solo] recorded %u samples%s\n", (unsigned)job.samples, cancel ? ", dropped" : "");
  if (cancel || job.samples < MIN_SAMPLES || xQueueSend(jobs, &job, 0) != pdTRUE) {
    heap_caps_free(job.pcm);
    if (!cancel) show("error", nullptr, "말이 너무 짧습니다\n다시 눌러 주세요", true);
  }
}

void solo_test(int seconds) {
  Job job = {nullptr, 0, 0, seconds > 0 ? (seconds > 20 ? 20000 : seconds * 1000) : 0};
  if (!jobs || busy || recording || xQueueSend(jobs, &job, 0) != pdTRUE) Serial.println("[solo] test refused: busy");
}
