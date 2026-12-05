#include "completion_inbox.h"
#include <cassert>
#include <cstring>
#include <string>
int main() {
  CompletionInbox inbox;
  char snapshot[CompletionInbox::SNAPSHOT_SIZE];
  inbox.push("ORCA 작업 완료\n첫 번째");
  inbox.push("ORCA 작업 완료\n두 번째");
  assert(inbox.count() == 2);  // 배너 시간 만료는 큐를 바꾸지 않는다
  inbox.snapshot(snapshot, sizeof(snapshot));
  assert(std::strstr(snapshot, "두 번째") < std::strstr(snapshot, "첫 번째"));
  assert(inbox.count() == 2);  // 패널을 여는 것만으로는 읽음이 아니다
  inbox.clear();  // "모두 읽음"
  inbox.snapshot(snapshot, sizeof(snapshot));
  assert(snapshot[0] == 0 && inbox.count() == 0);
  for (int i = 0; i < 12; ++i) { char n[8]; std::snprintf(n, sizeof(n), "task-%d", i); inbox.push(n); }
  assert(inbox.count() == 8);
  inbox.snapshot(snapshot, sizeof(snapshot));
  assert(std::strstr(snapshot, "task-11") && std::strstr(snapshot, "task-4"));
  assert(!std::strstr(snapshot, "task-3"));
  std::string korean;
  for (int i = 0; i < 100; ++i) korean += "완";
  inbox.push(korean.c_str());
  assert(std::strlen(inbox.latest()) < CompletionInbox::TEXT_SIZE);
  assert(std::strlen(inbox.latest()) % 3 == 0);
  inbox.clear();
  inbox.push("new completion while shade is open");
  inbox.snapshot(snapshot, sizeof(snapshot));
  assert(!std::strcmp(snapshot, "new completion while shade is open"));
  assert(inbox.count() == 1);
  // 다른 곳에서 풀린 결정은 꼬리표로 지운다 (결정 번호 하나, 또는 그 봇 전부). 꼬리표 없는 완료 알림은 남는다
  inbox.clear();
  inbox.push("결정 1", "bot_a#901;");
  inbox.push("작업 끝");
  inbox.push("결정 2", "bot_a#90;");
  inbox.push("다른 봇", "bot_b#901;");
  assert(inbox.remove("bot_a#901;") == 1 && inbox.count() == 3);
  assert(inbox.remove("") == 0 && inbox.count() == 3);
  assert(!std::strcmp(inbox.latest(), "다른 봇") && !std::strcmp(inbox.latest_tag(), "bot_b#901;"));
  assert(inbox.remove("bot_a#") == 1 && inbox.count() == 2);
  inbox.snapshot(snapshot, sizeof(snapshot));
  assert(!std::strcmp(snapshot, "다른 봇\n\n작업 끝"));
  for (int i = 0; i < 9; ++i) inbox.push("x", i == 8 ? "bot_c#1;" : "");  // 가득 차 밀려도 꼬리표가 글과 함께 간다
  assert(!std::strcmp(inbox.latest_tag(), "bot_c#1;") && inbox.remove("bot_c#") == 1 && inbox.count() == 7);
}
