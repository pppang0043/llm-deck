#pragma once
#include <stdint.h>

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

// PC 연결이 limit_ms 넘게 끊겼는가. 끊긴 때(*lost_at, 0 이면 연결됨)를 기록하고, 끊긴 동안 한 번만 true (*done).
// 끊긴 동안 Orca 에서 답한 결정은 기기에 전해지지 않는다: true 이면 봇 결정 알림과 "결정 N" 을 지운다 (orcabot.cpp)
inline bool orca_link_lost(bool pc, uint32_t now, uint32_t limit_ms, uint32_t *lost_at, bool *done) {
  if (pc) {
    *lost_at = 0;
    *done = false;
    return false;
  }
  if (!*lost_at) *lost_at = now ? now : 1;  // 0 은 "연결됨"
  if (*done || now - *lost_at < limit_ms) return false;
  *done = true;
  return true;
}
