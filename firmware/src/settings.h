#pragma once

#include <Arduino.h>
#include <lvgl.h>

// 기기 설정. 바꾸면 바로 적용하고 기기에 저장한다 (껐다 켜도 유지).
void settings_init();

uint8_t settings_brightness();
void settings_set_brightness(uint8_t pct);

// 기울이면 화면이 따라 도는지
bool settings_auto_rotate();
// 회전 버튼으로 돌린 뒤 기기가 5분 동안 같은 방향이면 기울기 방향으로 되돌릴지 (자동 회전이 켜져 있을 때)
bool settings_rotate_restore();
// 마이크를 켜고 끌 때 알림음을 낼지 (블루투스 스피커가 있으면 그쪽, 없으면 PC 스피커)
bool settings_mic_sound();
// 배터리로만 쓸 때 만지지 않으면 화면을 어둡게(1분) 하고 끄는지(3분)
bool settings_auto_dim();
// 배터리로만 쓸 때 20분 안 만지면 깊은 잠에 드는지 (배터리 절약과 따로, 기본 끔)
bool settings_auto_off();
// 들어 올리면 꺼진 화면을 켜고(터치처럼), 깊은 잠에서도 깨우는지 (기본 켬)
bool settings_pickup_wake();
// 만지지 않은 지 이만큼 지나면 화면 보호기를 띄운다 (0 이면 끔)
uint32_t settings_saver_ms();
// 사용률이 80%, 90% 를 넘거나 초기화되면 알릴지
bool settings_limit_alerts();
// 미러링을 시작하면 나눠 쓰기(기기 LCD 는 사용량)로 시작할지 (기본 켬)
bool settings_mirror_auto_split();
// 색 신호 (화면 테두리). 끄면 지금처럼 불빛 없음 (docs/VIBE_DEVICE_SPEC.md 4.1)
bool settings_vibe_light();
// 예전 홈 (앱 아이콘 5칸). 끄면 결정 먼저 홈과 더보기
bool settings_classic_home();
// 미러링 중 PC 에서 고른 ORCA 세션을 따라 기기 화면을 ORCA 로 바꾸고 팝업을 열지 (기본 켬)
bool settings_mirror_follow_pc();

// 연결 방식을 쓸지 (link.h 의 Link 값: USB / 블루투스 / Wi-Fi / 클라우드). 끈 방식으로 오는 데이터는 받지 않는다.
bool settings_link_allowed(int link);
void settings_set_link_allowed(int link, bool allowed);
// 빠른 설정 "PC 연결 끊기": 켜 두면 USB·블루투스·Wi-Fi 연결이 모두 꺼진 것처럼 된다 (각 스위치 값은 그대로, 재부팅해도 유지)
bool settings_pc_off();
void settings_set_pc_off(bool off);

// 찍은 사진을 SD 카드에도 저장할지
bool settings_sd_photos();
// 녹화한 동영상을 SD 카드에도 저장할지
bool settings_sd_videos();

// 블루투스 스피커(ATOM Lite 모듈): 알림음을 스피커로 낼지, 항상 연결해 둘지, 소리 크기(20~100)
bool settings_speaker_on();
bool settings_speaker_keep();
uint8_t settings_speaker_volume();
// 설정의 스피커 화면이 보이는 중인지 (그동안은 모듈 상태를 자주 읽는다)
bool settings_speaker_page();

// 설정 화면이 보이는 동안 loop() 에서 부른다 (연결 상태 등을 1초마다 고친다)
void settings_loop();
// 지금 바로 상태 글자를 고친다 (화면 찍기 직전)
void settings_redraw();
// 분류 화면에 들어가 있으면 목록으로 돌아가고 true (오른쪽으로 밀기)
bool settings_back();
// 분류 화면 바로 열기: "wifi" / "bluetooth" / "speaker" / "notify" / "display" / "battery" / "camera" / "sd" / "general" / "info" / "alerts"
// "end" 는 지금 화면의 맨 아래로 (진단용)
void settings_open(const char *name);

// 설정 > 알림 및 사운드 > 마이크 스위치를 눌렀을 때 부를 함수 (main.cpp 의 set_mic)
void settings_set_mic_handler(void (*handler)(bool on));
// 설정 맨 아래 "전원 끄기"를 확인했을 때 부를 함수 (main.cpp 의 깊은 잠, BOOT 버튼으로 다시 켠다)
void settings_set_power_off_handler(void (*handler)());

// 설정 > 정보 화면이 보이는지, 그 내용 (main.cpp 가 채운다)
bool settings_info_visible();
void settings_set_info(const char *text);

// 설정 화면을 parent 안에 만든다 (ui.cpp 가 부른다)
void settings_build(lv_obj_t *parent);
// 설정 화면이 보일 때마다 불러 값을 다시 맞춘다
void settings_refresh();
