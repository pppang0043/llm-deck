#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <driver/rtc_io.h>
#include <esp_sleep.h>
#include <time.h>

#include "alerts.h"
#include "battery.h"
#include "ble_link.h"
#include "camera.h"
#include "camera_ui.h"
#include "gallery.h"
#include "cloud.h"
#include "solo.h"
#include "display.h"
#include "imu.h"
#include "link.h"
#include "mic.h"
#include "motion_logic.h"
#include "net.h"
#include "photo.h"
#include "saver.h"
#include "quickpanel.h"
#include "standby_state.h"
#include "usb_drive.h"
#include "sd_video.h"
#include "settings.h"
#include "askpanel.h"
#include "health.h"
#include "history.h"
#include "pcpanel.h"
#include "speaker.h"
#include "video.h"
#include "mirror.h"
#include "orcabot.h"
#include "vibehome.h"
#include "pins.h"
#include "ui.h"
#include "usb_link.h"

static void set_mic(bool on) {
  if (on == mic_is_on()) return;
  mic_set_on(on);
  ui_set_mic(on);
  // 켜고 끈 것을 귀로도 알 수 있게 짧은 소리를 낸다 (블루투스 스피커가 있으면 그쪽, 없으면 PC 스피커)
  if (settings_mic_sound()) alerts_sound(on ? "mic_on" : "mic_off");
}

static void toggle_mic() {
  set_mic(!mic_is_on());
}

// BOOT 짧게 = 말하기 (docs/VIBE_DEVICE_SPEC.md 5장): 받아쓰기 중이면 끝내고, 아니면 연 봇(보던 결정)이나 홈 결정 카드에 말한다.
// 말할 곳이 없거나 설정에서 기존 홈을 고르면 예전처럼 기기 마이크를 켜고 끈다
static void talk_button() {
  if (settings_classic_home()) return toggle_mic();
  if (orcabot_talk()) return;
  if (askpanel_dictating()) {
    askpanel_release();
    return;
  }
  if (!vibehome_talk()) toggle_mic();
}

// BOOT 버튼이 눌린 순간을 한 번만 잡아낸다 (떨림 방지 30ms)
static bool boot_button_pressed() {
  static bool stable = HIGH;
  static bool last = HIGH;
  static uint32_t changed_ms = 0;

  bool now = digitalRead(BTN_BOOT);
  if (now != last) {
    last = now;
    changed_ms = millis();
  }
  if (now != stable && millis() - changed_ms > 30) {
    stable = now;
    return stable == LOW;
  }
  return false;
}

// 화면 방향 = 기울기로 알아낸 방향 + 버튼으로 더 돌린 횟수.
// 자동 회전이 켜져 있으면 버튼은 잠깐만 돌린다: 기기를 다른 방향으로 세우면 다시 기울기를 따른다 (저장하지 않음).
//   (전에는 버튼 횟수를 저장해서, 한 번 어긋나면 세울 때마다 계속 틀린 방향으로 돌았다)
// 자동 회전을 끄면 버튼으로 맞춘 방향을 저장해 두고 그대로 쓴다.
static Preferences prefs;
static uint8_t rotate_offset = 0;
static int tilt = 0;

static void apply_rotation() {
  uint8_t rotation = (tilt + rotate_offset) & 3;
  if (rotation == display_rotation()) return;
  display_set_rotation(rotation);
  ui_layout();
  camera_ui_layout();
  gallery_layout();
  saver_layout();
  quickpanel_layout();
  lv_refr_now(nullptr);
  Serial.printf("[main] screen rotation %d (tilt %d + button %d)\n", rotation, tilt, rotate_offset);
}

// 버튼으로 돌린 뒤 기울기가 이만큼 그대로면 기울기 방향으로 되돌린다 (설정 > 디스플레이 > 회전 되돌리기)
#define ROTATE_RESTORE_MS (5 * 60 * 1000UL)
static uint32_t stable_since = 0;

static void rotate_by_button() {
  rotate_offset = (rotate_offset + 1) & 3;
  stable_since = millis();
  if (!settings_auto_rotate()) prefs.putUChar("rot_fixed", (tilt + rotate_offset) & 3);
  apply_rotation();
}

// 기기를 돌려 세우면 화면도 따라 돈다. 손으로 크게 돌린 뒤 멈추면 약 0.2초 만에, 아니면 같은 방향이 1초쯤
// 유지되어야 바꾼다. 자이로가 계속 움직이면(걷기·흔들기) 바꾸지 않는다 (motion_logic.h).
// 눕혀 놓았거나 애매하게 기울어 있으면 마지막 방향을 유지한다.
// 같은 값으로 들어 올림도 본다: 화면이 쉬는 동안 들면 lifted 를 세운다 (wake_on_pickup).
static TurnSettle turn;
static PickupDetect pickup;
static bool lifted = false;

static void follow_tilt() {
  static uint32_t checked_ms = 0;
  static uint32_t restore_ms = 0;

  if (millis() - checked_ms < 40) return;
  checked_ms = millis();
  float x, y, z;
  if (!imu_read(&x, &y, &z)) return;
  if (pickup.sample(x, y, z)) lifted = true;
  if (!settings_auto_rotate()) return;
  float gx, gy, gz;
  float rate = imu_read_gyro(&gx, &gy, &gz) ? sqrtf(gx * gx + gy * gy + gz * gz) : -1;
  int now = imu_rotation_of(x, y);
  // 버튼으로 돌려 둔 상태: 기기가 움직이지 않고 5분 동안 그대로면 기울기 방향(눕혀 두었으면 마지막으로 세웠던 방향)으로
  // 되돌린다. 들거나 흔들리거나 다른 방향으로 세우면 처음부터 다시 센다. (전처럼 0.15초마다 비교)
  if (rotate_offset && settings_rotate_restore() && millis() - restore_ms >= 150) {
    restore_ms = millis();
    static float last_x = 0, last_y = 0, last_z = 0;
    bool moved = fabsf(x - last_x) + fabsf(y - last_y) + fabsf(z - last_z) > 0.15f;
    last_x = x, last_y = y, last_z = z;
    if (moved || (now >= 0 && now != tilt)) {
      stable_since = millis();
    } else if (millis() - stable_since >= ROTATE_RESTORE_MS) {
      Serial.println("[main] rotation restored to tilt after 5 min steady");
      rotate_offset = 0;
      apply_rotation();
    }
  }
  int next = turn.sample(millis(), rate, now, tilt);
  if (next >= 0) {
    tilt = next;
    rotate_offset = 0;  // 새로 세운 방향은 기울기 그대로 (버튼으로 돌린 것은 잊는다)
    apply_rotation();
  }
}

// 배터리 절약: 배터리로만 쓰는 동안 만지지 않으면 1분 뒤 어둡게, 3분 뒤 화면을 끈다.
// 화면 보호기: 배터리로만 쓸 때 정해 둔 시간(기본 5분) 동안 만지지 않으면 어두운 시계 화면으로 바꾼다.
// 전원이 연결돼 있으면 보호기를 띄우지 않고, 보호기 설정과 상관없이 60분 뒤 지금 화면 그대로 밝기만 낮춘다 (S31 과 같다).
// 전원이 연결돼 있어도 3시간 동안 알림·조작이 없으면 화면을 끈다 (첫 터치는 깨우기만 한다).
// 터치·BOOT 버튼·알림이 있으면 다시 켠다. 카메라를 쓰는 중에는 둘 다 하지 않는다.
#define DIM_AFTER_MS 60000
#define OFF_AFTER_MS 180000
#define POWERED_DIM_AFTER_MS (60 * 60 * 1000UL)
#define POWERED_OFF_AFTER_MS (3 * 60 * 60 * 1000UL)
// 보호기 화면의 밝기. 검은 바탕이라 백라이트를 낮춰도 시계는 잘 보인다.
#define SAVER_BRIGHTNESS 20
// 전원이 연결돼 있을 때 안 만지면 낮추는 밝기. 화면이 그대로라 보호기보다 밝게 둔다.
#define IDLE_BRIGHTNESS 30
// 칩 절전 (배터리 절약을 켜고 배터리로만 쓸 때): 화면이 꺼졌거나 보호기면 CPU 를 낮추고(발열·전력),
// 이만큼 안 만지면 깊은 잠에 든다. 깨우기는 BOOT 버튼, 들어 올려 깨우기가 켜져 있으면 움직임도 (깨면 처음부터 켜진다)
#define CPU_FULL_MHZ 240
#define CPU_SAVE_MHZ 80
#define DEEP_SLEEP_AFTER_MS (20 * 60 * 1000UL)

// 저전압으로 잠든 뒤 이만큼마다 깨어 충전되는지 본다. VBUS 를 읽는 핀이 없어 USB·충전기를 꽂아도 스스로 켜지 못한다.
// 깨면 setup() 맨 앞에서 전압만 재고 (약 0.1초, PC USB 가 있으면 1.5초까지) 아직 낮으면 다시 잔다
#define EMPTY_RECHECK_US (30ULL * 60 * 1000000)

// BOOT 버튼(GPIO0, 누르면 LOW)으로 깨운다. 잠자는 동안에도 끌어올려 둔다
static void wake_on_boot_button() {
  rtc_gpio_pullup_en((gpio_num_t)BTN_BOOT);
  rtc_gpio_pulldown_dis((gpio_num_t)BTN_BOOT);
  esp_sleep_enable_ext0_wakeup((gpio_num_t)BTN_BOOT, 0);
}

// motion: 들어 올려 깨우기 설정을 따를지. 빠른 설정의 전원 버튼은 일부러 끈 것이라 BOOT 버튼으로만 깨운다
static void deep_sleep(bool motion = true) {
  Serial.println(motion ? "[power] deep sleep (BOOT button wakes)" : "[power] off by user (BOOT button wakes)");
  Serial.flush();
  display_set_brightness(0);
  camera_stop();
  wake_on_boot_button();
  // 들어 올려 깨우기: 센서가 움직임을 느끼면 INT1(GPIO3)을 HIGH 로 올린다 (센서가 직접 내보내므로 당김 저항은 쓰지 않는다)
  if (motion && settings_pickup_wake() && imu_wake_on_motion()) {
    esp_sleep_enable_ext1_wakeup(1ULL << IMU_INT1, ESP_EXT1_WAKEUP_ANY_HIGH);
    Serial.println("[power] motion also wakes");
    Serial.flush();
  }
  delay(50);
  esp_deep_sleep_start();
}

static void cpu_save(bool save) {
  static int mhz = CPU_FULL_MHZ;
  int want = save ? CPU_SAVE_MHZ : CPU_FULL_MHZ;
  if (want == mhz) return;
  if (setCpuFrequencyMhz(want)) {
    mhz = want;
    Serial.printf("[power] cpu %d MHz\n", mhz);
  }
}

// 배터리만으로 3.30V 아래 (battery_empty): "배터리 없음" 을 잠깐 보이고 잠든다. BOOT 버튼과 30분마다 타이머로 깬다
static void power_off_empty() {
  ui_toast("배터리 없음\n충전해 주세요", 3000);
  display_set_brightness(max<uint8_t>(settings_brightness(), 30));
  lv_refr_now(nullptr);
  delay(2500);
  esp_sleep_enable_timer_wakeup(EMPTY_RECHECK_US);
  Serial.println("[power] battery empty: sleeping, checking for power every 30 min");
  deep_sleep(false);
}

static StandbyState standby;
// 화면이 꺼졌거나(수동 절전·배터리 절약) 보호기인 동안 true. 이때 들어 올리면 켠다.
static bool screen_resting = false;

static void enter_standby() {
  standby.enter(display_wake_sequence());
  Serial.println("[power] standby: screen off, links kept (touch/BOOT wakes)");
}

// 빠른 설정 > USB 드라이브
static void start_usb_drive() {
  const char *why = usb_drive_start();
  if (why) ui_toast(why);
}

static void power_save() {
  static uint8_t shown = 255;
  static bool shown_saver = false;
  bool manual = standby.update(display_wake_sequence());
  uint32_t idle = millis() - display_last_touch_ms();
  bool busy = camera_ui_open() || video_recording() || (manual && gallery_open()) || usb_drive_active();
  bool powered = battery_pct() < 0 || battery_external_power();  // 배터리가 없으면 USB 전원으로 켜진 것
  bool battery_only = settings_auto_dim() && !powered && !busy;
  bool idle_long = !busy && settings_saver_ms() && idle > settings_saver_ms();
  bool saver = !manual && ((idle_long && !powered) || saver_demo_active());

  uint8_t level = settings_brightness();
  if (battery_only && idle > OFF_AFTER_MS) {
    level = 0;
  } else if (battery_only && idle > DIM_AFTER_MS) {
    level = 10;
  }
  if (powered && !busy && idle > POWERED_OFF_AFTER_MS) level = 0;
  if (manual) level = 0;
  screen_resting = manual || level == 0 || saver;
  if (saver && level > 0) level = min(level, (uint8_t)SAVER_BRIGHTNESS);
  if (powered && !busy && idle > POWERED_DIM_AFTER_MS && level > 0) level = min(level, (uint8_t)IDLE_BRIGHTNESS);
  // 사진·동영상을 보내거나 카드에 쓰는 중에는 잠들지 않는다
  bool transferring = photo_sending() || photo_streaming() || sd_video_active();
  // 수동 절전은 USB 전원에서도 CPU 를 낮추되 녹음/전송/카메라는 기존 속도를 유지한다.
  bool audio = mic_is_on() || askpanel_talk_state() == ASK_TALKING;
  cpu_save(manual ? standby.lower_cpu(busy, transferring, audio) : !powered && !busy && (level == 0 || saver));
  // 꺼지는 것은 배터리 절약과 따로 "자동 꺼짐" 설정을 따른다. 전원이 들어오면 화면만 쉬고 꺼지지 않는다
  if (!manual && settings_auto_off() && !powered && !busy && !transferring && idle > DEEP_SLEEP_AFTER_MS) deep_sleep();
  // 배터리 보호는 자동 꺼짐 설정·사진 전송과 상관없이 한다
  if (battery_empty()) power_off_empty();
  if (level == shown && saver == shown_saver) return;
  bool first = shown == 255;
  shown = level;
  shown_saver = saver;
  saver_set_visible(saver);
  display_set_brightness(level);
  display_set_sleeping(saver || level < settings_brightness());
  if (!first) Serial.printf("[power] screen %s%s\n", level == 0 ? "off" : level < settings_brightness() ? "dim" : "on",
                            saver ? " (saver)" : "");
}

// setup() 맨 앞: 화면·무선을 켜기 전에 배터리가 너무 낮으면 바로 다시 잔다 (켜는 전류로 전압 부족 재부팅을 되풀이했다).
// PC USB 가 꽂혀 있으면 (USB 신호가 오면) 켠다. 충전기만 꽂혔으면 전압이 오른 뒤 다음 타이머에 켜진다
static void sleep_if_battery_empty(bool timer_wake) {
  if (!battery_check_at_boot(timer_wake)) return;
  // 연결 감시는 처음에 "이어짐" 으로 시작해 USB 신호가 없으면 몇 ms 안에 바뀐다. PC 가 다시 알아보는 시간까지 기다린다
  delay(20);
  for (uint32_t start = millis(); millis() - start < 1500; delay(10)) {
    if (Serial.isPlugged()) return;
  }
  esp_sleep_enable_timer_wakeup(EMPTY_RECHECK_US);
  wake_on_boot_button();
  esp_deep_sleep_start();
}

// 화면이 쉬는 동안 들어 올리면 터치처럼 깨운다 (BOOT 버튼과 같지만 마이크는 건드리지 않는다)
// 수동 절전은 사용자가 일부러 끈 것이라 움직임으로는 깨우지 않는다 (터치·BOOT 로만)
static void wake_on_pickup() {
  if (!lifted) return;
  lifted = false;
  if (!screen_resting || standby.active() || !settings_pickup_wake()) return;
  Serial.println("[power] picked up, screen on");
  standby.wake();
  display_poke();
}

// 정보 화면 내용 (보이는 동안 1초마다)
static void show_info() {
  static uint32_t checked_ms = 0;
  static bool was_visible = false;
  bool visible = ui_info_visible();
  // 화면을 연 직후에는 바로 채운다
  bool just_opened = visible && !was_visible;
  was_visible = visible;
  if (!visible || (!just_opened && millis() - checked_ms < 1000)) return;
  checked_ms = millis();
  static const char *LINKS[] = {"없음", "USB", "블루투스", "Wi-Fi", "클라우드"};
  char text[800];
  char err[64];
  if (!health_last_error(err, sizeof(err))) strlcpy(err, "없음", sizeof(err));
  int pct = battery_pct();
  char bat[80];
  if (pct < 0) {
    snprintf(bat, sizeof(bat), "없음");
  } else {
    snprintf(bat, sizeof(bat), "%d%% (%.2fV)%s", pct, battery_mv() / 1000.0f, battery_charging() ? ", 충전 중" : "");
    int left = battery_minutes_left();
    if (left >= 0) {
      size_t n = strlen(bat);
      snprintf(bat + n, sizeof(bat) - n, ", 약 %d시간 %d분 남음", left / 60, left % 60);
    }
  }
  // 지금 쓰는 PC 도우미: 이름, 버전, 마지막 사용량 수집 시각(몇 분 전), 수집 오류
  const HelperInfo &h = link_helper();
  char pc[240];
  if (!h.known) {
    strlcpy(pc, "PC 도우미: 아직 소식 없음\n", sizeof(pc));
  } else {
    int n = snprintf(pc, sizeof(pc), "PC 도우미: %s, %s (proto %d)\n", h.host[0] ? h.host : "?",
                     h.ver[0] ? h.ver : "옛 버전", h.proto);
    time_t now = time(nullptr);
    if (h.at > 0 && now > 1700000000) {
      struct tm local;
      time_t at = (time_t)h.at;
      localtime_r(&at, &local);
      long ago = max(0L, (long)(now - at));
      char when[24];
      if (ago < 60) strlcpy(when, "방금", sizeof(when));
      else if (ago < 3600) snprintf(when, sizeof(when), "%ld분 전", ago / 60);
      else snprintf(when, sizeof(when), "%ld시간 전", ago / 3600);
      n += snprintf(pc + n, sizeof(pc) - n, "마지막 수집: %02d:%02d (%s)\n", local.tm_hour, local.tm_min, when);
    }
    if (h.err[0] && n < (int)sizeof(pc)) snprintf(pc + n, sizeof(pc) - n, "수집 오류: %s\n", h.err);
  }
  snprintf(text, sizeof(text),
           "PC 연결: %s\n"
           "Wi-Fi: %s\n"
           "배터리: %s\n"
           "화면 밝기: %d%%\n"
           "마이크: %s\n"
           "메모리: 내부 %uKB, PSRAM %uKB 남음\n"
           "켜진 지: %lu분 (%s)\n"
           "오류 재시작: %s\n"
           "%s"
           "펌웨어: " __DATE__ " " __TIME__ " (proto %d)",
           LINKS[link_active()], WiFi.isConnected() ? WiFi.localIP().toString().c_str() : "연결 안 됨", bat,
           settings_brightness(), mic_is_on() ? "켜짐" : "꺼짐", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
           (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024), (unsigned long)(millis() / 60000), health_boot_reason(), err,
           pc, FW_PROTO);
  ui_set_info(text);
}

// 상태줄의 날짜와 시각. 시각은 Wi-Fi(인터넷) 또는 PC 도우미에게서 받으며, 받기 전에는 비워 둔다.
static void show_clock() {
  static uint32_t checked_ms = 0;
  if (millis() - checked_ms < 1000) return;
  checked_ms = millis();

  char date[24] = "", hm[8] = "";
  time_t now = time(nullptr);
  if (now > 1700000000) {
    struct tm local;
    localtime_r(&now, &local);
    snprintf(date, sizeof(date), "%d월 %d일", local.tm_mon + 1, local.tm_mday);
    snprintf(hm, sizeof(hm), "%02d:%02d", local.tm_hour, local.tm_min);
  }
  ui_set_clock(date, hm);
  ui_set_battery(battery_pct(), battery_external_power());
  ui_set_wifi(net_wifi_bars());
}

// 내부 RAM 이 얼마나 남았는지 (부팅 단계별로 무엇이 얼마나 쓰는지 볼 때)
static void mem_log(const char *tag) {
  Serial.printf("[mem] %-10s internal free %6u largest %6u min %6u | psram free %u\n", tag,
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
  health_watch_feed();  // setup() 도 단계마다 감시한다 (한 단계가 LOOP_LIMIT_MS 를 넘으면 멈춘 것)
}

void setup() {
  // 512 바이트 이상의 malloc 은 PSRAM 에서 받는다 (기본 4KB). 내부 RAM 이 잘게 쪼개지는 것을 줄인다.
  // 내부 RAM 이 꼭 필요한 곳은 드라이버가 따로 지정해서 받으므로 영향이 없다.
  heap_caps_malloc_extmem_enable(512);
  bool timer_wake = esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_TIMER;
  if (timer_wake || esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_EXT0)
    rtc_gpio_deinit((gpio_num_t)BTN_BOOT);  // 잠들 때 깨우기용(RTC)으로 바꾼 핀을 다시 보통 입력으로
  sleep_if_battery_empty(timer_wake);
  bool after_drive = usb_drive_boot();
  usb_link_init();
  Serial.begin(115200);
  if (after_drive) usb_reconnect("leaving USB drive mode");  // PC 가 저장장치를 잊고 시리얼을 다시 알아보게
  if (esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_EXT0) {
    Serial.println("[power] woke from deep sleep (BOOT button)");
  } else if (timer_wake) {
    Serial.println("[power] woke from battery-empty sleep: power is back");
  } else if (esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_EXT1) {
    Serial.println("[power] woke from deep sleep (motion)");
    rtc_gpio_deinit((gpio_num_t)IMU_INT1);  // 센서는 imu_init() 이 처음 상태로 되돌린다
  }
  pinMode(BTN_BOOT, INPUT_PULLUP);
  health_init();
  health_watch_start();
  mem_log("start");

  display_init();
  mem_log("display");
  ui_init(rotate_by_button);
  mem_log("ui");
  camera_init();
  mem_log("camera");
  camera_ui_init();
  gallery_init();
  mem_log("camera_ui");
  saver_init();
  quickpanel_init(enter_standby, start_usb_drive, [] { deep_sleep(false); });
  ui_set_home_actions(camera_ui_show);
  imu_init();
  battery_init();
  prefs.begin("llm-deck");
  prefs.remove("rot_offset");  // 예전 펌웨어가 저장한 버튼 횟수 (어긋난 채 남아 있으면 계속 틀린 방향이 된다)
  settings_init();
  settings_set_mic_handler(set_mic);
  history_init();
  delay(50);  // 센서가 첫 값을 낼 때까지 잠깐 기다린다
  int start = imu_rotation();
  if (start >= 0) tilt = start;
  if (!settings_auto_rotate() && prefs.isKey("rot_fixed")) {
    // 자동 회전을 끈 채 버튼으로 맞춰 둔 방향
    tilt = prefs.getUChar("rot_fixed", 0) & 3;
    rotate_offset = 0;
  }
  float ax = 0, ay = 0, az = 0;
  imu_read(&ax, &ay, &az);
  Serial.printf("[main] tilt %d (accel %.2f %.2f %.2f), button %d\n", start, ax, ay, az, rotate_offset);
  apply_rotation();
  link_init(set_mic);
  mem_log("link");
  link_set_rotate(rotate_by_button);
  mic_init();
  mem_log("mic");
  net_init();
  mem_log("net");
  ble_link_init();
  mem_log("ble");
  cloud_init();
  solo_init();
  mem_log("cloud");
  photo_init();
  mem_log("photo");
  video_init();
  mirror_init();
  mem_log("video");
  speaker_init();
  Serial.printf("[main] setup done (%lu ms)\n", (unsigned long)millis());
}

void loop() {
  health_watch_feed();
  // 연결이 다 붙은 뒤(30초)와 그 뒤 5분마다 남은 내부 RAM 을 적는다
  static uint32_t mem_ms = 0;
  if ((!mem_ms && millis() > 30000) || (mem_ms && millis() - mem_ms > 300000)) {
    mem_ms = millis();
    mem_log("running");
  }
  static uint32_t level_ms = 0;

  ui_toast_loop();
  display_loop();
  usb_link_loop();
  net_loop();
  ble_link_loop();
  link_loop();
  if (boot_button_pressed()) {
    bool waking = standby.wake();
    display_poke();
    if (!waking) talk_button();
  }
  follow_tilt();
  wake_on_pickup();
  battery_loop();
  show_clock();
  camera_ui_loop();
  gallery_loop();
  sd_video_loop();
  mirror_loop();
  health_loop();
  history_loop();
  pcpanel_loop();
  askpanel_loop();
  speaker_loop(settings_speaker_page());
  show_info();
  usb_drive_loop();
  if (ui_settings_visible()) settings_loop();
  power_save();
  saver_loop();

  if (mic_is_on() && millis() - level_ms > 50) {
    level_ms = millis();
    ui_set_level(mic_level());
  }
  delay(5);
}
