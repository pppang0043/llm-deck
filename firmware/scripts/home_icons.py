# /// script
# requires-python = ">=3.11"
# dependencies = ["pillow==12.0.0", "resvg-py==0.5.0"]
# ///
"""홈 아이콘 비트맵(흰색 A8 = alpha 만)을 LVGL 8 C 파일로 만든다. 색은 화면에서 img_recolor 로 입힌다.

  uv run scripts/home_icons.py --size 26 --out src/home_icons.c orca camera

원본은 scripts/home_icons/ 에 있다 (S31 저장소 idf/deck/tools/home_icons.py 와 같은 스크립트) (2026-12-05 시안 A, ui-designer iot-icons).
"""
import argparse
import io
from pathlib import Path

import resvg_py
from PIL import Image, ImageChops, ImageFilter

SRC = Path(__file__).with_name("home_icons")
SOURCES = {"orca": "orca_logo_src.png", "jarvis": "jarvis_hud_ring.svg", "camera": "camera_compact.svg"}


def orca_alpha(size):
    # 앱 로고는 어두운 바탕에 밝은 선이다: 밝기를 alpha 로 바꾸고 256px 기준 반지름 4px 만큼 굵게 한다 (작게 줄여도 선이 남게)
    im = Image.open(SRC / SOURCES["orca"]).convert("RGBA").resize((256, 256), Image.LANCZOS)
    black = Image.new("RGBA", im.size, (0, 0, 0, 255))
    lum = Image.alpha_composite(black, im).convert("L")
    alpha = lum.point(lambda v: round(min(1.0, max(0.0, (v / 255 - 0.18) * 2.6)) * 255))
    alpha = alpha.point(lambda a: a if a > 20 else 0)  # 로고 바탕의 옅은 회색(alpha 5% 안팎)이 흐린 네모로 보여 지운다
    inside = im.getchannel("A").filter(ImageFilter.MinFilter(31))  # 로고 바탕 둥근 사각형의 밝은 테두리는 지운다
    alpha = ImageChops.multiply(alpha, inside)
    grown = alpha
    for dy in range(-4, 5):
        for dx in range(-4, 5):
            if dx * dx + dy * dy <= 16:
                grown = ImageChops.lighter(grown, ImageChops.offset(alpha, dx, dy))  # 가장자리는 투명이라 감겨도 된다
    return grown.resize((size, size), Image.LANCZOS)


def svg_alpha(name, size):
    png = resvg_py.svg_to_bytes(svg_path=str(SRC / SOURCES[name]), width=size, height=size)
    return Image.open(io.BytesIO(bytes(png))).convert("RGBA").getchannel("A")


def c_image(name, alpha):
    w, h = alpha.size
    data = alpha.tobytes()
    rows = ",\n".join("  " + ", ".join(f"0x{b:02x}" for b in data[y * w:(y + 1) * w]) for y in range(h))
    return (f"static const uint8_t {name}_map[] = {{\n{rows}\n}};\n"
            f"const lv_img_dsc_t home_icon_{name} = {{\n"
            f"  .header = {{.cf = LV_IMG_CF_ALPHA_8BIT, .always_zero = 0, .reserved = 0, .w = {w}, .h = {h}}},\n"
            f"  .data_size = sizeof({name}_map),\n  .data = {name}_map,\n}};\n")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--size", type=int, required=True)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("names", nargs="+", choices=sorted(SOURCES))
    args = ap.parse_args()
    parts = [f"// scripts/home_icons.py 로 만든다. 손으로 고치지 않는다. 흰색 A8 {args.size}px\n#include \"lvgl.h\"\n"]
    for name in args.names:
        alpha = orca_alpha(args.size) if name == "orca" else svg_alpha(name, args.size)
        assert alpha.size == (args.size, args.size) and alpha.getextrema()[1] > 200, name  # 빈 그림이 아니어야 한다
        parts.append(c_image(name, alpha))
    args.out.write_text("\n".join(parts))


if __name__ == "__main__":
    main()
