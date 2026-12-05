#pragma once

#include <ArduinoJson.h>
#include <lvgl.h>

// PC 와 함께 쓰는 것: PC 상태 화면과 키워드 목록(ORCA 세션 팝업이 쓴다).
//  - PC 상태: 사용 중인 PC 의 CPU, GPU, 메모리, 드라이브별 디스크, 네트워크. 사용량 화면의 맨 앞 페이지이고,
//    그 페이지가 보이는 동안만 PC 가 3초마다 보내 준다.

// PC 상태 화면을 만들고 키워드 목록을 읽는다 (ui.cpp 가 부른다). 처음에는 숨겨져 있다.
void pcpanel_build(lv_obj_t *parent);
// PC 상태는 사용량 페이지들의 맨 앞 페이지다 (ui.cpp). 페이지를 다시 만들기 전에 떼어 두고, 만든 뒤 붙인다.
void pcpanel_status_attach(lv_obj_t *tile, int w, int h);
void pcpanel_status_detach();
// PC 상태 페이지가 지금 보이는지 (보이는 동안만 PC 에 계속 보내 달라고 한다)
void pcpanel_show_status(bool on);
bool pcpanel_status_visible();
// 미러링을 나눠 쓰는 동안 기기 화면의 PC 상태 페이지 (ui_usage_pages 의 맨 앞). tile 이 지워지면 같이 없어진다.
void pcpanel_device_status(lv_obj_t *tile, int w, int h);
// 기기 화면의 PC 상태 페이지가 지금 보이는지
void pcpanel_device_watch(bool on);

// 키워드 목록 (ORCA 화면의 세션 팝업이 쓴다). 없는 번호면 false.
bool pcpanel_keyword(int i, const char **id, const char **name, uint32_t *color);
// PC 가 보낸 {"keywords": [{"id", "name", "obj"}]} (link.cpp 가 부른다). 최대 7개.
// 바뀌었을 때만 NVS 에 저장하고 ORCA 팝업을 다시 만든다 (받은 적이 없으면 기본 목록).
void pcpanel_set_keywords(JsonArrayConst list);

// PC 가 보낸 {"pc": {...}} (link.cpp 가 부른다)
void pcpanel_set_status(JsonObjectConst pc, const char *host);
// loop() 에서 부른다: PC 상태 화면이 보이면 PC 에 계속 보내 달라고 한다
void pcpanel_loop();
