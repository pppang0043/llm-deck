"""짧은 음성 명령 5개: 추천, 첫째/둘째…, 나중에, 멈춰, 상태 (docs/VIBE_DEVICE_SPEC.md 5장).

s31-deck 과 llm-deck 도우미가 같은 파일을 쓴다. 고치면 두 저장소에 같이 옮긴다.
ORCA 받아쓰기(기기 [말하기], 말하기 물리 버튼)로 받아 적은 글이 명령이면 여기서 처리하고, 아니면 부르는 쪽이 지금처럼 보던 봇·세션에 보낸다.
결정 답은 orca.Orca._send_choice 로 보낸다 (같은 결정에 두 번 답하지 않게 _claim, [q:] 를 그대로 쓴다).
"""
import difflib
import re
import time

import vibe
from orca import BOT_SENDER, DICTATE_ITEM_S

CONFIRM_S = 60     # "A로 보낼까요?" 뒤 이 안의 "네"만 받는다
GUESS = 0.75       # 선택지 이름과 이만큼 닮으면 그것으로 짐작해 묻는다
MAX_LEN = 14       # 명령은 짧다. 다듬은 글이 이보다 길면 선택지 이름과만 맞춘다

WORDS = {
    "recommend": ("추천", "추천답", "추천대로", "추천한거", "추천한걸", "추천해준거"),
    "later": ("나중에", "나중", "이따가", "이따", "미뤄", "보류"),
    "stop": ("멈춰", "멈춤", "멈춰라", "그만", "중단", "중지", "정지", "스톱", "stop"),
    "status": ("상태", "상태는", "상태보고", "현황", "상황"),
    "yes": ("네", "예", "응", "어", "그래", "좋아", "맞아", "보내", "오케이", "ok", "확인"),
    "no": ("아니", "아니요", "아니오", "아냐", "아니야", "취소", "됐어", "하지마"),
}
ORDINALS = (
    ("첫째", "첫번째", "첫번", "1번", "1번째", "일번", "하나", "1"),
    ("둘째", "두번째", "두번", "2번", "2번째", "둘", "2"),
    ("셋째", "세번째", "세번", "3번", "3번째", "삼번", "셋", "3"),
    ("넷째", "네번째", "네번", "4번", "4번째", "사번", "넷", "4"),
)
ENDINGS = ("해주세요", "알려주세요", "알려줘", "해줘", "주세요", "해", "줘", "요", "으로", "로")


def _norm(text: str) -> str:
    """띄어쓰기·문장부호를 빼고 끝의 높임·조사를 떼어 낸다 ("추천해 줘." -> "추천")"""
    text = re.sub(r"[^0-9a-z가-힣]", "", text.lower())
    for _ in range(3):
        cut = next((e for e in ENDINGS if text.endswith(e) and len(text) > len(e)), None)
        if not cut:
            break
        text = text[:-len(cut)]
    return text


def match(text: str, labels: list[str] = ()) -> tuple[str, int | None, bool] | None:
    """받아 적은 글 -> (종류, 선택지 순번, 확실함). 명령이 아니면 None.
    종류: recommend, pick, later, stop, status, yes, no. 선택지 이름(labels)과 같은 말이면 pick."""
    said = _norm(text)
    if not said:
        return None
    if len(said) <= MAX_LEN:
        for kind, words in WORDS.items():
            if said in words:
                return kind, None, True
        for i, words in enumerate(ORDINALS):
            if said in words:
                return "pick", i, True
    names = [_norm(label) for label in labels]
    if said in names and names.count(said) == 1:
        return "pick", names.index(said), True
    # 짐작(확인을 묻는다): 보내는 말(추천·순번·선택지 이름)만. 멈춰·상태·나중에는 같은 말일 때만 (아니면 봇에 그냥 간다)
    if len(said) <= MAX_LEN:  # 짧은 말 안에 하나만 들어 있다 ("두 번째 거", "추천으로 보내")
        words = [(w, "recommend", None) for w in WORDS["recommend"]]
        words += [(w, "pick", i) for i, ws in enumerate(ORDINALS) for w in ws if re.search("[번째]", w)]
        words += [(n, "pick", i) for i, n in enumerate(names) if len(n) > 1]
        hits = {(kind, i) for w, kind, i in words if w in said}
        if len(hits) == 1:
            return (*hits.pop(), False)
    ratio, index = max(((difflib.SequenceMatcher(None, said, n).ratio(), i) for i, n in enumerate(names) if n), default=(0, 0))
    if ratio >= GUESS:  # 긴 선택지 이름을 조금 다르게 받아 적었다
        return "pick", index, False
    return None


class VoiceCommands:
    """받아 적은 글 하나를 명령으로 처리한다. 확인 질문("A로 보낼까요?")을 기억해 다음 "네"로 보낸다."""

    def __init__(self) -> None:
        self.asked: tuple | None = None  # (handle, 항목 번호, 선택지 순번, 이름, monotonic)

    def run(self, orca, handle: str, text: str) -> tuple[str, str] | None:
        """명령이면 (종류, 기기에 보일 말). 명령이 아니면 None (부르는 쪽이 지금처럼 보낸다)."""
        found = self._decision(orca, handle)
        labels = found[1]["o"] if found else []
        got = match(text, labels)
        asked, self.asked = self.asked, None
        if asked and (asked[0] != handle or time.monotonic() - asked[4] > CONFIRM_S):
            asked = None
        if got and got[0] in ("yes", "no"):
            if not asked:
                return None  # 물은 것이 없으면 그냥 말이다
            if got[0] == "no":
                return self._done(orca, handle, found, "no", "보내지 않았습니다")
            if not found or found[1]["n"] != asked[1] or asked[2] >= len(labels) or labels[asked[2]] != asked[3]:
                return self._done(orca, handle, found, "yes", "결정이 바뀌어 보내지 않았습니다")
            return self._send(orca, handle, found, asked[2])
        if not got:
            return None
        kind, index, sure = got
        print(f"[voice] 명령 {kind} {'' if index is None else index + 1} {'확실' if sure else '짐작'}: {text.strip()[:40]}")
        if kind == "status":
            return self._done(orca, handle, found, kind, status_text(orca))
        if kind == "stop":
            return self._done(orca, handle, found, kind, self._stop(orca, handle))
        if not found:
            # 나중에: 결정이 없으면 무시한다. 추천·순번: 결정이 없다고 알린다
            return self._done(orca, handle, found, kind, "" if kind == "later" else "결정이 없습니다")
        bot, row, risky = found[0], found[1], found[2]
        if kind == "later":
            orca.later.add(_vibe_key(bot, row["n"], found[4]))
            orca._wake.set()  # 기기 홈이 바로 노랑 점으로
            return self._done(orca, handle, found, kind, f"나중에 답합니다\n{row['q'][:40]}")
        if kind == "recommend":
            if risky:
                return self._done(orca, handle, found, kind, "되돌릴 수 없는 결정입니다\n화면에서 길게 눌러 보내세요")
            if not row.get("rec"):
                return self._done(orca, handle, found, kind, "추천 답이 없습니다\n순번이나 답을 말해 주세요")
            index = row["rec"][0]
        if index >= len(labels):
            return self._done(orca, handle, found, kind, f"선택지가 {len(labels)}개입니다")
        if not sure or risky:
            self.asked = (handle, row["n"], index, labels[index], time.monotonic())
            return self._done(orca, handle, found, "ask", f"'{labels[index][:30]}'(으)로 보낼까요?\n네/아니요로 답해 주세요")
        return self._send(orca, handle, found, index)

    @staticmethod
    def _decision(orca, handle: str) -> tuple | None:
        """지금 보이는 결정: (봇, 기기 결정 창 모양 항목, 되돌릴 수 없음, 어디서, eventId). 결정 받아쓰기면 그 항목, 아니면 그 봇의 첫 항목."""
        bot = next((b for b in orca.bots if handle == "bot:" + b["name"]), None)
        if not bot or not bot.get("items"):
            return None
        rows = orca._bot_items(bot)
        item = orca.dictate_item
        picked = item and item[0] == handle and time.monotonic() - item[2] < DICTATE_ITEM_S
        row = next((r for r in rows if r["n"] == item[1]), None) if picked else (rows[0] if rows else None)
        if not row:
            return None  # 결정 받아쓰기였는데 그 항목이 사라졌다: 다른 결정에 답하지 않는다
        raw = next((i for i in bot["items"] if i.get("number") == row["n"]), {})
        question = raw.get("question") if isinstance(raw.get("question"), dict) else {}
        return bot, row, bool(question.get("irreversible")), item[3] if picked else "기기", question.get("eventId") or ""

    @staticmethod
    def _done(orca, handle: str, found, kind: str, said: str) -> tuple[str, str]:
        """보내지 않고 끝냈다. 결정 받아쓰기였으면 기기의 "보내는 중"을 실패가 아닌 명령 처리로 푼다."""
        item, orca.dictate_item = orca.dictate_item, None
        if item and item[0] == handle:  # 그 결정이 그사이 사라졌어도 (다른 곳에서 답함) 기다림은 푼다
            short = next((s for s, h in orca.handles.items() if h == handle), "")
            orca._result(short, item[1], False, said.split("\n")[0][:60] or "명령을 처리했습니다", voice=True)
        print(f"[voice] {kind}: {said.splitlines()[0] if said else '(무시)'}")
        return kind, said

    @staticmethod
    def _send(orca, handle: str, found, index: int) -> tuple[str, str]:
        bot, row = found[0], found[1]
        orca.dictate_item = None
        ok, why = orca._send_choice("bot_" + bot["id"][:8], handle, row["n"], row, index, found[3])
        return "send", f"보냈습니다: {row['o'][index][:40]}" if ok else why

    @staticmethod
    def _stop(orca, handle: str) -> str:
        """보던 세션에 Esc, 봇에는 멈추라는 메시지 (봇은 Esc 를 받는 터미널이 아니다)"""
        if handle.startswith("bot:"):
            ok = orca._run("orchestration", "send", "--from", BOT_SENDER, "--to", handle, "--type", "handoff",
                           "--subject", "멈춰", "--body", "오너가 음성으로 '멈춰'라고 했습니다. 하던 일을 멈추고 기다려 주세요.") is not None
        else:
            ok = orca._run("terminal", "send", "--terminal", handle, "--text", "\x1b") is not None
        orca._wake.set()
        return f"멈춤을 보냈습니다: {orca._title(handle)}" if ok else "멈춤을 보내지 못했습니다"


def _vibe_key(bot: dict, number: int, event: str) -> str:
    return f"bot_{bot['id'][:8]}:{number}:{event}"  # vibe.py 의 top.id 와 같다


def status_text(orca) -> str:
    """"작업 중 3, 결정 1, IOT 봇이 3분째 기다립니다" (vibe 요약과 같은 수)"""
    msg = vibe.Vibe().build(orca)
    counts, top = msg["counts"], msg["top"]
    text = f"작업 중 {counts['work']}, 결정 {counts['wait']}" + (f", 실패 {counts['fail']}" if counts["fail"] else "")
    if top:
        s = top["waited_s"]
        age = "방금부터" if s < 60 else f"{s // 60}분째" if s < 3600 else f"{s // 3600}시간째"
        text += f"\n{top['bot']} 봇이 {age} 기다립니다"
    return text


if __name__ == "__main__":
    # 자체 점검: python3 voice_command.py
    labels = ["옮긴다", "둔다"]
    assert match("추천해 줘.", labels) == ("recommend", None, True)
    assert match("두 번째요", labels) == ("pick", 1, True)
    assert match("둔다", labels) == ("pick", 1, True)
    assert match("상태 알려 줘", labels) == ("status", None, True)
    assert match("멈춰!", labels) == ("stop", None, True)
    assert match("나중에", labels) == ("later", None, True)
    assert match("두 번째 거", labels) == ("pick", 1, False)
    assert match("추천으로 보내", labels) == ("recommend", None, False)
    assert match("카메라를 더보기로 옮김", ["카메라를 더보기로 옮긴다", "둔다"]) == ("pick", 0, False)
    assert match("하나도 안 돼", labels) is None
    assert match("테스트 돌리고 상태 알려 줘", labels) is None
    print("ok")
