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

#define ORCA_TOLD 64  // 알린 결정 번호 기록 (봇 전체, 오래된 것부터 버린다). 재부팅해도 NVS deck/told 에 남긴다 (S31 DECK_TOLD)

// 결정 번호 n 을 알린 기록에 넣는다. 처음 보는 번호면 true
inline bool orca_tell(int *told, int *count, int n) {
  if (orca_has_num(told, *count, n)) return false;
  if (*count == ORCA_TOLD) {
    for (int k = 1; k < ORCA_TOLD; k++) told[k - 1] = told[k];
    --*count;
  }
  told[(*count)++] = n;
  return true;
}

// 봇 줄의 결정 n 을 어떻게 알릴까. 알린 기록(told)에 없는 번호는 켠 뒤 첫 목록, ORCA 를 못 읽다 다시 읽은 목록,
// 다시 연결된 뒤, 새로 나온 봇 줄이어도 소리·팝업으로 알린다 (S31 PR #86). 기록이 아예 없는 첫 설치(known 거짓)만 기준으로 쓴다.
// shown: 지난 목록에 있던 결정 (알림함에 이미 있다)
enum class OrcaAlert { None, Quiet, Ring };
inline OrcaAlert orca_decision_alert(int *told, int *count, bool known, bool shown, int n) {
  bool fresh = orca_tell(told, count, n) && known;
  if (fresh) return OrcaAlert::Ring;
  return shown ? OrcaAlert::None : OrcaAlert::Quiet;  // 알린 결정이 알림함에 없으면 (켠 뒤, 끊겨 지운 뒤) 조용히 다시 넣는다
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
