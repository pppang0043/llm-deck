#include "vibehome.h"

#include <Arduino.h>

#include "askpanel.h"
#include "link.h"
#include "orcabot.h"
#include "psram_json.h"
#include "settings.h"
#include "ui.h"

LV_FONT_DECLARE(font_ko_14);

#define STALE_MS 60000
#define SEEN_MS 300000  // 이만큼 요약을 못 받으면 불빛을 끄고 결정을 숨긴다
#define BTN_H 44        // 손가락 크기 (규격 3.2)
#define ROW_H 32
#define LIGHT_ROWS 4
#define EDGE 4
#define PAD 6

static const lv_color_t TEXT = lv_color_white(), DIM = lv_color_hex(0x8A939E), LINE = lv_color_hex(0x2A323C),
                        REC = lv_color_hex(0x0B4FB3), BAD = lv_color_hex(0xE0483C);

static JsonDocument last(PSRAM_JSON);
static uint32_t got_ms;
static bool seen, show_lights, shown_fresh;
static char later_id[96], sent_id[96];
static void (*app_cb)(int);
static lv_obj_t *box, *head, *summary, *gist, *opts[3], *opt_lbl[3], *fixed[3], *lights, *rows[LIGHT_ROWS], *dots[LIGHT_ROWS],
    *names[LIGHT_ROWS], *states[LIGHT_ROWS], *more_lbl, *empty_lbl, *apps[3], *edge[4], *later_dot;
static char row_ids[LIGHT_ROWS][64];
static int box_w, box_h;

static lv_obj_t *plain(lv_obj_t *parent) {
  lv_obj_t *o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  return o;
}

static lv_obj_t *text(lv_obj_t *parent, lv_color_t color) {
  lv_obj_t *l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, &font_ko_14, 0);
  lv_obj_set_style_text_color(l, color, 0);
  lv_label_set_text(l, "");
  return l;
}

static bool fresh() { return seen && link_pc_connected() && millis() - got_ms < STALE_MS; }
static JsonObjectConst top() { return fresh() ? last["top"].as<JsonObjectConst>() : JsonObjectConst(); }
static bool snoozed() {
  JsonObjectConst t = last["top"].as<JsonObjectConst>();
  if (!t.isNull() && (t["later"] | false)) return true;  // 음성 "나중에" (도우미가 표시한다, companion/voice_command.py)
  return !t.isNull() && later_id[0] && strcmp(later_id, t["id"] | "") == 0;
}

static void render();

static void send_answer(int opt) {
  JsonObjectConst t = top();
  if (t.isNull() || opt < 0 || opt >= (int)t["replies"].size()) return;
  if (sent_id[0] && strcmp(sent_id, t["id"] | "") == 0) return ui_toast("앞의 답을 보내는 중입니다", 2000);
  char json[160];
  snprintf(json, sizeof(json), "{\"bot\":\"answer\",\"id\":\"%s\",\"item\":%d,\"opt\":%d}", t["bot_id"] | "", t["n"] | 0, opt);
  if (!link_send_event(json)) return ui_toast("PC로 보내지 못했습니다", 2000);
  snprintf(sent_id, sizeof(sent_id), "%s", t["id"] | "");
  render();
}

static int recommended() {
  int i = 0;
  for (JsonObjectConst r : top()["replies"].as<JsonArrayConst>()) {
    if (r["recommended"] | false) return i;
    i++;
  }
  return -1;
}

// 0,1 선택지, 2 선택지 더보기 (결정 창), 3 추천 답, 4 말로 답, 5 나중에
static void tap(int slot) {
  JsonObjectConst t = top();
  if (t.isNull()) return;
  if (slot < 2) return send_answer(slot);
  if (slot == 3) return send_answer(recommended());
  if (slot == 2 || slot == 4) {  // 결정 창을 열고, 말로 답이면 받아쓰기도 시작한다
    orcabot_open(t["bot_id"] | "", slot == 4 ? t["n"] | 0 : 0);
    ui_show("orca");
    return;
  }
  snprintf(later_id, sizeof(later_id), "%s", t["id"] | "");  // 나중에: PC 창·텔레그램에 남고 불빛은 노랑 점
  render();
}

static bool risky() { return top()["irreversible"] | false; }
static void on_short(lv_event_t *e) {
  int slot = (intptr_t)lv_event_get_user_data(e);
  if (risky() && (slot < 2 || slot == 3)) return ui_toast("되돌릴 수 없는 결정입니다\n길게 눌러 보냅니다", 2500);
  tap(slot);
}
static void on_long(lv_event_t *e) {
  int slot = (intptr_t)lv_event_get_user_data(e);
  if (risky() && (slot < 2 || slot == 3)) tap(slot);
}

static lv_obj_t *button(lv_obj_t *parent, int slot, lv_obj_t **lbl) {
  lv_obj_t *b = lv_btn_create(parent);
  lv_obj_set_style_shadow_width(b, 0, 0);
  lv_obj_set_style_radius(b, 8, 0);
  lv_obj_set_style_pad_all(b, 2, 0);
  lv_obj_set_style_bg_color(b, LINE, 0);
  lv_obj_add_event_cb(b, on_short, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)slot);
  lv_obj_add_event_cb(b, on_long, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)slot);
  *lbl = text(b, TEXT);
  lv_label_set_long_mode(*lbl, LV_LABEL_LONG_DOT);
  lv_obj_set_style_text_align(*lbl, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_center(*lbl);
  return b;
}

static void place_row(lv_obj_t **row, lv_obj_t **lbls, int count, int y) {
  int w = (box_w - PAD * (count - 1)) / count;
  for (int i = 0; i < count; i++) {
    lv_obj_set_size(row[i], w, BTN_H);
    lv_obj_set_pos(row[i], i * (w + PAD), y);
    if (lbls) lv_obj_set_width(lbls[i], w - 8);
  }
}

static const char *state_word(const char *s, lv_color_t *color) {
  if (!strcmp(s, "wait")) return *color = lv_color_hex(0xE0A030), "결정 대기";
  if (!strcmp(s, "fail")) return *color = BAD, "실패";
  if (!strcmp(s, "work")) return *color = lv_color_hex(0x4A90D9), "작업 중";
  if (!strcmp(s, "done")) return *color = lv_color_hex(0x2E8B5E), "끝";
  return *color = LINE, "쉼";
}

static void age_text(char *out, size_t size, int s) {
  if (s < 60) snprintf(out, size, "방금");
  else if (s < 3600) snprintf(out, size, "%d분", s / 60);
  else snprintf(out, size, "%d시간", s / 3600);
}

static void show(lv_obj_t *o, bool on) { on ? lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN) : lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); }

static void render() {
  if (!box) return;
  bool ok = fresh();
  JsonObjectConst t = top();
  if (t.isNull() || strcmp(sent_id, t["id"] | "")) sent_id[0] = 0;  // 보낸 결정이 빠지면 다시 누를 수 있다
  if (last["top"].isNull()) later_id[0] = 0;
  static char top_seen[96];
  if (strcmp(top_seen, t["id"] | "")) {  // 새 결정이 오면 신호등에서 결정 카드로 돌아온다
    snprintf(top_seen, sizeof(top_seen), "%s", t["id"] | "");
    if (top_seen[0]) show_lights = false;
  }
  bool decide = !t.isNull() && !show_lights && !snoozed();
  char line[300], age[16];
  JsonObjectConst counts = last["counts"];
  if (ok) snprintf(line, sizeof(line), counts["fail"] | 0 ? "결정 %d · 작업 %d · 실패 %d" : "결정 %d · 작업 %d",
                   counts["wait"] | 0, counts["work"] | 0, counts["fail"] | 0);
  else line[0] = 0;
  lv_label_set_text(summary, line);
  show(head, decide);
  show(gist, decide);
  for (lv_obj_t *o : fixed) show(o, decide);
  show(lights, !decide);
  if (decide) {
    bool sending = sent_id[0];
    age_text(age, sizeof(age), t["waited_s"] | 0);
    snprintf(line, sizeof(line), "%s · %s", t["bot"] | "", age);
    lv_label_set_text(head, sending ? "보내는 중…" : line);
    if (risky()) lv_label_set_text(summary, "되돌릴 수 없음 · 길게 눌러 보냄");
    lv_obj_set_style_text_color(summary, risky() ? BAD : DIM, 0);
    lv_label_set_text(gist, t["gist"] | "");
    JsonArrayConst replies = t["replies"];
    int n = replies.size(), shown = n > 2 ? 3 : n;  // 선택지 2개 + 더보기 (화면 크기)
    for (int i = 0; i < 3; i++) {
      show(opts[i], i < shown);
      if (i >= shown) continue;
      bool more = i == 2;
      bool rec = !more && (replies[i]["recommended"] | false);
      if (more) snprintf(line, sizeof(line), "더보기 +%d", n - 2);
      else snprintf(line, sizeof(line), rec ? "추천 · %s" : "%s", replies[i]["label"] | "");
      lv_label_set_text(opt_lbl[i], line);
      lv_obj_set_style_bg_color(opts[i], rec ? REC : LINE, 0);
      lv_obj_set_style_bg_opa(opts[i], sending ? LV_OPA_40 : LV_OPA_COVER, 0);
    }
    if (shown) place_row(opts, opt_lbl, shown, 60);
    lv_obj_set_style_bg_opa(fixed[0], recommended() >= 0 && !sending ? LV_OPA_COVER : LV_OPA_30, 0);
    return;
  }
  for (lv_obj_t *o : opts) show(o, false);
  lv_obj_set_style_text_color(summary, DIM, 0);
  JsonArrayConst sessions = last["sessions"];
  int count = ok ? sessions.size() : 0, shown = count < LIGHT_ROWS ? count : LIGHT_ROWS;
  for (int i = 0; i < LIGHT_ROWS; i++) {
    show(rows[i], i < shown);
    row_ids[i][0] = 0;
    if (i >= shown) continue;
    JsonObjectConst s = sessions[i];
    lv_color_t color;
    const char *word = state_word(s["state"] | "", &color);
    age_text(age, sizeof(age), s["age_s"] | 0);
    snprintf(line, sizeof(line), "%s %s", word, age);
    lv_obj_set_style_bg_color(dots[i], color, 0);
    lv_label_set_text(names[i], s["bot"] | "");
    lv_label_set_text(states[i], line);
    snprintf(row_ids[i], sizeof(row_ids[i]), "%s", s["bot_id"] | "");
  }
  if (count > LIGHT_ROWS) snprintf(line, sizeof(line), "외 %d개", count - LIGHT_ROWS);
  else line[0] = 0;
  lv_label_set_text(more_lbl, line);
  lv_label_set_text(empty_lbl, !ok ? (seen ? "PC 도우미를 기다리는 중" : "") : shown ? "" : "할 일 없음");
}

static void on_row(lv_event_t *e) {
  int i = (intptr_t)lv_event_get_user_data(e);
  if (!row_ids[i][0]) return;
  if (strncmp(row_ids[i], "bot_", 4) == 0) orcabot_open(row_ids[i], 0);
  ui_show("orca");
}

// ---- 색 신호 (S31 main/vibe_logic.h 와 같은 규칙) ----
enum class Signal : uint8_t { Off, Done, Work, Fail, Wait, WaitDot, Listen };

static Signal pick() {
  if (!settings_vibe_light()) return Signal::Off;
  if (askpanel_talk_state() == ASK_TALKING) return Signal::Listen;
  if (!fresh()) return Signal::Off;
  const char *l = last["light"] | "off";
  if (!strcmp(l, "wait")) return snoozed() ? Signal::WaitDot : Signal::Wait;
  if (!strcmp(l, "fail")) return Signal::Fail;
  if (!strcmp(l, "work")) return Signal::Work;
  if (!strcmp(l, "done")) return Signal::Done;
  return Signal::Off;
}

static uint32_t scale(uint32_t rgb, uint32_t level) {
  return ((rgb >> 16 & 0xFF) * level / 255) << 16 | ((rgb >> 8 & 0xFF) * level / 255) << 8 | (rgb & 0xFF) * level / 255;
}

static uint32_t signal_rgb(Signal s, uint32_t t) {
  switch (s) {
    case Signal::Wait: return (t / 500) % 2 ? 0 : 0xFFB000;  // 노랑만 깜빡인다
    case Signal::Fail: return 0xFF0000;
    case Signal::Listen: return 0x9040FF;
    case Signal::Done: return t < 1500 ? 0x00FF40 : 0;  // 한 번 켰다 끈다
    case Signal::Work: {  // 느리고 어둡게 숨쉬기
      uint32_t p = t % 4000, up = p < 2000 ? p : 4000 - p;
      return scale(0x0050FF, 40 + 120 * up / 2000);
    }
    default: return 0;
  }
}

static void tick(lv_timer_t *) {
  static Signal shown = Signal::Off;
  static uint32_t since, shown_rgb = 1;
  static bool shown_seen;
  if (vibehome_seen() != shown_seen) {  // 홈 모양(예전 홈 ↔ 결정 먼저)을 다시 고른다
    shown_seen = !shown_seen;
    if (app_cb) app_cb(-1);
  }
  bool ok = fresh();
  if (ok != shown_fresh) {  // 오래되거나 PC 가 끊기면 결정을 숨긴다
    shown_fresh = ok;
    render();
  }
  Signal s = pick();
  if (s != shown) {
    shown = s;
    since = millis();
  }
  uint32_t rgb = s == Signal::WaitDot ? 0 : signal_rgb(s, millis() - since);
  if (rgb != shown_rgb) {
    shown_rgb = rgb;
    for (lv_obj_t *e : edge) {
      if (rgb) lv_obj_set_style_bg_color(e, lv_color_hex(rgb), 0);
      show(e, rgb);
    }
  }
  show(later_dot, s == Signal::WaitDot);
}

// ---- 만들기 ----

void vibehome_build(lv_obj_t *home, void (*on_app)(int index)) {
  app_cb = on_app;
  box = plain(home);
  head = text(box, TEXT);
  lv_label_set_long_mode(head, LV_LABEL_LONG_DOT);
  summary = text(box, DIM);
  gist = text(box, TEXT);
  lv_label_set_long_mode(gist, LV_LABEL_LONG_DOT);
  for (int i = 0; i < 3; i++) opts[i] = button(box, i, &opt_lbl[i]);
  static const char *const FIXED[] = {"추천 답", "말로 답", "나중에"};
  for (int i = 0; i < 3; i++) {
    lv_obj_t *l;
    fixed[i] = button(box, 3 + i, &l);
    lv_label_set_text(l, FIXED[i]);
  }
  lv_obj_set_style_bg_color(fixed[0], REC, 0);
  lights = plain(box);
  for (int i = 0; i < LIGHT_ROWS; i++) {
    lv_obj_t *r = rows[i] = plain(lights);
    lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(r, LINE, LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(r, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_add_event_cb(r, on_row, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)i);
    dots[i] = plain(r);
    lv_obj_set_size(dots[i], 12, 12);
    lv_obj_set_style_radius(dots[i], 6, 0);
    lv_obj_set_style_bg_opa(dots[i], LV_OPA_COVER, 0);
    lv_obj_align(dots[i], LV_ALIGN_LEFT_MID, 2, 0);
    names[i] = text(r, TEXT);
    lv_label_set_long_mode(names[i], LV_LABEL_LONG_DOT);
    states[i] = text(r, DIM);
  }
  more_lbl = text(lights, DIM);
  empty_lbl = text(lights, DIM);
  static const char *const APPS[] = {"ORCA", "사용량", "더보기"};
  static const int APP_INDEX[] = {0, 1, 5};
  for (int i = 0; i < 3; i++) {
    apps[i] = lv_btn_create(box);
    lv_obj_set_style_shadow_width(apps[i], 0, 0);
    lv_obj_set_style_radius(apps[i], 8, 0);
    lv_obj_set_style_bg_color(apps[i], lv_color_hex(0x1C232B), 0);
    lv_obj_add_event_cb(apps[i], [](lv_event_t *e) { app_cb((intptr_t)lv_event_get_user_data(e)); }, LV_EVENT_CLICKED,
                        (void *)(intptr_t)APP_INDEX[i]);
    lv_obj_t *l = text(apps[i], TEXT);
    lv_label_set_text(l, APPS[i]);
    lv_obj_center(l);
  }
  for (lv_obj_t *&e : edge) {
    e = plain(lv_layer_top());
    lv_obj_clear_flag(e, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_opa(e, LV_OPA_COVER, 0);
    lv_obj_add_flag(e, LV_OBJ_FLAG_HIDDEN);
  }
  later_dot = plain(lv_layer_top());
  lv_obj_set_size(later_dot, 8, 8);
  lv_obj_set_style_radius(later_dot, 4, 0);
  lv_obj_set_style_bg_color(later_dot, lv_color_hex(0xFFB000), 0);
  lv_obj_set_style_bg_opa(later_dot, LV_OPA_COVER, 0);
  lv_obj_add_flag(later_dot, LV_OBJ_FLAG_HIDDEN);
  lv_timer_create(tick, 100, nullptr);
}

// 가로 화면에 들어가게: 머리 18, 질문 2줄, 선택지 44, 고정 줄 44, 앱 줄 42
void vibehome_layout(int w, int h) {
  if (!box) return;
  box_w = w - 2 * PAD;
  box_h = h - PAD;
  lv_obj_set_pos(box, PAD, 2);
  lv_obj_set_size(box, box_w, box_h);
  lv_obj_set_pos(head, 0, 0);
  lv_obj_set_width(head, box_w / 2);
  lv_obj_align(summary, LV_ALIGN_TOP_RIGHT, 0, 0);
  lv_obj_set_pos(gist, 0, 20);
  lv_obj_set_size(gist, box_w, 38);
  int apps_y = box_h - 42;
  place_row(fixed, nullptr, 3, apps_y - BTN_H - PAD);
  for (int i = 0; i < 3; i++) {
    int aw = (box_w - PAD * 2) / 3;
    lv_obj_set_size(apps[i], aw, 40);
    lv_obj_set_pos(apps[i], i * (aw + PAD), apps_y);
  }
  lv_obj_set_pos(lights, 0, 20);
  lv_obj_set_size(lights, box_w, apps_y - 20);
  // 가로 화면은 4줄 + '외 N개'(15px)가 앱 줄 위에 다 들어가게 줄 간격을 줄인다
  int pitch = min(ROW_H, (apps_y - 20 - 15 - 2) / LIGHT_ROWS);
  for (int i = 0; i < LIGHT_ROWS; i++) {
    lv_obj_set_size(rows[i], box_w, pitch - 2);
    lv_obj_set_pos(rows[i], 0, i * pitch);
    lv_obj_set_width(names[i], box_w - 110);
    lv_obj_align(names[i], LV_ALIGN_LEFT_MID, 20, 0);
    lv_obj_align(states[i], LV_ALIGN_RIGHT_MID, -2, 0);
  }
  lv_obj_set_pos(more_lbl, 20, LIGHT_ROWS * pitch);
  lv_obj_align(empty_lbl, LV_ALIGN_CENTER, 0, 0);
  int dw = lv_disp_get_hor_res(nullptr), dh = lv_disp_get_ver_res(nullptr);
  const int16_t pos[4][4] = {{0, 0, (int16_t)dw, EDGE}, {0, (int16_t)(dh - EDGE), (int16_t)dw, EDGE},
                             {0, 0, EDGE, (int16_t)dh}, {(int16_t)(dw - EDGE), 0, EDGE, (int16_t)dh}};
  for (int i = 0; i < 4; i++) {
    lv_obj_set_pos(edge[i], pos[i][0], pos[i][1]);
    lv_obj_set_size(edge[i], pos[i][2], pos[i][3]);
  }
  lv_obj_set_pos(later_dot, 1, 1);  // 상태줄 글자와 종을 가리지 않게 왼쪽 위 구석
  render();
}

void vibehome_show(bool on) {
  if (box) show(box, on);
}

bool vibehome_talk() {
  if (!box || lv_obj_has_flag(box, LV_OBJ_FLAG_HIDDEN) || top().isNull() || show_lights || snoozed()) return false;
  tap(4);
  return true;
}

void vibehome_set(JsonObjectConst vibe) {
  if ((vibe["v"] | 0) != 1) return;  // 모르는 판이면 지금 화면을 둔다
  last.set(vibe);
  got_ms = millis();
  seen = true;  // 홈 모양은 tick 이 바꾼다
  shown_fresh = true;
  render();
}

// 5분 넘게 요약이 없으면(옛 도우미로 바꿈, PC 꺼짐) 예전 홈으로 돌아간다
bool vibehome_seen() { return seen && millis() - got_ms < SEEN_MS; }

void vibehome_swipe(bool up) {
  if (up == show_lights) return;
  show_lights = up;
  render();
}
