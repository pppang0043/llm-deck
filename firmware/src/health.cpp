#include "health.h"

#include <Preferences.h>
#include <esp_heap_caps.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include <esp_task_wdt.h>
#include <time.h>

#include "battery.h"
#include "battery_level.h"
#include "crash_log.h"

// 재시작(패닉, 감시 장치, 소프트웨어 재시작)해도 지워지지 않는 곳. 전원을 새로 넣으면 지워진다.
#define RTC_MAGIC 0x4845414C
RTC_NOINIT_ATTR static uint32_t rtc_magic;
RTC_NOINIT_ATTR static uint32_t rtc_uptime_s;
RTC_NOINIT_ATTR static uint32_t rtc_min_internal;
RTC_NOINIT_ATTR static CrashLog rtc_crash;
// 직전 전원 상태 (1초마다). 오류 재시작이 배터리 저전압 때문인지 가린다
#define POWER_EXTERNAL 1
#define POWER_BATTERY 2
#define POWER_LOW 3  // 외부 전원 없이 보정 전 CUTOFF_RESUME_MV 아래
RTC_NOINIT_ATTR static uint8_t rtc_power;
// 이만큼 살아남으면 연달아 죽는 중이 아니다
#define CRASH_SURVIVED_MS (5 * 60 * 1000UL)

// loop() 한 바퀴의 한계시간. 평소에는 10ms, 화면을 새로 그릴 때도 0.2초 안쪽이다.
#define LOOP_LIMIT_MS 20000

// 무선으로 받은 새 펌웨어가 이만큼 돌아야 정상으로 친다. 그 전에 다시 켜지면 부트로더가 앞 펌웨어로 되돌린다.
// (이 시간 안에는 다음 무선 업로드도 받지 않는다)
#define OTA_CONFIRM_MS 30000

// 프레임워크 기본값은 setup() 전에 새 펌웨어를 정상으로 표시해서, setup() 에서 죽으면 되돌아가지 못한다
extern "C" bool verifyRollbackLater() {
  return true;
}

static Preferences prefs;
static bool watching = false;
static esp_reset_reason_t reason;
static bool error_reset = false;
static bool when_saved = false;
// 저장된 마지막 오류
static uint8_t err_reason = 0;
static uint32_t err_uptime_s = 0, err_count = 0;
// 이유별 횟수 (count 는 예전부터 모두 더한 값). 이 키들은 2026-12-16 펌웨어부터 센다
static const char *const KIND_KEYS[] = {"n_brown", "n_panic", "n_wdt", "n_lowbat"};
static uint32_t kinds[4];
static bool err_low = false;
static int64_t err_when = 0;

static const char *reason_text(int r) {
  switch (r) {
    case ESP_RST_POWERON:
      return "전원 켬";
    case ESP_RST_SW:
      return "재시작";
    case ESP_RST_USB:
    case ESP_RST_EXT:
    case ESP_RST_JTAG:
      return "업로드/리셋 버튼";
    case ESP_RST_DEEPSLEEP:
      return "잠에서 깸";
    case ESP_RST_PANIC:
      return "프로그램 멈춤";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:
      return "응답 없음 (감시 장치)";
    case ESP_RST_BROWNOUT:
      return "전압 부족";
    default:
      return "알 수 없음";
  }
}

static bool is_error(int r) {
  return r == ESP_RST_PANIC || r == ESP_RST_INT_WDT || r == ESP_RST_TASK_WDT || r == ESP_RST_WDT ||
         r == ESP_RST_BROWNOUT;
}

static void format_duration(uint32_t s, char *out, size_t size) {
  if (s >= 3600) {
    snprintf(out, size, "%lu시간 %lu분", (unsigned long)(s / 3600), (unsigned long)(s % 3600 / 60));
  } else if (s >= 60) {
    snprintf(out, size, "%lu분", (unsigned long)(s / 60));
  } else {
    snprintf(out, size, "%lu초", (unsigned long)s);
  }
}

void health_init() {
  reason = esp_reset_reason();
  bool have_rtc = rtc_magic == RTC_MAGIC;
  uint32_t prev_uptime = have_rtc ? rtc_uptime_s : 0;
  uint32_t prev_min = have_rtc ? rtc_min_internal : 0;

  prefs.begin("health");
  err_count = prefs.getUInt("count", 0);
  err_reason = prefs.getUChar("reason", 0);
  err_uptime_s = prefs.getUInt("uptime", 0);
  err_when = prefs.getLong64("when", 0);
  err_low = prefs.getBool("low", false);
  for (int i = 0; i < 4; i++) kinds[i] = prefs.getUInt(KIND_KEYS[i], 0);

  error_reset = is_error(reason);
  if (error_reset) {
    err_count++;
    int kind = reason == ESP_RST_BROWNOUT ? 0 : reason == ESP_RST_PANIC ? 1 : 2;
    prefs.putUInt(KIND_KEYS[kind], ++kinds[kind]);
    // 배터리만으로 저전압이던 중에 난 것은 따로 센다 (패닉도 전압이 떨어지며 날 수 있다)
    err_low = have_rtc && rtc_power == POWER_LOW;
    if (err_low) prefs.putUInt(KIND_KEYS[3], ++kinds[3]);
    prefs.putBool("low", err_low);
    err_reason = reason;
    err_uptime_s = prev_uptime;
    err_when = 0;  // 시각은 시계가 맞춰진 뒤에 적는다
    prefs.putUInt("count", err_count);
    prefs.putUChar("reason", err_reason);
    prefs.putUInt("uptime", err_uptime_s);
    prefs.putLong64("when", 0);
  }
  char up[24];
  format_duration(prev_uptime, up, sizeof(up));
  static const char *const POWER[] = {"unknown", "external", "battery", "low battery"};
  Serial.printf("[health] reset: %s (%d)%s%s, power before %s, internal min before %u, errors so far %lu "
                "(brownout %lu, panic %lu, watchdog %lu; on low battery %lu)\n",
                reason_text(reason), (int)reason, have_rtc ? ", ran " : "", have_rtc ? up : "",
                POWER[have_rtc && rtc_power <= POWER_LOW ? rtc_power : 0], (unsigned)prev_min, (unsigned long)err_count,
                (unsigned long)kinds[0], (unsigned long)kinds[1], (unsigned long)kinds[2], (unsigned long)kinds[3]);

  esp_ota_img_states_t state;
  const esp_partition_t *running = esp_ota_get_running_partition();
  if (esp_ota_get_state_partition(running, &state) == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY) {
    Serial.printf("[ota] new firmware on trial for %us (%s)\n", OTA_CONFIRM_MS / 1000, running->label);
  }
  const esp_partition_t *invalid = esp_ota_get_last_invalid_partition();
  if (invalid) Serial.printf("[ota] %s failed and was rolled back, running %s\n", invalid->label, running->label);

  rtc_crash.boot(reason == ESP_RST_POWERON, error_reset, reason, prev_uptime);

  rtc_magic = RTC_MAGIC;
  rtc_uptime_s = 0;
  rtc_power = 0;
  rtc_min_internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
}

void health_loop() {
  static uint32_t checked_ms = 0;
  if (millis() - checked_ms < 1000) return;
  checked_ms = millis();
  rtc_uptime_s = millis() / 1000;
  rtc_min_internal = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
  // 배터리가 없으면 (USB 전원으로만 켜짐) 외부 전원이다
  rtc_power = battery_external_power() || battery_pct() < 0 ? POWER_EXTERNAL
              : battery_raw_mv() < CUTOFF_RESUME_MV     ? POWER_LOW
                                                        : POWER_BATTERY;
  static bool survived = false;
  if (!survived && millis() > CRASH_SURVIVED_MS) {
    survived = true;
    rtc_crash.survived();
  }
  static bool ota_checked = false;
  if (!ota_checked && millis() > OTA_CONFIRM_MS) {
    ota_checked = true;
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
        state == ESP_OTA_IMG_PENDING_VERIFY) {
      esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
      Serial.printf("[ota] new firmware confirmed (%s)\n", esp_err_to_name(err));
    }
  }
  // 오류로 켜졌으면, 시계가 맞춰진 뒤 그 시각(=이번에 켜진 시각)을 적어 둔다
  if (error_reset && !when_saved && time(nullptr) > 1700000000) {
    when_saved = true;
    err_when = (int64_t)time(nullptr) - millis() / 1000;
    prefs.putLong64("when", err_when);
  }
}

const char *health_boot_reason() {
  return reason_text(reason);
}

bool health_last_error(char *out, size_t size) {
  if (err_count == 0) return false;
  char up[24];
  format_duration(err_uptime_s, up, sizeof(up));
  char when[24] = "";
  if (err_when > 0) {
    time_t t = (time_t)err_when;
    struct tm local;
    localtime_r(&t, &local);
    snprintf(when, sizeof(when), "%d/%d %02d:%02d ", local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min);
  }
  snprintf(out, size, "%s%s (%s 켜진 뒤%s)", when, reason_text(err_reason), up, err_low ? ", 배터리 저전압" : "");
  return true;
}

uint32_t health_error_count() {
  return err_count;
}

// 도우미와 맞춘 이름 (companion 의 crash 알림)
static const char *crash_name(uint32_t r) {
  switch (r) {
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_TASK_WDT: return "task_wdt";
    case ESP_RST_INT_WDT: return "int_wdt";
    case ESP_RST_WDT: return "wdt";
    case ESP_RST_BROWNOUT: return "brownout";
    default: return "unknown";
  }
}

bool health_crash_event(char *out, size_t size, const char *build) {
  return rtc_crash.take(out, size, crash_name(rtc_crash.reason), build);
}

void health_clear() {
  err_count = 0;
  err_reason = 0;
  err_uptime_s = 0;
  err_when = 0;
  err_low = false;
  memset(kinds, 0, sizeof(kinds));
  error_reset = false;
  prefs.clear();
  Serial.println("[health] error record cleared");
}

void health_watch_start() {
  // 기본 감시 장치는 CPU0 의 쉬는 작업만 본다(5초). loop() 가 도는 작업도 더해 한계시간을 같이 맞춘다.
  esp_task_wdt_config_t config = {
      .timeout_ms = LOOP_LIMIT_MS,
      .idle_core_mask = 1 << 0,
      .trigger_panic = true,
  };
  esp_task_wdt_reconfigure(&config);
  watching = esp_task_wdt_add(NULL) == ESP_OK;
  Serial.printf("[health] loop watchdog %s (%us)\n", watching ? "on" : "failed", LOOP_LIMIT_MS / 1000);
}

void health_watch_feed() {
  if (watching) esp_task_wdt_reset();
}

void health_watch_pause(bool paused) {
  if (!watching) return;
  if (paused) {
    esp_task_wdt_delete(NULL);
  } else {
    esp_task_wdt_add(NULL);
  }
}
