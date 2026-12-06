"""docs/VIBE_DEVICE_SPEC.md 사본이 원본(s31-deck)과 같은지 확인한다. 다르면 1로 끝난다.

  python3 companion/vibe_spec_check.py               # GitHub s31-deck main 의 원본과 비교 (gh 로그인 필요)
  python3 companion/vibe_spec_check.py --src <파일>   # 로컬 원본과 비교
  python3 companion/vibe_spec_check.py --write       # 원본으로 사본을 덮어쓴다
"""

import argparse
import subprocess
import sys
from pathlib import Path

COPY = Path(__file__).resolve().parent.parent / "docs" / "VIBE_DEVICE_SPEC.md"
GH = ["gh", "api", "-H", "Accept: application/vnd.github.raw",
      "repos/pppang0043/s31-deck/contents/docs/VIBE_DEVICE_SPEC.md?ref=main"]


def main() -> int:
    ap = argparse.ArgumentParser(description="VIBE_DEVICE_SPEC.md 사본 확인")
    ap.add_argument("--src", type=Path, help="원본 파일 (없으면 GitHub s31-deck main)")
    ap.add_argument("--write", action="store_true", help="원본으로 사본을 덮어쓴다")
    args = ap.parse_args()
    src = args.src.read_bytes() if args.src else subprocess.run(GH, capture_output=True, check=True).stdout
    if args.write:
        COPY.write_bytes(src)
        print(f"옮김: {COPY}")
        return 0
    if COPY.exists() and COPY.read_bytes() == src:
        print("같음")
        return 0
    print(f"다름: {COPY} 를 원본과 맞추세요 (--write)")
    return 1


if __name__ == "__main__":
    sys.exit(main())
