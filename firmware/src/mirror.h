#pragma once

#include <Arduino.h>

// 미러링: PC 의 미러링 창(companion/mirror.py)에 기기 화면을 보내고, 창에서 누른 것을 기기 터치로 받는다.
// USB 또는 Wi-Fi (Wi-Fi 는 동영상처럼 기기가 PC 의 TCP 4011 번에 접속해 같은 묶음 형식으로 보낸다).
//   PC -> 기기: {"mirror": true} 창이 열려 있는 동안 2초마다 (6초 동안 안 오면 끈다)
//              {"touch": {"x", "y", "down"}} 창에서 누르기·끌기·떼기 (좌표는 지금 화면 방향 기준)
//              {"touch": [{...}, ...]} 휠·키보드로 밀기: 누르기부터 떼기까지 한 번에 (기기가 10ms 마다 하나씩 쓴다)
//   기기 -> PC: 화면이 바뀌면 한 장을 USB_FRAME_MIRROR 조각으로 [장 번호 4][위치 4][장 크기 4][폭 2][높이 2][데이터]
//              데이터는 같은 색이 이어지는 것만 줄인 RGB565 (mirror.cpp 의 pack, 브라우저가 푼다)
// 미러링을 시작하면 기본은 나눠 쓰기다: 기기 LCD 에는 사용량(구독 한도 표)을 따로 보여 주고, PC 창에서 화면을 옮겨도
// 기기는 그대로 있다. 구독제 화면의 작은 "분리" 버튼으로 끄면 기기 LCD 와 PC 창이 같은 화면이 된다.
// 나눠 쓰는 동안 기기 사용량 화면을 오른쪽으로 밀면 선택 화면이 나오고, 카메라·ORCA·질문·설정·받아쓰기·합치기·홈을 고른다.
// 카메라가 열려 있는 동안은 LCD 가 카메라 화면을 보여 주고, 닫으면 사용량으로 돌아간다.
// 나눠 쓰는 동안 두 번 탭으로 받아쓰기를 시작하고, 다시 누르면 입력한다 (진행은 제목 자리에 보인다).
// 미러링 시작 때 나눠 쓰기와 PC 의 ORCA 선택 따라가기는 설정 > 디스플레이에서 끌 수 있다 (settings_mirror_*).
#define USB_FRAME_MIRROR 5

void mirror_init();
// PC 가 보낸 {"mirror": on}
void mirror_keep(bool on);
// loop() 에서 부른다: 켜져 있으면 바뀐 화면을 보낸다 (초당 최대 약 25장)
void mirror_loop();
// 미러링 창이 열려 있는지
bool mirror_active();
// 나눠 쓰기 (미러링을 새로 시작하면 settings_mirror_auto_split() 값으로 돌아간다)
bool mirror_split();
void mirror_set_split(bool on);
