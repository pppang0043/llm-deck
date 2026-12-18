#include "orca_ring.h"
#include <assert.h>

int main() {
  using A = OrcaAlert;
  int told[ORCA_TOLD], n = 0;
  // 알린 기록이 없는 첫 설치: 지금 목록은 기준으로만 (알림함에는 조용히)
  assert(orca_decision_alert(told, &n, false, false, 160) == A::Quiet && n == 1);
  // 재부팅 (기록만 남음): 그 사이 온 161 은 켠 뒤 첫 목록이어도 울리고, 알린 160 은 알림함에 조용히 다시
  assert(orca_decision_alert(told, &n, true, false, 160) == A::Quiet);
  assert(orca_decision_alert(told, &n, true, false, 161) == A::Ring && n == 2);
  // 지난 목록에 있던 결정은 그대로 (이미 알림함에 있다)
  assert(orca_decision_alert(told, &n, true, true, 161) == A::None);
  // ok:false 뒤나 새로 나온 봇 줄의 새 결정도 울린다. 한 번 알린 결정은 사라졌다 다시 보여도 울리지 않는다
  assert(orca_decision_alert(told, &n, true, false, 162) == A::Ring);
  assert(orca_decision_alert(told, &n, true, false, 162) == A::Quiet);
  // 기록은 ORCA_TOLD 개까지, 오래된 것부터 버린다
  for (int i = 0; i < ORCA_TOLD; i++) assert(orca_tell(told, &n, 1000 + i));
  assert(n == ORCA_TOLD && told[0] == 1000 && told[ORCA_TOLD - 1] == 1000 + ORCA_TOLD - 1);
  assert(orca_tell(told, &n, 160));  // 밀려난 번호는 다시 새것
  // PC 연결이 60초 넘게 끊기면 한 번만 지운다. 잠깐 끊긴 것(USB->Wi-Fi 바꿈)은 지우지 않는다
  uint32_t lost = 0;
  bool done = false;
  assert(!orca_link_lost(true, 1000, 60000, &lost, &done));
  assert(!orca_link_lost(false, 2000, 60000, &lost, &done));
  assert(!orca_link_lost(true, 30000, 60000, &lost, &done) && lost == 0);
  assert(!orca_link_lost(false, 40000, 60000, &lost, &done));
  assert(!orca_link_lost(false, 99000, 60000, &lost, &done));
  assert(orca_link_lost(false, 100000, 60000, &lost, &done));
  assert(!orca_link_lost(false, 200000, 60000, &lost, &done));
  // 다시 연결됐다가 또 끊기면 다시 센다
  assert(!orca_link_lost(true, 210000, 60000, &lost, &done));
  assert(!orca_link_lost(false, 220000, 60000, &lost, &done));
  assert(orca_link_lost(false, 280000, 60000, &lost, &done));
  return 0;
}
