#include "quickpanel.h"
#include "quick_swipe.h"
#include "usb_drive.h"
#include "display.h"
#include "completion_inbox.h"
#include "ui.h"
#include "settings.h"
#include <new>

LV_FONT_DECLARE(font_ko_14);
LV_FONT_DECLARE(font_ko_20);

struct QuickPanel {
  lv_disp_t *display = nullptr;
  lv_obj_t *overlay = nullptr, *sheet = nullptr, *handle = nullptr;
  lv_obj_t *power = nullptr, *power_dialog = nullptr;
  lv_obj_t *title = nullptr, *close = nullptr, *sleep = nullptr, *drive = nullptr, *pc = nullptr, *hint = nullptr;
  lv_obj_t *sleep_name = nullptr, *sleep_detail = nullptr, *drive_name = nullptr, *drive_detail = nullptr;
  lv_obj_t *pc_name = nullptr, *pc_detail = nullptr;
  lv_obj_t *notices = nullptr, *notice_text = nullptr, *read_all = nullptr, *banner = nullptr, *banner_text = nullptr;
  lv_obj_t *status = nullptr, *status_text = nullptr, *status_anchor = nullptr;
  bool tracking = false, header_touch = false;
  bool open = false;
  QuickSwipe swipe;
};
static QuickPanel panels[2];  // 원래 화면과 미러링 중 기기 화면은 서로 다른 LVGL 디스플레이
static void (*on_sleep)() = nullptr;
static void (*on_drive)() = nullptr;
static void (*on_power)() = nullptr;
static CompletionInbox *inbox = nullptr;  // PSRAM
static lv_timer_t *banner_timer = nullptr;
// 떠 있는 팝업이 결정 대기다: S31 급함 배너처럼 누르거나 풀릴 때까지 남고, 저절로 내려가는 알림이 덮지 않는다
static bool banner_sticky = false;
static char banner_tag[32];  // 떠 있는 결정 대기 팝업의 꼬리표
static void open_panel(QuickPanel &p);

static lv_obj_t *label(lv_obj_t *parent, const char *text, const lv_font_t *font, uint32_t color) {
  lv_obj_t *l = lv_label_create(parent);
  lv_label_set_text(l, text);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
  return l;
}

static void close_power_dialog(QuickPanel &p) {
  if (p.power_dialog) lv_obj_del(p.power_dialog);
  p.power_dialog = nullptr;
}

static void close(QuickPanel &p) {
  p.open = false;
  close_power_dialog(p);
  if (p.overlay) lv_obj_add_flag(p.overlay, LV_OBJ_FLAG_HIDDEN);
  if (p.notice_text) lv_label_set_text(p.notice_text, "새 알림이 없습니다");
}

static void close_clicked(lv_event_t *e) { close(*(QuickPanel *)lv_event_get_user_data(e)); }

static void refresh_counts();
// 알림은 이 버튼으로만 읽음 처리한다 (밝기·절전만 만지러 연 경우 남아 있게)
static void read_all_clicked(lv_event_t *) {
  if (inbox) inbox->clear();
  for (QuickPanel &p : panels) {
    if (p.notice_text) lv_label_set_text(p.notice_text, "새 알림이 없습니다");
    if (p.read_all) lv_obj_add_flag(p.read_all, LV_OBJ_FLAG_HIDDEN);
  }
  refresh_counts();
}

static void sleep_clicked(lv_event_t *) {
  for (QuickPanel &p : panels) close(p);
  if (on_sleep) on_sleep();
}

static void drive_clicked(lv_event_t *) {
  for (QuickPanel &p : panels) close(p);
  if (on_drive) on_drive();
}

static void power_cancel_clicked(lv_event_t *e) { close_power_dialog(*(QuickPanel *)lv_event_get_user_data(e)); }

static void power_confirm_clicked(lv_event_t *) {
  if (on_power) on_power();
}

static lv_obj_t *dialog_button(lv_obj_t *parent, const char *text, uint32_t color, lv_event_cb_t cb, QuickPanel *p) {
  lv_obj_t *b = lv_btn_create(parent);
  lv_obj_set_style_shadow_width(b, 0, 0);
  lv_obj_set_style_pad_hor(b, 14, 0);
  lv_obj_set_style_pad_ver(b, 6, 0);
  lv_obj_set_style_bg_color(b, lv_color_hex(color), 0);
  lv_obj_center(label(b, text, &font_ko_14, 0xFFFFFF));
  lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, p);
  return b;
}

// 잘못 눌러 꺼지지 않게 한 번 묻는다. 패널을 닫고 맨 위 층 전체를 덮어 뒤의 화면이 눌리지 않게 한다
static void power_clicked(lv_event_t *e) {
  QuickPanel &p = *(QuickPanel *)lv_event_get_user_data(e);
  close(p);
  p.power_dialog = lv_obj_create(lv_disp_get_layer_top(p.display));
  lv_obj_remove_style_all(p.power_dialog);
  lv_obj_add_flag(p.power_dialog, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(p.power_dialog, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_GESTURE_BUBBLE);
  lv_obj_set_size(p.power_dialog, lv_pct(100), lv_pct(100));
  lv_obj_set_style_bg_color(p.power_dialog, lv_color_black(), 0);
  lv_obj_set_style_bg_opa(p.power_dialog, LV_OPA_60, 0);
  lv_obj_t *box = lv_obj_create(p.power_dialog);
  lv_obj_remove_style_all(box);
  lv_obj_set_size(box, lv_pct(90), LV_SIZE_CONTENT);
  lv_obj_set_style_bg_color(box, lv_color_hex(0x1C232B), 0);
  lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(box, 10, 0);
  lv_obj_set_style_pad_all(box, 14, 0);
  lv_obj_set_style_pad_row(box, 8, 0);
  lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
  lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_center(box);
  label(box, "끌까요?", &font_ko_20, 0xFFFFFF);
  lv_obj_t *note = label(box, "다시 켜려면 BOOT 버튼", &font_ko_14, 0x8A939E);
  lv_label_set_long_mode(note, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(note, lv_pct(100));
  lv_obj_t *row = lv_obj_create(box);
  lv_obj_remove_style_all(row);
  lv_obj_set_size(row, lv_pct(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(row, 10, 0);
  dialog_button(row, "취소", 0x4A5560, power_cancel_clicked, &p);  // 끄기(빨강)와 헷갈리지 않게 회색
  dialog_button(row, "끄기", 0xD8433A, power_confirm_clicked, &p);
}

static void show_pc(QuickPanel &p) {
  if (!p.pc) return;
  bool off = settings_pc_off();
  lv_label_set_text(p.pc_name, off ? "PC 다시 연결" : "PC 연결 끊기");
  lv_label_set_text(p.pc_detail, off ? "지금 PC 와 끊겨 있음" : "USB/Wi-Fi/블루투스");
  lv_obj_set_style_bg_color(p.pc, lv_color_hex(off ? 0x4A2A2A : 0x2E2A40), 0);
}

static void pc_clicked(lv_event_t *) {
  settings_set_pc_off(!settings_pc_off());
  for (QuickPanel &p : panels) show_pc(p);
}

static void layout(QuickPanel &p) {
  int w = lv_disp_get_hor_res(p.display), h = lv_disp_get_ver_res(p.display);
  if (p.banner) {
    lv_obj_set_size(p.banner, w - 24, LV_SIZE_CONTENT);
    lv_obj_align(p.banner, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_width(p.banner_text, w - 52);
  }
  if (!p.overlay) return;
  lv_obj_set_size(p.overlay, w, h);
  lv_obj_set_pos(p.overlay, 0, 0);
  // 왼쪽은 알림, 오른쪽은 버튼 3개. 세로 화면은 폭이 좁아 버튼 이름을 줄이고 설명을 두 줄로 나눈다
  bool narrow = w < 300;
  int button_w = narrow ? 110 : 150, button_h = narrow ? 64 : 48;
  int column_h = button_h * 3 + 16, button_x = 12 + (w - 40) - button_w;
  lv_obj_set_size(p.sheet, w - 16, LV_MIN(h - 8, 56 + column_h + 52));
  lv_obj_set_pos(p.sheet, 8, 4);
  lv_obj_set_size(p.handle, 30, 3);
  lv_obj_set_pos(p.handle, (w - 16 - 30) / 2, 7);
  lv_obj_set_pos(p.title, 12, 23);
  lv_obj_set_size(p.close, 32, 30);
  lv_obj_set_pos(p.close, w - 16 - 40, 17);
  lv_obj_set_size(p.notices, w - 40 - button_w - 8, column_h);
  lv_obj_set_pos(p.notices, 12, 56);
  lv_obj_set_width(p.notice_text, lv_pct(100));
  // 절전 모드 줄 오른쪽 끝에 전원 버튼 (S31 과 같은 자리). 세로 화면은 폭이 좁아 작게 두고 절전 설명을 숨긴다
  int power_w = narrow ? 40 : button_h;
  lv_obj_set_size(p.sleep, button_w - power_w - 6, button_h);
  lv_obj_set_pos(p.sleep, button_x, 56);
  lv_obj_set_size(p.power, power_w, button_h);
  lv_obj_set_pos(p.power, button_x + button_w - power_w, 56);
  if (narrow) lv_obj_add_flag(p.sleep_detail, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_clear_flag(p.sleep_detail, LV_OBJ_FLAG_HIDDEN);
  lv_obj_set_size(p.drive, button_w, button_h);
  lv_obj_set_pos(p.drive, button_x, 56 + button_h + 8);
  lv_obj_set_size(p.pc, button_w, button_h);
  lv_obj_set_pos(p.pc, button_x, 56 + (button_h + 8) * 2);
  for (lv_obj_t *name : {p.sleep_name, p.drive_name, p.pc_name}) {
    lv_obj_set_style_text_font(name, narrow ? &font_ko_14 : &font_ko_20, 0);
    lv_obj_set_pos(name, 8, narrow ? 5 : 3);
  }
  for (lv_obj_t *detail : {p.sleep_detail, p.drive_detail, p.pc_detail}) {
    lv_obj_set_width(detail, (detail == p.sleep_detail ? button_w - power_w - 6 : button_w) - 16);
    lv_obj_set_pos(detail, 8, narrow ? 24 : 27);
  }
  lv_obj_set_pos(p.hint, 12, 56 + column_h + 8);
  lv_obj_set_width(p.hint, w - 40);
}

static void build(QuickPanel &p) {
  p.overlay = lv_obj_create(lv_disp_get_layer_top(p.display));
  lv_obj_remove_style_all(p.overlay);
  lv_obj_set_style_bg_color(p.overlay, lv_color_black(), 0);
  lv_obj_set_style_bg_opa(p.overlay, LV_OPA_70, 0);
  lv_obj_add_flag(p.overlay, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(p.overlay, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_GESTURE_BUBBLE);
  lv_obj_add_event_cb(p.overlay, close_clicked, LV_EVENT_CLICKED, &p);

  p.sheet = lv_obj_create(p.overlay);
  lv_obj_remove_style_all(p.sheet);
  lv_obj_add_flag(p.sheet, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(p.sheet, LV_OBJ_FLAG_GESTURE_BUBBLE);
  lv_obj_set_scroll_dir(p.sheet, LV_DIR_VER);
  lv_obj_set_style_bg_color(p.sheet, lv_color_hex(0x171E26), 0);
  lv_obj_set_style_bg_opa(p.sheet, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(p.sheet, 12, 0);
  p.handle = lv_obj_create(p.sheet);
  lv_obj_remove_style_all(p.handle);
  lv_obj_clear_flag(p.handle, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_color(p.handle, lv_color_hex(0x58616C), 0);
  lv_obj_set_style_bg_opa(p.handle, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(p.handle, 2, 0);
  p.title = label(p.sheet, "알림 / 빠른 설정", &font_ko_20, 0xE9EDF1);
  p.close = lv_btn_create(p.sheet);
  lv_obj_remove_style_all(p.close);
  lv_obj_clear_flag(p.close, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_t *x = label(p.close, "X", &font_ko_14, 0x8A939E);
  lv_obj_center(x);
  lv_obj_add_event_cb(p.close, close_clicked, LV_EVENT_CLICKED, &p);
  p.notices = lv_obj_create(p.sheet);
  lv_obj_remove_style_all(p.notices);
  lv_obj_set_scroll_dir(p.notices, LV_DIR_VER);
  lv_obj_clear_flag(p.notices, LV_OBJ_FLAG_GESTURE_BUBBLE);
  lv_obj_set_flex_flow(p.notices, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(p.notices, 8, 0);
  p.notice_text = label(p.notices, "새 알림이 없습니다", &font_ko_14, 0xB8E0CD);
  lv_label_set_long_mode(p.notice_text, LV_LABEL_LONG_WRAP);
  p.read_all = lv_btn_create(p.notices);
  lv_obj_set_size(p.read_all, LV_SIZE_CONTENT, 30);
  lv_obj_set_style_pad_hor(p.read_all, 10, 0);
  lv_obj_set_style_radius(p.read_all, 6, 0);
  lv_obj_set_style_shadow_width(p.read_all, 0, 0);
  lv_obj_set_style_bg_color(p.read_all, lv_color_hex(0x2A3038), 0);
  lv_obj_center(label(p.read_all, "모두 읽음", &font_ko_14, 0xE9EDF1));
  lv_obj_add_event_cb(p.read_all, read_all_clicked, LV_EVENT_CLICKED, nullptr);

  p.sleep = lv_btn_create(p.sheet);
  lv_obj_remove_style_all(p.sleep);
  lv_obj_clear_flag(p.sleep, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_color(p.sleep, lv_color_hex(0x253C38), 0);
  lv_obj_set_style_bg_opa(p.sleep, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(p.sleep, lv_color_hex(0x34564E), LV_STATE_PRESSED);
  lv_obj_set_style_radius(p.sleep, 8, 0);
  p.sleep_name = label(p.sleep, "절전 모드", &font_ko_20, 0xB8E0CD);
  p.sleep_detail = label(p.sleep, "화면 끄기 / 연결 유지", &font_ko_14, 0xB3C4BE);
  lv_label_set_long_mode(p.sleep_detail, LV_LABEL_LONG_WRAP);
  lv_obj_add_event_cb(p.sleep, sleep_clicked, LV_EVENT_CLICKED, nullptr);
  // 전원 끄기: 절전 모드 오른쪽의 빨간 정사각 버튼 (S31 과 같은 자리·색·아이콘)
  p.power = lv_btn_create(p.sheet);
  lv_obj_remove_style_all(p.power);
  lv_obj_clear_flag(p.power, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_color(p.power, lv_color_hex(0xD8433A), 0);
  lv_obj_set_style_bg_color(p.power, lv_color_hex(0xB8352B), LV_STATE_PRESSED);
  lv_obj_set_style_bg_opa(p.power, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(p.power, 8, 0);
  lv_obj_center(label(p.power, LV_SYMBOL_POWER, &lv_font_montserrat_20, 0xFFFFFF));
  lv_obj_add_event_cb(p.power, power_clicked, LV_EVENT_CLICKED, &p);

  p.drive = lv_btn_create(p.sheet);
  lv_obj_remove_style_all(p.drive);
  lv_obj_clear_flag(p.drive, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_color(p.drive, lv_color_hex(0x1F3045), 0);
  lv_obj_set_style_bg_opa(p.drive, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(p.drive, lv_color_hex(0x2B4560), LV_STATE_PRESSED);
  lv_obj_set_style_radius(p.drive, 8, 0);
  p.drive_name = label(p.drive, "USB 드라이브", &font_ko_20, 0xB8D4F0);
  p.drive_detail = label(p.drive, "PC 에서 SD 카드 열기", &font_ko_14, 0xA9B8C8);
  lv_label_set_long_mode(p.drive_detail, LV_LABEL_LONG_WRAP);
  lv_obj_add_event_cb(p.drive, drive_clicked, LV_EVENT_CLICKED, nullptr);

  p.pc = lv_btn_create(p.sheet);
  lv_obj_remove_style_all(p.pc);
  lv_obj_clear_flag(p.pc, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_opa(p.pc, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(p.pc, lv_color_hex(0x5A4A70), LV_STATE_PRESSED);
  lv_obj_set_style_radius(p.pc, 8, 0);
  p.pc_name = label(p.pc, "", &font_ko_20, 0xE0D4F0);
  p.pc_detail = label(p.pc, "", &font_ko_14, 0xC0B8C8);
  lv_label_set_long_mode(p.pc_detail, LV_LABEL_LONG_WRAP);
  lv_obj_add_event_cb(p.pc, pc_clicked, LV_EVENT_CLICKED, nullptr);
  show_pc(p);
  p.hint = label(p.sheet, "터치 / BOOT 버튼으로 깨우기\n상단을 위로 쓸어 닫기", &font_ko_14, 0x8A939E);
  layout(p);
  lv_obj_add_flag(p.overlay, LV_OBJ_FLAG_HIDDEN);
}

void quickpanel_init(void (*sleep_handler)(), void (*drive_handler)(), void (*power_handler)()) {
  on_sleep = sleep_handler;
  on_power = power_handler;
  on_drive = drive_handler;
  void *memory = ps_malloc(sizeof(CompletionInbox));
  if (memory) inbox = new (memory) CompletionInbox();
  panels[0].display = lv_disp_get_default();
  panels[1].display = lv_obj_get_disp(display_device_screen());
}

static void hide_banners(lv_timer_t *) {
  banner_sticky = false;
  for (QuickPanel &p : panels) if (p.banner) lv_obj_add_flag(p.banner, LV_OBJ_FLAG_HIDDEN);
  if (banner_timer) lv_timer_pause(banner_timer);
}

unsigned quickpanel_unread_count() { return inbox ? inbox->count() : 0; }

static void refresh_counts() {
  for (QuickPanel &p : panels) if (p.status_anchor) quickpanel_status_before(p.status_anchor);
  ui_layout_status();
}

static void open_panel(QuickPanel &p) {
  if (!p.overlay) build(p);
  char *snapshot = (char *)ps_malloc(CompletionInbox::SNAPSHOT_SIZE);
  if (snapshot) {
    if (inbox) inbox->snapshot(snapshot, CompletionInbox::SNAPSHOT_SIZE);
    else snapshot[0] = 0;
    lv_label_set_text(p.notice_text, snapshot[0] ? snapshot : "새 알림이 없습니다");
    if (snapshot[0]) lv_obj_clear_flag(p.read_all, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(p.read_all, LV_OBJ_FLAG_HIDDEN);
    free(snapshot);
    hide_banners(nullptr);
    refresh_counts();
  }
  show_pc(p);
  layout(p);
  lv_obj_scroll_to_y(p.sheet, 0, LV_ANIM_OFF);
  lv_obj_scroll_to_y(p.notices, 0, LV_ANIM_OFF);
  p.open = true;
  lv_obj_move_foreground(p.overlay);
  lv_obj_clear_flag(p.overlay, LV_OBJ_FLAG_HIDDEN);
}

static void banner_clicked(lv_event_t *e) {
  // 팝업을 닫는 것만으로는 읽음 처리하지 않는다. 상단 목록에서 다시 확인할 수 있다.
  QuickPanel &p = *(QuickPanel *)lv_event_get_user_data(e);
  lv_obj_add_flag(p.banner, LV_OBJ_FLAG_HIDDEN);
  banner_sticky = false;
}

static void status_clicked(lv_event_t *e) { open_panel(*(QuickPanel *)lv_event_get_user_data(e)); }

// 그 화면의 판. ui_init 이 quickpanel_init 보다 먼저 상태줄을 그려 아직 정해지지 않았을 수 있다
static QuickPanel *panel_of(lv_disp_t *display) {
  for (QuickPanel &p : panels) if (p.display == display) return &p;
  for (QuickPanel &p : panels) if (!p.display) {
    p.display = display;
    return &p;
  }
  return nullptr;
}

lv_obj_t *quickpanel_status_before(lv_obj_t *right) {
  QuickPanel *p = panel_of(lv_obj_get_disp(right));
  if (!p) return right;
  lv_disp_t *display = p->display;
  p->status_anchor = right;
  if (!p->status) {
    p->status = lv_btn_create(lv_disp_get_layer_sys(display));
    lv_obj_remove_style_all(p->status);
    lv_obj_set_size(p->status, 36, 24);
    lv_obj_clear_flag(p->status, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(p->status, lv_color_hex(0x2A3038), 0);
    lv_obj_set_style_bg_opa(p->status, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(p->status, 5, 0);
    lv_obj_add_event_cb(p->status, status_clicked, LV_EVENT_CLICKED, p);
    p->status_text = label(p->status, "", &lv_font_montserrat_14, 0xE0A030);
    lv_obj_center(p->status_text);
  }
  unsigned count = quickpanel_unread_count();
  if (!count) {
    lv_obj_add_flag(p->status, LV_OBJ_FLAG_HIDDEN);
    return right;
  }
  lv_label_set_text_fmt(p->status_text, LV_SYMBOL_BELL " %u", count);
  lv_obj_align_to(p->status, right, LV_ALIGN_OUT_LEFT_MID, -4, 0);
  lv_obj_clear_flag(p->status, LV_OBJ_FLAG_HIDDEN);
  return p->status;
}

void quickpanel_resolve(const char *tag) {
  if (!inbox || !tag || !*tag) return;
  if (banner_sticky && strncmp(banner_tag, tag, strlen(tag)) == 0) hide_banners(nullptr);  // 떠 있는 팝업이 그 결정이다
  ui_resolve_alert(tag);
  if (!inbox->remove(tag)) return;
  refresh_counts();
  for (QuickPanel &p : panels) if (p.open) open_panel(p);  // 보던 목록에서도 뺀다
}

void quickpanel_notify(const char *text, const char *tag) {
  if (!inbox || !text || !*text) return;
  inbox->push(text, tag);
  refresh_counts();
  display_poke();
  ui_log_alert(text, tag);  // 읽음 처리한 뒤에도 설정 > 알림 기록에서 다시 볼 수 있게
  // 이미 알림을 보는 중이면 새 완료 문구를 그 자리 목록에 더한다.
  for (QuickPanel &p : panels) if (p.open) { open_panel(p); return; }
  bool sticky = tag && *tag;
  if (banner_sticky && !sticky) return;  // 결정 대기 팝업을 완료 소식이 덮지 않는다 (알림함에는 남는다)
  banner_sticky = sticky;
  snprintf(banner_tag, sizeof(banner_tag), "%s", sticky ? tag : "");
  for (QuickPanel &p : panels) {
    if (!p.banner) {
      p.banner = lv_btn_create(lv_disp_get_layer_sys(p.display));
      lv_obj_remove_style_all(p.banner);
      lv_obj_clear_flag(p.banner, LV_OBJ_FLAG_SCROLLABLE);
      lv_obj_set_style_bg_color(p.banner, lv_color_hex(0x2A3038), 0);
      lv_obj_set_style_bg_opa(p.banner, LV_OPA_COVER, 0);
      lv_obj_set_style_radius(p.banner, 8, 0);
      lv_obj_set_style_border_width(p.banner, 2, 0);
      lv_obj_set_style_border_color(p.banner, lv_color_hex(0xD97757), 0);
      lv_obj_set_style_pad_all(p.banner, 12, 0);
      lv_obj_set_flex_flow(p.banner, LV_FLEX_FLOW_COLUMN);
      lv_obj_add_event_cb(p.banner, banner_clicked, LV_EVENT_CLICKED, &p);
      p.banner_text = label(p.banner, "", &font_ko_20, 0xE9EDF1);
      lv_label_set_long_mode(p.banner_text, LV_LABEL_LONG_WRAP);
      lv_obj_set_style_text_align(p.banner_text, LV_TEXT_ALIGN_CENTER, 0);
    }
    int w = lv_disp_get_hor_res(p.display);
    lv_obj_set_size(p.banner, w - 24, LV_SIZE_CONTENT);
    lv_obj_set_width(p.banner_text, w - 52);
    lv_label_set_text(p.banner_text, inbox->latest());
    lv_obj_update_layout(p.banner);
    lv_obj_align(p.banner, LV_ALIGN_CENTER, 0, 0);
    lv_obj_clear_flag(p.banner, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(p.banner);
  }
  if (!banner_timer) banner_timer = lv_timer_create(hide_banners, 5000, nullptr);
  lv_timer_reset(banner_timer);
  if (sticky) lv_timer_pause(banner_timer);
  else lv_timer_resume(banner_timer);
}

bool quickpanel_is_open() {
  for (QuickPanel &p : panels) if (p.open) return true;
  return false;
}

void quickpanel_layout() {
  for (QuickPanel &p : panels) {
    p.swipe.reset();
    layout(p);
  }
}

bool quickpanel_touch(lv_disp_t *display, int x, int y, bool down) {
  if (!on_sleep || usb_drive_active()) return false;  // USB 드라이브 화면에서는 열지 않는다
  QuickPanel *p = panel_of(display);
  if (!p) return false;
  if (down && !p->tracking) {
    p->tracking = true;
    p->header_touch = y < 56;
  }
  if (!down) p->tracking = false;
  // 알림 목록과 아래쪽 설정은 스크롤한다. 닫기 쓸기는 판의 상단에서만 시작한다.
  if (p->open && !p->header_touch) {
    p->swipe.reset();
    return false;
  }
  QuickSwipeAction action = p->swipe.sample(x, y, down, p->open);
  if (action == QuickSwipeAction::Open) {
    open_panel(*p);
  } else if (action == QuickSwipeAction::Close) {
    close(*p);
  }
  if (action != QuickSwipeAction::None) {
    // 상단의 회전/뒤로 버튼에서 시작했어도 손을 뗄 때 원래 버튼을 누르지 않는다.
    lv_indev_t *input = lv_indev_get_act();
    if (input) lv_indev_wait_release(input);
  }
  return p->swipe.consumed();
}
