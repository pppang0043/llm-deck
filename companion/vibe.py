"""바이브코딩 공통 상태 요약 메시지 {"vibe": {...}} (docs/VIBE_DEVICE_SPEC.md 6장).

s31-deck 과 llm-deck 도우미가 같은 파일을 쓴다. 고치면 두 저장소에 같이 옮긴다.
orca.Orca 가 읽어 둔 봇·세션(bots, state)만 쓰고 CLI 를 부르지 않는다.
"""
import time

from orca import question_parts

RESEND_S = 30            # 바뀌지 않아도 이만큼마다 다시 보낸다 (기기는 60초 넘게 못 받으면 불빛을 끈다)
REMIND_S = 15 * 60       # 결정 대기 소리를 한 번만 다시 낸다
MAX_SESSIONS = 8
MAX_REPLIES = 4
GIST_BYTES = 190
LABEL_BYTES = 120
RANK = {"wait": 0, "fail": 1, "work": 2, "done": 3, "idle": 4}
# ORCA 세션 상태 → 규격 상태. 모르는 것은 쉼
STATES = {"permission": "wait", "blocked": "wait", "working": "work", "error": "fail", "failed": "fail",
          "done": "done", "waiting": "done", "awaiting-input": "done"}


def _cut(text: str, size: int) -> str:
    data = text.encode()
    return text if len(data) <= size else data[:size - 3].decode(errors="ignore") + "…"


def _decision(bot: dict, item: dict, now: float, seen: dict) -> dict:
    q, options, recommended = question_parts(item)
    question = item.get("question") if isinstance(item.get("question"), dict) else {}
    gist = question.get("gist") if isinstance(question.get("gist"), str) and question["gist"].strip() else q
    short = "bot_" + bot["id"][:8]
    key = f"{short}:{item['number']}:{question.get('eventId') or ''}"
    at = item.get("updatedAt") or item.get("createdAt")
    since = at / 1000 if isinstance(at, (int, float)) else seen.setdefault(key, now)
    top = {"id": key, "n": item["number"], "bot": bot["name"], "bot_id": short, "waited_s": max(0, int(now - since)),
           "gist": _cut(gist.replace("**", "").strip(), GIST_BYTES),
           "replies": [{"label": _cut(o, LABEL_BYTES), "recommended": i in recommended}
                       for i, o in enumerate(options[:MAX_REPLIES])],
           "irreversible": bool(question.get("irreversible"))}
    if isinstance(question.get("basis"), str) and question["basis"].strip():
        top["basis"] = _cut(question["basis"].strip(), 90)
    return top


class Vibe:
    def __init__(self) -> None:
        self.since: dict[str, tuple[str, float]] = {}  # 세션 id -> (상태, 그 상태가 된 때)
        self.seen: dict[str, float] = {}               # 시각을 모르는 결정의 처음 본 때
        self.alerted: dict[str, float] = {}            # 결정 key -> 소리 낸 때 (재알림하면 0)
        self.first = True                              # 처음 읽은 것은 기준이라 소리를 내지 않는다
        self.sent: dict | None = None
        self.sent_at = 0.0

    def build(self, orca, now: float | None = None) -> dict:
        now = time.time() if now is None else now
        state = orca.state or {}
        reachable = bool(state.get("ok")) and not getattr(orca, "bots_error", "")
        rows, decisions = [], []
        for bot in orca.bots if reachable else []:
            if "bot:" + bot["name"] in orca.hidden or bot.get("items") is None:
                continue
            items = [i for i in bot["items"] if isinstance(i.get("number"), int)]
            decisions += [_decision(bot, i, now, self.seen) for i in items]
            rows.append({"bot": bot["name"], "bot_id": "bot_" + bot["id"][:8],
                         "state": "wait" if items else STATES.get(bot.get("state"), "idle")})
        for row in state.get("list", []):
            if row.get("p") != "bot":
                rows.append({"bot": row.get("t") or row.get("p") or "?", "bot_id": row["id"],
                             "state": STATES.get(row.get("s"), "idle")})
        # 소리: 새 결정(15분 뒤 한 번 더), 작업이 끝나거나 실패로 바뀐 세션
        sound = None
        keys = {d["id"] for d in decisions}
        for key in keys:
            if key not in self.alerted:
                self.alerted[key] = now
                sound = sound or ("wait" if not self.first else None)
            elif self.alerted[key] and now - self.alerted[key] >= REMIND_S:
                self.alerted[key] = 0
                sound = "wait"
        self.alerted = {k: v for k, v in self.alerted.items() if k in keys}
        for row in rows:
            old = self.since.get(row["bot_id"])
            if not old or old[0] != row["state"]:
                if old and not self.first and sound is None:
                    if row["state"] == "fail":
                        sound = "fail"
                    elif old[0] == "work" and row["state"] in ("done", "idle"):
                        sound = "done"
                self.since[row["bot_id"]] = (row["state"], now)
            row["age_s"] = int(now - self.since[row["bot_id"]][1])
        self.since = {k: v for k, v in self.since.items() if any(r["bot_id"] == k for r in rows)}
        self.first = False
        rows.sort(key=lambda r: (RANK[r["state"]], -r["age_s"]))
        counts = {s: sum(r["state"] == s for r in rows) for s in ("wait", "work", "fail")}
        counts["wait"] = len(decisions)  # 결정 수 (한 봇이 여럿을 기다릴 수 있다)
        done = any(r["state"] == "done" and r["age_s"] < 60 for r in rows)
        light = ("wait" if decisions else "fail" if counts["fail"] else "work" if counts["work"]
                 else "done" if done else "off")
        top = max(decisions, key=lambda d: d["waited_s"]) if decisions else None
        later = getattr(orca, "later", set())  # 음성 "나중에" (voice_command.py)
        later &= keys
        if top and top["id"] in later:
            top = {**top, "later": True}
        return {"v": 1, "at": int(now), "light": light, "sound": sound, "counts": counts, "top": top,
                "sessions": rows[:MAX_SESSIONS], "focus": False}

    def pending(self, orca) -> dict | None:
        """기기로 보낼 것: 상태가 바뀌었거나 소리가 있거나 30초가 지났을 때만."""
        if not getattr(orca, "enabled", False) or getattr(orca, "state", None) is None:
            return None
        msg = self.build(orca)
        # 흐른 시간만 다른 것은 같은 상태로 본다
        same = (self.sent and msg["sound"] is None and time.time() - self.sent_at < RESEND_S
                and _shape(msg) == _shape(self.sent))
        if same:
            return None
        self.sent, self.sent_at = msg, time.time()
        return msg


def _shape(msg: dict) -> tuple:
    top = msg["top"] and {k: v for k, v in msg["top"].items() if k != "waited_s"}
    return (msg["light"], msg["counts"], top, [(r["bot_id"], r["state"]) for r in msg["sessions"]])

