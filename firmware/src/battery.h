#pragma once

#include <Arduino.h>

void battery_init();

// loop() 에서 불러준다. 몇 초마다 전압을 재서 잔량을 갱신한다.
void battery_loop();

// 배터리 전압 (mV). 배터리가 없으면 0.
int battery_mv();

// 남은 양 (0~100). 배터리가 없으면 -1.
int battery_pct();

// 멀티미터로 잰 실제 배터리 전압(mV)을 알려 주면 측정값을 그에 맞게 보정하고 기억한다. 0 이면 보정을 지운다.
void battery_calibrate(int actual_mv);

// 충전기(또는 PC 의 USB)가 연결되어 충전 중인지. 충전이 끝나면 false (잔량은 100).
bool battery_charging();
// 충전기나 PC 의 USB 로 전원이 들어오는지 (충전이 끝났어도 true). 이 동안은 절전으로 꺼지지 않고 화면에 번개가 나온다.
bool battery_external_power();
// 전원이 들어오고 충전이 끝났는지
bool battery_full();

// 배터리로만 쓸 때 남은 시간 짐작 (분). 충전 중이거나 아직 모르면(뽑은 뒤 잔량이 3% 줄기 전) -1.
int battery_minutes_left();

// 배터리만으로 쓰는데 보정 전 전압이 3.30V 아래로 연달아 읽혔다 (battery_level.h LowCutoff). main.cpp 가 깊은 잠에 든다
bool battery_empty();
// 마지막으로 잰 보정 전 전압 (mV)
int battery_raw_mv();
// setup() 맨 앞에서 (화면·무선을 켜기 전) 부른다. 배터리가 너무 낮아 켜지 말고 다시 잠들어야 하면 true.
// 외부 전원은 여기서 보지 않는다 (부른 쪽이 USB 신호를 본다). timer_wake: 저전압으로 잠든 뒤 충전 확인용 타이머로 깸
bool battery_check_at_boot(bool timer_wake);
