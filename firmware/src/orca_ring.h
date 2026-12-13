#pragma once

// ORCA 알림음 규칙: 봇이 오너에게 새 결정(질문)을 올릴 때만 낸다 (orcabot.cpp check_decisions).
// 세션 상태 변화(권한 요청, 입력 기다림, 작업 끝)는 소리도 팝업도 내지 않는다 (2026-12-13 오너 결정).
// LVGL 없이 판단하는 부분만 여기에 둔다 (firmware/tests/orca_ring_test.cpp).

inline bool orca_has_num(const int *d, int dn, int n) {
  for (int k = 0; k < dn; k++) {
    if (d[k] == n) return true;
  }
  return false;
}

// 결정 n 이 지난 목록에 없던 새 결정인가. 번호를 모르던 옛 도우미 목록과 비교할 때는 결정 수가 늘 때만 새것으로 본다
inline bool orca_decision_new(const int *was_d, int was_dn, bool was_has_d, int was_need, int need, int n) {
  if (was_has_d) return !orca_has_num(was_d, was_dn, n);
  return need > was_need;
}
