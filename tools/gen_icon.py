#!/usr/bin/env python3
"""生成"静"字应用图标：蓝色圆角矩形 + 白色静字。"""
import os
import sys

from PIL import Image, ImageDraw, ImageFont

try:
    sys.stdout.reconfigure(encoding="utf-8")
except Exception:
    pass

SIZE = 1024
BLUE = (47, 107, 255, 255)
RADIUS = int(SIZE * 0.225)

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

FONT_CANDIDATES = [
    r"C:\Windows\Fonts\msyhbd.ttc",
    r"C:\Windows\Fonts\msyh.ttc",
    "/System/Library/Fonts/PingFang.ttc",
    "/System/Library/Fonts/STHeiti Medium.ttc",
    "/System/Library/Fonts/Hiragino Sans GB.ttc",
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Bold.ttc",
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/opentype/noto/NotoSansCJKsc-Bold.otf",
    "/usr/share/fonts/truetype/noto/NotoSansCJK-Bold.ttc",
]


def load_font(size):
    for path in FONT_CANDIDATES:
        if not os.path.exists(path):
            continue
        try:
            return ImageFont.truetype(path, size)
        except OSError:
            continue
    raise SystemExit("未找到可用的中文字体")


def draw_centered_text(img, text, font, fill):
    draw = ImageDraw.Draw(img)
    left, top, right, bottom = draw.textbbox((0, 0), text, font=font)
    x = (img.width - (right - left)) / 2 - left
    y = (img.height - (bottom - top)) / 2 - top
    draw.text((x, y), text, font=font, fill=fill)


def rounded_icon():
    mask = Image.new("L", (SIZE, SIZE), 0)
    ImageDraw.Draw(mask).rounded_rectangle(
        [0, 0, SIZE - 1, SIZE - 1], radius=RADIUS, fill=255
    )
    icon = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 0))
    icon.paste(Image.new("RGBA", (SIZE, SIZE), BLUE), (0, 0), mask)
    draw_centered_text(icon, "静", load_font(int(SIZE * 0.56)), (255, 255, 255, 255))
    return icon


def foreground():
    img = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 0))
    draw_centered_text(img, "静", load_font(int(SIZE * 0.40)), (255, 255, 255, 255))
    return img


def main():
    assets = os.path.join(ROOT, "flutter_app", "assets")
    qt_res = os.path.join(ROOT, "windows_qt", "resources")
    os.makedirs(assets, exist_ok=True)
    os.makedirs(qt_res, exist_ok=True)

    icon = rounded_icon()
    icon.save(os.path.join(assets, "icon.png"))
    foreground().save(os.path.join(assets, "icon_foreground.png"))
    icon.save(
        os.path.join(qt_res, "app.ico"),
        sizes=[(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)],
    )
    print("图标已生成")


if __name__ == "__main__":
    main()
