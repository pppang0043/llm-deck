#include "askpanel.h"

#include "display.h"
#include "link.h"
#include "mic.h"
#include "pcmic.h"
#include "solo.h"
#include "ui.h"

LV_FONT_DECLARE(font_ko_14);
LV_FONT_DECLARE(font_ko_20);

#define COLOR_BG lv_color_hex(0x101418)
#define COLOR_DIM lv_color_hex(0x8A939E)
#define COLOR_ACCENT lv_color_hex(0xD97757)
#define COLOR_ROW lv_color_hex(0x1C232B)
#define COLOR_TALK lv_color_hex(0x2E7D5B)
#define COLOR_TALKING lv_color_hex(0xC8372D)
#define TALK_H 56
// 가로 화면에서는 말하기 버튼을 오른쪽에 세로로 둔다 (홈 화면 마이크 버튼처럼)
#define TALK_W 72


static bool wide = false;  // 가로 화면 (askpanel_layout 이 정한다)
static lv_obj_t *panel, *state_lbl, *new_btn, *mute_btn, *mute_lbl, *text_box, *q_lbl, *a_lbl, *talk_btn, *talk_lbl;
static bool talking = false;  // 녹음 중 (한 번 눌러 시작, 다시 눌러 끝)
static bool dictating = false;  // 지금 누른 것이 받아쓰기(사용량 화면 버튼)인지
static int dictate_step = DICTATE_IDLE;  // 받아쓰기 진행 (PC 가 알려 준다)
static char dictate_target[16] = "";  // 받아쓰기를 넣을 ORCA 세션 id (ORCA 화면에서 눌렀을 때. 아니면 빈 글자)
// 답을 PC 스피커로 읽어 줄지. 켤 때마다 음소거(읽지 않음)로 시작한다. PC 음량은 건드리지 않는다.
static bool voice = false;
static bool mic_ok = true;    // PC 마이크를 쓸 수 있는지 (PC 가 알려 준다. 모르면 된다고 본다)
// 준비·듣기·답 받는 중이 된 마지막 시각. PC 가 이만큼 아무 말이 없으면 (도우미가 다시 켜졌거나 멈춤) 표시를 지운다
#define BUSY_TIMEOUT_MS 70000
static uint32_t busy_ms = 0;
// 끝 신호는 약한 Wi-Fi 에서 빠질 수 있다 (2026-11-08: 보내지 못해 PC 가 60초를 기다렸다).
// PC 가 녹음 중이 아닌 상태를 알려 올 때까지 1초마다 다시 보낸다. PC 는 녹음 중이 아니면 끝 신호를 무시한다
#define STOP_RESENDS 8
#define STOP_RESEND_MS 1000
static int stop_resends = 0;
static uint32_t stop_ms = 0;
static const char *stop_json = "";

static lv_obj_t *add_label(lv_obj_t *parent, const char *text, const lv_font_t *font, lv_color_t color) {
  lv_obj_t *lbl = lv_label_create(parent);
  lv_label_set_text(lbl, text);
  lv_obj_set_style_text_font(lbl, font, 0);
  lv_obj_set_style_text_color(lbl, color, 0);
  return lbl;
}

int askpanel_talk_state() {
  if (talking) return ASK_TALKING;
  // PC 도우미가 없으면 기기 단독 질문 (solo.h). 받아쓰기는 PC 가 있어야 한다 (press 가 막는다)
  if (!link_pc_connected()) return solo_ready() ? ASK_READY : ASK_NO_PC;
  // 기기 마이크가 있으면 PC 마이크가 없어도 된다
  return mic_ok || mic_present() ? ASK_READY : ASK_NO_MIC;
}

void askpanel_refresh() {
  if (!talk_btn) return;
  int st = askpanel_talk_state();
  lv_obj_set_style_bg_color(talk_btn, st == ASK_TALKING ? COLOR_TALKING : st == ASK_READY ? COLOR_TALK : COLOR_ROW, 0);
  lv_obj_set_style_text_color(talk_lbl, st == ASK_READY || st == ASK_TALKING ? lv_color_white() : COLOR_DIM, 0);
  // 가로 화면의 버튼은 좁아서 작은 글씨로 여러 줄로 쓴다
  lv_obj_set_style_text_font(talk_lbl, wide ? &font_ko_14 : &font_ko_20, 0);
  if (st == ASK_READY && !link_pc_connected()) {
    lv_label_set_text(talk_lbl, wide ? LV_SYMBOL_AUDIO "\nClaude\n질문\n\n기기\n단독" : LV_SYMBOL_AUDIO "  눌러서 Claude 에 질문 (기기 단독)");
  } else if (wide) {
    lv_label_set_text(talk_lbl, st == ASK_TALKING ? LV_SYMBOL_AUDIO "\nClaude\n질문\n\n다\n말하면\n다시\n누르기"
                                : st == ASK_NO_PC ? "PC\n연결\n없음"
                                : st == ASK_NO_MIC ? "PC\n마이크\n없음"
                                                   : LV_SYMBOL_AUDIO "\nClaude\n질문\n\n눌러서\n말하기");
  } else {
    lv_label_set_text(talk_lbl, st == ASK_TALKING ? LV_SYMBOL_AUDIO "  Claude 질문 · 다 말하면 다시 누르기"
                                : st == ASK_NO_PC ? "PC 연결 없음"
                                : st == ASK_NO_MIC ? "PC 마이크 없음"
                                                   : LV_SYMBOL_AUDIO "  눌러서 Claude 에 질문");
  }
  ui_refresh_talk();
}

static bool press(bool dictate, const char *orca_id, bool browser = false) {
  if (dictate && !talking && !link_pc_connected()) {
    ui_toast("연결된 PC가 없습니다\nPC 도우미를 켜 주세요", 2500);
    return false;
  }
  int st = askpanel_talk_state();
  if (st == ASK_NO_PC) ui_toast("연결된 PC가 없습니다\nPC 도우미를 켜 주세요", 2500);
  if (st == ASK_NO_MIC) ui_toast(pcmic_why()[0] ? pcmic_why() : "PC에 쓸 수 있는 마이크가 없습니다", 2500);
  if (st != ASK_READY) return false;
  if (!link_pc_connected()) {
    const char *why = solo_start();
    if (why) {
      ui_toast(why, 2500);
      return false;
    }
    talking = true;
    dictating = false;
    stop_resends = 0;
    lv_label_set_text(state_lbl, "듣는 중... 말하세요");
    askpanel_refresh();
    return true;
  }
  // 기기 마이크가 있으면 녹음하는 동안 소리를 PC 로 보내고 "dev_mic" 로 알린다 (PC 가 PC 마이크보다 먼저 쓴다)
  bool dev = mic_present();
  char json[128];
  if (orca_id) {
    snprintf(json, sizeof(json), "{\"ask\":\"start\",\"mode\":\"dictate\",\"orca\":\"%s\"%s}", orca_id,
             dev ? ",\"dev_mic\":true" : "");
  } else {
    // 음소거를 풀어 두었으면 시작할 때도 알린다 (PC 가 60초에 스스로 녹음을 끝내도 읽어 주도록)
    snprintf(json, sizeof(json), "{\"ask\":\"start\"%s%s%s}",
             dictate ? ",\"mode\":\"dictate\"" : voice ? ",\"voice\":true" : "", dictate && browser ? ",\"browser\":true" : "",
             dev ? ",\"dev_mic\":true" : "");
  }
  mic_set_ask(dev);
  stop_resends = 0;  // 새 녹음을 끝내면 안 된다
  link_send_event(json);
  snprintf(dictate_target, sizeof(dictate_target), "%s", orca_id ? orca_id : "");
  talking = true;
  dictating = dictate;
  // PC 가 마이크를 열 때까지 (처음엔 몇 초 걸린다). 열리면 PC 가 "듣는 중" 으로 바꾼다
  if (dictate) {
    dictate_step = DICTATE_PREPARING;
  } else {
    lv_label_set_text(state_lbl, "마이크 준비 중...");
  }
  busy_ms = millis();
  askpanel_refresh();
  return true;
}

bool askpanel_press(bool dictate) {
  return press(dictate, nullptr);
}

bool askpanel_press_orca(const char *id) {
  return press(true, id);
}

bool askpanel_press_browser() {
  return press(true, nullptr, true);
}

const char *askpanel_dictate_target() {
  return dictate_target;
}

bool askpanel_release() {
  if (!talking) return false;
  if (solo_recording()) {
    solo_stop(false);
    talking = false;
    lv_label_set_text(state_lbl, "받아 적는 중...");
    askpanel_refresh();
    return true;
  }
  stop_json = voice && !dictating ? "{\"ask\":\"stop\",\"voice\":true}" : "{\"ask\":\"stop\"}";
  link_send_event(stop_json);
  stop_resends = STOP_RESENDS;
  stop_ms = millis();
  talking = false;
  mic_set_ask(false);
  if (dictating) {
    dictate_step = DICTATE_WRITING;
  } else {
    // PC 가 앞 녹음을 처리하는 중이면 그 상태가 먼저 온다 (이 녹음은 줄을 서서 기다린다)
    lv_label_set_text(state_lbl, "받아 적는 중...");
  }
  askpanel_refresh();
  return true;
}

void askpanel_set_mic(bool available) {
  if (available == mic_ok) return;
  mic_ok = available;
  askpanel_refresh();
}

bool askpanel_dictating() {
  return talking && dictating;
}

// 한 번 누르면 듣기 시작, 다시 누르면 끝내고 묻는다
static void talk_event(lv_event_t *e) {
  if (!talking) {
    askpanel_press(false);
  } else if (!dictating) {
    askpanel_release();
  }
}

static void draw_mute() {
  lv_label_set_text(mute_lbl, voice ? LV_SYMBOL_VOLUME_MAX : LV_SYMBOL_MUTE);
  lv_obj_set_style_bg_color(mute_btn, voice ? COLOR_TALK : COLOR_ROW, 0);
}

static void mute_event(lv_event_t *e) {
  voice = !voice;
  draw_mute();
  // 음소거로 바꾸면 PC 가 읽던 답도 바로 멈춘다
  if (!voice && link_pc_connected()) link_send_event("{\"ask\":\"mute\"}");
  ui_toast(voice ? "답을 PC 스피커로 읽어 줍니다" : "음소거: 답을 글로만 보여 줍니다", 1500);
}

static void new_event(lv_event_t *e) {
  // 기기 단독 질문은 한 번에 하나라 이어 대화가 없다: 화면만 지운다
  if (link_pc_connected()) link_send_event("{\"ask\":\"new\"}");
  lv_label_set_text(q_lbl, "");
  lv_label_set_text(a_lbl, "");
}

void askpanel_build(lv_obj_t *parent) {
  panel = lv_obj_create(parent);
  lv_obj_remove_style_all(panel);
  lv_obj_set_style_bg_color(panel, COLOR_BG, 0);
  lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
  lv_obj_set_style_pad_all(panel, 10, 0);
  lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(panel, LV_OBJ_FLAG_HIDDEN);
  lv_obj_align(add_label(panel, "질문", &font_ko_20, COLOR_ACCENT), LV_ALIGN_TOP_LEFT, 0, 0);
  state_lbl = add_label(panel, "", &font_ko_14, COLOR_DIM);

  new_btn = lv_btn_create(panel);
  lv_obj_set_size(new_btn, 88, 44);
  lv_obj_set_style_bg_color(new_btn, COLOR_ROW, 0);
  lv_obj_set_style_shadow_width(new_btn, 0, 0);
  lv_obj_set_style_pad_all(new_btn, 0, 0);
  lv_obj_add_event_cb(new_btn, new_event, LV_EVENT_CLICKED, NULL);
  lv_obj_center(add_label(new_btn, "새 대화", &font_ko_20, lv_color_white()));

  // 음소거 (기본). 풀면 답이 다 나온 뒤 PC 가 소리로 읽어 준다.
  mute_btn = lv_btn_create(panel);
  lv_obj_set_size(mute_btn, 52, 44);
  lv_obj_set_style_shadow_width(mute_btn, 0, 0);
  lv_obj_set_style_pad_all(mute_btn, 0, 0);
  lv_obj_add_event_cb(mute_btn, mute_event, LV_EVENT_CLICKED, NULL);
  mute_lbl = add_label(mute_btn, "", &lv_font_montserrat_14, lv_color_white());
  lv_obj_center(mute_lbl);
  draw_mute();

  // 질문과 답. 길면 위아래로 밀어 본다.
  text_box = lv_obj_create(panel);
  lv_obj_remove_style_all(text_box);
  lv_obj_set_flex_flow(text_box, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(text_box, 6, 0);
  lv_obj_set_scroll_dir(text_box, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(text_box, LV_SCROLLBAR_MODE_AUTO);
  q_lbl = add_label(text_box, "", &font_ko_14, COLOR_DIM);
  lv_label_set_long_mode(q_lbl, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(q_lbl, lv_pct(100));
  a_lbl = add_label(text_box, "", &font_ko_20, lv_color_white());
  lv_label_set_long_mode(a_lbl, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(a_lbl, lv_pct(100));

  talk_btn = lv_btn_create(panel);
  lv_obj_set_style_radius(talk_btn, 14, 0);
  lv_obj_set_style_shadow_width(talk_btn, 0, 0);
  lv_obj_add_event_cb(talk_btn, talk_event, LV_EVENT_CLICKED, NULL);
  lv_obj_set_style_pad_all(talk_btn, 0, 0);
  talk_lbl = add_label(talk_btn, "", &font_ko_20, lv_color_white());
  lv_obj_set_style_text_align(talk_lbl, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_center(talk_lbl);
  askpanel_refresh();
}

void askpanel_layout(int x, int y, int w, int h) {
  lv_obj_set_size(panel, w, h);
  lv_obj_set_pos(panel, x, y);
  int inner_w = w - 20, inner_h = h - 20;
  lv_obj_align(state_lbl, LV_ALIGN_TOP_LEFT, 48, 4);
  lv_obj_align(new_btn, LV_ALIGN_TOP_RIGHT, 0, -2);
  lv_obj_align_to(mute_btn, new_btn, LV_ALIGN_OUT_LEFT_MID, -6, 0);
  // 상태 글자는 제목과 음소거 버튼 사이에 (좁으면 끝을 줄인다)
  lv_label_set_long_mode(state_lbl, LV_LABEL_LONG_DOT);
  lv_obj_set_width(state_lbl, inner_w - 48 - 88 - 6 - 52 - 6);
  wide = w > h;
  if (wide) {
    lv_obj_set_size(text_box, inner_w - TALK_W - 8, inner_h - 50);
    lv_obj_set_size(talk_btn, TALK_W, inner_h - 50);
    lv_obj_set_pos(talk_btn, inner_w - TALK_W, 50);
  } else {
    lv_obj_set_size(text_box, inner_w, inner_h - 50 - TALK_H - 8);
    lv_obj_set_size(talk_btn, inner_w, TALK_H);
    lv_obj_set_pos(talk_btn, 0, inner_h - TALK_H);
  }
  lv_obj_set_pos(text_box, 0, 50);
  askpanel_refresh();
}

void askpanel_show(bool on) {
  if (on) {
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_HIDDEN);
  } else {
    // 듣는 중에 다른 화면으로 가면 녹음을 버린다
    if (talking && !dictating) {
      if (solo_recording()) solo_stop(true);
      else link_send_event("{\"ask\":\"cancel\"}");
      talking = false;
      mic_set_ask(false);
      askpanel_refresh();
    }
    lv_obj_add_flag(panel, LV_OBJ_FLAG_HIDDEN);
  }
}

int askpanel_dictate_step() {
  return dictate_step;
}

void askpanel_set(JsonObjectConst ask) {
  const char *state = ask["state"] | "";
  // 받아쓰기는 질문 화면을 건드리지 않고 사용량 화면 버튼에만 보여 준다 (결과는 PC 가 알림으로 보낸다)
  // PC 가 녹음을 스스로 끝냈으면 (60초 넘음, 마이크 오류) 버튼도 듣는 중을 푼다
  bool recording = strcmp(state, "preparing") == 0 || strcmp(state, "listening") == 0;
  if (!recording) stop_resends = 0;  // PC 가 끝 신호를 받았다
  if (talking && !recording) {
    talking = false;
    mic_set_ask(false);
    askpanel_refresh();
  }
  if (strcmp(ask["mode"] | "ask", "dictate") == 0) {
    busy_ms = (ask["done"] | false) ? 0 : millis();
    dictate_step = strcmp(state, "preparing") == 0   ? DICTATE_PREPARING
                   : strcmp(state, "listening") == 0 ? DICTATE_LISTENING
                   : strcmp(state, "thinking") == 0  ? DICTATE_WRITING
                                                     : DICTATE_IDLE;
    ui_refresh_talk();
    return;
  }
  int queued = ask["queued"] | 0;
  // 기다리는 녹음이 있으면 PC 가 아직 일하는 중이다
  busy_ms = (ask["done"] | false) && !queued ? 0 : millis();
  if (strcmp(state, "preparing") == 0) {
    lv_label_set_text(state_lbl, "마이크 준비 중...");
  } else if (strcmp(state, "listening") == 0) {
    lv_label_set_text(state_lbl, "듣는 중... 말하세요");
  } else if (queued > 0) {
    // 녹음을 마치고 처리를 기다리는 것이 더 있다
    lv_label_set_text_fmt(state_lbl, "%s (+%d 대기)", strcmp(state, "thinking") == 0 ? "답 받는 중..." : "다음 것 처리 중...",
                          queued);
  } else if (strcmp(state, "thinking") == 0) {
    lv_label_set_text(state_lbl, "답 받는 중...");
  } else {
    lv_label_set_text(state_lbl, "");
  }
  // 준비·듣는 중에는 앞 질문·답을 그대로 둔다 (말을 다 하면 새 질문으로 바뀐다)
  if (strcmp(state, "listening") != 0 && strcmp(state, "preparing") != 0) {
    lv_label_set_text(q_lbl, ask["q"] | "");
    lv_label_set_text(a_lbl, ask["a"] | "");
    lv_obj_set_style_text_color(a_lbl, strcmp(state, "error") == 0 ? COLOR_ACCENT : lv_color_white(), 0);
    // 답이 나오는 동안은 끝을 따라가고, 다 나오면 질문부터 읽게 맨 위로 둔다
    if (ask["done"] | false) {
      lv_obj_scroll_to_y(text_box, 0, LV_ANIM_OFF);
    } else {
      lv_obj_update_layout(text_box);
      lv_obj_scroll_to_y(text_box, LV_COORD_MAX, LV_ANIM_OFF);
    }
  }
  // 질문 화면이 아닐 때 답이 오면 화면을 깨우고 알린다
  display_poke();
  if (lv_obj_has_flag(panel, LV_OBJ_FLAG_HIDDEN) && (ask["done"] | false) && strcmp(state, "done") == 0) {
    ui_toast("질문의 답이 왔습니다", 2000);
  }
}

void askpanel_loop() {
  static SoloView solo;
  if (solo_poll(&solo)) {
    JsonDocument doc;
    doc["state"] = solo.state;
    doc["q"] = solo.q;
    doc["a"] = solo.a;
    doc["done"] = solo.done;
    askpanel_set(doc.as<JsonObjectConst>());
  }
  if (stop_resends > 0 && millis() - stop_ms >= STOP_RESEND_MS) {
    stop_ms = millis();
    stop_resends--;
    link_send_event(stop_json);
  }
  if (!busy_ms || millis() - busy_ms < BUSY_TIMEOUT_MS) return;
  // PC 가 70초 동안 아무것도 안 보냈다. 듣는 중이었으면 (PC 는 60초에 스스로 끝낸다) 끝을 보내 본다
  if (talking) askpanel_release();
  busy_ms = 0;
  if (dictate_step != DICTATE_IDLE) {
    dictate_step = DICTATE_IDLE;
    ui_refresh_talk();
    ui_toast("PC에서 받아쓰기 결과가 오지 않았습니다", 2500);
    return;
  }
  lv_label_set_text(state_lbl, "");
  lv_label_set_text(a_lbl, "PC에서 답이 오지 않았습니다\n다시 눌러 주세요");
  lv_obj_set_style_text_color(a_lbl, COLOR_ACCENT, 0);
}
