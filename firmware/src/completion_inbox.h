#pragma once
#include <cstdio>
#include <cstring>

// 두 화면이 공유하는 미확인 완료 알림. 시간 경과나 패널 열기는 읽음이 아니며, "모두 읽음"(clear)만 지운다.
class CompletionInbox {
 public:
  static constexpr unsigned CAPACITY = 8;
  static constexpr unsigned TEXT_SIZE = 280;  // "ORCA-프로젝트(20자)-세션(30자)\n요약(40자)" 전부 한글이어도 들어간다
  static constexpr unsigned SNAPSHOT_SIZE = CAPACITY * (TEXT_SIZE + 2) + 1;
  static constexpr unsigned TAG_SIZE = 32;  // 다른 곳에서 풀리면 지울 알림의 꼬리표 (ORCA 봇 결정: "bot_xxxxxxxx#번호;")
  void push(const char *text, const char *tag = "") {
    if (!text || !*text) return;
    if (count_ == CAPACITY) {
      std::memmove(items_, items_ + 1, sizeof(items_[0]) * (CAPACITY - 1));
      std::memmove(tags_, tags_ + 1, sizeof(tags_[0]) * (CAPACITY - 1));
      --count_;
    }
    std::snprintf(tags_[count_], TAG_SIZE, "%s", tag ? tag : "");
    unsigned n = std::strlen(text);
    if (n >= TEXT_SIZE) {
      n = TEXT_SIZE - 1;
      while (n && (static_cast<unsigned char>(text[n]) & 0xc0) == 0x80) --n;
    }
    std::memcpy(items_[count_], text, n);
    items_[count_++][n] = 0;
  }
  unsigned count() const { return count_; }
  const char *latest() const { return count_ ? items_[count_ - 1] : ""; }
  // 최근 것부터 이어 붙인 목록. 목록은 그대로 둔다.
  void snapshot(char *out, unsigned size) const {
    if (!size) return;
    out[0] = 0;
    unsigned used = 0;
    for (unsigned i = count_; i && used < size - 1; --i) {
      int n = std::snprintf(out + used, size - used, "%s%s", used ? "\n\n" : "", items_[i - 1]);
      if (n < 0 || static_cast<unsigned>(n) >= size - used) break;
      used += n;
    }
  }
  void clear() { count_ = 0; }
  // 꼬리표가 prefix 로 시작하는 알림을 지운다 (풀린 결정). 지운 수. 빈 prefix 는 아무것도 지우지 않는다
  unsigned remove(const char *prefix) {
    if (!prefix || !*prefix) return 0;
    unsigned n = 0, len = std::strlen(prefix);
    for (unsigned i = 0; i < count_; ++i) {
      if (std::strncmp(tags_[i], prefix, len) == 0) continue;
      if (n != i) {
        std::memcpy(items_[n], items_[i], TEXT_SIZE);
        std::memcpy(tags_[n], tags_[i], TAG_SIZE);
      }
      ++n;
    }
    unsigned removed = count_ - n;
    count_ = n;
    return removed;
  }
  const char *latest_tag() const { return count_ ? tags_[count_ - 1] : ""; }
 private:
  char items_[CAPACITY][TEXT_SIZE] = {};
  char tags_[CAPACITY][TAG_SIZE] = {};
  unsigned count_ = 0;
};
