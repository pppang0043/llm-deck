#pragma once

#include <ArduinoJson.h>
#include <lvgl.h>

// 홈 = 결정 먼저 (docs/VIBE_DEVICE_SPEC.md 3.1 H1)와 색 신호 화면 테두리 4px (4.1).
// PC 도우미의 {"vibe": {...}} (companion/vibe.py, S31 과 같은 메시지)를 그린다.
// 결정이 있으면 가장 오래 기다린 결정 카드, 없으면 세션 신호등. 위로 밀면 신호등, 아래로 밀면 결정.
// 아래 줄 [ORCA] [사용량] [더보기]. 앱 칸 누르기는 ui.cpp 가 맡는다 (on_app 에 0 ORCA, 1 사용량, 5 더보기).

void vibehome_build(lv_obj_t *home, void (*on_app)(int index));
void vibehome_layout(int w, int h);
void vibehome_show(bool on);
void vibehome_set(JsonObjectConst vibe);
bool vibehome_seen();  // 요약을 받은 적이 있다. 옛 도우미(요약 없음)면 예전 홈을 보인다
void vibehome_swipe(bool up);
// 말하기 물리 버튼 (BOOT 짧게): 홈에 결정 카드가 보이면 [말로 답]과 같다. 보이지 않으면 false
bool vibehome_talk();
