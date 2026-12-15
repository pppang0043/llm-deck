#include "battery.h"

#include <Preferences.h>
#include <esp_system.h>

#include "battery_level.h"
#include "camera_ui.h"
#include "pins.h"
#include "usb_link.h"
#include "video.h"


static float smooth_mv = 0;
static BatteryLevel level;

// 측정 보정 배율. 전압을 1/3 로 나누는 저항(오차 1%)과 ESP32 ADC 의 오차가 곱해져 수십~100mV 가 틀어질 수 있어서,
// 실제 전압을 아는 순간의 값으로 배율을 구해 저장해 둔다.
//  - 자동: USB 가 꽂혀 있는데 전압이 한참 그대로면 충전이 끝난 것(또는 막바지)이다. 충전 칩(ETA6098)은
//    4.1V 아래로 내려가면 다시 충전을 시작하므로, 이때 실제 전압은 4.1~4.2V 사이 → FULL_REST_MV(4.15V) 로 본다.
//    그런데 PC USB 전원이 약하면 충전이 덜 된 채로도 전압이 그대로여서, 그렇게 평탄했던 값(보정 전 4018~4158mV)에
//    맞추다 배율이 1.003~1.031 로 흔들리고 잔량이 10% 넘게 높게 보였다 (2026-10-27 로그). 충전 칩이 맞추는 전압은
//    늘 같으므로, 지금까지 평탄했던 값 중 가장 높은 값(full_raw)만 배율을 정하는 데 쓴다.
//    100% 표시는 따로 본다: 충전이 끝나면 칩이 쉬면서 전압이 4.1V 대로 내려와 그대로 있어서 (2026-10-31, 보정 전 4125mV 로 16시간)
//    full_raw 근처만 인정하면 꽂아 둔 채 94% 에 머물렀다. FULL_MIN_RAW 위에서 평탄하면 충전 끝으로 본다.
//  - 수동: PC 도우미로 멀티미터 값을 알려 주면 그 값으로 맞춘다 (자동보다 우선).
#define FLAT_MINUTES 20  // 이 시간 동안
#define FLAT_RANGE_MV 12 // 이 폭 안에서만 움직이면 "그대로"
// 충전 칩은 4.1V 아래면 다시 충전하므로 충전 끝은 그보다 높다. 보정 전 값으로도 이보다 낮으면 덜 찬 것이다
#define FULL_MIN_RAW 4100
static Preferences prefs;
static float scale = 1.0f;
static bool scale_saved = false;
static bool scale_manual = false;
static int full_raw = 0;  // 충전 끝으로 본 평탄한 값 중 가장 높은 값 (보정 전 mV, 0 이면 아직 모름)
static int minute_mv[FLAT_MINUTES];
static int minute_n = 0;
static bool full = false;

// 전원이 들어오는지. 보드의 충전 칩 상태선은 LED 에만 연결되어 있어 직접 읽을 수 없으므로 짐작한다.
//  1) USB 신호가 오간다 → PC 와 이어져 있다
//  2) PC 가 USB 로 무언가 보냈다 (최근 PC_RX_MS 안). PC 가 잠들거나 하면 USB 신호가 몇 분씩 끊긴 것처럼 보이는데,
//     그동안에도 그대로 이어져 있어서 "배터리 사용 중" 으로 잘못 바뀌곤 했다.
//     단, 그 뒤에 전압이 갑자기 떨어졌으면 케이블을 뽑은 것이다.
//  3) 꽂는 순간 전압이 갑자기 오르고, 뽑는 순간 갑자기 떨어진다 (충전기만 꽂았을 때는 이것뿐이다)
// PC 와 이어져 있으면(1, 2) 전원이 들어오는 것으로 본다. 전압이 올라야 인정하던 때는 충전이 거의 끝난 4.1V 대에서
// 전압이 그대로라 꽂혀 있어도 표시가 안 나왔다. 이어진 채 전압은 400분·967분 그대로였고, 배터리만 쓸 때는 12분에 36mV 씩 떨어졌다 (2026-10-31 로그)
// 도우미는 30초마다 보낸다. PC 가 잠들면 신호가 1~2분 끊기는 일이 잦아 (전압은 그대로) 넉넉히 기다린다
#define PC_RX_MS 180000
#define USB_SETTLE_MS 5000  // usb_host_present() 는 켠 뒤 3초 동안 무조건 true 라 그동안은 보지 않는다
// 2026-10-26 충전기(어댑터)로 잰 값: 잔량 75% 쯤에서 뽑을 때 73mV 떨어지고 꽂을 때 62mV 올랐다 (80 이면 못 알아봤다).
// 평소 흔들림은 10mV 안쪽이다
#define JUMP_MV 40
#define WINDOW 10  // 최근 30초 (3초 x 10)
static int recent[WINDOW];
static int recent_n = 0;
static bool charger_by_voltage = false;
static uint32_t dropped_ms = 0;  // USB 신호가 없을 때 전압이 갑자기 떨어진 때
static bool linked = false;         // 1), 2): PC 와 USB 로 이어져 있다
static bool charging = false;       // 전원이 들어온다 (1, 2, 3 중 하나)

// 한 번 잴 때 보정 전 전압 (mV). 무선 송신 때 잠깐 출렁이는 값에 덜 걸리도록 약 5ms 동안 나눠 32번 재고,
// 크고 작은 쪽 1/4 씩을 버리고 가운데만 평균한다.
static int read_once_mv() {
  uint16_t v[32];
  for (int i = 0; i < 32; i++) {
    v[i] = analogReadMilliVolts(BAT_ADC);
    delayMicroseconds(150);
  }
  // 삽입 정렬 (32개라 충분히 빠르다)
  for (int i = 1; i < 32; i++) {
    uint16_t x = v[i];
    int j = i - 1;
    while (j >= 0 && v[j] > x) {
      v[j + 1] = v[j];
      j--;
    }
    v[j + 1] = x;
  }
  uint32_t sum = 0;
  for (int i = 8; i < 24; i++) sum += v[i];
  return (int)(sum * BAT_DIVIDER / 16);
}

// 최근 다섯 번(15초) 잰 값의 가운데 값. 카메라를 켜는 순간처럼 한두 번 크게 튀는 값을 버린다.
#define MEDIAN_N 5
static int last_raw[MEDIAN_N];
static int last_raw_n = 0;

static int read_raw_mv() {
  int mv = read_once_mv();
  if (last_raw_n == MEDIAN_N) {
    memmove(last_raw, last_raw + 1, sizeof(int) * (MEDIAN_N - 1));
    last_raw_n--;
  }
  last_raw[last_raw_n++] = mv;
  int v[MEDIAN_N];
  memcpy(v, last_raw, sizeof(int) * last_raw_n);
  for (int i = 1; i < last_raw_n; i++) {
    int x = v[i], j = i - 1;
    while (j >= 0 && v[j] > x) {
      v[j + 1] = v[j];
      j--;
    }
    v[j + 1] = x;
  }
  return v[last_raw_n / 2];
}

static int raw_mv = 0;  // 마지막으로 잰 보정 전 값
static bool empty = false;  // 저전압 차단 (battery_empty)

static int read_mv() {
  raw_mv = read_raw_mv();
  return (int)(raw_mv * scale + 0.5f);
}

// 전원을 꽂거나 뽑으면 전압이 한 번에 바뀌므로 지난 값들을 버린다
static void restart_readings() {
  last_raw_n = 0;
  smooth_mv = 0;
}

static void set_scale(float value, bool manual) {
  // 부품 오차로 생길 수 있는 범위를 넘으면 잘못 잰 것으로 보고 무시한다
  if (value < 0.9f || value > 1.1f) {
    Serial.printf("[battery] calibration %.4f out of range, ignored\n", value);
    return;
  }
  float old = scale;
  scale = value;
  scale_manual = manual;
  scale_saved = true;
  prefs.putFloat("bat_scale", scale);
  prefs.putBool("bat_manual", manual);
  // 다듬던 값은 새 배율로 옮긴다 (지우면 다음 3초 동안 0 mV 로 보인다)
  last_raw_n = 0;
  smooth_mv = smooth_mv * scale / old;
  Serial.printf("[battery] calibrated (%s): scale %.4f\n", manual ? "manual" : "auto", scale);
}

void battery_calibrate(int actual_mv) {
  if (actual_mv <= 0) {
    // 0 이면 보정을 지우고 처음 상태로 (자동 보정은 다시 동작한다)
    scale = 1.0f;
    scale_manual = false;
    scale_saved = false;
    prefs.remove("bat_scale");
    prefs.remove("bat_manual");
    full_raw = 0;
    prefs.remove("bat_full_raw");
    restart_readings();
    Serial.println("[battery] calibration cleared");
    return;
  }
  int raw = read_once_mv();
  if (raw < NO_BATTERY_MV) return;
  set_scale((float)actual_mv / raw, true);
}

// 1분마다 불린다. USB 가 꽂힌 채 FLAT_MINUTES 동안 전압이 그대로면 충전이 끝난 것으로 본다.
static void check_full(int raw) {
  if (!charging) {
    minute_n = 0;
    full = false;
    return;
  }
  if (minute_n == FLAT_MINUTES) {
    memmove(minute_mv, minute_mv + 1, sizeof(int) * (FLAT_MINUTES - 1));
    minute_n--;
  }
  minute_mv[minute_n++] = raw;
  int lo = minute_mv[0], hi = minute_mv[0];
  long sum = 0;
  for (int i = 0; i < minute_n; i++) {
    lo = min(lo, minute_mv[i]);
    hi = max(hi, minute_mv[i]);
    sum += minute_mv[i];
  }
  if (full) {
    // 꽂아 둔 채 시간이 지나 배터리가 조금 줄면 충전 칩이 다시 충전을 시작한다 → 전압이 오른다
    if (raw - lo > FLAT_RANGE_MV * 2) {
      full = false;
      minute_n = 0;
      Serial.println("[battery] charging again");
    }
    return;
  }
  if (minute_n < FLAT_MINUTES || hi - lo > FLAT_RANGE_MV) return;
  int avg = sum / minute_n;
  if (avg < FULL_MIN_RAW) return;  // 전원이 약해 덜 찬 채 멈춤
  full = true;
  Serial.printf("[battery] charge looks complete (raw %d..%d mV)\n", lo, hi);
  if (avg <= full_raw) return;
  full_raw = avg;
  prefs.putShort("bat_full_raw", full_raw);
  if (!scale_manual) set_scale((float)FULL_REST_MV / avg, false);
}

// 기기가 쓰는 전류가 바뀌면 (화면 밝기·끄기, CPU 속도, 카메라·동영상) 배터리 전압도 함께 뛴다.
// 줄면 오르고 늘면 떨어져서, 충전기를 꽂거나 뺀 것으로 잘못 알아보곤 했다. 바뀐 뒤 LOAD_SETTLE_MS 동안은
// 그 방향(줄었으면 오름, 늘었으면 떨어짐)의 변화는 보지 않는다. 가운데 값(MEDIAN_N, 15초)이 따라오는 시간보다 조금 길게.
#define LOAD_UP 1
#define LOAD_DOWN 2
#define LOAD_SETTLE_MS 20000
static uint8_t load_ignore = 0;
static uint32_t load_ignore_until = 0;

static uint8_t load_change() {
  static int cpu = -1;
  static uint32_t bl = 0;
  static bool busy = false;
  int now_cpu = getCpuFrequencyMhz();
  uint32_t now_bl = ledcRead(LCD_BL);
  bool now_busy = camera_ui_open() || video_recording();
  uint8_t dir = 0;
  if (cpu >= 0) {
    if (now_cpu > cpu || now_bl > bl || (now_busy && !busy)) dir |= LOAD_UP;
    if (now_cpu < cpu || now_bl < bl || (!now_busy && busy)) dir |= LOAD_DOWN;
  }
  cpu = now_cpu;
  bl = now_bl;
  busy = now_busy;
  return dir;
}

static int trend_n = 0;

static void detect_charger(int mv) {
  uint8_t dir = load_change();
  if (dir) {
    load_ignore |= dir;
    load_ignore_until = millis() + LOAD_SETTLE_MS;
    // 1분마다 보는 추세(check_trend)도 바뀐 뒤부터 다시 잰다
    trend_n = 0;
  } else if (load_ignore && (int32_t)(millis() - load_ignore_until) >= 0) {
    // 바뀌기 전의 값이 남아 있으면 끝나자마자 뛴 것으로 보이므로 지운다
    load_ignore = 0;
    recent_n = 0;
  }
  // 카메라·동영상은 쓰는 동안 전류가 크게 오르내리므로 아예 보지 않는다 (끈 뒤는 위에서 LOAD_DOWN 으로 쉰다)
  if (camera_ui_open() || video_recording()) {
    recent_n = 0;
    return;
  }
  if (recent_n >= 2) {
    int lo = recent[0], hi = recent[0];
    for (int i = 1; i < recent_n; i++) {
      lo = min(lo, recent[i]);
      hi = max(hi, recent[i]);
    }
    int prev = recent[recent_n - 1];
    // 한 번 튄 값에 속지 않도록 직전 값과 이번 값이 둘 다 넘어야 한다
    if (!charger_by_voltage && !(load_ignore & LOAD_DOWN) && mv - lo >= JUMP_MV && prev - lo >= JUMP_MV) {
      charger_by_voltage = true;
      recent_n = 0;
    } else if (!(load_ignore & LOAD_UP) && hi - mv >= JUMP_MV && hi - prev >= JUMP_MV) {
      charger_by_voltage = false;
      if (!usb_host_present()) dropped_ms = millis() ? millis() : 1;
      recent_n = 0;
    }
  }
  if (recent_n == WINDOW) {
    memmove(recent, recent + 1, sizeof(int) * (WINDOW - 1));
    recent_n--;
  }
  recent[recent_n++] = mv;
}

static bool usb_linked() {
  if (charger_by_voltage) dropped_ms = 0;
  if (usb_host_present()) {
    dropped_ms = 0;
    return true;
  }
  uint32_t rx = usb_last_rx_ms();
  if (!rx || millis() - rx > PC_RX_MS) return false;
  // 뽑아서 전압이 떨어진 뒤로 PC 가 보낸 것이 없으면 배터리로 쓰는 중이다
  return !dropped_ms || (int32_t)(rx - dropped_ms) > 0;
}

// 1분마다. 충전기(PC 없이)가 꽂혀 있다고 알았는데 뽑는 순간을 못 봤을 때(카메라를 쓰는 중이나 화면이 바뀌는 순간에 뺌)
// 전압이 TREND_FALL_MV 넘게 내려갔으면 전원이 안 들어오는 것으로 고친다.
// 충전이 끝난 뒤에는 충전기가 꽂혀 있어도 4.1V 근처까지 천천히 내려가므로 TREND_FALL_BELOW_MV 아래에서만 본다
#define TREND_MINUTES 10
#define TREND_FALL_MV 25
#define TREND_FALL_BELOW_MV 4050
static int trend_mv[TREND_MINUTES];

static void check_trend(int raw) {
  // 화면·CPU 등이 바뀐 직후(load_ignore)는 가운데 값에 바뀌기 전 값이 섞여 있어 오르내림으로 잘못 보인다
  if (!charger_by_voltage || linked || load_ignore || camera_ui_open() || video_recording()) {
    trend_n = 0;
    return;
  }
  if (trend_n == TREND_MINUTES) {
    memmove(trend_mv, trend_mv + 1, sizeof(int) * (TREND_MINUTES - 1));
    trend_n--;
  }
  trend_mv[trend_n++] = raw;
  int hi = trend_mv[0];
  for (int i = 1; i < trend_n; i++) hi = max(hi, trend_mv[i]);
  if (full || hi - raw < TREND_FALL_MV || battery_mv() >= TREND_FALL_BELOW_MV) return;
  charger_by_voltage = false;
  Serial.printf("[battery] voltage falling (-%d mV): no power after all\n", hi - raw);
  trend_n = 0;
}

// ---- 배터리로 쓴 기록 ----
// 배터리로 쓰는 동안은 기기 기록이 PC 에 닿지 않아, 잔량 표(battery_level.cpp CURVE)를 실제 방전에 맞출 자료가 없었다.
// 뽑은 뒤 5분마다 보정 전 전압·보인 잔량·부하를 NVS 에 적어 두고 (다 써서 꺼져도 남는다), USB 로 PC 에 이어지면 한 번 출력한다.
// 꺼지기 직전 값까지 남으므로, 다 쓸 때까지 걸린 시간으로 전압별 실제 잔량을 구할 수 있다.
#define LOG_EVERY_MIN 5
#define LOG_MAX 240  // 최근 20시간
struct __attribute__((packed)) BatSample {
  uint16_t minute;   // 이번 부팅에서 배터리로 쓴 분
  uint16_t raw_mv;   // 보정 전 전압
  uint8_t pct;       // 화면에 보인 잔량
  uint8_t backlight; // 화면 밝기 %
  uint8_t cpu_mhz10; // CPU MHz / 10
  uint8_t flags;     // 1: 이번 부팅의 첫 기록 (깊은 잠·재시작 뒤), 2: 카메라·녹화 중
};
static BatSample bat_log[LOG_MAX];
static int bat_log_n = 0;
// 이미 PC 로 보낸 앞쪽 기록 수. 도우미가 다시 붙을 때마다 40칸을 모두 다시 보냈다 (2026-12-15). NVS 에 두어 다시 켜도 이어 간다
static int bat_log_sent = 0, bat_log_sent_saved = 0;

static void save_log_sent() {
  if (bat_log_sent == bat_log_sent_saved) return;
  bat_log_sent_saved = bat_log_sent;
  prefs.putShort("bat_log_sent", bat_log_sent);
}
static uint16_t battery_minutes = 0;

static void log_discharge() {
  static bool first = true;
  ++battery_minutes;
  if (battery_minutes % LOG_EVERY_MIN) return;
  if (bat_log_n == LOG_MAX) {
    memmove(bat_log, bat_log + 1, sizeof(BatSample) * --bat_log_n);
    if (bat_log_sent) bat_log_sent--;
  }
  bat_log[bat_log_n++] = {battery_minutes, (uint16_t)raw_mv, (uint8_t)battery_pct(),
                          (uint8_t)(ledcRead(LCD_BL) * 100 / 1023), (uint8_t)(getCpuFrequencyMhz() / 10),
                          (uint8_t)((first ? 1 : 0) | (camera_ui_open() || video_recording() ? 2 : 0))};
  first = false;
  prefs.putBytes("bat_log", bat_log, sizeof(BatSample) * bat_log_n);
  save_log_sent();
}

// 한 줄씩 보내다 PC 가 받아 가지 않으면 (USB 가 멈춤) 그만둔다. 줄마다 최대 0.4초씩 기다려 화면이 1분 넘게 멈출 수 있다
static bool send_line(const char *fmt, ...) {
  char buf[128];
  va_list args;
  va_start(args, fmt);
  int n = vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  n = min(n, (int)sizeof(buf) - 1);
  return Serial.write((const uint8_t *)buf, n) == (size_t)n;
}

// 아직 보내지 않은 것만 보낸다
static void print_discharge_log() {
  if (!send_line("[battery-log] %d new of %d samples every %d min, scale %.4f, full raw %d\n", bat_log_n - bat_log_sent,
                 bat_log_n, LOG_EVERY_MIN, scale, full_raw))
    return;
  for (; bat_log_sent < bat_log_n; bat_log_sent++) {
    const BatSample &s = bat_log[bat_log_sent];
    if (!send_line("[battery-log] %u min, raw %u mV, %u%%, backlight %u%%, cpu %u MHz%s%s\n", s.minute, s.raw_mv, s.pct,
                   s.backlight, s.cpu_mhz10 * 10, s.flags & 1 ? ", boot" : "", s.flags & 2 ? ", camera" : ""))
      break;
  }
  save_log_sent();
}

static void update(int mv) {
  if (mv < NO_BATTERY_MV) {
    restart_readings();
    level.update(0, false, false, millis());
    charging = false;
    linked = false;
    recent_n = 0;
    return;
  }
  bool was_charging = charging, was_linked = linked;
  detect_charger(mv);
  linked = millis() >= USB_SETTLE_MS && usb_linked();
  if (was_linked && !linked) charger_by_voltage = false;  // 전압이 뛴 것이 그 USB 였다면 함께 끊겼다
  // 켤 때 이미 꽂혀 있었으면 꽂는 순간의 오름 폭을 잴 수 없다
  if (linked && !was_linked && millis() < USB_SETTLE_MS + 5000) level.skip_offset_measure();
  charging = charger_by_voltage || linked;
  if (charging != was_charging) {
    if (!charging) {  // 뽑았다: 이번 방전을 새로 적는다
      bat_log_n = 0;
      bat_log_sent = 0;  // NVS 에는 새 기록을 처음 적을 때 함께 쓴다 (log_discharge)
      battery_minutes = 0;
    }
    restart_readings();
    full = false;
    minute_n = 0;
  }
  if (charging != was_charging || linked != was_linked) {
    trend_n = 0;
    Serial.printf("[battery] %s (%d mV)\n", linked ? "USB power" : charging ? "charger" : "on battery", mv);
  }
  // 무선 송신 등으로 전압이 출렁이므로 천천히 따라간다
  smooth_mv = smooth_mv == 0 ? mv : smooth_mv * 0.8f + mv * 0.2f;
  level.update((int)smooth_mv, charging, full, millis());
}

void battery_init() {
  prefs.begin("llm-deck");
  scale_saved = prefs.isKey("bat_scale");
  scale = prefs.getFloat("bat_scale", 1.0f);
  scale_manual = prefs.getBool("bat_manual", false);
  full_raw = prefs.getShort("bat_full_raw", 0);
  bat_log_n = prefs.getBytes("bat_log", bat_log, sizeof(bat_log)) / sizeof(BatSample);
  bat_log_sent = bat_log_sent_saved = min<int>(prefs.getShort("bat_log_sent", 0), bat_log_n);
  // 가장 높은 평탄 값을 쓰기 전에 저장한 자동 배율은 덜 찬 값에 맞춘 것일 수 있어 버린다
  // (ADC 자체 보정만 써도 그보다 가깝다: 충전 끝 4151~4158mV 로 4150 과 0.2% 차이)
  if (!full_raw && scale_saved && !scale_manual) {
    scale = 1.0f;
    scale_saved = false;
    prefs.remove("bat_scale");
  }
  // 끄기 전 충전 중이었으면 그때 잔량부터 (save_level). 배터리로 쓰다 꺼졌으면 저장값이 -1 이다
  level.resume(prefs.getChar("bat_resume", -1));
  // 소프트웨어로 다시 켰으면 (무선 펌웨어 올리기, 오류 뒤 재시작) 전원은 끊기지 않았다. 그전에 충전기가 꽂혀 있었으면
  // 꽂는 순간의 전압 변화를 다시 볼 수 없으니 그대로 꽂혀 있는 것으로 본다 (안 그러면 배터리로 알고 20분 뒤 깊은 잠에 든다).
  // 뽑으면 전압이 떨어져 알아본다 (detect_charger)
  esp_reset_reason_t why = esp_reset_reason();
  if (prefs.getChar("bat_resume", -1) >= 0 && why != ESP_RST_POWERON && why != ESP_RST_DEEPSLEEP &&
      why != ESP_RST_BROWNOUT) {
    charger_by_voltage = true;
    Serial.printf("[battery] restarted (reason %d) while charging: charger kept\n", (int)why);
  }
  // 감쇠는 기본값(11dB, 약 3.1V 까지)을 그대로 쓴다
  update(read_mv());
  Serial.printf("[battery] %d mV, %d%%, %s, scale %.4f%s\n", battery_mv(), battery_pct(),
                charging ? "charging" : "on battery", scale, scale_manual ? " (manual)" : "");
}

// ---- 남은 시간 짐작 ----
// 배터리로만 쓰는 동안 1분마다 잔량을 적어 두고, 최근 40분(모자라면 뽑은 뒤부터) 동안 줄어든 빠르기로 나눈다.
// 잔량이 전압으로 짐작한 값이라 처음 몇 %는 흔들리므로, 3% 이상 줄어든 뒤에야 알려 준다.
#define DRAIN_SAMPLES 41
#define DRAIN_MIN_DROP 3
static uint8_t drain_pct[DRAIN_SAMPLES];
static int drain_count = 0, drain_head = 0;
static int start_pct = -1;
static uint32_t start_min = 0;
static int minutes_left = -1;

static void track_drain() {
  uint32_t now_min = millis() / 60000;
  int pct = battery_pct();
  if (charging || pct < 0) {
    drain_count = 0;
    start_pct = -1;
    minutes_left = -1;
    return;
  }
  if (start_pct < 0) {
    start_pct = pct;
    start_min = now_min;
  }
  // 배터리로 쓰는 동안 잔량은 무거운 일이 끝나 다시 오를 때가 있는데, 남은 시간은 줄어든 빠르기로만 본다
  int now_pct = pct;
  if (drain_count > 0) {
    int last = drain_pct[(drain_head - 1 + DRAIN_SAMPLES) % DRAIN_SAMPLES];
    if (now_pct > last) now_pct = last;
  }
  drain_pct[drain_head] = now_pct;
  drain_head = (drain_head + 1) % DRAIN_SAMPLES;
  if (drain_count < DRAIN_SAMPLES) drain_count++;
  // 창 안의 가장 오래된 값과 지금 값
  int oldest = drain_pct[(drain_head - drain_count + DRAIN_SAMPLES) % DRAIN_SAMPLES];
  int span = drain_count - 1;
  int drop = oldest - now_pct;
  if (drop < DRAIN_MIN_DROP) {
    // 창이 짧으면(적게 쓰는 중) 뽑은 뒤 전체로 본다
    drop = start_pct - now_pct;
    span = now_min - start_min;
  }
  if (drop < DRAIN_MIN_DROP || span <= 0) {
    minutes_left = -1;
    return;
  }
  minutes_left = (int)((long)now_pct * span / drop);
}

int battery_minutes_left() {
  return minutes_left;
}

// 충전 중 잔량이 바뀔 때마다 적어 둔다 (다시 켜도 이어 가게). 배터리로 쓰는 중이면 지운다.
// 충전 한 번에 100번 남짓 쓰므로 NVS 수명에는 문제없다
static void save_level() {
  static int saved = -2;
  // 켠 직후에는 USB 를 아직 못 알아봐 "배터리 사용 중" 일 수 있다. 그때 지우지 않게 30초 기다린다.
  // 충전이 끝나도(full) 꽂혀 있는 동안은 적어 둔다
  if (millis() < 30000) return;
  int value = charging ? battery_pct() : -1;
  if (value == saved) return;
  saved = value;
  prefs.putChar("bat_resume", value);
}

void battery_loop() {
  static uint32_t checked_ms = 0;
  if (millis() - checked_ms < 3000) return;
  checked_ms = millis();
  int mv = read_mv();
  update(mv);
  save_level();
  static uint32_t linked_ms = 0;
  static bool log_printed = false;
  if (!linked) {
    linked_ms = 0;
    log_printed = false;
  } else if (!linked_ms) {
    linked_ms = millis();
  } else if (!log_printed && bat_log_n > bat_log_sent && millis() - linked_ms > 30000) {
    log_printed = true;  // 도우미가 포트를 연 뒤에 보낸다
    print_discharge_log();
  }
  // 1분마다 기록을 남긴다 (충전/방전 추세 확인용)
  static uint32_t logged_ms = 0;
  if (millis() - logged_ms >= 60000) {
    logged_ms = millis();
    check_trend(raw_mv);
    check_full(raw_mv);
    track_drain();
    if (!charging && raw_mv >= NO_BATTERY_MV) log_discharge();
    // 잔량이 바뀔 때와 10분마다만 남긴다 (1분마다 2줄이 도우미 기록을 채웠다). 빼는 값은 바뀔 때만
    static int logged_pct = -2, logged_offset = -1;
    static bool logged_full = false;
    static uint32_t pct_logged_ms = 0;
    if (battery_pct() != logged_pct || full != logged_full || !pct_logged_ms || millis() - pct_logged_ms >= 600000) {
      logged_pct = battery_pct();
      logged_full = full;
      pct_logged_ms = millis();
      Serial.printf("[battery] %d mV (now %d, raw %d), %d%% (voltage %d%%), %s%s\n", battery_mv(), mv, raw_mv,
                    battery_pct(), charging ? battery_mv_to_pct(battery_mv()) : battery_discharge_pct(battery_mv()),
                    linked ? "USB power" : charging ? "charger" : "on battery", full ? ", full" : "");
    }
    if (charging && level.charge_offset_mv() != logged_offset) {
      logged_offset = level.charge_offset_mv();
      Serial.printf("[battery] charge offset %d mV\n", logged_offset);
    }
  }
  // 배터리만으로 너무 낮으면 main.cpp 가 깊은 잠에 든다
  static LowCutoff cutoff;
  if (!empty && cutoff.sample(raw_mv, charging || usb_host_present(), millis())) {
    empty = true;
    Serial.printf("[battery] empty: raw %d mV below %d mV on battery\n", raw_mv, CUTOFF_MV);
  }
}

bool battery_empty() {
  return empty;
}

int battery_raw_mv() {
  return raw_mv;
}

bool battery_check_at_boot(bool timer_wake) {
  // 화면·무선을 켜기 전이라 부하가 없는 값이다. 세 번 다 낮아야 (한 번 튄 값에 속지 않게)
  int highest = 0;
  for (int i = 0; i < 3; i++) highest = max(highest, read_once_mv());
  return battery_boot_too_low(highest, timer_wake);
}

int battery_mv() {
  return (int)smooth_mv;
}

int battery_pct() {
  return level.pct();
}

bool battery_charging() {
  // 충전기는 꽂혀 있어도 충전이 끝났으면 충전 중이 아니다
  return charging && !full;
}

bool battery_external_power() {
  return charging;
}

bool battery_full() {
  return charging && full;
}
