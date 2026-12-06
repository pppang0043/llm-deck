"""짧은 음성 명령 (voice_command.py). s31-deck 과 llm-deck 이 같은 파일을 쓴다."""
import time

import pytest

import orca
import vibe
from voice_command import VoiceCommands, match

BOT = "bot:IOT"


@pytest.fixture
def o(tmp_path, monkeypatch):
    monkeypatch.setattr(orca, "HIDDEN_FILE", tmp_path / "orca_hidden.json")
    inst = orca.Orca({"enabled": False})
    inst.sent_cmds = []
    inst._run = lambda *a, **k: inst.sent_cmds.append(a) or {}
    inst.handles = {"bot_aaaaaaaa": BOT, "abc": "term_abc"}
    inst.state = {"ok": True, "list": [{"id": "abc", "t": "세션", "p": "proj", "s": "working"}]}
    inst.bots = [{"id": "aaaaaaaa-1", "name": "IOT", "state": "idle", "items": [
        {"number": 7, "question": {"eventId": "e7", "gist": "옮길까요?", "decisions": [
            {"question": "옮길까요?", "replies": [{"label": "옮긴다", "recommended": True}, {"label": "둔다"}]}]}}]}]
    return inst


def answers(o):
    return [a for a in o.sent_cmds if a[:2] == ("orchestration", "send") and "--item" in a]


@pytest.mark.parametrize("text, want", [
    ("추천해 줘.", ("recommend", None, True)), ("첫 번째", ("pick", 0, True)), ("2번요", ("pick", 1, True)),
    ("둔다", ("pick", 1, True)), ("나중에", ("later", None, True)), ("멈춰!", ("stop", None, True)),
    ("상태 알려 줘", ("status", None, True)), ("네", ("yes", None, True)), ("아니요", ("no", None, True)),
    ("두 번째 거", ("pick", 1, False)), ("추천으로 보내", ("recommend", None, False)),
    ("테스트 돌리고 상태 알려 줘", None), ("하나도 안 돼", None), ("", None),
])
def test_match(text, want):
    assert match(text, ["옮긴다", "둔다"]) == want


def test_recommend_sends_once_with_mark(o):
    v = VoiceCommands()
    assert v.run(o, BOT, "추천") == ("send", "보냈습니다: 옮긴다")
    sent = answers(o)
    assert len(sent) == 1 and "[q:e7]" in sent[0][-1] and "옮긴다" in sent[0][-1]
    assert v.run(o, BOT, "추천") == ("recommend", "결정이 없습니다")  # 답한 결정은 빠졌다
    assert len(answers(o)) == 1


def test_answered_elsewhere_not_sent_twice(o):
    o.answered.add(("aaaaaaaa-1", 7, "e7"))  # 다른 곳(기기 화면, PC 창)에서 이미 답했다
    assert VoiceCommands().run(o, BOT, "첫째") == ("send", "이미 답한 결정입니다")
    assert answers(o) == []


def test_unsure_asks_then_yes_sends(o):
    v = VoiceCommands()
    kind, said = v.run(o, BOT, "두 번째 거")
    assert kind == "ask" and "'둔다'" in said and answers(o) == []
    assert v.run(o, BOT, "네") == ("send", "보냈습니다: 둔다")
    assert len(answers(o)) == 1


def test_unsure_then_no_or_other_words(o):
    v = VoiceCommands()
    v.run(o, BOT, "두 번째 거")
    assert v.run(o, BOT, "아니요") == ("no", "보내지 않았습니다")
    assert v.run(o, BOT, "네") is None  # 물은 것이 없으면 그냥 말 (봇에 간다)
    v.run(o, BOT, "두 번째 거")
    assert v.run(o, BOT, "로그를 먼저 보여 줘") is None and v.asked is None and answers(o) == []


def test_irreversible(o):
    o.bots[0]["items"][0]["question"]["irreversible"] = True
    v = VoiceCommands()
    assert v.run(o, BOT, "추천")[1].startswith("되돌릴 수 없는 결정입니다")
    assert v.run(o, BOT, "첫째")[0] == "ask"  # 순번도 바로 보내지 않고 묻는다
    assert answers(o) == []


def test_decision_dictation_item_and_device_result(o):
    o.bots[0]["items"].append({"number": 8, "question": {"eventId": "e8", "question": "어디?", "options": ["가", "나"]}})
    o.dictate_item = (BOT, 8, time.monotonic(), "기기")
    assert VoiceCommands().run(o, BOT, "둘째") == ("send", "보냈습니다: 나")
    assert "--item" in answers(o)[0] and answers(o)[0][answers(o)[0].index("--item") + 1] == "8"
    o.dictate_item = (BOT, 7, time.monotonic(), "기기")
    VoiceCommands().run(o, BOT, "상태")
    assert o.result["v"] is True and o.result["n"] == 7 and o.dictate_item is None  # 기기의 "보내는 중"을 명령으로 푼다
    o.dictate_item = (BOT, 9, time.monotonic(), "기기")  # 사라진 항목: 다른 결정에 답하지 않는다
    assert VoiceCommands().run(o, BOT, "추천") == ("recommend", "결정이 없습니다")
    assert o.result["v"] is True and o.result["n"] == 9  # 사라진 결정의 받아쓰기도 기기의 기다림을 푼다


def test_later_marks_vibe_top(o):
    assert VoiceCommands().run(o, BOT, "나중에")[0] == "later"
    top = vibe.Vibe().build(o)["top"]
    assert top["id"] == "bot_aaaaaaaa:7:e7" and top["later"] is True
    o.bots[0]["items"] = []
    vibe.Vibe().build(o)
    assert o.later == set()  # 결정이 빠지면 잊는다
    assert VoiceCommands().run(o, BOT, "나중에") == ("later", "")  # 결정이 없으면 무시


def test_stop_and_status(o):
    v = VoiceCommands()
    assert v.run(o, "term_abc", "멈춰")[0] == "stop"
    assert o.sent_cmds[-1] == ("terminal", "send", "--terminal", "term_abc", "--text", "\x1b")
    assert v.run(o, BOT, "그만")[0] == "stop" and o.sent_cmds[-1][5] == BOT and "--item" not in o.sent_cmds[-1]
    kind, said = v.run(o, BOT, "상태")
    assert kind == "status" and said.startswith("작업 중 1, 결정 1") and "IOT 봇이" in said
    assert v.run(o, "term_abc", "추천") == ("recommend", "결정이 없습니다")
    assert v.run(o, BOT, "이 테스트 다시 돌려 줘") is None
