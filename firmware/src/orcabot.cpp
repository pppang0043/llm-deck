#include "orcabot.h"

#include <Preferences.h>

#include "askpanel.h"
#include "link.h"
#include "alerts.h"
#include "orca_ring.h"
#include "orcapanel.h"
#include "quickpanel.h"
#include "ui.h"

LV_FONT_DECLARE(font_ko_14);
LV_FONT_DECLARE(font_ko_20);

// S31 deck(idf/deck/main/ui.cpp 의 봇 탭)을 기준으로 320x240 / 240x320 화면에 맞췄다. 글은 14px, 긴 글은 위아래로 민다
#define MAX_BOTS 8
#define CHAT_LINES 10     // companion/orca.py CHAT_MAX_MSGS
#define CHAT_ITEMS 3      // MAX_ITEMS
#define ITEM_OPTIONS 4    // MAX_OPTIONS
#define MAX_DECISIONS 8   // MAX_DECISION_IDS
#define SIDE 8
#define TAB_MIN 56        // 봇을 골랐을 때 탭 폭 (세로 화면의 탭 폭과 같다). 남는 폭은 봇 이름
#define FOOT_H 52         // 대화 화면 아래: 말하기, 결정
#define CARD_H 44         // 봇 목록 한 줄: 상태 점, 이름, 오른쪽에 상태 (홈 신호등과 같은 모양)
#define TAP_H 48          // 결정 창·탭의 누르는 높이
#define SEND_MS 20000          // 선택지 답: 도우미가 orca CLI 로 보내는 데 보통 1초 안
#define DICTATE_SEND_MS 90000  // 받아쓰기 답: 녹음을 받아 적고 보내기까지

#define C_TEXT 0xE9EDF1
#define C_DIM 0x8A939E
#define C_WARN 0xE0A030
#define C_BAD 0xD8433A
#define C_GOOD 0x4CC38A
#define C_ACCENT 0xD97757
#define C_LINE 0x2A3038

struct Bot {
  char id[16];
  char title[96];
  char state[16];
  int need;
  int d[MAX_DECISIONS];  // 기다리는 결정 id (도우미 "d", 비교와 알림 꼬리표에만 쓴다)
  int dn;
  bool has_d;
  uint32_t asked_at;  // 이 봇의 결정 알림음을 마지막으로 낸 때 (S31 ORCA_QUIET_MS)
};
struct ChatLine {
  char role;  // 'm' 오너, 'b' 봇, 'n' 다른 메일 제목
  char text[640];
};
struct ChatItem {
  int n;
  char q[300], title[96], gist[200], detail[1024];
  char opts[ITEM_OPTIONS][256];
  int opt_count, more_opts, more_qs;
  uint8_t rec_mask;
};
struct Chat {
  char id[16];
  ChatLine lines[CHAT_LINES];
  int line_count;
  ChatItem items[CHAT_ITEMS];
  int item_count, more_items;
};

// 내부 RAM 을 아끼려고 PSRAM 에 둔다 (orcabot_build)
static Bot *bots, *seen;
static int bot_n, seen_n;
static bool seen_ok;  // seen 이 지난 목록이다 (알림함에 이미 있는 결정). 켠 뒤와 PC 연결이 끊겨 지운 뒤에는 false
static int *told, told_n;  // 알린 결정 번호 (ORCA_TOLD 개, PSRAM). NVS deck/told 에 남겨 재부팅해도 다시 울리지 않는다
static bool told_known;    // 알린 기록이 있다. 거짓이면(이 펌웨어를 처음 올림) 받은 첫 목록을 기준으로만 쓴다
static uint32_t pc_lost_at;
static bool pc_lost_done;
static Chat *chat, *chat_in;

static lv_obj_t *tab_btn[2], *view, *list, *talk, *head_name, *msgs, *say_btn, *decide_btn, *decide;
static int tabs_x, tabs_y, tabs_w, tabs_h;  // 상태줄에서 탭(과 봇 이름)이 쓰는 자리
static void place_tabs();
static int view_w = 320, view_h = 178;
static bool tab_bot = true;  // 봇 탭이 기본이다 (S31 과 같다). 봇이 없으면 세션을 보인다
static bool visible;
static bool tabs_on;  // ORCA 화면이 보인다: 상태줄의 탭을 보인다 (세션이 없어 봇 쪽을 숨겨도 탭은 남는다)
static char open_id[16];  // 대화를 연 봇. 비면 봇 목록
static int item_at = -1;  // 연 결정 (chat->items 칸)
static bool auto_decide;  // 봇을 열면 결정이 먼저
static bool q_open;       // 결정 창의 접은 글을 펼쳤다
static int answered[8], answered_n;  // 이 봇에서 답한 결정 번호. 도우미 목록에서 빠질 때까지 다시 묻지 않는다
static char answered_for[16];
static bool msgs_dirty, list_dirty = true;
static char decide_sig[96];  // 결정 창을 마지막으로 만든 내용 (같으면 다시 만들지 않는다)
static int decide_n = -1;    // 그 창의 결정 번호 (같은 결정을 다시 만들면 읽던 자리를 지킨다)
static uint32_t chat_version;
// 결정 답 보내기: 도우미 결과("r")를 받을 때까지 "보내는 중". 실패하거나 답이 없으면 같은 결정에서 다시 고른다
enum class Send : uint8_t { None, Sending, Failed };
static Send send_state;
static int send_n;
static uint32_t send_until, result_seen;
static bool result_first = true;
static char send_why[64];

static void redraw();

static void copy(char *out, size_t size, const char *text) { snprintf(out, size, "%s", text ? text : ""); }

static lv_obj_t *text_label(lv_obj_t *parent, uint32_t color, const char *text) {
  lv_obj_t *l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, &font_ko_14, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
  lv_label_set_text(l, text);
  return l;
}

// 같은 글이면 넣지 않는다 (LVGL 은 같은 글도 다시 그린다)
static void set_text(lv_obj_t *l, const char *text) {
  if (strcmp(lv_label_get_text(l), text) != 0) lv_label_set_text(l, text);
}

static lv_obj_t *one_line(lv_obj_t *parent, uint32_t color, const char *text, int w) {
  lv_obj_t *l = text_label(parent, color, text);
  lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
  lv_obj_set_width(l, w);
  return l;
}

static lv_obj_t *one_line20(lv_obj_t *parent, uint32_t color, const char *text, int w) {
  lv_obj_t *l = one_line(parent, color, text, w);
  lv_obj_set_style_text_font(l, &font_ko_20, 0);
  return l;
}

static lv_obj_t *button(lv_obj_t *parent, uint32_t color, const char *text, int w, int h) {
  lv_obj_t *b = lv_btn_create(parent);
  lv_obj_set_size(b, w, h);
  lv_obj_set_style_radius(b, 8, 0);
  lv_obj_set_style_shadow_width(b, 0, 0);
  lv_obj_set_style_pad_all(b, 2, 0);
  lv_obj_set_style_bg_color(b, lv_color_hex(color), 0);
  lv_obj_t *t = one_line(b, C_TEXT, text, w - 8);
  lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_center(t);
  return b;
}

static void plain(lv_obj_t *obj) {
  lv_obj_remove_style_all(obj);
  lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
}

static lv_obj_t *scroller(lv_obj_t *parent) {
  lv_obj_t *o = lv_obj_create(parent);
  plain(o);
  // 눌리는 칸이어야 끌기가 이 칸을 민다 (S31 2026-12-02)
  lv_obj_add_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_flex_flow(o, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_scroll_dir(o, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(o, LV_SCROLLBAR_MODE_AUTO);
  lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLL_CHAIN);
  return o;
}

static const Bot *find_bot(const char *id) {
  for (int i = 0; i < bot_n; i++) {
    if (strcmp(bots[i].id, id) == 0) return &bots[i];
  }
  return nullptr;
}

// 봇 상태 이름. 결정 기다림은 "권한 요청"이 아니라 "결정 대기"다 (S31 bot_state_name)
static const char *state_name(const Bot &b, uint32_t *color) {
  if (b.need > 0 || strcmp(b.state, "permission") == 0) return *color = C_BAD, "결정 대기";
  if (strcmp(b.state, "done") == 0) return *color = C_GOOD, "끝남";
  if (strcmp(b.state, "waiting") == 0 || strcmp(b.state, "awaiting-input") == 0) return *color = C_WARN, "입력 대기";
  if (strcmp(b.state, "working") == 0) return *color = C_ACCENT, "작업 중";
  return *color = C_DIM, "대기";
}

// 도우미가 붙인 " · 결정 N" 을 뗀다
static void bot_name(const Bot &b, char *out, size_t size) {
  copy(out, size, b.title[0] ? b.title : b.id);
  char *cut = strstr(out, " · 결정");
  if (cut) *cut = 0;
}

static bool loaded() { return chat && strcmp(chat->id, open_id) == 0; }

static bool answered_has(int n) {
  for (int i = 0; i < answered_n; i++) {
    if (answered[i] == n) return true;
  }
  return false;
}

// from 칸부터 돌아가며 아직 답하지 않은 첫 결정 칸. 없으면 -1
static int next_item(int from) {
  int count = loaded() ? chat->item_count : 0;
  for (int k = 0; k < count; k++) {
    int i = (from + k) % count;
    if (!answered_has(chat->items[i].n)) return i;
  }
  return -1;
}

static int pending_items() {
  int n = 0;
  for (int i = 0; loaded() && i < chat->item_count; i++) n += !answered_has(chat->items[i].n);
  return n;
}

static void send_start(int n, uint32_t ms) {
  send_state = Send::Sending;
  send_n = n;
  send_until = (lv_tick_get() + ms) | 1;
  send_why[0] = 0;
}

static void send_fail(const char *why) {
  send_state = Send::Failed;
  copy(send_why, sizeof(send_why), why);
}

// 이 봇에 받아쓰기하는 중인지 (듣는 중, 받아 적는 중)
static bool dictating_here() {
  return open_id[0] && strcmp(askpanel_dictate_target(), open_id) == 0 &&
         (askpanel_dictating() || askpanel_dictate_step() != DICTATE_IDLE);
}

static const char *dictate_text() {
  int step = askpanel_dictate_step();
  return !askpanel_dictating() ? "보내는 중..." : step == DICTATE_PREPARING ? "마이크 준비 중..." : "말하고 다시 누르기";
}

static void open_bot(const char *id) {
  if (strcmp(open_id, id) != 0) msgs_dirty = true;
  if (strcmp(answered_for, id) != 0) {
    copy(answered_for, sizeof(answered_for), id);
    answered_n = 0;
    send_state = Send::None;
  }
  q_open = false;
  copy(open_id, sizeof(open_id), id);
  tab_bot = true;
  item_at = -1;
  auto_decide = true;
  decide_sig[0] = 0;
  // 도우미가 그 봇의 대화와 결정을 보내기 시작한다 (ORCA 화면은 바꾸지 않는다)
  char json[64];
  snprintf(json, sizeof(json), "{\"orca\":\"activate\",\"id\":\"%s\"}", id);
  link_send_event(json);
  redraw();
}

static void on_tab(lv_event_t *e) {
  tab_bot = (intptr_t)lv_event_get_user_data(e) == 0;
  orcapanel_refresh();  // 세션 쪽과 봇 쪽 중 보일 것을 바꾼다
}

static void on_card(lv_event_t *e) {
  if (!link_pc_connected()) return ui_toast("연결된 PC가 없습니다", 2000);
  int i = (intptr_t)lv_event_get_user_data(e);
  if (i >= 0 && i < bot_n) open_bot(bots[i].id);
}

static void on_back(lv_event_t *) {
  if (askpanel_dictating() && strcmp(askpanel_dictate_target(), open_id) == 0) {
    return ui_toast("받아쓰기 중입니다\n받아쓰기를 끝내 주세요", 2500);
  }
  open_id[0] = 0;
  item_at = -1;
  list_dirty = true;
  redraw();
}

// 받아쓰기를 시작하기 직전에 무엇의 답인지 알린다: n 은 결정 번호, 0 은 보통 대화
static void bot_dictate(int item) {
  if (!askpanel_dictating()) {
    char json[96];
    snprintf(json, sizeof(json), "{\"bot\":\"dictate_item\",\"id\":\"%s\",\"item\":%d}", open_id, item);
    link_send_event(json);
  }
  orcapanel_dictate(open_id);  // 받아 적은 글은 도우미가 그 봇에 보낸다
}

static void on_say(lv_event_t *) {
  if (!link_pc_connected()) return ui_toast("연결된 PC가 없습니다", 2000);
  bot_dictate(0);
  redraw();
}

static void on_decide(lv_event_t *) {
  item_at = next_item(0);
  if (item_at < 0) ui_toast("결정 항목을 불러오는 중입니다", 2000);
  redraw();
}

// 연 결정에 받아쓰기로 답하기 (누를 때마다 시작·끝)
static void item_dictate() {
  if (send_state == Send::Sending && !dictating_here()) return ui_toast("앞의 답을 보내는 중입니다\n결과를 기다려 주세요", 2500);
  bool stop = askpanel_dictating() && strcmp(askpanel_dictate_target(), open_id) == 0;
  int n = chat->items[item_at].n;
  bot_dictate(n);
  // 녹음을 끝냈다: 받아 적고 봇에 보낼 때까지 이 결정에서 기다린다 (도우미 결과로 다음 결정)
  if (stop) send_start(n, DICTATE_SEND_MS);
}

// 결정 창의 버튼: 0..선택지 수-1 은 답, -1 닫기, -2 다음 결정, -3 받아쓰기로 답하기, -4 자세히/접기
static void on_option(lv_event_t *e) {
  int opt = (intptr_t)lv_event_get_user_data(e);
  bool on_item = item_at >= 0 && item_at < chat->item_count;
  if (on_item && opt >= 0 && send_state == Send::Sending) {
    return ui_toast("앞의 답을 보내는 중입니다\n결과를 기다려 주세요", 2500);
  }
  if ((opt >= 0 || opt == -3) && !link_pc_connected()) return ui_toast("연결된 PC가 없습니다", 2000);
  if (opt == -4) {
    q_open = !q_open;
    decide_n = -2;  // 펼치거나 접으면 창 맨 위부터 (읽던 자리는 다른 글의 자리다)
  } else if (opt == -3 && on_item) {
    item_dictate();
  } else if (opt == -2) {
    item_at = next_item(item_at + 1);
    q_open = false;
  } else if (opt >= 0 && on_item) {
    int n = chat->items[item_at].n;
    char json[128];
    snprintf(json, sizeof(json), "{\"bot\":\"answer\",\"id\":\"%s\",\"item\":%d,\"opt\":%d}", open_id, n, opt);
    if (link_send_event(json)) {
      send_start(n, SEND_MS);
    } else {
      send_n = n;
      send_fail("PC로 보내지 못했습니다");
    }
  } else {
    item_at = -1;
    auto_decide = false;  // 닫았다: 불러오는 중이던 결정 창도 다시 열지 않는다
  }
  redraw();
}

static void add_bubble(char role, const char *text) {
  int width = view_w - 2 * SIDE;
  lv_obj_t *row = lv_obj_create(msgs);
  plain(row);
  lv_obj_set_size(row, width, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(row, role == 'm' ? LV_FLEX_ALIGN_END : role == 'b' ? LV_FLEX_ALIGN_START : LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  lv_obj_t *bubble = lv_obj_create(row);
  plain(bubble);
  lv_obj_set_size(bubble, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_style_pad_all(bubble, role == 'n' ? 1 : 6, 0);
  lv_obj_set_style_radius(bubble, 10, 0);
  if (role != 'n') {
    lv_obj_set_style_bg_color(bubble, lv_color_hex(role == 'm' ? 0x2B4A73 : 0x26313D), 0);
    lv_obj_set_style_bg_opa(bubble, LV_OPA_COVER, 0);
  }
  lv_obj_t *t = text_label(bubble, role == 'n' ? C_DIM : C_TEXT, "");
  // LVGL 8 은 내용 폭 글이 최대 폭에서 줄을 넘기지 않는다: 폭을 재서 넘치면 정한 폭으로 감싼다. 말풍선은 한쪽으로 치우쳐 보이게 줄인다
  int max_w = role == 'n' ? width - 4 : width - 40, w = max_w;
  if (strlen(text) < 80) {
    lv_point_t size;
    lv_txt_get_size(&size, text, &font_ko_14, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    w = LV_MIN(size.x + 2, max_w);
  }
  lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(t, w);
  lv_label_set_text(t, text);
}

static void fill_list() {
  lv_obj_clean(list);
  int w = view_w - 2 * SIDE;
  // 결정을 기다리는 봇을 위로 (결정 먼저). 나머지는 PC 가 보낸 차례
  int order[MAX_BOTS], n = 0;
  for (int pass = 0; pass < 2; pass++) {
    for (int i = 0; i < bot_n; i++) {
      if ((bots[i].need > 0) == (pass == 0)) order[n++] = i;
    }
  }
  for (int k = 0; k < n; k++) {
    int i = order[k];
    const Bot &b = bots[i];
    uint32_t color;
    const char *state = state_name(b, &color);
    lv_obj_t *box = lv_obj_create(list);
    plain(box);
    lv_obj_add_flag(box, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLL_CHAIN);
    lv_obj_set_size(box, w, CARD_H);
    lv_obj_set_style_radius(box, 8, 0);
    lv_obj_set_style_bg_color(box, lv_color_hex(b.need > 0 ? 0x2A2414 : 0x1C232B), 0);
    lv_obj_set_style_bg_color(box, lv_color_hex(C_LINE), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_add_event_cb(box, on_card, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    lv_obj_t *dot = lv_obj_create(box);
    plain(dot);
    lv_obj_set_size(dot, 12, 12);
    lv_obj_set_style_radius(dot, 6, 0);
    lv_obj_set_style_bg_color(dot, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
    lv_obj_align(dot, LV_ALIGN_LEFT_MID, 10, 0);
    char name[96], line[32];
    bot_name(b, name, sizeof(name));
    if (b.need > 0) snprintf(line, sizeof(line), "결정 %d", b.need);
    else copy(line, sizeof(line), state);
    lv_obj_t *st = one_line(box, color, line, 84);
    lv_obj_set_style_text_align(st, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_align(st, LV_ALIGN_RIGHT_MID, -10, 0);
    lv_obj_align(one_line20(box, C_TEXT, name, w - 32 - 84 - 10), LV_ALIGN_LEFT_MID, 32, 0);
  }
}

// 선택지 버튼: 긴 글은 줄을 넘겨 끝까지 보인다
static lv_obj_t *choice(lv_obj_t *parent, uint32_t color, const char *text, int w) {
  lv_obj_t *b = lv_btn_create(parent);
  lv_obj_set_size(b, w, LV_SIZE_CONTENT);
  lv_obj_set_style_min_height(b, TAP_H, 0);
  lv_obj_set_style_radius(b, 10, 0);
  lv_obj_set_style_shadow_width(b, 0, 0);
  lv_obj_set_style_pad_ver(b, 10, 0);
  lv_obj_set_style_bg_color(b, lv_color_hex(color), 0);
  lv_obj_t *t = text_label(b, C_TEXT, text);
  lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(t, w - 16);
  lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_center(t);
  return b;
}

// 결정 창: 머리(번호·제목) -> 맥락 -> 질문(길면 접고 "자세히") -> 선택지 -> 받아쓰기 -> 자른 것 안내 -> 다음/닫기.
// 창은 위아래로 밀어 읽는다 (작은 화면이라 긴 글은 스크롤)
static void fill_decide() {
  const ChatItem &it = chat->items[item_at];
  int pending = pending_items();
  int w = view_w - 2 * SIDE - 20;  // 창 안쪽 폭
  int line_h = lv_font_get_line_height(&font_ko_14);
  char head[160], more[24] = "";
  if (pending > 1) snprintf(more, sizeof(more), " (남은 %d)", pending);
  snprintf(head, sizeof(head), "결정 %d%s%s%s", it.n, more, it.title[0] ? " · " : "", it.title);
  auto lines_of = [&](const char *text) {
    lv_point_t size;
    lv_txt_get_size(&size, text, &font_ko_14, 0, 0, w, LV_TEXT_FLAG_NONE);
    return size.y / line_h;
  };
  bool long_q = it.detail[0] || lines_of(head) > 2 || (it.gist[0] && lines_of(it.gist) > 2) || lines_of(it.q) > 3;
  auto folded = [&](uint32_t color, const char *text, int max_lines) {
    lv_obj_t *t = text_label(decide, color, text);
    lv_label_set_long_mode(t, q_open ? LV_LABEL_LONG_WRAP : LV_LABEL_LONG_DOT);
    lv_obj_set_width(t, w);
    if (!q_open && lines_of(text) > max_lines) lv_obj_set_height(t, line_h * max_lines);
  };
  folded(C_WARN, head, 2);
  bool sending = send_state == Send::Sending && send_n == it.n;
  if (sending || (send_state == Send::Failed && send_n == it.n)) {
    char status[120];
    if (sending) {
      snprintf(status, sizeof(status), "보내는 중... 도우미 확인을 기다립니다");
    } else {
      snprintf(status, sizeof(status), "전송 실패: %s\n다시 골라 주세요", send_why);
    }
    lv_obj_t *st = text_label(decide, sending ? C_WARN : C_BAD, status);
    lv_label_set_long_mode(st, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(st, w);
  }
  if (it.gist[0]) folded(C_DIM, it.gist, 2);
  if (q_open && it.detail[0]) {  // 결정 본문은 펼쳤을 때만 (길면 도우미가 자르고 "(Orca에서 보기)")
    lv_obj_t *d = text_label(decide, C_TEXT, it.detail);
    lv_label_set_long_mode(d, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(d, w);
  }
  folded(C_TEXT, it.q, 3);
  if (long_q) {
    lv_obj_add_event_cb(button(decide, 0x273442, q_open ? "접기" : "자세히", 112, TAP_H), on_option, LV_EVENT_CLICKED, (void *)(intptr_t)-4);
  }
  for (int o = 0; o < it.opt_count; o++) {
    // 봇이 추천한 선택지는 "추천 · " 을 붙이고 노란 테두리로 가른다
    bool rec = it.rec_mask & (1u << o);
    char text[sizeof(it.opts[0]) + 16];
    snprintf(text, sizeof(text), rec ? "추천 · %s" : "%s", it.opts[o]);
    lv_obj_t *b = choice(decide, rec ? 0x1F7A4D : 0x2E8B5E, text, w);
    if (rec) {
      lv_obj_set_style_border_color(b, lv_color_hex(0xFFD54A), 0);
      lv_obj_set_style_border_width(b, 3, 0);
    }
    if (sending) lv_obj_add_state(b, LV_STATE_DISABLED);
    lv_obj_add_event_cb(b, on_option, LV_EVENT_CLICKED, (void *)(intptr_t)o);
  }
  // 받아쓰기는 늘 있는 선택지다 (선택지가 없는 결정도). 받아 적은 글이 이 결정의 답으로 간다
  bool mine = dictating_here();
  char say_text[48];
  snprintf(say_text, sizeof(say_text), "받아쓰기로 답하기 → 결정 %d", it.n);
  lv_obj_t *say = button(decide, 0x7A2E2A, mine ? dictate_text() : say_text, w, TAP_H);
  if (askpanel_dictating() && mine) lv_obj_set_style_bg_color(say, lv_color_hex(C_BAD), 0);
  if (sending && !mine) lv_obj_add_state(say, LV_STATE_DISABLED);
  lv_obj_add_event_cb(say, on_option, LV_EVENT_CLICKED, (void *)(intptr_t)-3);
  char cut[96] = "";
  if (it.more_qs > 0) snprintf(cut, sizeof(cut), "이 결정에 질문 %d개 더 · 받아쓰기로 답하세요", it.more_qs);
  else if (it.more_opts > 0) snprintf(cut, sizeof(cut), "선택지 %d개 더 · 받아쓰기로 답하세요", it.more_opts);
  else if (chat->more_items > 0) snprintf(cut, sizeof(cut), "결정 %d건 더 · PC ORCA에서 보세요", chat->more_items);
  if (cut[0]) {
    lv_obj_t *c = text_label(decide, C_DIM, cut);
    lv_label_set_long_mode(c, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(c, w);
  }
  lv_obj_t *nav = lv_obj_create(decide);
  plain(nav);
  lv_obj_set_size(nav, w, TAP_H);
  int half = pending > 1 ? (w - 8) / 2 : w;
  if (pending > 1) lv_obj_add_event_cb(button(nav, 0x4A5563, "다음 결정", half, TAP_H), on_option, LV_EVENT_CLICKED, (void *)(intptr_t)-2);
  lv_obj_t *close = button(nav, 0x4A5563, "닫기", half, TAP_H);
  lv_obj_align(close, LV_ALIGN_RIGHT_MID, 0, 0);
  lv_obj_add_event_cb(close, on_option, LV_EVENT_CLICKED, (void *)(intptr_t)-1);
}

// 봇 탭을 그린다. 대화와 결정 창은 바뀌었을 때만 다시 만들어 읽던 자리를 지킨다
static void redraw() {
  if (!view) return;
  bool tabs = bot_n > 0 && tabs_on, shown = visible && orcabot_tab_shown();
  for (int i = 0; i < 2; i++) {
    if (tabs) lv_obj_clear_flag(tab_btn[i], LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(tab_btn[i], LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_bg_color(tab_btn[i], lv_color_hex((i == 0) == orcabot_tab_shown() ? C_ACCENT : C_LINE), 0);
  }
  // 열린 세션이 없으면 세션 탭을 흐리게 '세션 0' 으로 (들어가도 빈 화면이다)
  bool no_sessions = orcapanel_session_count() == 0;
  lv_obj_t *session_lbl = lv_obj_get_child(tab_btn[1], 0);
  if (!tabs_w) set_text(session_lbl, no_sessions ? "세션 0" : "세션");  // 자리를 받으면 place_tabs 가 정한다
  lv_obj_set_style_text_color(session_lbl, lv_color_hex(no_sessions && orcabot_tab_shown() ? C_DIM : C_TEXT), 0);
  if (open_id[0] && !find_bot(open_id)) open_id[0] = 0;  // 봇이 사라졌다
  if (tabs_w) place_tabs();
  if (!shown) {
    lv_obj_add_flag(view, LV_OBJ_FLAG_HIDDEN);
    return;
  }
  lv_obj_clear_flag(view, LV_OBJ_FLAG_HIDDEN);
  const Bot *open = open_id[0] ? find_bot(open_id) : nullptr;
  if (!open) {
    lv_obj_add_flag(talk, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(decide, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(list, LV_OBJ_FLAG_HIDDEN);
    // 목록은 바뀔 때만 다시 만든다 (누르는 중에 지우지 않게). 내부 RAM 을 아끼려고 글 대신 해시로 비교한다
    static uint32_t sig;
    uint32_t next = 2166136261u;
    auto mix = [&](const void *data, size_t n) {
      for (size_t k = 0; k < n; k++) next = (next ^ ((const uint8_t *)data)[k]) * 16777619u;
    };
    for (int i = 0; i < bot_n; i++) {
      mix(bots[i].id, strlen(bots[i].id) + 1);
      mix(bots[i].state, strlen(bots[i].state) + 1);
      mix(bots[i].title, strlen(bots[i].title) + 1);
      mix(&bots[i].need, sizeof(bots[i].need));
    }
    if (list_dirty || sig != next) {
      list_dirty = false;
      sig = next;
      fill_list();
    }
    return;
  }
  lv_obj_add_flag(list, LV_OBJ_FLAG_HIDDEN);
  char name[96];
  bot_name(*open, name, sizeof(name));
  set_text(head_name, name);
  bool got = loaded();
  if (msgs_dirty) {
    msgs_dirty = false;
    lv_obj_clean(msgs);
    if (!got) add_bubble('n', "대화를 불러오는 중...");
    else if (!chat->line_count) add_bubble('n', "아직 대화가 없습니다");
    for (int i = 0; got && i < chat->line_count; i++) add_bubble(chat->lines[i].role, chat->lines[i].text);
    lv_obj_update_layout(msgs);
    int below = lv_obj_get_scroll_bottom(msgs);
    if (below > 0) lv_obj_scroll_by(msgs, 0, -below, LV_ANIM_OFF);  // 최근 대화가 보이게 맨 아래로
  }
  // 답한 결정은 도우미 목록에서 빠질 때까지 세지 않고, 빠지면 기록도 지운다 (다시 물으면 다시 보인다)
  if (got) {
    int keep = 0;
    for (int i = 0; i < answered_n; i++) {
      bool still = false;
      for (int j = 0; j < chat->item_count; j++) still |= chat->items[j].n == answered[i];
      if (still) answered[keep++] = answered[i];
    }
    answered_n = keep;
    bool still = false;  // 보내던 결정이 목록에서 빠졌다 (ORCA 나 다른 기기에서 답했거나 봇이 처리했다)
    for (int j = 0; j < chat->item_count; j++) still |= chat->items[j].n == send_n;
    if (!still) send_state = Send::None;
  }
  if (send_state == Send::Sending && (int32_t)(lv_tick_get() - send_until) >= 0) send_fail("도우미 응답이 없습니다");
  int items = got ? pending_items() : 0;
  bool deciding = got ? items > 0 : open->need > 0;
  if (got && auto_decide) {  // 대화를 열면 결정이 먼저
    auto_decide = false;
    if (item_at < 0) item_at = next_item(0);
  }
  int width = view_w - 2 * SIDE, say_w = deciding ? width - 78 : width;
  bool mine = dictating_here();
  char say_text[120];
  snprintf(say_text, sizeof(say_text), "말하기 → %s", name);  // 받아 적은 글이 어디로 가는지 늘 보인다
  lv_obj_set_width(say_btn, say_w);
  lv_obj_t *say_lbl = lv_obj_get_child(say_btn, 0);
  lv_obj_set_width(say_lbl, say_w - 8);
  set_text(say_lbl, mine ? dictate_text() : say_text);
  lv_obj_set_style_bg_color(say_btn, lv_color_hex(askpanel_dictating() && mine ? C_BAD : 0x7A2E2A), 0);
  if (deciding) {
    char count[24];
    snprintf(count, sizeof(count), "결정 %d", got ? items : open->need);
    set_text(lv_obj_get_child(decide_btn, 0), count);
    lv_obj_clear_flag(decide_btn, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_add_flag(decide_btn, LV_OBJ_FLAG_HIDDEN);
  }
  if (item_at >= (got ? chat->item_count : 0) || (item_at >= 0 && answered_has(chat->items[item_at].n))) item_at = next_item(0);
  // 처음 여는 봇은 대화·결정이 아직 없다. 목록의 결정 수로 결정 창을 먼저 열어 두고 내용이 오면 채운다 (깜빡이지 않게)
  bool waiting = !got && auto_decide && open->need > 0;
  if (item_at >= 0 || waiting) {
    char sig[sizeof(decide_sig)];
    const ChatItem *it = item_at >= 0 ? &chat->items[item_at] : nullptr;
    snprintf(sig, sizeof(sig), "%s|%d|%d|%d|%d|%d|%d|%d|%u|%s", open_id, it ? it->n : -1, items, (int)send_state, send_n, q_open, mine,
             mine ? askpanel_dictate_step() * 2 + askpanel_dictating() : 0, (unsigned)chat_version, send_why);
    // 같은 내용이면 다시 만들지 않는다: 읽던 자리(스크롤)를 지킨다. 같은 결정을 다시 만들 때도 자리를 둔다
    if (strcmp(sig, decide_sig) != 0) {
      int n = it ? it->n : -1;
      int y = decide_sig[0] && n == decide_n ? lv_obj_get_scroll_y(decide) : 0;
      decide_n = n;
      copy(decide_sig, sizeof(decide_sig), sig);
      lv_obj_clean(decide);
      if (it) {
        fill_decide();
      } else {
        char head[120];
        snprintf(head, sizeof(head), "결정 %d건 · %s", open->need, name);
        one_line(decide, C_WARN, head, width - 20);
        text_label(decide, C_DIM, "결정을 불러오는 중...");
        // 도우미가 끝내 보내지 않아도 대화로 갈 수 있게
        lv_obj_add_event_cb(button(decide, 0x4A5563, "닫기", width - 20, TAP_H), on_option, LV_EVENT_CLICKED, (void *)(intptr_t)-1);
      }
      lv_obj_update_layout(decide);
      if (y) lv_obj_scroll_to_y(decide, y, LV_ANIM_OFF);
    }
    lv_obj_clear_flag(decide, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(decide);
    lv_obj_add_flag(talk, LV_OBJ_FLAG_HIDDEN);
  } else {
    decide_sig[0] = 0;
    lv_obj_add_flag(decide, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(talk, LV_OBJ_FLAG_HIDDEN);
  }
}

// 새 결정은 알림함(종)에 결정마다 하나씩 남기고, 누르거나 풀릴 때까지 남는 가운데 팝업과 알림음(S31 결정 대기와 같은 limit_warn)을 낸다.
// 어디서든 풀리면 알림함·종 수·팝업·알림 기록에서 지운다 (S31 PR #19). 권한 요청 띠와 빠른 답은 쓰지 않는다.
// 알린 기록(told)에 없는 결정은 켠 뒤 첫 목록, 다시 연결된 뒤, 새로 나온 봇 줄이어도 알린다. 이미 알린 결정이 알림함에 없으면
// (켠 뒤, 끊겨 지운 뒤) 소리·팝업 없이 다시 넣는다. 목록을 못 읽었거나 잘렸으면 풀렸다고 보지 않는다
static void tag_of(char *out, size_t size, const char *id, int n) {
  if (n >= 0) snprintf(out, size, "%s#%d;", id, n);
  else snprintf(out, size, "%s#", id);  // 그 봇의 결정 알림 모두
}

static bool has_num(const Bot &b, int n) { return orca_has_num(b.d, b.dn, n); }

// n: 도우미 "d" 의 결정 id (항목 번호와 질문 eventId 로 만든 값이라 화면에는 쓰지 않는다, companion/orca.py Orca._alert_id).
// 0 이면 번호를 모르는 옛 도우미 (결정 수로 알린다)
static void notify_decision(const Bot &b, int n, bool quiet) {
  char name[96], text[200], tag[32];
  bot_name(b, name, sizeof(name));
  if (n) snprintf(text, sizeof(text), "ORCA 결정 대기\n%s - 새 결정", name);
  else snprintf(text, sizeof(text), "ORCA 결정 대기\n%s - %d건", name, b.need);
  tag_of(tag, sizeof(tag), b.id, n);
  quickpanel_notify(text, tag, quiet);
}

// PC 연결이 1분 넘게 끊겼다: 그동안 Orca 에서 답한 결정은 전해지지 않으므로 봇 결정 알림(알림함·종 수·알림 기록·팝업)과
// 봇 줄의 "결정 N", 결정 창을 지운다. 다시 받은 첫 목록에서 알린 결정은 조용히 알림함에 다시 넣고, 그 사이 온 결정은 알린다
static void forget_decisions() {
  quickpanel_resolve("bot_");  // 꼬리표 "bot_xxxxxxxx#번호;" 인 봇 결정 알림만. 다른 알림은 그대로
  for (int i = 0; i < bot_n; i++) {
    Bot &b = bots[i];
    b.need = b.dn = 0;
    if (strcmp(b.state, "permission") == 0) copy(b.state, sizeof(b.state), "idle");
  }
  chat->item_count = chat->more_items = 0;
  item_at = -1;
  auto_decide = false;
  decide_sig[0] = 0;
  chat_version++;
  seen_ok = false;
  redraw();
}

static void check_decisions(bool ok, bool cut) {
  char tag[32];
  // ORCA 를 잠깐 못 읽은 목록은 기준(seen)을 지우지 않는다. 지우면 그동안 생긴 결정이 다음 목록의 기준으로 묻혀
  // 알림함·팝업·소리가 모두 빠졌다 (2026-12-19)
  if (!ok || !told) return;
  bool ring = false, told_dirty = false;
  for (int i = 0; i < bot_n; i++) {
    Bot &b = bots[i];
    const Bot *was = nullptr;
    for (int j = 0; seen_ok && j < seen_n && !was; j++) {
      if (strcmp(seen[j].id, b.id) == 0) was = &seen[j];
    }
    b.asked_at = was ? was->asked_at : 0;
    bool fresh = false;  // 이번에 새 결정을 알렸다
    if (b.has_d) {
      for (int k = 0; k < b.dn; k++) {
        bool shown = was && was->has_d && orca_has_num(was->d, was->dn, b.d[k]);
        OrcaAlert a = orca_decision_alert(told, &told_n, told_known, shown, b.d[k]);
        if (a != OrcaAlert::None) notify_decision(b, b.d[k], a == OrcaAlert::Quiet);
        fresh |= a == OrcaAlert::Ring;
        told_dirty |= a == OrcaAlert::Ring;
      }
      for (int k = 0; was && was->has_d && k < was->dn; k++) {
        if (has_num(b, was->d[k])) continue;
        tag_of(tag, sizeof(tag), b.id, was->d[k]);
        quickpanel_resolve(tag);
      }
    } else if (!was) {  // 번호를 모르는 옛 도우미: 지난 목록이 없으면 조용히
      if (b.need > 0) notify_decision(b, 0, true);
    } else if (b.need > was->need) {  // 결정 수가 늘 때만, 0 이 되면 지운다
      notify_decision(b, 0, false);
      fresh = true;
    }
    // 같은 봇의 알림음은 1분에 한 번 (S31 ORCA_QUIET_MS. 결정이 몰려 와도 한 번)
    if (fresh && !(b.asked_at && lv_tick_elaps(b.asked_at) < 60000)) {
      b.asked_at = lv_tick_get() | 1;
      ring = true;
    }
    if (b.need == 0) {
      tag_of(tag, sizeof(tag), b.id, -1);
      quickpanel_resolve(tag);
    }
  }
  for (int j = 0; seen_ok && !cut && j < seen_n; j++) {  // 목록에서 빠진 봇
    if (find_bot(seen[j].id)) continue;
    tag_of(tag, sizeof(tag), seen[j].id, -1);
    quickpanel_resolve(tag);
  }
  if (told_dirty || !told_known) {
    told_known = true;
    Preferences prefs;
    if (prefs.begin("deck")) {
      prefs.putBytes("told", told, sizeof(int) * ORCA_TOLD);
      prefs.putUChar("told_n", told_n);  // 0 이어도 남겨 "기록 있음"을 안다
      prefs.end();
    }
  }
  if (ring) alerts_sound("limit_warn");  // 기기 스피커가 없으면 PC 도우미가 낸다 (companion/sounds.py)
  memcpy(seen, bots, sizeof(Bot) * bot_n);
  seen_n = bot_n;
  seen_ok = true;
}

bool orcabot_is_bot(JsonObjectConst row) { return strcmp(row["p"] | "", "bot") == 0; }

static void read_chat(JsonObjectConst c) {
  Chat &x = *chat_in;
  memset(&x, 0, sizeof(x));
  copy(x.id, sizeof(x.id), c["id"] | "");
  for (JsonArrayConst line : c["m"].as<JsonArrayConst>()) {
    if (x.line_count >= CHAT_LINES) break;
    const char *role = line[0] | "", *text = line[1] | (const char *)nullptr;
    if (!text) continue;
    ChatLine &l = x.lines[x.line_count++];
    l.role = strcmp(role, "me") == 0 ? 'm' : strcmp(role, "bot") == 0 ? 'b' : 'n';
    copy(l.text, sizeof(l.text), text);
  }
  for (JsonObjectConst item : c["items"].as<JsonArrayConst>()) {
    if (x.item_count >= CHAT_ITEMS) break;
    if (!item["n"].is<int>()) continue;
    ChatItem &it = x.items[x.item_count++];
    it.n = item["n"];
    copy(it.q, sizeof(it.q), item["q"] | "");
    copy(it.title, sizeof(it.title), item["t"] | "");
    copy(it.gist, sizeof(it.gist), item["g"] | "");
    copy(it.detail, sizeof(it.detail), item["x"] | "");
    it.more_opts = item["xo"] | 0;
    it.more_qs = item["xq"] | 0;
    for (int r : item["rec"].as<JsonArrayConst>()) {
      if (r >= 0 && r < ITEM_OPTIONS) it.rec_mask |= 1u << r;
    }
    for (JsonVariantConst o : item["o"].as<JsonArrayConst>()) {
      if (it.opt_count >= ITEM_OPTIONS) break;
      if (o.is<const char *>()) copy(it.opts[it.opt_count++], sizeof(it.opts[0]), o.as<const char *>());
    }
  }
  x.more_items = c["xi"] | 0;
  // 연 봇의 것만 화면에 쓴다 (늦게 온 앞 봇의 대화가 덮지 않게). 같은 내용이면 다시 만들지 않는다
  if ((!open_id[0] || strcmp(x.id, open_id) == 0) && memcmp(chat, chat_in, sizeof(Chat)) != 0) {
    memcpy(chat, chat_in, sizeof(Chat));
    msgs_dirty = true;
    chat_version++;
  }
}

void orcabot_set(JsonObjectConst orca) {
  if (!bots) return;
  bool ok = orca["ok"] | false;
  int rows = 0;
  bot_n = 0;
  for (JsonObjectConst row : orca["list"].as<JsonArrayConst>()) {
    rows++;
    if (!ok || !orcabot_is_bot(row) || bot_n >= MAX_BOTS) continue;
    Bot &b = bots[bot_n++];
    memset(&b, 0, sizeof(b));
    copy(b.id, sizeof(b.id), row["id"] | "");
    copy(b.title, sizeof(b.title), row["t"] | "");
    copy(b.state, sizeof(b.state), row["s"] | "idle");
    b.need = row["n"] | 0;
    b.has_d = row["d"].is<JsonArrayConst>();
    for (int n : row["d"].as<JsonArrayConst>()) {
      if (n > 0 && b.dn < MAX_DECISIONS) b.d[b.dn++] = n;
    }
  }
  check_decisions(ok, rows >= 24);  // 24: companion/orca.py MAX_SESSIONS (잘린 목록)
  if (orca["chat"].is<JsonObjectConst>()) read_chat(orca["chat"]);
  // 결정 답의 결과. 연 봇의 보내던 결정일 때만 본다 (켠 뒤 처음 받은 옛 결과는 버린다)
  JsonObjectConst r = orca["r"];
  if (r["k"].is<uint32_t>()) {
    uint32_t k = r["k"];
    if (result_first) {
      result_first = false;
      result_seen = k;
    } else if (k != result_seen) {
      result_seen = k;
      int n = r["n"] | 0;
      if (send_state == Send::Sending && n == send_n && strcmp(r["id"] | "", answered_for) == 0) {
        if (r["v"] | false) {
          send_state = Send::None;  // 답이 아니라 음성 명령("상태", "나중에", 확인 질문)으로 끝났다. 알림은 도우미 토스트가 보인다
        } else if (r["ok"] | false) {
          send_state = Send::None;
          if (!answered_has(n) && answered_n < (int)(sizeof(answered) / sizeof(answered[0]))) answered[answered_n++] = n;
          if (item_at >= 0 && item_at < chat->item_count && chat->items[item_at].n == n) {
            item_at = next_item(item_at + 1);  // 다음 결정, 없으면 대화
            q_open = false;
          }
        } else {
          const char *why = r["e"] | "";
          send_fail(why[0] ? why : "봇에 보내지 못했습니다");
        }
      }
    }
  } else {
    result_first = false;
  }
  redraw();
}

bool orcabot_talk() {
  if (!visible || !orcabot_tab_shown() || !open_id[0]) return false;
  if (!link_pc_connected()) return ui_toast("연결된 PC가 없습니다", 2000), true;
  item_at >= 0 && item_at < chat->item_count ? item_dictate() : bot_dictate(0);
  redraw();
  return true;
}

void orcabot_open(const char *id, int item) {
  open_bot(id);
  if (item > 0) bot_dictate(item);
}

bool orcabot_tabs() { return bot_n > 0; }

bool orcabot_tab_shown() { return tab_bot && bot_n > 0; }

void orcabot_show_tab(bool bots) {
  tab_bot = bots && bot_n > 0;
  orcapanel_refresh();
}

bool orcabot_chat_open() { return open_id[0] != 0; }

bool orcabot_back() {
  if (!visible || !orcabot_tab_shown()) return false;
  if (item_at >= 0 || !lv_obj_has_flag(decide, LV_OBJ_FLAG_HIDDEN)) {
    item_at = -1;
    auto_decide = false;
    decide_sig[0] = 0;
    redraw();
    return true;
  }
  if (open_id[0]) {
    on_back(nullptr);
    return true;
  }
  return false;
}

void orcabot_show(bool on) {
  visible = on;
  redraw();
}

void orcabot_show_tabs(bool on) {
  tabs_on = on;
  redraw();
}

// 봇을 고르면 상태줄이 '< 봇이름 [봇][세션]' 이 된다 (따로 있던 '< 봇' 줄 대신). 목록에서는 탭이 자리를 다 쓴다
static void place_tabs() {
  bool named = !lv_obj_has_flag(tab_btn[0], LV_OBJ_FLAG_HIDDEN) && visible && orcabot_tab_shown() && open_id[0];
  int tab_w = (tabs_w - 6) / 2;
  int name_w = named ? tabs_w - 2 * (TAB_MIN + 6) : 0;
  if (name_w >= 24) tab_w = TAB_MIN;  // 이름 자리가 없으면 (세로 화면) 이름은 숨기고 탭은 그대로
  else named = false;
  int x = tabs_x + tabs_w - (2 * tab_w + 6);
  // 봇 이름 옆 좁은 탭에는 '세션 0' 이 들어가지 않아 수는 뺀다 (흐린 색은 그대로)
  set_text(lv_obj_get_child(tab_btn[1], 0), orcapanel_session_count() == 0 && !named ? "세션 0" : "세션");
  for (int i = 0; i < 2; i++) {
    lv_obj_set_size(tab_btn[i], tab_w, tabs_h);
    lv_obj_set_pos(tab_btn[i], x + i * (tab_w + 6), tabs_y);
    lv_obj_set_width(lv_obj_get_child(tab_btn[i], 0), tab_w - 8);
  }
  if (named) {
    // 바탕을 칠해 숨은 상태 글자 옆의 PC 마이크 표시를 덮는다 (목록에서는 봇 탭이 덮는다)
    lv_obj_set_size(head_name, name_w, tabs_h);
    lv_obj_set_style_pad_top(head_name, (tabs_h - lv_font_get_line_height(&font_ko_20)) / 2, 0);
    lv_obj_set_pos(head_name, tabs_x, tabs_y);
    lv_obj_clear_flag(head_name, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(head_name);
  } else {
    lv_obj_add_flag(head_name, LV_OBJ_FLAG_HIDDEN);
  }
}

void orcabot_place_tabs(int x, int y, int w, int h) {
  if (!view) return;
  tabs_x = x, tabs_y = y, tabs_w = w, tabs_h = h;
  place_tabs();
}

void orcabot_refresh() { redraw(); }

void orcabot_build(lv_obj_t *panel) {
  bots = (Bot *)ps_calloc(MAX_BOTS, sizeof(Bot));
  seen = (Bot *)ps_calloc(MAX_BOTS, sizeof(Bot));
  chat = (Chat *)ps_calloc(1, sizeof(Chat));
  chat_in = (Chat *)ps_calloc(1, sizeof(Chat));
  told = (int *)ps_calloc(ORCA_TOLD, sizeof(int));
  if (!bots || !seen || !chat || !chat_in || !told) {
    bots = nullptr;  // 봇 탭 없이 간다 (세션 화면은 그대로)
    return;
  }
  Preferences prefs;  // 알린 결정 번호 (check_decisions). 없으면 처음 켬: 첫 목록은 기준으로만
  if (prefs.begin("deck", true)) {
    int n = prefs.getUChar("told_n", 0xFF);
    if (n <= ORCA_TOLD && prefs.getBytes("told", told, sizeof(int) * ORCA_TOLD) == sizeof(int) * ORCA_TOLD) {
      told_n = n;
      told_known = true;
    }
    prefs.end();
  }
  for (int i = 0; i < 2; i++) {
    // 탭은 상태줄 안에 둔다 (S31 처럼 '< ORCA [봇][세션]' 한 줄). 자리는 ui.cpp 가 orcabot_place_tabs 로 정한다
    tab_btn[i] = button(lv_obj_get_parent(panel), C_LINE, i ? "세션" : "봇", 88, 32);
    lv_obj_set_ext_click_area(tab_btn[i], 4);
    lv_obj_set_style_text_font(lv_obj_get_child(tab_btn[i], 0), &font_ko_20, 0);
    lv_obj_add_event_cb(tab_btn[i], on_tab, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    lv_obj_add_flag(tab_btn[i], LV_OBJ_FLAG_HIDDEN);
  }
  view = lv_obj_create(panel);
  plain(view);
  lv_obj_set_style_bg_color(view, lv_color_hex(0x101418), 0);
  lv_obj_set_style_bg_opa(view, LV_OPA_COVER, 0);
  lv_obj_add_flag(view, LV_OBJ_FLAG_HIDDEN);

  list = scroller(view);
  lv_obj_set_style_pad_hor(list, SIDE, 0);
  lv_obj_set_style_pad_ver(list, 4, 0);
  lv_obj_set_style_pad_row(list, 8, 0);

  talk = lv_obj_create(view);
  plain(talk);
  lv_obj_add_flag(talk, LV_OBJ_FLAG_HIDDEN);
  // 봇 이름은 상태줄 탭 왼쪽에 둔다. 목록으로 돌아가기는 상태줄 왼쪽 끝 '<' (ui.cpp go_back)
  head_name = one_line20(lv_obj_get_parent(panel), C_TEXT, "", 100);
  lv_obj_set_style_bg_color(head_name, lv_color_hex(0x101418), 0);
  lv_obj_set_style_bg_opa(head_name, LV_OPA_COVER, 0);
  lv_obj_add_flag(head_name, LV_OBJ_FLAG_HIDDEN);
  msgs = scroller(talk);
  lv_obj_set_style_pad_hor(msgs, SIDE, 0);
  lv_obj_set_style_pad_row(msgs, 6, 0);
  say_btn = button(talk, 0x7A2E2A, "말하기", 100, FOOT_H);
  lv_obj_add_event_cb(say_btn, on_say, LV_EVENT_CLICKED, nullptr);
  decide_btn = button(talk, 0xC2621F, "결정", 70, FOOT_H);
  lv_obj_add_event_cb(decide_btn, on_decide, LV_EVENT_CLICKED, nullptr);
  lv_obj_add_flag(decide_btn, LV_OBJ_FLAG_HIDDEN);

  decide = scroller(view);
  lv_obj_set_style_bg_color(decide, lv_color_hex(0x1C232B), 0);
  lv_obj_set_style_bg_opa(decide, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(decide, 10, 0);
  lv_obj_set_style_border_color(decide, lv_color_hex(C_WARN), 0);
  lv_obj_set_style_border_width(decide, 2, 0);
  lv_obj_set_style_pad_all(decide, 8, 0);
  lv_obj_set_style_pad_row(decide, 8, 0);
  lv_obj_add_flag(decide, LV_OBJ_FLAG_HIDDEN);

  // 보내는 중이 끝내 답을 못 받으면 실패로 바꾼다
  lv_timer_create([](lv_timer_t *) {
    if (send_state == Send::Sending && (int32_t)(lv_tick_get() - send_until) >= 0) redraw();
    if (orca_link_lost(link_pc_connected(), lv_tick_get(), 60000, &pc_lost_at, &pc_lost_done)) forget_decisions();
  }, 1000, nullptr);
}

void orcabot_layout(int w, int h) {
  if (!view) return;
  view_w = w, view_h = h;
  int width = w - 2 * SIDE;
  lv_obj_set_pos(view, 0, 0);
  lv_obj_set_size(view, w, h);
  lv_obj_set_size(list, w, h);
  lv_obj_set_size(talk, w, h);
  lv_obj_set_pos(msgs, 0, 2);
  lv_obj_set_size(msgs, w, h - FOOT_H - 8);
  lv_obj_set_pos(say_btn, SIDE, h - FOOT_H - 2);
  lv_obj_set_pos(decide_btn, w - SIDE - 70, h - FOOT_H - 2);
  lv_obj_set_pos(decide, SIDE, 0);
  lv_obj_set_size(decide, width, h - 2);
  // 폭이 바뀌었다: 말풍선과 목록, 결정 창을 다시 만든다
  msgs_dirty = list_dirty = true;
  decide_sig[0] = 0;
  redraw();
}
