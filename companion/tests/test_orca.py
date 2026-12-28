import json

import pytest

import orca
import typer


@pytest.fixture
def o(tmp_path, monkeypatch):
    monkeypatch.setattr(orca, "_screen_order", lambda: ({}, {}))
    monkeypatch.setattr(orca, "_custom_titles", lambda: {})
    monkeypatch.setattr(orca.time, "sleep", lambda s: None)
    monkeypatch.setattr(orca, "HIDDEN_FILE", tmp_path / "orca_hidden.json")
    monkeypatch.setattr(typer, "mirror_in_front", lambda: False)  # 테스트 중 실제 앞 앱을 보지 않는다
    inst = orca.Orca({"enabled": False})  # 읽는 스레드는 띄우지 않는다
    inst.sent_cmds = []
    return inst


def fake_session(o, state):
    """_read 가 늘 세션 하나(abc, 상태 state["s"])를 돌려주고, _run 은 보낸 것을 적기만 한다."""
    def read():
        o.handles = {"abc": "term_abc"}
        return {"ok": True, "list": [{"id": "abc", "t": "세션", "p": "proj", "s": state["s"]}]}

    o._read = read
    o._run = lambda *a, **k: o.sent_cmds.append(a) or {}


@pytest.mark.parametrize("message, expected", [
    ("48장 수집을 완료했습니다.\n\n- 변경: a.py", "48장 수집을 완료했습니다."),
    ("\n## **결과**: `a.py` 수정\n", "결과: a.py 수정"),
    ("- 첫 항목", "첫 항목"),
    ("가" * 50, "가" * 37 + "..."),
    ("", ""),
    (None, ""),
])
def test_summary(message, expected):
    assert orca._summary(message) == expected


@pytest.mark.parametrize("state, program, shown", [
    ("waiting", {"state": "blocked", "kind": "permission"}, "permission"),  # 실제 권한 질문 (2026-10-31 확인)
    ("waiting", {"state": "blocked", "kind": "other"}, "waiting"),
    ("waiting", None, "waiting"),
    ("working", {"state": "blocked", "kind": "permission"}, "working"),  # 답한 뒤 남은 값
])
def test_read_finds_permission_in_program_status(o, monkeypatch, state, program, shown):
    term = {"handle": "term_abc", "tabId": "t", "leafId": "l", "connected": True, "title": "세션"}
    ps = {"worktrees": [{"agents": [{"paneKey": "t:l", "mainAgent": {"state": state}, "programStatus": program}]}]}
    monkeypatch.setattr(o, "_run", lambda *args: ps if args[0] == "worktree" else {"terminals": [term]})
    assert o._read()["list"][0]["s"] == shown


@pytest.mark.parametrize("state, program, question", [
    ("waiting", {"state": "blocked", "kind": "question"}, True),  # 실제 질문 (2026-11-01 확인)
    ("waiting", {"state": "blocked", "kind": "permission"}, False),
    ("waiting", None, False),
    ("working", {"state": "blocked", "kind": "question"}, False),  # 답한 뒤 남은 값
])
def test_read_marks_question_without_changing_state(o, monkeypatch, state, program, question):
    term = {"handle": "term_abc", "tabId": "t", "leafId": "l", "connected": True, "title": "세션"}
    ps = {"worktrees": [{"agents": [{"paneKey": "t:l", "mainAgent": {"state": state}, "programStatus": program}]}]}
    monkeypatch.setattr(o, "_run", lambda *args: ps if args[0] == "worktree" else {"terminals": [term]})
    row = o._read()["list"][0]
    assert row.get("q") is (True if question else None)  # 펌웨어가 bool 만 받는다
    assert row["s"] == ("permission" if program and program["kind"] == "permission" and state == "waiting" else state)


@pytest.mark.parametrize("state, has_summary", [("done", True), ("waiting", True), ("working", False), ("permission", False)])
def test_read_sends_summary_only_when_finished(o, state, has_summary):
    terminals = [{"handle": "term_a1", "tabId": "t", "leafId": "l", "connected": True, "title": "세션", "worktreePath": "/p"}]
    ps = {"worktrees": [{"agents": [{"paneKey": "t:l", "mainAgent": {"state": state}, "lastAssistantMessage": "끝났습니다"}]}]}
    o._run = lambda *a, **k: ps if a[:2] == ("worktree", "ps") else {"terminals": terminals}
    row = o._read()["list"][0]
    assert row.get("m") == ("끝났습니다" if has_summary else None)


@pytest.mark.parametrize("reply, state, expected", [
    ("allow", "permission", [("terminal", "send", "--terminal", "term_abc", "--text", "1")]),
    ("deny", "permission", [("terminal", "send", "--terminal", "term_abc", "--text", "\x1b")]),
    ("continue", "waiting", [("terminal", "send", "--terminal", "term_abc", "--text", "계속"),
                             ("terminal", "send", "--terminal", "term_abc", "--enter")]),
    ("continue", "done", [("terminal", "send", "--terminal", "term_abc", "--text", "계속"),
                          ("terminal", "send", "--terminal", "term_abc", "--enter")]),
])
def test_reply_whitelist(o, reply, state, expected):
    fake_session(o, {"s": state})
    o.reply("abc", reply)
    assert o.sent_cmds == expected
    assert "보냈습니다" in o.pending_toast


@pytest.mark.parametrize("reply, state", [
    ("allow", "working"), ("deny", "done"), ("continue", "permission"), ("allow", "shell"),
])
def test_reply_rechecks_state(o, reply, state):
    fake_session(o, {"s": state})
    o.state = {"ok": True, "list": [{"id": "abc", "t": "세션", "p": "proj", "s": "permission"}]}  # 늦은 목록
    o.reply("abc", reply)
    assert o.sent_cmds == []
    assert "상태가 바뀌어" in o.pending_toast


@pytest.mark.parametrize("name", ["rm -rf", "yes", "", "ALLOW", "1"])
def test_reply_unknown_rejected(o, name):
    fake_session(o, {"s": "permission"})
    o.reply("abc", name)
    assert o.sent_cmds == []
    assert "모르는 답" in o.pending_toast


def test_reply_unknown_session(o):
    fake_session(o, {"s": "permission"})
    o.reply("zzz", "allow")
    assert o.sent_cmds == []
    assert "찾지 못했습니다" in o.pending_toast


def test_send_key_keyword_and_unknown(o):
    fake_session(o, {"s": "waiting"})
    o.handles = {"abc": "term_abc"}
    o.send_key("abc", "push")
    assert o.sent_cmds == [("terminal", "send", "--terminal", "term_abc", "--text", typer.KEYWORDS["push"]),
                           ("terminal", "send", "--terminal", "term_abc", "--enter")]
    o.sent_cmds.clear()
    o.send_key("abc", "rm -rf /")
    assert o.sent_cmds == [] and "모르는 키워드" in o.pending_toast
    o.send_key("abc", "tab_enter")
    assert o.sent_cmds == [("terminal", "send", "--terminal", "term_abc", "--text", "\t"),
                           ("terminal", "send", "--terminal", "term_abc", "--enter")]
    o.sent_cmds.clear()
    o.send_key("abc", "erase")  # 입력칸을 여러 줄까지 비우기: 나눠 보내고 Enter 는 치지 않는다
    sent = [c[5] for c in o.sent_cmds]
    assert all(c[:5] == ("terminal", "send", "--terminal", "term_abc", "--text") for c in o.sent_cmds)
    assert sent == orca.erase_keys() and len(sent) > 1
    assert sent[0].count("\x1b[3~") == orca.ERASE_CHUNK and sent[-2].count("\x7f") == orca.ERASE_CHUNK
    assert sum(k.count("\x7f") for k in sent) == orca.ERASE_ABOVE
    assert "\r" not in "".join(sent)
    o.sent_cmds.clear()
    o.send_key("abc", "orchestration")  # 띄어쓰기로 끝나는 키워드: 글만 보내고 Enter 는 치지 않는다
    assert o.sent_cmds == [("terminal", "send", "--terminal", "term_abc", "--text", "/orchestration ")]
    assert o.pending_toast == "보냈습니다: /orchestration"
    o.sent_cmds.clear()
    o.send_key("abc", "skill:minipc")  # 팝업 스킬 버튼의 스킬: 글만 보내고 Enter 는 치지 않는다
    assert o.sent_cmds == [("terminal", "send", "--terminal", "term_abc", "--text", "/minipc ")]
    assert o.pending_toast == "보냈습니다: /minipc"
    o.sent_cmds.clear()
    o.send_key("abc", "skill:proto-design")  # 팝업 proto 버튼
    assert o.sent_cmds == [("terminal", "send", "--terminal", "term_abc", "--text", "/proto-design ")]
    o.sent_cmds.clear()
    o.send_key("abc", "resume")  # 팝업 /resume 버튼: 글 + Enter
    assert o.sent_cmds == [("terminal", "send", "--terminal", "term_abc", "--text", "/resume"),
                           ("terminal", "send", "--terminal", "term_abc", "--enter")]
    o.sent_cmds.clear()
    o.send_key("abc", "skill:rm -rf")  # SKILLS 에 없는 스킬은 입력하지 않는다
    assert o.sent_cmds == [] and "모르는 키워드" in o.pending_toast
    o.send_key("abc", "clear")  # /clear 키워드는 지우기와 다르다: /clear 를 치고 Enter
    assert o.sent_cmds == [("terminal", "send", "--terminal", "term_abc", "--text", "/clear"),
                           ("terminal", "send", "--terminal", "term_abc", "--enter")]


def test_session_order_follows_orca_screen(o, monkeypatch):
    # 상태(작업 중·권한 요청 등)와 상관없이 ORCA 화면 순서대로: 사이드바의 프로젝트 순서, 그 안에서 탭 순서
    def term(n, repo, tab_id, agent=True):
        return {"handle": f"term_{n}", "tabId": tab_id, "leafId": "l", "worktreeId": f"{repo}::/w/{repo}",
                "worktreePath": f"/w/{repo}", "title": f"✳ 세션{n}", "connected": True,
                "agentIdentity": "claude" if agent else None}

    terminals = [
        term("aaaa1", "alpha", "ta1"),
        term("bbbb1", "beta", "tb1"),
        term("bbbb2", "beta", "tb2"),
        term("cccc1", "gamma", "tc1", agent=False),
        term("zzzz1", "zeta", "tz1"),  # ORCA 화면 상태에 없는 것은 뒤에
        {**term("eeee1", "eps", "te1"), "connected": False},  # 끊긴 것은 뺀다
    ]
    states = {"aaaa1": "working", "bbbb1": "working", "bbbb2": "permission"}
    ps = {"worktrees": [{"agents": [{"paneKey": f"{t['tabId']}:l", "mainAgent": {"state": states[t['handle'][5:]]}}
                                    for t in terminals if t["handle"][5:] in states]}]}

    def run(*args, **kw):
        return ps if args[:2] == ("worktree", "ps") else {"terminals": terminals}

    o._run = run
    # 사이드바: gamma, beta, alpha 순. beta 안의 탭은 tb2, tb1 순
    monkeypatch.setattr(orca, "_screen_order", lambda: ({"gamma": 0, "beta": 1, "alpha": 2}, {"tb2": 0, "tb1": 1}))
    state = o._read()
    assert [r["id"] for r in state["list"]] == ["cccc1", "bbbb2", "bbbb1", "aaaa1", "zzzz1"]
    assert state["list"][1]["s"] == "permission"
    assert state["list"][1]["t"] == "세션bbbb2"  # 앞의 ✳ 표시를 뗀다
    assert o.handles["bbbb2"] == "term_bbbb2"

    # 화면 상태를 못 읽으면 orca terminal list 순서 그대로
    monkeypatch.setattr(orca, "_screen_order", lambda: ({}, {}))
    assert [r["id"] for r in o._read()["list"]] == ["aaaa1", "bbbb1", "bbbb2", "cccc1", "zzzz1"]


def test_orchestration_workers_hidden(o, monkeypatch):
    # /orchestration 이 띄운 워커(parentPaneKey 가 있는 것)는 목록에서 뺀다
    terminals = [{"handle": f"term_{n}", "tabId": n, "leafId": "l", "worktreePath": "/w/a",
                  "title": n, "connected": True, "agentIdentity": "claude"} for n in ("main1", "work1")]
    ps = {"worktrees": [{"agents": [{"paneKey": "main1:l", "parentPaneKey": None, "state": "working"},
                                    {"paneKey": "work1:l", "parentPaneKey": "main1:l", "state": "working"}]}]}
    o._run = lambda *a, **k: ps if a[:2] == ("worktree", "ps") else {"terminals": terminals}
    monkeypatch.setattr(orca, "_screen_order", lambda: ({}, {}))
    assert [r["id"] for r in o._read()["list"]] == ["main1"]
    assert "work1" not in o.handles


def test_finished_worker_hidden(o):
    # 일을 끝낸 워커는 ORCA 가 parentPaneKey 를 지운다. 첫 글(WORKER_PROMPT)로 알아본다
    terminals = [{"handle": f"term_{n}", "tabId": n, "leafId": "l", "worktreePath": "/w/a",
                  "title": n, "connected": True, "agentIdentity": "claude"} for n in ("main1", "done1")]
    ps = {"worktrees": [{"agents": [
        {"paneKey": "main1:l", "parentPaneKey": None, "state": "working", "prompt": "/orchestration 진행해"},
        {"paneKey": "done1:l", "parentPaneKey": None, "state": "done",
         "prompt": orca.WORKER_PROMPT + " Your task ID is: task_831c3998cb04"}]}]}
    o._run = lambda *a, **k: ps if a[:2] == ("worktree", "ps") else {"terminals": terminals}
    assert [r["id"] for r in o._read()["list"]] == ["main1"]


def test_hide_session(o):
    terminals = [{"handle": f"term_{n}", "tabId": n, "leafId": "l", "worktreePath": "/w/a",
                  "title": n, "connected": True, "agentIdentity": "claude"} for n in ("keep1", "hide1")]
    o._run = lambda *a, **k: {"worktrees": []} if a[:2] == ("worktree", "ps") else {"terminals": terminals}
    o._read()
    o.on_event({"orca": "hide", "id": "hide1"})
    assert [r["id"] for r in o._read()["list"]] == ["keep1"]
    # 도우미를 다시 켜도 숨긴 채로
    again = orca.Orca({"enabled": False})
    again._run = o._run
    assert [r["id"] for r in again._read()["list"]] == ["keep1"]
    # 터미널을 닫으면 숨긴 목록에서도 지운다
    terminals.pop()
    again._read()
    assert again.hidden == set()
    assert orca.json.loads(orca.HIDDEN_FILE.read_text()) == []


def test_hide_unknown_session(o):
    o.on_event({"orca": "hide", "id": "nope"})
    assert o.hidden == set()
    assert "찾지 못했습니다" in o.pending_toast


def test_read_when_cli_missing(o):
    o._run = lambda *a, **k: None
    assert o._read() == {"ok": False, "list": []}


def test_fix_slash():
    cmds = ["commit", "clear", "skill-creator"]
    aliases = orca.SLASH_ALIASES
    assert orca.fix_slash("슬래시 커밋", cmds, aliases) == "/commit"
    assert orca.fix_slash("/ clear.", cmds, aliases) == "/clear"
    assert orca.fix_slash("그냥 문장", cmds, aliases) == "그냥 문장"


@pytest.fixture
def no_orca(monkeypatch):
    """PATH·설치 자리·실행 중인 ORCA 어디에도 orca 가 없는 PC."""
    monkeypatch.delenv("ORCA_CLI_BIN_DIR", raising=False)
    monkeypatch.setattr(orca.shutil, "which", lambda name: None)
    monkeypatch.setattr(orca, "EXTRA_PATHS", [])
    monkeypatch.setattr(orca.sys, "platform", "linux")


def test_find_orca_prefers_orca_bin_dir(tmp_path, monkeypatch, no_orca):
    (tmp_path / "orca").write_text("")
    monkeypatch.setenv("ORCA_CLI_BIN_DIR", str(tmp_path))
    monkeypatch.setattr(orca.shutil, "which", lambda name: "/elsewhere/orca")
    assert orca.find_orca() == str(tmp_path / "orca")


def test_find_orca_uses_shim_only_as_last_resort(tmp_path, monkeypatch, no_orca):
    shim = tmp_path / "shim" / "orca.cmd"  # install.py 가 까는 것. 옆에 orca.exe 가 없다
    shim.parent.mkdir()
    shim.write_text("")
    real = tmp_path / "Orca" / "orca.exe"
    real.parent.mkdir()
    real.write_text("")
    monkeypatch.setattr(orca.shutil, "which", lambda name: str(shim))
    monkeypatch.setattr(orca, "EXTRA_PATHS", [str(real)])
    assert orca.find_orca() == str(real)
    real.unlink()
    assert orca.find_orca() == str(shim)


def test_find_orca_missing(no_orca):
    assert orca.find_orca() is None


@pytest.fixture
def two_tabs(o, monkeypatch):
    # 받아쓰기를 고른 세션(abc, 탭 t1)과 다른 에이전트의 세션(xyz, 탭 t2)
    o.handles = {"abc": "term_abc", "xyz": "term_xyz"}
    o.tabs = {"term_abc": "t1", "term_xyz": "t2"}
    o.state = {"ok": True, "list": [{"id": "abc", "t": "내 세션"}, {"id": "xyz", "t": "남의 세션"}]}
    o._run = lambda *a, **k: o.sent_cmds.append(a) or {}
    copied = []
    monkeypatch.setattr(orca, "_copy", lambda text: copied.append(text) or True)
    return copied


def test_send_text_when_session_showing(o, two_tabs, monkeypatch):
    monkeypatch.setattr(orca, "active_tab", lambda: "t1")
    assert o.send_text("term_abc", "안녕") is None
    assert o.sent_cmds == [("terminal", "send", "--terminal", "term_abc", "--text", "안녕")]
    assert two_tabs == []


def test_send_text_refused_after_other_session_took_screen(o, two_tabs, monkeypatch):
    # 받아 적는 동안 다른 세션이 자기 세션을 앞으로 띄웠다: 넣지 않고 글은 클립보드에 남긴다
    monkeypatch.setattr(orca, "active_tab", lambda: "t2")
    error = o.send_text("term_abc", "안녕")
    assert "남의 세션" in error and "클립보드" in error
    assert o.sent_cmds == []
    assert two_tabs == ["안녕"]


def test_send_text_waits_for_late_saved_tab(o, two_tabs, monkeypatch):
    # 막 바꾼 탭은 ORCA 가 1~1.5초 뒤에 저장한다: 한 번 더 읽어 보고 맞으면 넣는다
    seen = iter(["t2", "t1"])
    monkeypatch.setattr(orca, "active_tab", lambda: next(seen))
    assert o.send_text("term_abc", "안녕") is None
    assert o.sent_cmds


def test_send_text_when_screen_state_unreadable(o, two_tabs, monkeypatch):
    # 예전 ORCA 등으로 화면 상태를 못 읽으면 막지 않는다 (handle 로 그 세션에만 보낸다)
    monkeypatch.setattr(orca, "active_tab", lambda: None)
    assert o.send_text("term_abc", "안녕") is None


def test_send_key_esc_without_enter(o):
    # 팝업의 Esc 버튼: Esc 한 번만 보내고 Enter 는 치지 않는다
    o.handles = {"abc": "term_abc"}
    o.sent_cmds = []
    o._run = lambda *args, **kw: o.sent_cmds.append(args) or {}
    o.send_key("abc", "esc")
    assert o.sent_cmds == [("terminal", "send", "--terminal", "term_abc", "--text", "\x1b")]
    assert o.pending_toast == "보냈습니다: Esc"


def test_pending_follows_pc_selection_without_full_poll(o, monkeypatch):
    original = {"ok": True, "a": "a", "list": [{"id": "a"}, {"id": "b"}]}
    o.state = original
    o.sent = original
    o.handles = {"a": "term_a", "b": "term_b"}
    o.tabs = {"term_a": "tab-a", "term_b": "tab-b"}
    monkeypatch.setattr(orca, "active_tab", lambda: "tab-b")
    assert o.pending()["a"] == "b"
    assert original["a"] == "a"
    assert o.pending() is None
    monkeypatch.setattr(orca, "active_tab", lambda: "non-agent-tab")
    assert o.pending()["a"] == ""


def test_pending_keeps_selection_when_pc_state_unavailable(o, monkeypatch):
    o.state = {"ok": True, "a": "a", "list": [{"id": "a"}]}
    monkeypatch.setattr(orca, "active_tab", lambda: None)
    assert o.pending()["a"] == "a"


@pytest.mark.parametrize("mirror", [True, False])
def test_send_from_mirror_shows_session(o, monkeypatch, mirror):
    """미러링 창에서 누르면 글을 보낸 뒤 그 세션 탭으로 바꾸고 ORCA 를 띄운다. 기기를 직접 누르면 그대로 둔다."""
    fake_session(o, {"s": "waiting"})
    o.handles = {"abc": "term_abc"}
    opened = []
    monkeypatch.setattr(typer, "mirror_in_front", lambda: mirror)
    monkeypatch.setattr(orca.sys, "platform", "darwin")
    monkeypatch.setattr(orca.subprocess, "run", lambda args, **k: opened.append(args))
    o.send_key("abc", "push")
    switch = ("terminal", "switch", "--terminal", "term_abc")
    assert o.sent_cmds[:2] == [("terminal", "send", "--terminal", "term_abc", "--text", typer.KEYWORDS["push"]),
                               ("terminal", "send", "--terminal", "term_abc", "--enter")]
    assert (o.sent_cmds[2:] == [switch]) is mirror
    assert (opened == [["open", "-b", orca.BUNDLE_ID]]) is mirror
    o.sent_cmds.clear()
    o.reply("abc", "continue")
    assert (switch in o.sent_cmds) is mirror


def test_send_failure_does_not_show(o, monkeypatch):
    o.handles = {"abc": "term_abc"}
    o._run = lambda *a, **k: o.sent_cmds.append(a) and None
    monkeypatch.setattr(typer, "mirror_in_front", lambda: True)
    o.send_key("abc", "push")
    assert not any(c[:2] == ("terminal", "switch") for c in o.sent_cmds)


def test_cursor_dictation_keeps_focus(o, monkeypatch):
    """커서 자리로 갈 받아쓰기가 남아 있으면 미러링 창에서 눌러도 ORCA 를 띄우지 않는다 (글이 ORCA 로 가지 않게)."""
    fake_session(o, {"s": "waiting"})
    o.handles = {"abc": "term_abc"}
    monkeypatch.setattr(typer, "mirror_in_front", lambda: True)
    o.keep_focus = lambda: True
    o.send_key("abc", "push")
    assert len(o.sent_cmds) == 2 and not any(c[:2] == ("terminal", "switch") for c in o.sent_cmds)


def test_idle_sessions_hidden_after_a_day(o, monkeypatch):
    # 터미널 출력이 하루 넘게 없으면 뺀다. 출력 시각이 없으면 작업 폴더의 활동 시각, 둘 다 없으면 남긴다 (S31 과 같다)
    now = 2_000_000_000
    old, new = (now - orca.IDLE_HIDE_S - 60) * 1000, (now - 60) * 1000
    monkeypatch.setattr(orca.time, "time", lambda: now)
    monkeypatch.setattr(orca, "active_tab", lambda: "shown")

    def term(n, out=None, wt="w1"):
        return {"handle": f"term_{n}", "tabId": n, "leafId": "l", "worktreeId": wt, "worktreePath": "/w/a",
                "title": n, "connected": True, "agentIdentity": "claude", "lastOutputAt": out}

    terminals = [term("fresh1", new), term("stale1", old), term("shown", old), term("perm1", old),
                 term("work1", old), term("wtold1", wt="w_old"), term("wtnew1", wt="w1"), term("unknown1", wt="w_none")]
    states = {"fresh1": "done", "stale1": "done", "shown": "idle", "perm1": "permission", "work1": "working",
              "wtold1": "done", "wtnew1": "done", "unknown1": "done"}
    ps = {"worktrees": [
        {"worktreeId": "w1", "lastActivityAt": new,
         "agents": [{"paneKey": f"{n}:l", "mainAgent": {"state": st}} for n, st in states.items()]},
        {"worktreeId": "w_old", "lastActivityAt": old, "agents": []},
        {"worktreeId": "w_none", "agents": []}]}
    o._run = lambda *a, **k: ps if a[:2] == ("worktree", "ps") else {"terminals": terminals}
    state = o._read()
    assert [r["id"] for r in state["list"]] == ["fresh1", "shown", "perm1", "work1", "wtnew1", "unknown1"]
    assert state["a"] == "shown"


def test_watch_tab_wakes_send_loop_only_on_change(monkeypatch):
    """ORCA 에서 탭을 바꾸면 전송 루프를 깨운다 (0.5초 기다리지 않게)"""
    inst = orca.Orca({"enabled": False})
    tabs = iter(["t1", "t1", "t2"])
    monkeypatch.setattr(orca, "active_tab", lambda: next(tabs))
    woke = []

    def sleep(_):
        woke.append(inst.tab_moved.is_set())
        inst.tab_moved.clear()
        if len(woke) == 3:
            raise StopIteration

    monkeypatch.setattr(orca.time, "sleep", sleep)
    with pytest.raises(StopIteration):
        inst._watch_tab()
    assert woke == [False, False, True]


def test_read_keeps_sessions_orphaned_by_orca_restart(o, monkeypatch):
    """ORCA 를 다시 켠 뒤 살아 있는 터미널이 모두 orphaned 로 와서 목록이 비었다 (2026-12-01). 원래 탭으로 넣는다."""
    terms = [
        {"handle": "term_live1", "tabId": "pty:x", "leafId": "pty:x", "orphaned": True,
         "recordedPaneKey": "t:l", "connected": True, "title": "세션"},
        {"handle": "term_gone1", "tabId": "pty:y", "leafId": "pty:y", "orphaned": True, "connected": True, "title": "옛것"},
    ]
    ps = {"worktrees": [{"agents": [{"paneKey": "t:l", "mainAgent": {"state": "working"}}]}]}
    monkeypatch.setattr(o, "_run", lambda *args: ps if args[0] == "worktree" else {"terminals": terms})
    rows = o._read()["list"]
    assert [r["id"] for r in rows] == ["live1"]
    assert rows[0]["s"] == "working"
    assert o.tabs["term_live1"] == "t"


def test_active_tab_reads_chat_tab_group(monkeypatch):
    """채팅 탭을 보고 있으면 activeTabId 는 비고 탭 묶음에 있다 (2026-12-06 실제 저장 값)."""
    session = {"activeTabId": None, "activeWorktreeId": "w1", "activeGroupIdByWorktree": {"w1": "g1"},
               "tabGroups": {"w1": [{"id": "g0", "activeTabId": "x"}, {"id": "g1", "activeTabId": "chat-tab"}]}}
    monkeypatch.setattr(orca, "_workspace_sessions", lambda: [session])
    assert orca.active_tab() == "chat-tab"
    session["activeTabId"] = "term-tab"
    assert orca.active_tab() == "term-tab"


BOTS = {"bots": [{"id": "13ee4d72-b083-40e5-a956-428dd439e260", "name": "IOT", "paused": False},
                 {"id": "99999999-0000", "name": "쉬는봇", "paused": True}]}


def bot_run(terminals, calls, need=0, home_state="done", other_state="done"):
    """terminal list + 봇 CLI 답. 봇 IOT 의 홈 채팅 h1, 다른 채팅 c2."""
    def run(*a, **k):
        calls.append(a)
        if a[:2] == ("bot", "list"):
            return BOTS
        if a[:2] == ("agent", "list"):
            return {"agents": [{"orcaSessionId": "h1", "state": home_state}, {"orcaSessionId": "c2", "state": other_state},
                               {"orcaSessionId": "x9", "state": "working"}]}  # 남의 채팅
        if a[:2] == ("bot", "chats"):
            return {"chats": [{"id": "h1", "home": True}, {"id": "c2", "home": False}]}
        if a[:3] == ("bot", "item", "list"):
            return {"items": [{"number": n + 1, "title": f"항목{n + 1}",
                               "question": {"question": "어느 쪽?", "options": [{"label": "A"}, {"label": "B"}]}}
                              for n in range(need)]}
        return {"worktrees": []} if a[0] == "worktree" else {"terminals": terminals}
    return run


MAIN_TERM = [{"handle": "term_main1", "tabId": "t1", "leafId": "l", "worktreePath": "/w/a",
              "title": "main", "connected": True, "agentIdentity": None}]


def test_bots_listed_first_with_home_state(o):
    # 봇은 세션보다 앞에, 쉬는 봇은 뺀다. 상태는 홈 채팅. 봇 상태는 BOT_POLL_SECONDS 동안 다시 읽지 않는다
    calls = []
    o._run = bot_run(MAIN_TERM, calls)
    rows = o._read()["list"]
    assert [r["id"] for r in rows] == ["bot_13ee4d72", "main1"]
    assert rows[0] == {"id": "bot_13ee4d72", "t": "IOT", "p": "bot", "s": "done", "n": 0, "d": []}
    assert o.handles["bot_13ee4d72"] == "bot:IOT"
    assert ("bot", "item", "list", "--bot", "IOT", "--status", "needs-you") in calls
    o._read()
    assert sum(1 for c in calls if c[:2] == ("bot", "list")) == 1
    # 봇 목록을 한 번 못 읽어도 이미 보이던 봇은 남긴다 (CLI 가 멈추면 S3 가 빈 세션 화면이 되던 것)
    o._run = lambda *a, **k: None if a[:2] == ("bot", "list") else bot_run(MAIN_TERM, [])(*a, **k)
    o.bots_at = 0
    assert [r["id"] for r in o._read()["list"]][0] == "bot_13ee4d72"
    # 숨긴 봇은 빠지고, 봇이 살아 있는 동안 숨긴 목록에 남는다
    o.hide("bot_13ee4d72")
    assert [r["id"] for r in o._read()["list"]] == ["main1"]
    assert "bot:IOT" in o.hidden


@pytest.mark.parametrize("need, home, other, title, state", [
    (0, "waiting", "done", "IOT", "waiting"),
    (0, "done", "working", "IOT", "working"),  # 다른 채팅이 일하면 일하는 중
    (2, "working", "done", "IOT · 결정 2", "permission"),  # 결정 기다림이 먼저
])
def test_bot_state_and_needs_you(o, need, home, other, title, state):
    o._run = bot_run(MAIN_TERM, [], need, home, other)
    row = o._read()["list"][0]
    assert (row["t"], row["s"]) == (title, state)


def test_bot_item_read_failure_keeps_need(o):
    # 결정 목록을 한 번 못 읽어도 결정 수를 0 으로 떨어뜨리지 않는다 (기기가 다시 늘 때 새 결정으로 알고 진동했다)
    base = bot_run(MAIN_TERM, [], need=1)
    o._run = base
    assert o._read()["list"][0]["n"] == 1
    o._run = lambda *a, **k: None if a[:3] == ("bot", "item", "list") else base(*a, **k)
    o.bots_at = 0
    assert o._read()["list"][0]["n"] == 1


def test_quick_reply_not_sent_to_bot(o):
    o.handles = {"bot_13ee4d72": "bot:IOT"}
    o._run = lambda *a, **k: o.sent_cmds.append(a) or {}
    for name in ("allow", "deny", "continue"):
        o.reply("bot_13ee4d72", name)
        assert o.sent_cmds == [] and "빠른 답" in o.pending_toast


def test_bot_list_failure_keeps_terminals(o):
    terminals = [{"handle": "term_main1", "tabId": "t1", "leafId": "l", "worktreePath": "/w/a",
                  "title": "main", "connected": True}]
    o._run = lambda *a, **k: None if a[0] == "bot" else {"worktrees": []} if a[0] == "worktree" else {"terminals": terminals}
    state = o._read()
    assert state["ok"] and [r["id"] for r in state["list"]] == ["main1"]


def test_dictation_to_bot_uses_orchestration_send(o):
    o.handles = {"bot_13ee4d72": "bot:IOT"}
    o._run = lambda *a, **k: o.sent_cmds.append(a) or {}
    assert o.send_text("bot:IOT", "오늘 할 일 정리해 줘 ") is None
    assert o.sent_cmds == [("orchestration", "send", "--from", orca.BOT_SENDER, "--to", "bot:IOT", "--type", "handoff",
                            "--subject", "오늘 할 일 정리해 줘", "--body", "오늘 할 일 정리해 줘")]
    o._run = lambda *a, **k: None
    assert o.send_text("bot:IOT", "안녕") == "ORCA 봇에 보내지 못했습니다"


def test_bot_activate_does_not_switch_terminal(o, monkeypatch):
    o.handles = {"bot_13ee4d72": "bot:IOT"}
    o._run = lambda *a, **k: o.sent_cmds.append(a) or {}
    monkeypatch.setattr(orca.subprocess, "run", lambda *a, **k: None)
    assert o.activate("bot_13ee4d72") == "bot:IOT"
    assert o.sent_cmds == []


def test_keys_not_sent_to_bot(o):
    o.handles = {"bot_13ee4d72": "bot:IOT"}
    o._run = lambda *a, **k: o.sent_cmds.append(a) or {}
    o.send_key("bot_13ee4d72", "enter")
    assert o.sent_cmds == [] and "봇에는 키를" in o.pending_toast


def test_chat_messages_roles_and_trims():
    entries = [
        {"kind": "message", "role": "user", "text": "오늘 할 일 정리해 줘"},
        {"kind": "tool", "name": "Bash"},
        {"kind": "message", "role": "assistant", "text": "NO_REPLY"},  # 답 없음은 뺀다
        {"kind": "message", "role": "assistant", "text": "**두 가지**입니다 `a`"},
        {"kind": "message", "role": "user", "text": "──── From: ORCA:ITEMS (orca:items) (status) ────\nSubject: 항목 2 바뀜\n본문"},
        {"kind": "message", "role": "user",
         "text": f"──── From: {orca.BOT_SENDER} ({orca.BOT_SENDER}) (handoff) ────\nSubject: 커밋\n커밋해 줘\n[Reply: orca ...]"},
    ]
    assert orca.chat_messages(entries) == [["me", "오늘 할 일 정리해 줘"], ["bot", "두 가지입니다 a"],
                                           ["note", "ORCA:ITEMS: 항목 2 바뀜"], ["me", "커밋해 줘"]]
    long = orca.chat_messages([{"kind": "message", "role": "assistant", "text": "가" * 2000}])
    assert long[0][1].endswith("…") and len(long[0][1].encode()) <= orca.CHAT_MSG_BYTES
    many = orca.chat_messages([{"kind": "message", "role": "user", "text": "나" * 190}] * 30)
    assert len(many) <= orca.CHAT_MAX_MSGS and sum(len(t.encode()) for _, t in many) <= orca.CHAT_MAX_BYTES


@pytest.mark.parametrize("question, expected", [
    ({"question": "어느 쪽?", "options": [{"label": "A", "detail": "x"}, "B"]}, ("어느 쪽?", ["A", "B"])),
    ({"questions": [{"ask": "합칠까?", "choices": [{"text": "예"}, {"text": "아니오"}]}]}, ("합칠까?", ["예", "아니오"])),
    ("그냥 질문", ("그냥 질문", [])),
    (None, ("제목", [])),  # 질문이 없으면 제목
])
def test_item_question_shapes(question, expected):
    assert orca.item_question({"title": "제목", "question": question}) == expected


def picked_bot(o, monkeypatch, need=0):
    calls = []
    run = bot_run(MAIN_TERM, calls, need)

    def run_with_read(*a, **k):
        if a[:2] == ("agent", "read"):
            calls.append(a)
            return {"entries": [{"kind": "message", "role": "assistant", "text": "네"}]}
        return run(*a, **k)  # 여기서 calls 에 적는다

    o._run = run_with_read
    monkeypatch.setattr(orca.subprocess, "run", lambda *a, **k: pytest.fail("봇을 고를 때 ORCA 를 앞으로 띄우지 않는다"))
    return calls


def test_chat_sent_only_for_picked_bot(o, monkeypatch):
    calls = picked_bot(o, monkeypatch)
    assert "chat" not in o._read()  # 고르기 전에는 보내지 않는다
    assert o.activate("bot_13ee4d72") == "bot:IOT"
    assert o._read()["chat"] == {"id": "bot_13ee4d72", "m": [["bot", "네"]], "items": []}
    assert ("agent", "read", "h1", "--limit", "100") in calls
    o.handles["main1"] = "term_main1"
    monkeypatch.setattr(orca.subprocess, "run", lambda *a, **k: None)
    o.activate("main1")  # 세션을 고르면 대화를 그만 보낸다
    assert "chat" not in o._read()


def test_home_card_answer_without_open_chat(o, monkeypatch):
    # 홈 결정 카드(vibe.top)는 봇 대화를 열지 않고 답한다: 그 봇의 지금 항목에서 찾는다
    calls = picked_bot(o, monkeypatch, need=1)
    o.state = o._read()
    assert "chat" not in o.state
    o.answer_item("bot_13ee4d72", 2, 0)  # 없는 항목은 그대로 거절
    assert not any(c[0] == "orchestration" for c in calls)
    o.answer_item("bot_13ee4d72", 1, 0)
    assert [c for c in calls if c[0] == "orchestration"] and o.pending_toast == "보냈습니다: A"


def test_answer_item_sends_only_current_choice(o, monkeypatch):
    calls = picked_bot(o, monkeypatch, need=1)
    o._read()
    o.activate("bot_13ee4d72")
    o.state = o._read()
    assert o.state["chat"]["items"] == [{"n": 1, "q": "어느 쪽?", "o": ["A", "B"], "t": "항목1", "g": ""}]
    assert o.state["list"][0]["n"] == 1 and o.state["list"][0]["s"] == "permission"
    calls.clear()
    for bad in ((2, 0), (1, 2), (1, "0")):  # 없는 항목, 없는 선택지, 숫자가 아닌 것
        o.answer_item("bot_13ee4d72", *bad)
        assert not any(c[0] == "orchestration" for c in calls) and "바뀌었" in o.pending_toast
    o.answer_item("main1", 1, 0)  # 봇이 아닌 줄
    assert not any(c[0] == "orchestration" for c in calls)
    o.answer_item("bot_13ee4d72", 1, 1)
    sent = [c for c in calls if c[0] == "orchestration"]
    assert len(sent) == 1 and sent[0][:9] == ("orchestration", "send", "--from", orca.BOT_SENDER, "--to", "bot:IOT",
                                               "--item", "1", "--type")
    assert "\"B\"" in sent[0][-1] and o.pending_toast == "보냈습니다: B"


def test_answer_result_sent_to_device(o, monkeypatch):
    # 결정 답의 결과를 "r" 로 알린다: 기기는 받을 때까지 "보내는 중", 실패면 같은 항목에서 다시 고르게 한다
    calls = picked_bot(o, monkeypatch, need=1)
    o._read()
    o.activate("bot_13ee4d72")
    o.state = o._read()
    o.answer_item("bot_13ee4d72", 2, 0)  # 없는 항목
    r = o.pending()["r"]
    assert (r["id"], r["n"], r["ok"]) == ("bot_13ee4d72", 2, False) and "바뀌었" in r["e"]
    base = o._run
    o._run = lambda *a, **k: None if a[0] == "orchestration" else base(*a, **k)  # 봇에 못 보냄
    o.answer_item("bot_13ee4d72", 1, 0)
    r2 = o.pending()["r"]
    assert (r2["n"], r2["ok"]) == (1, False) and r2["k"] > r["k"]
    o._run = base
    o.answer_item("bot_13ee4d72", 1, 1)
    r3 = o.pending()["r"]
    assert (r3["n"], r3["ok"], r3["e"]) == (1, True, "") and r3["k"] > r2["k"]
    assert o.pending() is None  # 같은 결과는 다시 보내지 않는다


def test_dictated_decision_result(o, monkeypatch):
    # 결정 받아쓰기: 보내면 ok, 받아 적지 못하면 실패 결과로 기기의 "보내는 중"을 푼다
    calls = picked_bot(o, monkeypatch, need=1)
    o._read()
    o.activate("bot_13ee4d72")
    o.state = o._read()
    o.on_event({"bot": "dictate_item", "id": "bot_13ee4d72", "item": 1})
    o.dictation_failed("bot:IOT")
    r = o.pending()["r"]
    assert (r["id"], r["n"], r["ok"]) == ("bot_13ee4d72", 1, False) and o.dictate_item is None
    o.dictation_failed("bot:IOT")  # 기다리는 결정이 없으면 그대로
    assert o.pending() is None
    o.on_event({"bot": "dictate_item", "id": "bot_13ee4d72", "item": 1})
    assert o.send_text("bot:IOT", "할게") is None
    r = o.pending()["r"]
    assert (r["n"], r["ok"]) == (1, True)


def test_cut_decisions_counted(o):
    # 작은 화면이라 자른 선택지(xo), 같은 항목의 다른 질문(xq), 보내지 못한 항목(xi)의 수를 보낸다
    replies = [{"label": f"답{i}"} for i in range(6)]
    item = {"number": 1, "title": "t", "question": {"decisions": [{"question": "첫 질문", "replies": replies},
                                                                  {"question": "둘째", "replies": []}]}}
    bot = {"items": [item] + [{"number": n, "question": "q"} for n in range(2, 6)]}
    rows = o._bot_items(bot)
    assert len(rows) == orca.MAX_ITEMS and rows[0]["xo"] == 2 and rows[0]["xq"] == 1
    assert "xo" not in rows[1] and "xq" not in rows[1]
    assert o._more_items(bot) == {"xi": 2} and o._more_items({"items": [item]}) == {}


def test_recommended_options_sent(o):
    # ORCA 의 추천 선택지(replies[].recommended)는 기기에 번호로 보낸다 (기기·미러 결정 창에 "추천")
    item = {"number": 1, "title": "t", "question": {"decisions": [{"question": "어느 쪽?", "replies": [
        {"label": "A", "recommended": False}, {"label": "B", "recommended": True}, {"label": "C"}]}]}}
    assert orca.question_parts(item) == ("어느 쪽?", ["A", "B", "C"], [1])
    assert orca.item_question(item) == ("어느 쪽?", ["A", "B", "C"])
    rows = o._bot_items({"items": [item]})
    assert rows[0]["o"] == ["A", "B", "C"] and rows[0]["rec"] == [1]
    item["question"]["decisions"][0]["replies"][1]["recommended"] = False
    assert "rec" not in o._bot_items({"items": [item]})[0]  # 추천이 없으면 칸을 보내지 않는다
    # 다섯째 선택지(기기에 안 가는 것)의 추천은 보내지 않는다
    item["question"]["decisions"][0]["replies"] = [{"label": str(i), "recommended": i == 4} for i in range(5)]
    assert "rec" not in o._bot_items({"items": [item]})[0]


def test_long_option_sent_whole(o):
    # 긴 선택지는 기기 버튼이 줄을 넘겨 끝까지 보인다 (90바이트에서 잘려 끝이 안 보였다, 2026-12-02 오너)
    label = "선택지가 아주 길어서 기기 버튼 안에서 두 줄을 넘고 세 줄째까지 이어지는 경우 (끝)"
    item = {"number": 1, "question": {"decisions": [{"question": "q", "replies": [{"label": label}, {"label": "가" * 80}]}]}}
    opts = o._bot_items({"items": [item]})[0]["o"]
    assert opts[0] == label and len(label.encode()) > 90
    assert len(opts[1].encode()) <= orca.OPTION_BYTES and opts[1].endswith("…")


def test_decision_detail_sent_and_cut(o):
    # 결정 본문(question.text)은 "자세히"로 펼쳐 본다. 길면 잘라 Orca 에서 보라고 붙인다
    item = {"number": 1, "question": {"text": "**본문** `코드`", "decisions": [{"question": "q", "replies": [{"label": "A"}]}]}}
    assert o._bot_items({"items": [item]})[0]["x"] == "본문 코드"
    item["question"]["text"] = "가" * 2000
    x = o._bot_items({"items": [item]})[0]["x"]
    assert x.endswith(orca.DETAIL_MORE) and len(x.encode()) <= orca.DETAIL_BYTES
    item["question"]["text"] = "q"  # 질문과 같으면 보내지 않는다
    assert "x" not in o._bot_items({"items": [item]})[0]


def test_worst_case_line_fits_device(o):
    # 말풍선·결정 3개·세션 목록이 모두 꽉 차도 기기 한 줄(16KB, usb.py 와 같은 꼴) 안에 든다
    reps = [{"label": "가" * 200} for _ in range(4)]
    items = [{"number": n, "title": "가" * 100, "question": {"gist": "가" * 100, "text": "나" * 2000,
              "decisions": [{"question": "다" * 200, "replies": reps}]}} for n in range(orca.MAX_ITEMS)]
    m = orca.chat_messages([{"kind": "message", "role": "assistant", "text": "가" * 300}] * 20)
    rows = [{"id": "s" * 40, "t": "가" * 30, "p": "가" * 20, "s": "permission", "n": 9, "d": list(range(8))}] * orca.MAX_SESSIONS
    state = {"orca": {"ok": True, "list": rows, "a": "x" * 40, "chat": {"id": "bot_12345678", "m": m, "items": o._bot_items({"items": items})}}}
    assert len(json.dumps(state, ensure_ascii=False, separators=(",", ":")).encode()) + 1 < 16384


def test_picked_bot_items_refreshed_often(o, monkeypatch):
    # 기기에서 연 봇은 결정 항목을 3초마다 다시 읽는다: ORCA 에서 답한 결정이 10초를 기다리지 않고 빠진다
    need = {"n": 1}
    calls = []
    run = bot_run(MAIN_TERM, calls)
    o._run = lambda *a, **k: (bot_run(MAIN_TERM, calls, need["n"])(*a, **k) if a[:3] == ("bot", "item", "list")
                              else ({"entries": []} if a[:2] == ("agent", "read") else run(*a, **k)))
    o._read()
    o.activate("bot_13ee4d72")
    assert len(o._read()["chat"]["items"]) == 1
    need["n"] = 0  # ORCA 에서 답했다
    o.bot_chat_at -= orca.BOT_CHAT_SECONDS  # 봇 전체 읽기(10초)는 아직이다
    state = o._read()
    assert state["chat"]["items"] == [] and state["list"][0]["n"] == 0


def test_chat_read_failure_keeps_messages_not_items(o, monkeypatch):
    # 대화를 못 읽어도 결정 항목은 지금 것으로 보낸다 (답한 결정이 남아 있지 않게)
    calls = picked_bot(o, monkeypatch, need=1)
    o._read()
    o.activate("bot_13ee4d72")
    o.state = o._read()
    assert len(o.state["chat"]["items"]) == 1
    base = o._run
    o._run = lambda *a, **k: None if a[:2] == ("agent", "read") else base(*a, **k)
    o.bots[0]["items"] = []
    o.bots[0]["need"] = 0
    chat = o._chat(o.handles)
    assert chat["m"] == o.state["chat"]["m"] and chat["items"] == []


def test_answer_event_routed(o, monkeypatch):
    got = []
    o.answer_item = lambda *a: got.append(a)
    monkeypatch.setattr(orca.threading, "Thread", lambda target, args, daemon: type("T", (), {"start": lambda self: target(*args)})())
    o.on_event({"bot": "answer", "id": "bot_1", "item": 2, "opt": 0})
    assert got == [("bot_1", 2, 0)]


def test_item_question_real_orca_shape(o, monkeypatch):
    # ORCA 1.4 의 실제 Needs you 항목 모양 (2026-11-27 IOT 항목 1, 글은 바꿨다). decisions[].replies[].label 이 선택지다
    import json
    from pathlib import Path
    real = json.loads((Path(__file__).parent / "fixtures" / "orca_needs_you.json").read_text(encoding="utf-8"))
    assert orca.item_question(real["items"][0]) == ("파일 3개를 덮어쓰셨나요?", ["했음", "아직"])
    # 기기로 가는 chat.items 와 결정 답 전송 경로 (실제 봇에는 보내지 않는다)
    calls = picked_bot(o, monkeypatch)
    base = o._run
    o._run = lambda *a, **k: real if a[:3] == ("bot", "item", "list") else base(*a, **k)
    o._read()
    o.activate("bot_13ee4d72")
    o.state = o._read()
    item = o.state["chat"]["items"][0]
    assert (item["n"], item["q"], item["o"]) == (1, "파일 3개를 덮어쓰셨나요?", ["했음", "아직"])
    assert item["t"] == "LLM Deck: USB 끊김 원인 찾기" and item["g"].startswith("USB 리셋 반복 수정 완료")
    assert len(item["g"].encode()) <= 190
    o.answer_item("bot_13ee4d72", 1, 1)
    sent = [c for c in calls if c[0] == "orchestration"]
    assert len(sent) == 1 and sent[0][sent[0].index("--item") + 1] == "1" and "\"아직\"" in sent[0][-1]


def test_bots_with_decisions_first(o):
    # 결정을 기다리는 봇이 봇 목록 맨 위로 (그 안에서는 원래 순서)
    o.bots = [{"id": "a" * 8, "name": "A", "need": 0, "state": "working"}, {"id": "b" * 8, "name": "B", "need": 2,
              "items": [{"number": 7}, {"number": 9}]}, {"id": "c" * 8, "name": "C", "need": 0}]
    o.bots_at = orca.time.monotonic()
    rows, handles = [], {}
    o._add_bots(rows, handles)
    assert [r["t"] for r in rows] == ["B · 결정 2", "A", "C"]
    assert rows[0]["d"] == [7, 9]  # 기기가 풀린 결정의 알림만 지우게 대기 결정 번호를 보낸다


def test_requestion_on_same_item_changes_decision_id(o):
    # 봇은 답을 받은 항목에 같은 번호로 새 질문을 건다: 기기 "d" 가 달라져야 옛 알림이 지워지고 새 질문이 울린다
    def d_for(event):
        o.bots = [{"id": "b" * 8, "name": "B", "items": [{"number": 146, "question": {"eventId": event}}]}]
        o.bots_at = orca.time.monotonic()
        rows = []
        o._add_bots(rows, {})
        return rows[0]["d"]
    first = d_for("e2790")
    assert first == d_for("e2790") and 0 < first[0] < 2 ** 31  # 같은 질문은 같은 id, 기기 int 에 들어간다
    assert d_for("e2795") != first


def test_dictated_decision_goes_to_item(o, monkeypatch):
    # 결정 창의 받아쓰기: 받아 적은 글이 선택지 답과 같은 --item 경로로 "결정 n: 글" 이 된다. 한 번만 쓴다
    calls = picked_bot(o, monkeypatch, need=1)
    o._read()
    o.activate("bot_13ee4d72")
    o.state = o._read()
    calls.clear()
    o.on_event({"bot": "dictate_item", "id": "bot_13ee4d72", "item": 1})
    assert o.send_text("bot:IOT", "다음 주에 할게 ") is None
    sent = [c for c in calls if c[0] == "orchestration"]
    assert len(sent) == 1 and sent[0][sent[0].index("--item") + 1] == "1"
    assert sent[0][sent[0].index("--subject") + 1] == "결정 1: 다음 주에 할게" and sent[0][-1].endswith("결정 1: 다음 주에 할게")
    calls.clear()
    o.send_text("bot:IOT", "그냥 말")  # 다음 받아쓰기는 보통 메시지
    assert "--item" not in [c for c in calls if c[0] == "orchestration"][0]
    # 모르는 항목, 지우기(item 0), 시간이 지난 것은 보통 메시지
    for item in (9, 0):
        calls.clear()
        o.on_event({"bot": "dictate_item", "id": "bot_13ee4d72", "item": 1})
        o.on_event({"bot": "dictate_item", "id": "bot_13ee4d72", "item": item})
        o.send_text("bot:IOT", "말")
        assert "--item" not in [c for c in calls if c[0] == "orchestration"][0]
    calls.clear()
    o.on_event({"bot": "dictate_item", "id": "bot_13ee4d72", "item": 1})
    o.dictate_item = (*o.dictate_item[:2], o.dictate_item[2] - orca.DICTATE_ITEM_S - 1)
    o.send_text("bot:IOT", "늦은 말")
    assert "--item" not in [c for c in calls if c[0] == "orchestration"][0]


def test_picked_bot_sends_cached_decisions_at_once(o, monkeypatch):
    # 봇을 고르면 CLI 를 다시 부르지 않고 읽어 둔 결정 항목을 바로 보낸다 (읽기 스레드의 새 대화가 오면 그것으로)
    calls = picked_bot(o, monkeypatch, need=1)
    o.state = o._read()
    o.sent = None
    o.pending()
    calls.clear()
    o.tab_moved.clear()
    o.activate("bot_13ee4d72")
    assert calls == [] and o.tab_moved.is_set()
    chat = o.pending()["chat"]
    assert chat["id"] == "bot_13ee4d72" and chat["m"] == [["bot", "네"]] and chat["items"][0]["q"] == "어느 쪽?"
    o.state = o._read()  # 읽기 스레드가 대화까지 채운다 (미리 읽은 것과 같으면 다시 보내지 않는다)
    assert o.state["chat"]["m"] == [["bot", "네"]] and o.pending() is None
    # 결정도 이전 대화도 없는 봇은 미리 보내지 않는다 (빈 대화를 잠깐 보이지 않게)
    o.quick_chat = None
    o.bots[0]["items"] = []
    o.bots[0]["m"] = []
    o.state = {**o.state, "chat": None}
    o.activate("bot_13ee4d72")
    assert o.quick_chat is None


def test_first_open_uses_prefetched_messages(o, monkeypatch):
    # 10초마다 모든 봇의 홈 대화를 미리 읽어 두어, 처음 누른 봇도 CLI 를 기다리지 않고 대화를 바로 보낸다
    calls = picked_bot(o, monkeypatch)  # 결정 없음
    o.state = o._read()
    assert ("agent", "read", "h1", "--limit", "100") in calls  # 목록을 읽을 때 대화도 읽었다
    o.sent = None
    o.pending()
    calls.clear()
    o.activate("bot_13ee4d72")
    assert calls == []
    assert o.pending()["chat"] == {"id": "bot_13ee4d72", "m": [["bot", "네"]], "items": []}
    # 대화를 못 읽은 번에는 전에 읽은 것을 그대로 둔다
    base = o._run
    o._run = lambda *a, **k: None if a[:2] == ("agent", "read") else base(*a, **k)
    o._read_bots()
    assert o.bots[0]["m"] == [["bot", "네"]]


def needs_you(n, event, question=True):
    return {"number": n, "title": f"항목{n}", "question": {"eventId": event, "decisions": [
        {"question": "어느 쪽?", "replies": [{"label": "A"}, {"label": "B"}]}]} if question else None}


def test_no_fake_decision_after_answer(o, monkeypatch):
    # 2026-11-27 실물: 기기에서 답한 뒤 봇이 처리할 때까지 13초 동안 "결정 1"이 남았다. 답한 질문은 바로 빼고,
    # ORCA 가 같은 질문을 계속 Needs you 로 보여도 세지 않는다. 같은 항목의 새 질문(eventId 가 다름)은 다시 센다
    listed = {"items": [needs_you(2, "e10")]}
    calls = picked_bot(o, monkeypatch)
    base = o._run
    o._run = lambda *a, **k: listed if a[:3] == ("bot", "item", "list") else base(*a, **k)
    o._read()
    o.activate("bot_13ee4d72")
    o.state = o._read()
    assert o.state["list"][0]["n"] == 1 and o.state["list"][0]["s"] == "permission"
    o.answer_item("bot_13ee4d72", 2, 0)
    row = o._read()["list"][0]
    assert row["n"] == 0 and row["s"] != "permission"  # 바로 빠진다
    o.bots_at = 0
    assert o._read()["list"][0]["n"] == 0  # ORCA 가 아직 같은 질문을 보여도
    listed["items"] = [needs_you(2, "e11")]  # 봇이 같은 항목에 새 질문
    o.bots_at = 0
    assert o._read()["list"][0]["n"] == 1
    listed["items"] = []  # 다 처리됨: 기억도 지운다
    o.bots_at = 0
    o._read()
    assert o.answered == set()


def test_needs_you_without_question_not_counted(o, monkeypatch):
    calls = picked_bot(o, monkeypatch)
    base = o._run
    o._run = lambda *a, **k: {"items": [needs_you(1, "e1", question=False)]} if a[:3] == ("bot", "item", "list") else base(*a, **k)
    assert o._read()["list"][0]["n"] == 0


def test_unknown_decisions_on_first_read_not_sent(o, monkeypatch):
    # 도우미를 켠 직후 항목 읽기가 실패하면 결정 0 으로 보냈다가 다음에 1 이 되어 기기가 새 결정으로 알렸다.
    # 모르면 그 봇 줄을 아예 보내지 않는다 (나중에 새로 생긴 줄은 기기가 알리지 않는다)
    calls = picked_bot(o, monkeypatch)
    base = o._run
    fail = {"on": True}
    o._run = lambda *a, **k: (None if fail["on"] else {"items": [needs_you(1, "e1")]}) if a[:3] == ("bot", "item", "list") else base(*a, **k)
    assert not any(r["p"] == "bot" for r in o._read()["list"])
    fail["on"] = False
    o.bots_at = 0
    assert o._read()["list"][0]["n"] == 1
    fail["on"] = True  # 한 번 읽은 뒤에는 실패해도 전 값을 쓴다
    o.bots_at = 0
    assert o._read()["list"][0]["n"] == 1


def test_working_bot_chat_prefetched_often(o, monkeypatch):
    # 일하는 중인 봇은 BOT_CHAT_SECONDS 마다 대화를 다시 읽어, 누를 때 새 답이 이미 와 있다. 쉬는(끝난) 봇은 10초 주기
    calls = picked_bot(o, monkeypatch)
    o._read()
    o.bots[0]["state"] = "working"
    calls.clear()
    o.bot_chat_at -= orca.BOT_CHAT_SECONDS
    o._read()
    assert ("agent", "read", "h1", "--limit", "100") in calls and not any(c[:2] == ("bot", "list") for c in calls)
    o.bots[0]["state"] = "done"
    calls.clear()
    o.bot_chat_at -= orca.BOT_CHAT_SECONDS
    o._read()
    assert ("agent", "read", "h1", "--limit", "100") not in calls


def test_chat_hides_orca_payload_of_our_messages():
    # 도우미가 보낸 메일: 결정 답은 "결정 25: A" 만, 받아 적은 글은 본문만. ORCA 가 붙인 [Payload: …] 는 말풍선에 보이지 않는다
    payload = '[Payload: {"botRequest":{"from":"your owner\'s agent","kind":"handoff"}}]\n[Reply: orca orchestration reply --id m]'
    head = f"──── From: {orca.BOT_SENDER.upper()} ({orca.BOT_SENDER}) (handoff) ────"
    entries = [
        {"kind": "message", "role": "user",
         "text": f'{head}\nSubject: 결정 25: A\n오너가 S3 기기에서 항목 25 "어느 쪽?" 에 "A" 를 골랐습니다.\n{payload}'},
        {"kind": "message", "role": "user", "text": f"{head}\nSubject: 내일 회의 정리\n내일 회의 정리해 줘\n{payload}"},
    ]
    assert orca.chat_messages(entries) == [["me", "결정 25: A"], ["me", "내일 회의 정리해 줘"]]


def test_remote_environment_for_bots_only(o, monkeypatch):
    monkeypatch.setattr(orca, "_pipe_call", lambda *a: ("unsent", None))  # Mac 소켓 읽기 대신 CLI 로
    # [orca] environment: 봇·대화·결정 명령은 그 환경으로, 세션(터미널) 명령은 이 PC 로. 닿지 않으면 결정을 숨기고 이유를 보인다
    o.env = "mac"
    seen = []
    o.cli = "orca"
    import subprocess as sp

    def fake_run(cmd, **k):
        seen.append(cmd)
        return sp.CompletedProcess(cmd, 1, "", "")

    orig = orca.subprocess.run
    orca.subprocess.run = fake_run
    try:
        o._run("bot", "list")
        o._run("terminal", "list")
        o._read_bots()
    finally:
        orca.subprocess.run = orig
    assert seen[0][-3:] == ["--environment", "mac", "--json"] and "--environment" not in seen[1]
    assert o.bots == [] and "mac ORCA 에 닿지 않습니다" in o.bots_error


def test_simultaneous_answers_send_once(o, monkeypatch):
    # 같은 결정에 거의 동시에 두 번 답한다 (기기 두 번 누르기, 미러 창): 보내는 동안 온 두 번째 답은 거절하고 봇에는 하나만 간다
    import threading
    calls = picked_bot(o, monkeypatch, need=1)
    o._read()
    o.activate("bot_13ee4d72")
    o.state = o._read()
    run, started, release = o._run, threading.Event(), threading.Event()

    def slow(*a, **k):
        if a[0] == "orchestration":
            started.set()
            release.wait(5)  # 첫 답을 보내는 중
        return run(*a, **k)

    o._run = slow
    calls.clear()
    first = threading.Thread(target=o.answer_item, args=("bot_13ee4d72", 1, 0))
    first.start()
    assert started.wait(5)
    o.answer_item("bot_13ee4d72", 1, 1)
    assert o.result["ok"] is False and "보내는 중" in o.result["e"]
    release.set()
    first.join(5)
    sent = [c for c in calls if c[0] == "orchestration"]
    assert len(sent) == 1 and "\"A\"" in sent[0][-1] and "S3 기기에서" in sent[0][-1]


def test_answer_refused_when_s31_answered(o, monkeypatch):
    # 같은 Mac 에 S31 도우미도 붙어 같은 봇에 답한다: 답 끝에 질문 표식 [q:eventId] 를 붙이고, 보내기 전에 봇 홈 채팅에서
    # 다른 도우미가 보낸 같은 표식을 찾으면 거절한다. 보낸 이 이름이 S31 과 같아 S31 도우미도 S3 의 표식을 알아본다
    calls, chat = [], []
    run = bot_run(MAIN_TERM, calls, need=1)
    item = {"number": 1, "title": "항목1", "question": {"eventId": "e42", "question": "어느 쪽?",
                                                       "options": [{"label": "A"}, {"label": "B"}]}}

    def run2(*a, **k):
        if a[:3] == ("bot", "item", "list"):
            calls.append(a)
            return {"items": [item]}
        if a[:2] == ("agent", "read"):
            calls.append(a)
            return {"entries": chat}
        return run(*a, **k)

    o._run = run2
    o._read()
    o.activate("bot_13ee4d72")
    o.state = o._read()
    o.answer_item("bot_13ee4d72", 1, 0)
    sent = [c for c in calls if c[0] == "orchestration"]
    assert len(sent) == 1 and sent[0][-1].endswith("\n[q:e42]") and sent[0][3] == "s31-deck"
    # S31 도우미(가정)가 먼저 답했다: 같은 질문이 아직 결정 대기로 보이지만 채팅에 표식이 있다
    other = orca.Orca({"enabled": False})
    other._run = run2
    other._read()
    other.activate("bot_13ee4d72")
    other.state = other._read()
    chat.append({"kind": "message", "role": "user",
                 "text": "──── From: S31-DECK (s31-deck) (handoff) ────\nSubject: 결정 1: A\n…\n[q:e42]"})
    calls.clear()
    other.answer_item("bot_13ee4d72", 1, 1)
    assert not any(c[0] == "orchestration" for c in calls)
    assert other.result["ok"] is False and "이미 답한" in other.result["e"]
    # 누르지 않은 도우미도 정기 읽기에서 채팅 표식을 보고 결정을 뺀다 (화면이 바로 맞는다)
    third = orca.Orca({"enabled": False})
    third._run = run2
    assert third._read()["list"][0]["n"] == 0


def owned_item_run(calls, reads, chats=None):
    """결정 1 을 Home(h1)이 아닌 채팅 c2 가 가진 봇. reads: 채팅 id -> entries (None 이면 읽기 실패)"""
    run = bot_run(MAIN_TERM, calls)
    item = {"number": 1, "title": "항목1", "chat": {"kind": "chat", "id": "c2"},
            "question": {"eventId": "e42", "question": "어느 쪽?", "options": [{"label": "A"}, {"label": "B"}]}}

    def run2(*a, **k):
        got = run(*a, **k)
        if a[:3] == ("bot", "item", "list"):
            return {"items": [item]}
        if a[:2] == ("bot", "chats") and chats is not None:
            return chats[0]
        if a[:2] == ("agent", "read"):
            return None if reads.get(a[2], []) is None else {"entries": reads.get(a[2], [])}
        return got
    return run2


MARKED = [{"kind": "message", "role": "user",
           "text": f"──── From: S31-DECK ({orca.BOT_SENDER}) (handoff) ────\nSubject: 결정 1: A\n…\n[q:e42]"}]
CLOSED = {"chats": [{"id": "h1", "home": True}, {"id": "c2", "home": False, "closed": True}]}
GONE = {"chats": [{"id": "h1", "home": True}]}


@pytest.mark.parametrize("chats, marked", [(None, "c2"), (CLOSED, "h1"), (GONE, "h1")])
def test_answer_mark_found_in_item_chat(o, chats, marked):
    # --item 의 답은 항목을 가진 채팅에, 그 채팅이 닫혔거나 없으면 Home 에 들어간다. 토스 프론트가 답한 표식을 거기서 찾는다
    calls, reads = [], {}
    o._run = owned_item_run(calls, reads, chats and [chats])
    o._read()
    assert o.bots[0]["need"] == 1
    reads[marked] = MARKED
    assert o._send_choice("bot_13ee4d72", "bot:IOT", 1, {"q": "어느 쪽?", "o": ["A", "B"]}, 1, "기기")[0] is False
    assert not any(c[0] == "orchestration" for c in calls) and o.bots[0]["need"] == 0
    # 누르지 않은 도우미도 정기 읽기에서 뺀다
    other = orca.Orca({"enabled": False})
    other._run = o._run
    other._read()
    assert other.bots[0]["need"] == 0


def test_answer_not_sent_when_chat_unread(o):
    # 이미 답했는지 모르면 보내지 않는다. 결정은 남아 다시 누를 수 있다
    calls, reads, chats = [], {"c2": None}, [None]
    o._run = owned_item_run(calls, reads, chats)
    chats[0] = {"chats": [{"id": "h1", "home": True}, {"id": "c2", "home": False}]}
    o._read()
    choose = lambda: o._send_choice("bot_13ee4d72", "bot:IOT", 1, {"q": "어느 쪽?", "o": ["A", "B"]}, 0, "기기")
    why = "이미 답했는지 확인하지 못해 보내지 않았습니다"
    assert choose() == (False, why)
    reads["c2"], known, chats[0] = [], chats[0], None  # 채팅 목록을 못 읽어도 어느 채팅인지 모른다
    assert choose() == (False, why)
    assert not any(c[0] == "orchestration" for c in calls) and o.bots[0]["need"] == 1
    chats[0] = known
    assert choose() == (True, "")


def test_new_question_logged_even_if_count_same(o, capsys):
    # 2026-12-19: 결정 수만 기록하면 답한 직후 같은 수로 온 새 질문이 기록에 없어 ORCA needs-you 와 맞춰 볼 수 없었다
    listed = {"items": [needs_you(2, "e10")]}
    o._run = lambda *a, **k: listed
    bot = {"id": "b" * 8, "name": "B"}
    o._read_items(bot, None, None)
    assert capsys.readouterr().out == ""  # 처음 읽은 것은 기준
    old = bot["items"]
    listed["items"] = [needs_you(2, "e11")]
    o._read_items(bot, old, 1)
    assert "B 결정 1 → 1 (새 질문 #2)" in capsys.readouterr().out
    o._read_items(bot, bot["items"], 1)
    assert capsys.readouterr().out == ""  # 같은 질문은 다시 남기지 않는다
