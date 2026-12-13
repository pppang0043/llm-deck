#include "orca_ring.h"
#include <assert.h>

int main() {
  int was[] = {3, 5};
  // 새 번호만 새 결정이다. 이미 알린 결정은 목록을 다시 받아도 다시 울리지 않는다
  assert(orca_decision_new(was, 2, true, 2, 3, 7));
  assert(!orca_decision_new(was, 2, true, 2, 2, 5));
  assert(!orca_decision_new(was, 2, true, 2, 1, 3));
  // 지난 목록이 비었으면 (결정 0건) 처음 올라온 결정은 새것
  assert(orca_decision_new(nullptr, 0, true, 0, 1, 1));
  // 옛 도우미(번호 없음): 결정 수가 늘 때만
  assert(orca_decision_new(nullptr, 0, false, 1, 2, 0));
  assert(!orca_decision_new(nullptr, 0, false, 2, 2, 0));
  assert(!orca_decision_new(nullptr, 0, false, 2, 1, 0));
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
