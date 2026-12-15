"""sync.py: 숫자가 그대로면 PUSH_INTERVAL 안에 다시 올리지 않는다."""
import sync


def snapshot(as_of, resets_5h, pct=0.0):
    return {"name": "Codex", "as_of": as_of, "windows": [["5h", pct, resets_5h], ["Week", 89.0, 1797740520]]}


def test_rolling_idle_reset_is_not_a_change():
    # 2026-12-15: 쓰지 않은 5시간 구간의 초기화 시각이 읽을 때마다 126초씩 밀려 2분마다 올렸다
    old = snapshot(1000, 19000)
    assert not sync._worth_pushing(snapshot(1126, 19126), old)
    assert sync._worth_pushing(snapshot(1000 + sync.PUSH_INTERVAL, 19000 + sync.PUSH_INTERVAL), old)


def test_real_changes_still_push():
    old = snapshot(1000, 19000)
    assert sync._worth_pushing(snapshot(1010, 19000, pct=1.0), old)  # 사용률이 바뀜
    assert sync._worth_pushing(snapshot(1010, 19000 + 5 * 3600), old)  # 새 구간
    assert sync._worth_pushing({**snapshot(1010, 19000), "windows": []}, old)
    assert sync._worth_pushing(snapshot(1010, 19000), None)
