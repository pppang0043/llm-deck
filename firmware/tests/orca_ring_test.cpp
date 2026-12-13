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
  return 0;
}
