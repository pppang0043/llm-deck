"""Windows 도우미 업데이트 (windows/update.py): 최신 릴리스 고르기, 덮어쓰기와 되돌리기."""

import importlib.util
import zipfile
from pathlib import Path

import pytest

spec = importlib.util.spec_from_file_location("windows_update", Path(__file__).resolve().parents[1] / "windows" / "update.py")
update = importlib.util.module_from_spec(spec)
spec.loader.exec_module(update)


def release(tag, assets=("llm-deck-companion-windows.zip",), **kw):
    return {"tag_name": tag, "draft": False, "prerelease": False,
            "assets": [{"name": a, "browser_download_url": f"https://x/{tag}/{a}", "digest": "sha256:ab"} for a in assets], **kw}


def test_pick_release_skips_old_tags_drafts_and_missing_zip():
    releases = [
        release("firmware-2026-12-09"),
        release("companion-windows-2026-12-09-aaaaaaa", draft=True),
        release("companion-windows-2026-12-08-bbbbbbb", assets=("other.zip",)),
        release("companion-windows-2026-12-07-ccccccc"),
        release("companion-windows-2026-10-27"),
    ]
    got = update.pick_release(releases)
    assert got["tag"] == "companion-windows-2026-12-07-ccccccc" and got["commit"] == "ccccccc"
    assert update.pick_release([release("companion-windows-2026-10-27")]) is None


def test_same_version():
    assert update.same_version("d81c8af", "d81c8af")
    assert update.same_version("d81c8afe", "d81c8af")
    assert not update.same_version("d81c8af-dirty", "d81c8af")
    assert not update.same_version("알 수 없음", "d81c8af")
    assert not update.same_version("24f7153", "d81c8af")


def make_zip(path: Path, files: dict) -> Path:
    with zipfile.ZipFile(path, "w") as z:
        for name, data in files.items():
            z.writestr("llm-deck-companion/" + name, data)
    return path


GOOD = {"install.cmd": "new cmd", "update.cmd": "new upd", "app/main.py": "new main", "app/windows/install.py": "i",
        "app/VERSION": "ccccccc", "app/config.toml": "example", "app/added.py": "added"}


def test_overwrite_keeps_config_and_restore_undoes(tmp_path):
    src = update.unpack(make_zip(tmp_path / "z.zip", GOOD), tmp_path / "new")
    dst = tmp_path / "install"
    (dst / "app" / "lib").mkdir(parents=True)
    (dst / "install.cmd").write_text("old cmd")
    (dst / "app" / "main.py").write_text("old main")
    (dst / "app" / "config.toml").write_text("mine")
    (dst / "app" / "lib" / "x.py").write_text("lib")

    done = update.overwrite(src, dst, tmp_path / "backup")
    assert (dst / "app" / "main.py").read_text() == "new main"
    assert (dst / "app" / "added.py").read_text() == "added"
    assert (dst / "app" / "config.toml").read_text() == "mine"
    assert "app/config.toml" not in done

    update.restore(done, dst, tmp_path / "backup")
    assert (dst / "install.cmd").read_text() == "old cmd"
    assert (dst / "app" / "main.py").read_text() == "old main"
    assert not (dst / "app" / "added.py").exists() and not (dst / "update.cmd").exists()
    assert (dst / "app" / "config.toml").read_text() == "mine" and (dst / "app" / "lib" / "x.py").exists()


def test_unpack_rejects_other_zips(tmp_path):
    with pytest.raises(RuntimeError):
        update.unpack(make_zip(tmp_path / "z.zip", {"app/main.py": "x"}), tmp_path / "a")  # install.py 등이 없다
    with zipfile.ZipFile(tmp_path / "other.zip", "w") as z:
        z.writestr("evil/app/main.py", "x")
    with pytest.raises(RuntimeError):
        update.unpack(tmp_path / "other.zip", tmp_path / "b")


def test_update_cmd_is_crlf_and_runs_update_py_on_its_last_line():
    data = (Path(update.__file__).parent / "update.cmd").read_bytes()
    assert data.count(b"\n") == data.count(b"\r\n")
    last = data.decode("utf-8").strip().splitlines()[-1]
    # update.py 가 실행 중인 update.cmd 를 덮어쓰므로 그 뒤 줄을 읽지 않게 한 줄로 끝낸다
    assert "update.py" in last and last.rstrip().endswith("exit /b")
