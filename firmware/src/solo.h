#pragma once

#include <stddef.h>

// 기기 단독 질문: PC 도우미가 연결돼 있지 않을 때 기기 마이크로 녹음해 OpenAI 받아쓰기(gpt-4o-transcribe, 한국어)와
// Claude Messages API 를 기기가 직접 부르고, 질문 화면(askpanel)에 질문·답을 띄운다 (2026-12-13 오너 결정).
// 도우미가 연결돼 있으면 지금처럼 PC 가 처리한다. 키 두 개는 USB 로만 받아 NVS 에 둔다 (README "기기 단독 질문").

void solo_init();
// USB 로 온 키 저장. 빈 글이면 지운다. 형식이 틀리면 false. 값은 기록에 찍지 않는다
enum SoloKey { SOLO_CLAUDE, SOLO_OPENAI };
bool solo_set_key(SoloKey which, const char *key);
// 도우미 연결 없음 + Wi-Fi 연결 + 키 두 개 + 기기 마이크
bool solo_ready();
// 녹음 시작. 못 하면 화면에 띄울 까닭을 돌려준다 (nullptr 이면 시작함). LVGL 태스크(loop)에서 부른다
const char *solo_start();
// 녹음 끝. cancel 이면 버린다
void solo_stop(bool cancel);
bool solo_recording();
// 진단(USB {"solo_test": 초}): 초 > 0 이면 그만큼 녹음해 묻고, 0 이면 마지막 녹음을 다시 묻는다 (카메라를 켠 채 메모리 재기).
// 도우미 연결 여부는 보지 않는다
void solo_test(int seconds);
// askpanel_loop 가 부른다: 화면이 바뀌었으면 true 와 함께 상태를 넘긴다
struct SoloView {
  char state[12];  // listening / thinking / done / error
  char q[400];
  char a[1600];
  bool done;
};
bool solo_poll(SoloView *out);
