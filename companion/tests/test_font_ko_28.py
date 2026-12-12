"""사용량 쪽 28px 제목에 쓰는 한글이 font_ko_28(+_more) 에 다 있는지 (빠지면 기기에 ▯ 로 나온다)."""
import subprocess
import sys
from pathlib import Path

SCRIPT = Path(__file__).resolve().parents[2] / "firmware/scripts/font_ko_28_more.py"


def test_font_ko_28_has_screen_letters():
    r = subprocess.run([sys.executable, str(SCRIPT)], capture_output=True, text=True, timeout=30)
    assert r.returncode == 0, r.stdout
    assert "계" in r.stdout and "정" in r.stdout
