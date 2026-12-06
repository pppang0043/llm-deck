"""공통 상태 요약 (vibe.py): 결정·소리·불빛 순서. s31-deck 과 llm-deck 이 같은 파일을 쓴다."""
from vibe import REMIND_S, Vibe


def test_vibe_summary():
    class FakeOrca:
        enabled, hidden, bots_error = True, set(), ""
        state = {"ok": True, "list": [{"id": "bot_aaaaaaaa", "p": "bot", "s": "permission"},
                                      {"id": "t1", "t": "MACnager", "p": "x", "s": "working"}]}
        bots = [{"id": "aaaaaaaa-1", "name": "IOT", "state": "idle", "items": [
            {"number": 7, "updatedAt": 1000_000, "question": {"eventId": "e7", "gist": "옮길까요?", "decisions": [
                {"question": "옮길까요?", "replies": [{"label": "옮긴다", "recommended": True}, {"label": "둔다"}]}]}}]}]

    o, v = FakeOrca(), Vibe()
    m = v.build(o, now=1200)
    assert m["light"] == "wait" and m["sound"] is None and m["counts"] == {"wait": 1, "work": 1, "fail": 0}, m
    assert m["top"]["waited_s"] == 200 and m["top"]["n"] == 7 and m["top"]["replies"][0]["recommended"], m["top"]
    assert [r["state"] for r in m["sessions"]] == ["wait", "work"], m["sessions"]
    o.bots[0]["items"].append({"number": 8, "question": {"eventId": "e8", "gist": "새 결정"}})
    assert v.build(o, now=1210)["sound"] == "wait"
    assert v.build(o, now=1220)["sound"] is None
    assert v.build(o, now=1210 + REMIND_S)["sound"] == "wait"  # 15분 뒤 한 번만
    assert v.build(o, now=1220 + 2 * REMIND_S)["sound"] is None
    o.bots[0]["items"] = []
    o.state["list"][1]["s"] = "done"
    m = v.build(o, now=5000)
    assert m["sound"] == "done" and m["light"] == "done" and m["top"] is None, m
    o.bots_error = "꺼짐"
    assert v.build(o, now=5001)["top"] is None
