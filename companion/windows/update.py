"""LLM Deck PC 도우미를 GitHub 의 최신 릴리스로 바꾼다 (Windows, update.cmd 가 부른다). 표준 라이브러리만 쓴다.

    update.cmd                  최신 릴리스를 받아 이 설치 폴더에 덮어쓰고 install.py 로 다시 설치한다
    update.cmd --zip <파일>      GitHub 이 막힌 PC: 다른 PC 에서 받은 llm-deck-companion-windows.zip 으로 바꾼다

- 공개 저장소라 로그인하지 않는다. 릴리스 태그 끝의 커밋(companion-windows-YYYY-MM-DD-<커밋>)과
  app\\VERSION 이 같으면 아무것도 하지 않는다.
- 압축 파일의 것으로 덮어쓰되 app\\config.toml 은 그대로 둔다. app\\lib(부품)·python.txt·모델·기록은 압축 파일에 없어
  건드리지 않는다. 부품은 install.py 가 requirements.txt 대로 다시 맞춘다 (pip 보관함에 있는 것은 다시 받지 않는다).
- 덮어쓰기나 설치가 실패하면 덮어쓴 파일을 되돌린다. 부품(lib)까지 바뀐 뒤 실패했으면 되돌린 install.py 로 다시 설치한다.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import urllib.request
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent  # app\windows
APP = HERE.parent  # app
TOP = APP.parent  # 설치 폴더 (install.cmd 가 있는 곳)
REPO = "pppang0043/llm-deck"
TAG_PREFIX = "companion-windows-"
ZIP_NAME = "llm-deck-companion-windows.zip"
ZIP_ROOT = "llm-deck-companion/"
KEEP = {"app/config.toml"}  # 압축 파일에 들어 있어도 덮어쓰지 않는다 (사용자 설정)


def say(text: str) -> None:
    print(text, flush=True)


def get(url: str):
    req = urllib.request.Request(url, headers={"User-Agent": "llm-deck-updater", "Accept": "application/vnd.github+json"})
    return urllib.request.urlopen(req, timeout=60)


def release_commit(tag: str) -> str | None:
    m = re.fullmatch(re.escape(TAG_PREFIX) + r"\d{4}-\d{2}-\d{2}-([0-9a-f]{7,40})", tag)
    return m.group(1) if m else None


def pick_release(releases: list) -> dict | None:
    """가장 최근의 Windows 도우미 릴리스 (태그에 커밋이 있고 압축 파일이 붙은 것). API 는 최근 것부터 준다"""
    for r in releases:
        if r.get("draft") or r.get("prerelease") or not release_commit(r.get("tag_name", "")):
            continue
        for a in r.get("assets", []):
            if a.get("name") == ZIP_NAME:
                return {"tag": r["tag_name"], "commit": release_commit(r["tag_name"]), "url": a["browser_download_url"],
                        "digest": a.get("digest") or ""}
    return None


def same_version(local: str, commit: str) -> bool:
    """app\\VERSION(git describe 의 짧은 커밋, 고친 게 있으면 -dirty)과 릴리스 커밋이 같은지"""
    return bool(re.fullmatch(r"[0-9a-f]{7,40}", local)) and (commit.startswith(local) or local.startswith(commit))


def read_local_version() -> str:
    try:
        return (APP / "VERSION").read_text(encoding="utf-8").strip()
    except OSError:
        return "알 수 없음"


def download(url: str, digest: str, out: Path) -> None:
    with get(url) as r, open(out, "wb") as f:
        shutil.copyfileobj(r, f)
    if digest.startswith("sha256:"):
        h = hashlib.sha256(out.read_bytes()).hexdigest()
        if h != digest[len("sha256:"):]:
            raise RuntimeError("받은 파일의 지문(sha256)이 GitHub 에 적힌 것과 다릅니다. 다시 실행해 보세요.")


def unpack(zip_path: Path, dest: Path) -> Path:
    """압축 파일을 dest 에 풀고 llm-deck-companion 폴더를 돌려준다. 도우미 압축 파일이 아니면 멈춘다"""
    with zipfile.ZipFile(zip_path) as z:
        names = z.namelist()
        if not all(n.startswith(ZIP_ROOT) for n in names):
            raise RuntimeError(f"도우미 압축 파일이 아닙니다: {zip_path}")
        z.extractall(dest)  # extractall 은 .. 이나 절대 경로를 이 폴더 밖으로 풀지 않는다
    root = dest / ZIP_ROOT.rstrip("/")
    for need in ("app/main.py", "app/windows/install.py", "app/VERSION", "install.cmd"):
        if not (root / need).is_file():
            raise RuntimeError(f"압축 파일에 {need} 가 없습니다: {zip_path}")
    return root


def new_files(src: Path) -> list:
    return sorted(p.relative_to(src).as_posix() for p in src.rglob("*") if p.is_file()
                  and p.relative_to(src).as_posix() not in KEEP)


def overwrite(src: Path, dst: Path, backup: Path) -> list:
    """src 의 파일로 dst 를 덮어쓴다. 덮일 파일은 backup 에 먼저 복사한다. 손댄 파일 목록을 돌려준다 (되돌릴 때 쓴다)"""
    done = []
    for rel in new_files(src):
        target = dst / rel
        if target.exists():
            (backup / rel).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(target, backup / rel)
        target.parent.mkdir(parents=True, exist_ok=True)
        done.append(rel)  # 복사가 중간에 실패해도 되돌리게 먼저 적는다
        shutil.copy2(src / rel, target)
    return done


def restore(done: list, dst: Path, backup: Path) -> None:
    """overwrite 가 손댄 파일을 되돌린다 (원래 있던 것은 backup 에서, 새로 생긴 것은 지운다)"""
    for rel in done:
        target = dst / rel
        if (backup / rel).exists():
            shutil.copy2(backup / rel, target)
        else:
            try:
                target.unlink()
            except OSError:
                pass


def lib_id() -> int | None:
    # install.py 는 부품을 lib.new 에 풀고 lib 로 이름을 바꾼다. 폴더 번호가 바뀌었으면 부품이 바뀐 것이다
    try:
        return os.stat(APP / "lib").st_ino
    except OSError:
        return None


def run_install() -> bool:
    env = dict(os.environ, PYTHONIOENCODING="utf-8")
    return subprocess.run([sys.executable, str(APP / "windows" / "install.py")], cwd=APP, env=env).returncode == 0


def use_network() -> None:
    """config.toml [network] proxy 를 이번에만 쓴다. 인증서는 Python 이 Windows 에 깔린 것을 그대로 믿는다"""
    try:
        sys.path.insert(0, str(HERE))
        import install

        install.use_network(install.read_section(APP / "config.toml", "network"), os.environ)
    except Exception as e:  # 회사망 설정을 못 읽어도 Windows 프록시 설정으로 시도한다
        say(f"회사망 설정을 읽지 못했습니다 ({e}). Windows 설정으로 연결합니다.")


def ask(prompt: str) -> str:
    try:
        return input(prompt).strip().lower()
    except EOFError:  # 창 없이 돌릴 때는 바꾸지 않는다
        return "n"


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--zip", type=Path, help="GitHub 대신 이 압축 파일로 바꾼다")
    parser.add_argument("--yes", action="store_true", help="묻지 않고 바꾼다")
    args = parser.parse_args()
    if not (APP / "main.py").is_file() or not (TOP / "install.cmd").is_file():
        say(f"도우미 설치 폴더가 아닙니다: {TOP}")
        return 1

    local = read_local_version()
    say(f"지금 버전: {local}")
    with tempfile.TemporaryDirectory(prefix="llm-deck-update-") as tmp:
        tmp = Path(tmp)
        zip_path = args.zip
        if zip_path is None:
            use_network()
            say("GitHub 에서 최신 릴리스를 찾습니다...")
            try:
                with get(f"https://api.github.com/repos/{REPO}/releases?per_page=30") as r:
                    release = pick_release(json.load(r))
            except Exception as e:
                say(f"GitHub 에 연결하지 못했습니다: {e}")
                say("회사망에서 막히면 다른 PC 에서 압축 파일을 받아 update.cmd --zip <파일> 로 바꿉니다 (INSTALL.txt 6).")
                return 1
            if release is None:
                say("받을 릴리스가 없습니다.")
                return 1
            say(f"최신 버전: {release['commit']}  ({release['tag']})")
            if same_version(local, release["commit"]):
                say("이미 최신입니다. 바꿀 것이 없습니다.")
                return 0
            if not args.yes and ask("바꿀까요? [Y/n] ") not in ("", "y", "yes", "예", "ㅇ"):
                say("그만둡니다.")
                return 0
            zip_path = tmp / ZIP_NAME
            say("받는 중...")
            try:
                download(release["url"], release["digest"], zip_path)
            except Exception as e:
                say(f"받지 못했습니다: {e}  (아무것도 바꾸지 않았습니다)")
                return 1
        try:
            src = unpack(zip_path, tmp / "new")
        except (OSError, zipfile.BadZipFile, RuntimeError) as e:
            say(f"압축 파일을 풀지 못했습니다: {e}  (아무것도 바꾸지 않았습니다)")
            return 1
        if args.zip is not None:
            version = (src / "app" / "VERSION").read_text(encoding="utf-8").strip()
            say(f"압축 파일 버전: {version}")
            if version == local:
                say("이미 이 버전입니다. 바꿀 것이 없습니다.")
                return 0

        backup = tmp / "backup"
        lib_before = lib_id()
        done: list = []
        try:
            done = overwrite(src, TOP, backup)
            say(f"파일 {len(done)}개를 바꿨습니다 (app\\config.toml 은 그대로). 다시 설치합니다.")
            say("")
            ok = run_install()
        except OSError as e:
            say(f"파일을 바꾸지 못했습니다: {e}")
            ok = False
        if ok:
            say("")
            say(f"업데이트했습니다: {local} -> {read_local_version()}")
            return 0
        say("")
        say("업데이트에 실패해 원래 파일로 되돌립니다.")
        restore(done, TOP, backup)
        if lib_id() != lib_before:
            say("부품이 이미 바뀌어 원래 버전으로 다시 설치합니다.")
            run_install()
        say(f"되돌렸습니다. 지금 버전: {read_local_version()}")
        return 1


if __name__ == "__main__":
    if sys.platform != "win32":
        raise SystemExit("Windows 에서만 씁니다.")
    sys.exit(main())
