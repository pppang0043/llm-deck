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
    assert state["list"][1]["t"] == "[터미널] 세션bbbb2"  # 앞의 ✳ 표시를 뗀다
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


def _chat_orca(o, monkeypatch, chats, ps_agents=(), terms=()):
    """채팅 세션만 있는 ORCA (2026-12-06: 세션이 모두 채팅이라 terminal list 가 비었다)."""
    host = {"kind": "host"}  # 봇·/orchestration 이 만든 작업 공간
    ps = {"worktrees": [{"worktreeId": "w1", "path": "/p/app", "creatorProvenance": None, "agents": list(ps_agents)},
                        {"worktreeId": "wb", "path": "/b/iot", "creatorProvenance": host, "botHome": True, "bot": "IOT",
                         "agents": []},
                        {"worktreeId": "wc", "path": "/w/conch", "creatorProvenance": host, "agents": []}]}
    monkeypatch.setattr(orca, "_tab_labels", lambda: {"structured-agent-session-a": "내 채팅",
                                                     "structured-agent-session-b": "Home"})

    def run(*args, **k):
        if args[:2] == ("worktree", "ps"):
            return ps
        if args[:2] == ("terminal", "list"):
            return {"terminals": list(terms)}
        if args[:2] == ("agent", "list"):
            return {"agents": chats}
        o.sent_cmds.append(args)
        return {}
    monkeypatch.setattr(o, "_run", run)


def _chat(sid, wt="w1", **kw):
    return {"orcaSessionId": sid, "kind": "chat", "worktreeId": wt, "state": "done",
            "paneKey": f"structured-agent-session-{sid}:leaf", "title": "첫 질문", **kw}


def test_read_lists_chat_sessions(o, monkeypatch):
    worker = {"paneKey": "structured-agent-session-w:leaf", "parentPaneKey": "p:l", "prompt": orca.WORKER_PROMPT}
    done_worker = {"paneKey": "structured-agent-session-d:leaf", "prompt": orca.WORKER_PROMPT + " ..."}
    asking = {"paneKey": "structured-agent-session-a:leaf", "mainAgent": {"state": "waiting"},
              "programStatus": {"state": "blocked", "kind": "question"}, "lastAssistantMessage": "고를까요?"}
    terminal = {"orcaSessionId": "t", "kind": "terminal", "paneKey": "x:y"}
    chats = [_chat("a"), _chat("w"), _chat("d"), _chat("b", wt="wb"), _chat("c", wt="wc"), _chat("x", wt="gone"), terminal]
    _chat_orca(o, monkeypatch, chats, [worker, done_worker, asking])
    state = o._read()
    assert state["ok"]
    assert state["list"] == [{"id": "ca", "t": "내 채팅", "p": "app", "s": "waiting", "q": True, "m": "고를까요?"},
                             {"id": "cb", "t": "IOT · Home", "p": "iot", "s": "done"}]
    assert o.handles == {"ca": "chat:a", "cb": "chat:b"}
    assert o.tabs["chat:a"] == "structured-agent-session-a" and o.places["chat:a"] == "w1"


def test_read_keeps_terminals_next_to_chats(o, monkeypatch):
    term = {"handle": "term_abc", "tabId": "t", "leafId": "l", "connected": True, "title": "터미널 세션"}
    _chat_orca(o, monkeypatch, [_chat("a")], terms=[term])
    assert [(r["id"], r["t"]) for r in o._read()["list"]] == [("abc", "[터미널] 터미널 세션"), ("ca", "내 채팅")]


def test_read_fails_whole_when_agent_list_fails(o, monkeypatch):
    """agent list 만 실패해도 빈 목록("열린 세션이 없습니다") 대신 못 읽었다고 보낸다."""
    _chat_orca(o, monkeypatch, [_chat("a")])
    run = o._run
    monkeypatch.setattr(o, "_run", lambda *a, **k: None if a[:2] == ("agent", "list") else run(*a, **k))
    assert o._read() == {"ok": False, "list": []}


def test_chat_dictation_goes_by_agent_send(o, monkeypatch):
    _chat_orca(o, monkeypatch, [_chat("a")])
    o._read()
    monkeypatch.setattr(o, "showing", lambda h: pytest.fail("채팅은 보이는 탭을 보지 않는다"))
    assert o.send_text("chat:a", "안녕") is None
    assert o.sent_cmds == [("agent", "send", "a", "안녕")]


def test_chat_keys_only_send_text_with_enter(o, monkeypatch):
    _chat_orca(o, monkeypatch, [_chat("a")])
    o._read()
    for key in ("tab", "erase", "esc", "skill:proto-design"):
        o.send_key("ca", key)
        assert "보낼 수 없습니다" in o.pending_toast
    o.reply("ca", "allow")
    assert o.sent_cmds == []
    o.send_key("ca", "resume")
    o.reply("ca", "continue")
    assert o.sent_cmds == [("agent", "send", "a", "/resume"), ("agent", "send", "a", "계속")]


def test_activate_chat_reveals_its_tab(o, monkeypatch):
    _chat_orca(o, monkeypatch, [_chat("a")])
    o._read()
    calls = []
    monkeypatch.setattr(orca, "_pipe_call", lambda *a: calls.append(a) or ("answered", {"reveal": {}}))
    monkeypatch.setattr(orca.subprocess, "run", lambda *a, **k: None)
    assert o.activate("ca") == "chat:a"
    assert calls == [("terminal.reveal", {"worktreeId": "w1", "tabId": "structured-agent-session-a"}, 10)]


def test_active_tab_reads_chat_tab_group(monkeypatch):
    """채팅 탭을 보고 있으면 activeTabId 는 비고 탭 묶음에 있다 (2026-12-06 실제 저장 값)."""
    session = {"activeTabId": None, "activeWorktreeId": "w1", "activeGroupIdByWorktree": {"w1": "g1"},
               "tabGroups": {"w1": [{"id": "g0", "activeTabId": "x"}, {"id": "g1", "activeTabId": "chat-tab"}]}}
    monkeypatch.setattr(orca, "_workspace_sessions", lambda: [session])
    assert orca.active_tab() == "chat-tab"
    session["activeTabId"] = "term-tab"
    assert orca.active_tab() == "term-tab"
