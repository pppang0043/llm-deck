#pragma once

#include <ArduinoJson.h>
#include <lvgl.h>

// 화면 구성: 위쪽 상태줄(오른쪽 끝에 화면 돌리기 버튼) / 가운데 서비스별 페이지(위아래로 넘김, 맨 앞은 PC 상태) / 질문 버튼
void ui_init(void (*on_rotate)());

// 상태줄 왼쪽 글자 (현재 연결 방식)
void ui_set_status(const char *text);
const char *ui_status_text();  // 상태줄 왼쪽의 연결 상태 글자

// 상태줄 오른쪽(배터리 옆)의 날짜와 시각. 자리가 모자라면 날짜는 빼고 시각만 보인다.
void ui_set_clock(const char *date, const char *time);

// 상태줄 오른쪽(화면 돌리기 버튼 옆)의 배터리 잔량. -1 이면 숨긴다. 전원이 연결돼 있으면 건전지 안에 번개를 그린다.
void ui_set_battery(int pct, bool charging);
// Wi-Fi 신호 칸 수 0~4, -1 이면 숨긴다
void ui_set_wifi(int bars);

// 대기 화면에 보여줄 Wi-Fi 안내 (IP 주소 등)
void ui_set_wifi_info(const char *text);

// PC 도우미가 보낸 사용량 데이터로 페이지를 다시 그린다.
// 서비스 하나: {"name", "note", "headline", "sub", "bars": [{"label", "note", "text", "pct", "resets"}], "rows": [[이름, 값]]}
// resets(초기화 시각, 초)가 있으면 지금 속도로 그 전에 한도가 찰 때 "16:40 소진" 을 함께 보인다.
void ui_set_usage(JsonArrayConst services);
void ui_usage_received();  // PC·클라우드에서 지금 받은 값이다 (저장해 둔 값을 다시 그릴 때는 부르지 않는다)

// 화면 방향이 바뀐 뒤(display_set_rotation) 부르면 가로/세로에 맞게 다시 배치한다.
void ui_layout();
// 상태줄만 다시 놓는다 (PC 마이크 표시가 나타났을 때)
void ui_layout_status();

void ui_set_mic(bool on);
// 사용량 화면 아래 받아쓰기 버튼과 ORCA 화면의 모양을 다시 그린다 (askpanel.cpp 가 부른다)
void ui_refresh_talk();

// 홈 화면 (아이콘 5개: ORCA, 사용량, 질문, 카메라, 설정). 어디서든 오른쪽으로 밀면 홈으로 온다.
// 홈에서 왼쪽으로 밀면 ORCA. ORCA 봇 목록에서 왼쪽으로 밀면 세션, 세션 첫 쪽에서 오른쪽으로 밀면 봇 목록.
// 밝기와 정보는 설정 안(디스플레이, 정보)에 있다.
void ui_show_home();
// 홈에서 왼쪽으로 밀면 ORCA. 어느 화면에서든 오른쪽으로 밀면 뒤로.
// 홈의 카메라 아이콘을 눌렀을 때 할 일
void ui_set_home_actions(void (*open_camera)());
// 설정 > 정보 화면이 보이는 중인지, 그 내용
bool ui_info_visible();
bool ui_settings_visible();
// 모든 화면 위에 잠깐 뜨는 알림 (ms 뒤에 사라진다)
// 어느 태스크에서 불러도 된다 (loop 밖에서 부르면 ui_toast_loop 가 대신 띄운다)
void ui_toast(const char *text, uint32_t ms = 4000);
void ui_toast_loop();
// 지금까지 뜬 알림 (최근 것부터 최대 30개, 한 줄에 하나: "14:05  내용"). 설정 > 알림 기록.
#define TOAST_HISTORY_SIZE 3200
void ui_toast_history(char *out, size_t size);
// 화면에 띄우지 않고 알림 기록에만 남긴다 (ORCA 완료 알림처럼 따로 보이는 것). LVGL 을 건드리지 않는다.
// tag: 다른 곳에서 풀리면 지울 알림의 꼬리표 (ORCA 봇 결정). ui_resolve_alert 가 그 꼬리표로 시작하는 기록을 지운다
void ui_log_alert(const char *text, const char *tag = "");
void ui_resolve_alert(const char *tag);

// 화면 바꾸기: "home" / "usage" / "info"(설정 > 정보) / "settings" / "pc" / "ask" / "orca"
void ui_show(const char *name);
// 지금 화면을 사진처럼 PC 로 보낸다 (진단용)
void ui_send_screenshot();
void ui_set_info(const char *text);
// 화면 보호기에 띄울 짧은 사용률 요약 (서비스마다 한 줄). 받은 사용량이 없으면 빈 글자.
void ui_usage_summary(char *out, size_t size);
// 나눠 쓰는 동안 기기 화면의 사용량 페이지들 (tv 는 tileview). 위아래로 넘길 수 있고, 보던 페이지에 머문다.
// 눌러도 그래프는 열지 않는다. 맨 앞은 원래 화면처럼 PC 상태 페이지다.
void ui_usage_pages(lv_obj_t *tv);
// 그 기기 화면이 지금 PC 상태 페이지를 보이는지
bool ui_usage_pages_on_pc(lv_obj_t *tv);
// 미러링 나눠 쓰기 버튼 (작은 "분리" / "합치기"). 미러링 중에만 보인다. 구독제 화면 제목 옆과 기기 화면 위에 둔다.
lv_obj_t *ui_split_button(lv_obj_t *parent);
// 미러링이 켜지고 꺼지거나 나눠 쓰기가 바뀌었을 때 (mirror.cpp)
void ui_mirror_changed();
// 받은 사용량이 바뀔 때마다 느는 번호
uint32_t ui_usage_version();
void ui_set_level(uint8_t pct);

// 사용량 구간을 눌러 연 기록 그래프 (화면 전체). 다른 화면으로 갈 때 닫는다.
bool ui_history_visible();
void ui_history_close();
