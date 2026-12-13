#pragma once
#include <lvgl.h>

// 상단에서 아래로 쓸면 빠른 설정, 위로 쓸거나 바깥/닫기를 누르면 닫는다.
// sleep_handler: 절전 모드 버튼, drive_handler: USB 드라이브 버튼. 세 번째 "PC 연결 끊기" 버튼은 settings_set_pc_off 를 바로 부른다
// power_handler: 제목 줄의 빨간 전원 버튼을 누르고 확인 창에서 "끄기"를 골랐을 때 (깊은 잠, BOOT 버튼으로 켬)
void quickpanel_init(void (*sleep_handler)(), void (*drive_handler)(), void (*power_handler)());
void quickpanel_layout();
// ORCA 완료 알림: 양쪽 화면 가운데 팝업. 팝업 노출은 읽음이 아니며 상단 목록을 열면 읽음 처리.
// tag: 다른 곳에서 풀리면 지울 알림의 꼬리표 (ORCA 봇 결정). quickpanel_resolve 가 그 꼬리표로 시작하는 알림을 목록·종 수·팝업에서 지운다
// quiet: 팝업·화면 깨우기 없이 알림함과 종 수에만 넣는다 (다시 연결된 뒤 아직 남은 결정)
void quickpanel_notify(const char *text, const char *tag = "", bool quiet = false);
void quickpanel_resolve(const char *tag);
unsigned quickpanel_unread_count();
bool quickpanel_is_open();
// 상태줄의 오른쪽 요소 앞에 알림 아이콘/개수를 놓고 그 요소를 돌려준다 (미확인 0개면 원래 요소).
lv_obj_t *quickpanel_status_before(lv_obj_t *right);
// LVGL 에 입력을 넘기기 전에 부른다. true 이면 이번 쓸기는 버튼 입력으로 넘기지 않는다.
bool quickpanel_touch(lv_disp_t *display, int x, int y, bool down);
