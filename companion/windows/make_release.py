"""Windows 도우미 압축 파일을 만들어 GitHub 릴리스로 올린다. 회사 PC 의 update.cmd 가 이 릴리스를 받는다.

    companion/.venv/bin/python companion/windows/make_release.py            # Mac 에서 (gh 로그인 필요)
    companion/.venv/bin/python companion/windows/make_release.py --dry-run  # 압축 파일만 만들고 올리지 않는다

GitHub Actions(.github/workflows/companion-windows-release.yml)도 llm-deck 브랜치에 도우미 파일이 바뀌면 이것을 돌린다.
태그는 companion-windows-YYYY-MM-DD-<커밋 7자리>. update.cmd 는 태그 끝의 커밋과 설치된 app\\VERSION 을 비교한다.
그래서 커밋하지 않은 것이 있거나(압축 파일 VERSION 이 -dirty) GitHub 에 올리지 않은 커밋이면 멈춘다.
"""

import argparse
import datetime
import os
import subprocess
import sys
import zipfile

import make_zip

ROOT = make_zip.ROOT


def git(*args: str) -> str:
    return subprocess.run(["git", *args], cwd=ROOT, capture_output=True, text=True, check=True).stdout.strip()


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--dry-run", action="store_true", help="압축 파일만 만들고 릴리스는 올리지 않는다")
    args = parser.parse_args()

    if git("status", "--porcelain", "companion"):
        raise SystemExit("companion 에 커밋하지 않은 변경이 있습니다. 커밋한 뒤 다시 실행하세요.")
    sha = git("rev-parse", "HEAD")
    if not os.environ.get("GITHUB_ACTIONS") and not args.dry_run:
        git("fetch", "--quiet", "origin")
        if not git("branch", "-r", "--contains", sha):
            raise SystemExit(f"{sha[:7]} 이 GitHub 에 없습니다. push 한 뒤 다시 실행하세요.")

    make_zip.main()
    with zipfile.ZipFile(make_zip.OUT) as z:
        version = z.read("llm-deck-companion/app/VERSION").decode().strip()
    if not sha.startswith(version):
        # 보통 requirements.txt 가 uv.lock 과 달라 make_zip 이 새로 쓴 것이다
        raise SystemExit(f"압축 파일 버전({version})이 커밋({sha[:7]})과 다릅니다. git status 로 바뀐 파일을 커밋하세요.")

    date = datetime.date.today().isoformat()
    tag = f"companion-windows-{date}-{sha[:7]}"
    if args.dry_run:
        print(f"올리지 않았습니다 (--dry-run). 태그가 될 이름: {tag}")
        return
    if subprocess.run(["gh", "release", "view", tag], cwd=ROOT, capture_output=True).returncode == 0:
        print(f"이미 있습니다: {tag}")
        return
    notes = (f"Windows용 LLM Deck 도우미 ({sha[:7]}).\n\n"
             "- 처음 설치: llm-deck-companion-windows.zip 을 받아 풀고 install.cmd 를 실행합니다.\n"
             "- 이미 설치한 PC: 설치 폴더의 update.cmd 를 실행하면 이 버전으로 바뀝니다 (app\\config.toml 은 그대로).\n"
             "- 64비트 Python 3.11~3.14 가 필요합니다. 자세한 것은 INSTALL.txt.")
    subprocess.run(["gh", "release", "create", tag, str(make_zip.OUT), "--target", sha,
                    "--title", f"Windows Companion · {date}", "--notes", notes], cwd=ROOT, check=True)
    print(f"릴리스를 올렸습니다: {tag}")


if __name__ == "__main__":
    sys.exit(main())
