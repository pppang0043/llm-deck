"""--set-device-keys: Mac 의 키 파일을 읽어 USB 로만 보내고 값은 출력하지 않는다. 가짜 키 파일과 가짜 USB 만 쓴다."""

import pytest

import main
import openai_stt
from transports.commands import CommandError

CLAUDE = "sk-ant-test_" + "c" * 40
OPENAI = "sk-proj-test_" + "o" * 40


def keys(tmp_path, monkeypatch, claude=True, openai=True):
    (tmp_path / "anthropic.env").write_text(f"ANTHROPIC_API_KEY={CLAUDE}\n" if claude else "")
    (tmp_path / "stt.env").write_text(f"OTHER=1\nOPENAI_API_KEY='{OPENAI}'\n" if openai else "")
    monkeypatch.setattr(main, "DEVICE_CLAUDE_KEY_FILE", str(tmp_path / "anthropic.env"))
    monkeypatch.setattr(openai_stt, "KEYS_FILE", str(tmp_path / "stt.env"))


def test_sends_both_keys_without_printing(tmp_path, monkeypatch, capsys):
    keys(tmp_path, monkeypatch)
    sent = []
    monkeypatch.setattr(main, "usb_command", lambda cfg, msg: sent.append(msg) or True)
    main.device_keys_setup({}, clear=False)
    assert sent == [{"claude_key": CLAUDE, "openai_key": OPENAI}]
    out = capsys.readouterr()
    assert CLAUDE not in out.out + out.err and OPENAI not in out.out + out.err


def test_missing_key_sends_nothing(tmp_path, monkeypatch):
    keys(tmp_path, monkeypatch, openai=False)
    monkeypatch.setattr(main, "usb_command", lambda *a: pytest.fail("보내면 안 된다"))
    with pytest.raises(SystemExit):
        main.device_keys_setup({}, clear=False)


def test_rejected_and_clear(tmp_path, monkeypatch):
    keys(tmp_path, monkeypatch)

    def reject(cfg, msg):
        raise CommandError("기기 명령 처리 결과: failed")

    monkeypatch.setattr(main, "usb_command", reject)
    with pytest.raises(SystemExit) as err:
        main.device_keys_setup({}, clear=False)
    assert CLAUDE not in str(err.value)
    sent = []
    monkeypatch.setattr(main, "usb_command", lambda cfg, msg: sent.append(msg) or True)
    main.device_keys_setup({}, clear=True)
    assert sent == [{"claude_key": "", "openai_key": ""}]
