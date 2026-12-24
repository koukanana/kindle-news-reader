#!/usr/bin/env python3
"""生成《新闻》的 Kindle 封面（icon.png）：600x900（Kindle 标准 2:3 封面），黑白墨水屏风格。

用法：python3 tools/make_cover.py [输出路径，默认 package/newsreader/icon.png]
依赖：Pillow，字体取自 fonts/noto 的 Noto Sans SC（SIL OFL 1.1）。
绘制在 2x 超采样画布上完成，再缩小到 600x900 抗锯齿。
"""
import os
import sys

from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FONT_BOLD = os.path.join(ROOT, "fonts", "noto", "NotoSansSC-Bold.otf")
FONT_REG = os.path.join(ROOT, "fonts", "noto", "NotoSansSC-Regular.otf")

W, H = 600, 900
S = 2  # 超采样倍数

INK = (13, 13, 13)
DARK = (17, 17, 17)
GRAY_TEXT = (70, 70, 70)
LIGHT_TEXT = (140, 140, 140)
FRAME = (200, 200, 200)
FOLD = (178, 178, 178)


def sc(*vals):
    return tuple(int(round(v * S)) for v in vals)


def draw_logo(d):
    """Logo：黑色圆角方块里一张带折角的报纸（报头、配图、栏线）。坐标均为 600x900 设计单位。"""
    lx, ly, lw, lh, lr = 184, 190, 232, 232, 56
    d.rounded_rectangle(sc(lx, ly, lx + lw, ly + lh), radius=lr * S, fill=DARK)

    # 报纸页（右上角折角）
    px0, py0, px1, py1, fold = 232, 232, 368, 368, 34
    d.polygon(
        [sc(px0, py0), sc(px1 - fold, py0), sc(px1, py0 + fold), sc(px1, py1), sc(px0, py1)],
        fill=(255, 255, 255),
    )
    d.polygon([sc(px1 - fold, py0), sc(px1, py0 + fold), sc(px1 - fold, py0 + fold)], fill=FOLD)

    # 报头
    d.rounded_rectangle(sc(250, 252, 322, 272), radius=3 * S, fill=INK)
    # 配图块
    d.rounded_rectangle(sc(250, 286, 292, 338), radius=4 * S, fill=INK)
    # 白点（图片里的“太阳”，缩小后仍可辨认）
    d.ellipse(sc(268, 296, 282, 310), fill=(255, 255, 255))
    # 右侧栏线
    for y, xe in ((286, 350), (302, 350), (318, 350), (334, 330)):
        d.rounded_rectangle(sc(300, y, xe, y + 7), radius=3 * S, fill=INK)
    # 底部通栏线
    d.rounded_rectangle(sc(250, 350, 350, 357), radius=3 * S, fill=INK)


def draw_tracked(d, text, font, y_center, tracking, fill, anchor_center_x=300):
    """逐字绘制以实现字距（tracking 为设计单位）。"""
    widths = [d.textlength(ch, font=font) / S for ch in text]
    total = sum(widths) + tracking * (len(text) - 1)
    x = anchor_center_x - total / 2.0
    for ch, w in zip(text, widths):
        d.text((x * S, y_center * S), ch, font=font, fill=fill, anchor="lm")
        x += w + tracking


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "package", "newsreader", "icon.png")
    img = Image.new("RGB", (W * S, H * S), (255, 255, 255))
    d = ImageDraw.Draw(img)

    # 细边框，让白色封面在书库白底上仍是一张“书封”
    d.rectangle(sc(16, 16, W - 16, H - 16), outline=FRAME, width=2 * S)

    # 顶部小标
    f_top = ImageFont.truetype(FONT_REG, 19 * S)
    draw_tracked(d, "KINDLE NEWS READER", f_top, 112, 5.5, LIGHT_TEXT)

    # Logo
    draw_logo(d)

    # 标题「新闻」
    f_title = ImageFont.truetype(FONT_BOLD, 132 * S)
    draw_tracked(d, "新闻", f_title, 556, 20, INK)

    # 分隔短线
    d.rounded_rectangle(sc(270, 650, 330, 653), radius=1 * S, fill=(170, 170, 170))

    # 副标题
    f_sub = ImageFont.truetype(FONT_REG, 33 * S)
    draw_tracked(d, "腾讯新闻 · 今日头条", f_sub, 700, 1, GRAY_TEXT)

    # 底部说明
    f_bot = ImageFont.truetype(FONT_REG, 23 * S)
    draw_tracked(d, "51 个新闻板块 · 离线可读", f_bot, 836, 1, LIGHT_TEXT)

    out_img = img.resize((W, H), Image.LANCZOS)
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    out_img.save(out, "PNG", optimize=True)
    print("已生成封面：%s (%dx%d, %d 字节)" % (out, W, H, os.path.getsize(out)))


if __name__ == "__main__":
    main()
