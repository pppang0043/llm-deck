#pragma once

#include <ArduinoJson.h>
#include <lvgl.h>

// ORCA 화면: PC 의 ORCA 에 열린 세션들과 작업 상태 (PC 도우미가 2초마다 읽어 바뀌면 보낸다, companion/orca.py).
// 세션을 한 쪽에 2줄 x 3칸 (세로 화면은 3줄 x 2칸) 버튼으로 보이고, 6개가 넘으면 다음 쪽으로 (좌우로 밀어 넘긴다). 작업 상태는 버튼 색.
// 프로젝트별로 모아 최근에 연 세션이 앞 (PC 가 정렬). 프로젝트가 바뀌는 버튼과 쪽의 첫 버튼 위에 프로젝트 이름.
// 버튼을 누르면 PC 가 그 세션을 앞으로 띄운다. 띄운 버튼을 한 번 더 누르면 받아쓰기, 또 누르면 받아 적은 글을 넣는다 (Enter 없이).
//   PC -> 기기: {"orca": {"ok": bool, "a": PC 에서 보고 있는 세션, "list": [{"id", "t": 이름, "p": 프로젝트, "s": 상태, "m": 마지막 답변 요약, "q": 질문하는 중}]}}
//   기기 -> PC: 버튼을 누르면 {"orca": "activate", "id": id}
//              띄운 뒤 아래 팝업(키워드 단축키, Tab, Tab + Enter, Enter)을 누르면 {"orca": "send", "id": id, "key": 이름}
//              띄운 버튼을 또 누르면 {"ask": "start", "mode": "dictate", "orca": id} ... {"ask": "stop"} (askpanel.cpp)
//              팝업의 녹음 버튼은 {"ask": "start", "mode": "dictate", "browser": true}: 직전에 쓰던 브라우저 입력칸에 넣는다
//              길게 누르면 빠른 답 창: 권한 요청은 허용 / 거부, 입력 기다림·완료는 계속 -> {"orca": "reply", "id": id, "reply": "allow" | "deny" | "continue"}
// 상태가 바뀌면 (새 권한 요청, 작업 중 -> 완료·입력 기다림) 어느 화면에서나 알림과 소리 (처음 받은 목록은 알리지 않는다).
// 팝업 버튼을 꾹 누르면 수정 / 위치 조정 / 취소. 배치와 이름의 원본은 PC 이고, 기기는 받은 것을 NVS 에 둔다.
//   PC -> 기기: {"pop": [[{"id", "name", "s": 입력 글이 / 로 시작}, ...], [...], [...]]}  항상 3줄. 없으면 기본 배치
//   기기 -> PC: {"orca": "edit", "key": id}  수정은 PC 미러 창에서 한다
//              {"orca": "layout", "rows": [[id, ...], [...], [...]]}  위치 조정 완료. 버튼 id 를 모두 한 번씩

void orcapanel_build(lv_obj_t *parent);
// 상태줄 아래 영역. 화면을 돌리면 다시 부른다.
void orcapanel_layout(int x, int y, int w, int h);
void orcapanel_show(bool on);
// PC 가 보낸 {"orca": {...}} (link.cpp 가 부른다)
void orcapanel_set(JsonObjectConst orca);
// 미러링 첫 화면 선택: PC 상태를 받았는지, ORCA 가 실행 중인지.
bool orcapanel_received();
bool orcapanel_running();
// 받아쓰기 진행이나 연결이 바뀌었을 때 다시 그린다 (ui_refresh_talk 가 부른다)
void orcapanel_refresh();
// 그 세션(봇)에 받아쓰기를 시작한다. 받아쓰는 중이면 끝내고 넣는다 (orcabot.cpp 도 쓴다)
void orcapanel_dictate(const char *id);
// 키워드 단축키 목록이 바뀌면 세션 팝업 버튼을 다시 만든다 (pcpanel.cpp 가 부른다)
void orcapanel_keywords_changed();
// PC 가 보낸 {"pop": [...]} (link.cpp 가 부른다)
void orcapanel_set_pop(JsonArrayConst rows);
// PC 가 고친 내용을 보드에 저장한다 {"pop_set"}, 저장된 것을 PC 로 보낸다 {"pop_sync"}
void orcapanel_save_edits(JsonArrayConst list);
void orcapanel_send_saved();
// 설정의 ORCA 버튼: 팝업 버튼을 많이 누른 순으로 "표시명  N회" 줄들 (없으면 빈 글). 지우기는 NVS 에서도 지운다
void orcapanel_hits_text(char *out, size_t size);
void orcapanel_hits_clear();
// 열린 세션 수 (봇 줄은 빼고). 0 이면 세션 탭을 흐리게
int orcapanel_session_count();
// 세션 쪽이 첫 페이지인지 (오른쪽으로 밀어 봇 탭으로 갈 때)
bool orcapanel_sessions_at_start();
