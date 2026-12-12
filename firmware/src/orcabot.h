#pragma once

#include <ArduinoJson.h>
#include <lvgl.h>

// ORCA 화면의 봇 탭 (S31 deck 의 봇 탭과 같은 기능, companion/orca.py 의 봇 부분).
// 상태줄의 '봇 | 세션' 탭은 봇이 있을 때만 보이고, 봇 탭이 먼저다. 봇 목록 -> 봇을 누르면 결정이 있으면 결정 창, 없으면 대화.
//   PC -> 기기: 목록의 봇 줄 {"id": "bot_" + 8자, "t": 이름 (" · 결정 N" 이 붙을 수 있다), "p": "bot", "s": 상태, "n": 결정 수, "d": [결정 번호]}
//              고른 봇의 대화 "chat": {"id", "m": [[역할, 글]], "items": [{"n", "q", "o", "t", "g", "x", "rec", "xo", "xq"}], "xi"}
//              결정 답의 결과 "r": {"id", "n", "ok", "k": 순번, "e": 이유}
//   기기 -> PC: 봇 열기 {"orca": "activate", "id"}, 결정 답 {"bot": "answer", "id", "item", "opt"},
//              받아쓰기 직전 {"bot": "dictate_item", "id", "item": n (대화 화면은 0)} 뒤 {"ask": "start", "mode": "dictate", "orca": id}
// 결정 대기 봇은 세션 목록(권한 요청 띠, 빠른 답, 알림음)에 넣지 않는다. 새 결정은 알림함(종)에 남기고, 어디서 풀리든 지운다.

void orcabot_build(lv_obj_t *panel);
// ORCA 화면 영역 (panel 안 좌표). '봇 | 세션' 탭은 상태줄 안에 있다
void orcabot_layout(int w, int h);
// 상태줄 안 탭 자리 (화면 좌표, ui.cpp layout_status_right)와 탭을 보일지 (ORCA 화면이 보이는 동안)
void orcabot_place_tabs(int x, int y, int w, int h);
void orcabot_show_tabs(bool on);
// PC 가 보낸 {"orca": {...}} 에서 봇 줄, 대화, 결과를 읽는다. 세션 목록(orcapanel.cpp)은 봇 줄을 건너뛴다
void orcabot_set(JsonObjectConst orca);
bool orcabot_is_bot(JsonObjectConst row);
// 탭 줄이 보이는지 (봇이 하나라도 있다), 봇 탭을 보고 있는지
bool orcabot_tabs();
bool orcabot_tab_shown();
// ORCA 화면이 보이는지 (보일 때만 그린다)
void orcabot_show(bool on);
// 그 봇을 연다 (결정이 있으면 결정 창). item > 0 이면 그 결정에 받아쓰기로 답하기를 시작한다 (홈 결정 카드)
void orcabot_open(const char *id, int item);
// 말하기 물리 버튼 (BOOT 짧게): 연 봇의 보던 결정(결정 창이 닫혀 있으면 대화)에 받아쓰기를 시작하거나 끝낸다. 연 봇이 없으면 false
bool orcabot_talk();
// 받아쓰기 진행이 바뀌었을 때 등 다시 그린다
void orcabot_refresh();
// 봇 탭/세션 탭. 봇이 없으면 세션만 보인다
void orcabot_show_tab(bool bots);
bool orcabot_chat_open();
// 대화·결정 창에서 오른쪽으로 밀면 한 단계 뒤로. 목록이면 false (홈으로)
bool orcabot_back();
