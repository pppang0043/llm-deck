"""28px 글꼴(font_ko_28 + font_ko_28_more)에 화면 문자열의 한글이 다 있는지 보고, 빠진 글자를 font_ko_28_more.c 에 더한다.

28px 로 그리는 글자는 도우미가 보내는 사용량 쪽 제목·구간 이름이다 (ui.cpp 의 svc title/name, bar label).
그래서 companion/collectors 에서 "name"/"title"/"label" 값과 name/title/NAME 변수, WINDOW_LABELS 에 들어가는 문자열을 본다.

  python3 firmware/scripts/font_ko_28_more.py            # 점검만 (빠진 글자가 있으면 종료 코드 1)
  python3 firmware/scripts/font_ko_28_more.py --write NanumGothic.ttf
      # 빠진 글자를 더해 font_ko_28_more.c 를 다시 만든다 (npx lv_font_conv@1.5.2 필요).
      # 글꼴 파일은 Ubuntu fonts-nanum 의 NanumGothic.ttf (Google Fonts 판은 모양이 달라 기존 글자와 어긋난다)
"""
import ast
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
FONTS = ROOT / "firmware/src/fonts"
KEYS = {"name", "title", "label"}
VARS = {"name", "title", "NAME", "WINDOW_LABELS"}


def font_chars(path: Path) -> set:
    s = path.read_text()
    lists = {m[1]: [int(x, 16) for x in re.findall(r"0x[0-9a-f]+", m[2])]
             for m in re.finditer(r"unicode_list_(\d+)\[\] = \{(.*?)\};", s, re.S)}
    out = set()
    for m in re.finditer(r"\.range_start = (\d+), \.range_length = (\d+).*?\.unicode_list = (\w+)", s, re.S):
        start, length, ul = int(m[1]), int(m[2]), m[3]
        offsets = range(length) if ul == "NULL" else lists[ul.rsplit("_", 1)[1]]
        out |= {chr(start + o) for o in offsets}
    return out


def _hangul(node) -> set:
    return {c for n in ast.walk(node) if isinstance(n, ast.Constant) and isinstance(n.value, str)
            for c in n.value if "가" <= c <= "힣"}


def screen_chars() -> set:
    out = set()
    for f in sorted((ROOT / "companion/collectors").glob("*.py")):
        for n in ast.walk(ast.parse(f.read_text())):
            if isinstance(n, ast.Dict):
                for k, v in zip(n.keys, n.values):
                    if isinstance(k, ast.Constant) and k.value in KEYS:
                        out |= _hangul(v)
            elif isinstance(n, ast.Assign) and any(isinstance(t, ast.Name) and t.id in VARS for t in n.targets):
                out |= _hangul(n.value)
    return out


def missing() -> tuple[set, set]:
    """(28px 에 없는 글자, font_ko_28_more 에 이미 있는 글자)."""
    more = font_chars(FONTS / "font_ko_28_more.c")
    return screen_chars() - font_chars(FONTS / "font_ko_28.c") - more, more


def write(ttf: str, chars: str) -> None:
    out = FONTS / "font_ko_28_more.c"
    subprocess.run(["npx", "-y", "lv_font_conv@1.5.2", "--font", ttf, "--symbols", chars, "--size", "28", "--bpp", "4",
                    "--no-compress", "--format", "lvgl", "--lv-include", "lvgl.h", "-o", str(out)], check=True)
    s = out.read_text()
    s = re.sub(r" \* Opts: .*", f" * Opts: NanumGothic (OFL), letters missing from font_ko_28 ({chars}), "
               "fallback of font_ko_28 (see firmware/scripts/font_ko_28_more.py)", s, count=1)
    s = s.replace("#if LV_VERSION_CHECK(8, 0, 0)\nconst lv_font_t font_ko_28_more",
                  "extern const lv_font_t lv_font_montserrat_28;\n\n#if LV_VERSION_CHECK(8, 0, 0)\nconst lv_font_t font_ko_28_more", 1)
    s = s.replace("    .dsc = &font_dsc           /*", "    .dsc = &font_dsc,          /*", 1)
    s = s.replace("`get_glyph_bitmap/dsc` */\n", "`get_glyph_bitmap/dsc` */\n    .fallback = &lv_font_montserrat_28,\n", 1)
    assert ".fallback = &lv_font_montserrat_28" in s
    out.write_text(s)


if __name__ == "__main__":
    lack, more = missing()
    print("font_ko_28_more:", "".join(sorted(more)))
    print("missing:", "".join(sorted(lack)) or "-")
    if len(sys.argv) == 3 and sys.argv[1] == "--write":
        if lack:
            write(sys.argv[2], "".join(sorted(more | lack)))
        sys.exit(0)
    sys.exit(1 if lack else 0)
