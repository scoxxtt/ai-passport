#!/usr/bin/env python3
"""回答時跟著換的表情（開心、驚訝、思考／冷淡、眨眼），寫成 assets/avatar/avatar_mood.c。

每種表情存兩小塊：眼睛那塊、嘴巴那塊（只存跟基本圖不一樣的範圍），工牌回答時疊在基本圖上。
做法跟 make_avatar_one.py 一樣（同一個畫布、同一組 48 色調色盤、同樣的掃描線），所以疊上去沒有接縫。

  開心        scott 用 Gemini 改的圖：兩眼閉、微笑
  驚訝        程式畫：眼睛放大一點、嘴巴小 o
  思考／冷淡  scott 用 Gemini 改的圖：兩眼閉、嘴抿平
  眨眼        scott 用 Gemini 改的圖，但睜著的那隻眼換回原圖（Gemini 畫的眼睛太圓、少了半瞇的感覺）
              只取畫面左邊那隻閉著的眼睛和微笑

Gemini 的圖跟原圖位置完全一樣（已檢查沒位移），只取「跟原圖差很多」的地方（眼睛、嘴巴），
頭髮、耳機、脖子都保持原圖。

用法：python3 tools/avatar/make_mood.py 原圖-基底avatar-v3.png 開心.webp 思考冷淡.webp 眨眼.webp [--preview 預覽.png]
"""
import argparse
from pathlib import Path

import numpy as np
from PIL import Image, ImageChops, ImageDraw, ImageFilter

import make_avatar_one as m
from make_avatar import emit

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "assets/avatar/avatar_mood.c"

# 原圖（1024 畫布）座標：左眼、右眼（畫面上的左右）、嘴巴，只在這些範圍裡找差異
EYE_L, EYE_R, MOUTH = (255, 385, 525, 600), (535, 385, 885, 600), (355, 560, 610, 690)
NAMES = ["happy", "surprised", "think", "wink"]   # 順序 = 韌體的 mood 1～4


def region(base, src, box):
    diff = np.asarray(ImageChops.difference(base, src).convert("L")) > 45
    x0, y0, x1, y1 = box
    r = np.zeros(diff.shape, np.uint8)
    r[y0:y1, x0:x1] = diff[y0:y1, x0:x1] * 255
    mk = Image.fromarray(r).filter(ImageFilter.MaxFilter(15)).filter(ImageFilter.MaxFilter(9))
    return mk.filter(ImageFilter.GaussianBlur(4))


def patch(base, src, boxes):
    mk = Image.new("L", base.size, 0)
    for b in boxes:
        mk = ImageChops.lighter(mk, region(base, src, b))
    return Image.composite(src, base, mk)


def poly_mask(size, pts, grow=0, blur=3):
    mk = Image.new("L", size, 0)
    ImageDraw.Draw(mk).polygon(pts, fill=255)
    if grow:
        mk = mk.filter(ImageFilter.MaxFilter(grow))
    return mk.filter(ImageFilter.GaussianBlur(blur)) if blur else mk


def surprised(im, k=1.16):
    out = im.copy()
    for pts in (m.EYE_ALL_L, m.EYE_ALL_R):
        xs = [p[0] for p in pts]
        ys = [p[1] for p in pts]
        cx, cy = (min(xs) + max(xs)) / 2, (min(ys) + max(ys)) / 2
        big = im.resize((int(im.width * k), int(im.height * k)), Image.LANCZOS)
        ox, oy = int(cx * k - cx), int(cy * k - cy)
        big = big.crop((ox, oy, ox + im.width, oy + im.height))
        sp = [(cx + (x - cx) * k, cy + (y - cy) * k) for x, y in pts]
        out = Image.composite(big, out, poly_mask(im.size, sp, grow=9, blur=4))
    d = ImageDraw.Draw(out)
    d.rectangle(m.MOUTH_AREA, fill=m.SKIN)
    d.ellipse((530 - 13, 664 - 12, 530 + 13, 664 + 14), fill=(120, 36, 58), outline=m.INK, width=6)
    return out


def bbox(mask, pad=1):
    ys, xs = np.nonzero(mask)
    return (max(0, xs.min() - pad), max(0, ys.min() - pad), min(m.W, xs.max() + pad + 1), min(m.H, ys.max() + pad + 1))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("base")
    ap.add_argument("happy")
    ap.add_argument("think")
    ap.add_argument("wink")
    ap.add_argument("--preview")
    a = ap.parse_args()
    base = m.canvas(Image.open(a.base))
    load = lambda p: m.canvas(Image.open(p))
    faces = [
        patch(base, load(a.happy), [EYE_L, EYE_R, MOUTH]),
        surprised(base),
        patch(base, load(a.think), [EYE_L, EYE_R, MOUTH]),
        patch(base, load(a.wink), [EYE_L, MOUTH]),   # 睜著那隻（畫面右邊）保持原圖
    ]
    pal = m.small(base).quantize(m.COLORS, method=Image.Quantize.MEDIANCUT)

    def pix(im):
        q = m.small(im).quantize(palette=pal, dither=Image.Dither.NONE).convert("RGB")
        return m.crt(np.asarray(q))

    b = pix(base)
    split = 165   # 畫面座標：這條線以上是眼睛那塊，以下是嘴巴那塊
    total = 0
    with open(OUT, "w") as f:
        f.write("// 由 tools/avatar/make_mood.py 產生，請勿手改。回答時的表情：眼睛、嘴巴各一小塊，疊在 avatar_base 上\n")
        f.write('#include "lvgl.h"\n\n')
        eyes_xy, mouth_xy = [], []
        for name, im in zip(NAMES, faces):
            fr = pix(im)
            diff = np.abs(fr - b).sum(2) > 30
            top, bot = diff.copy(), diff.copy()
            top[split:] = False
            bot[:split] = False
            for part, mk, xy in (("eyes", top, eyes_xy), ("mouth", bot, mouth_xy)):
                x0, y0, x1, y1 = bbox(mk)
                emit(f, f"avatar_mood_{name}_{part}", fr[y0:y1, x0:x1])
                xy.append(f"{{ {x0}, {y0} }}")
                total += (x1 - x0) * (y1 - y0) * 2
                print(f"{name} {part}: {x1 - x0}x{y1 - y0} at ({x0},{y0})")
        for part, xy in (("eyes", eyes_xy), ("mouth", mouth_xy)):
            f.write(f"const lv_image_dsc_t *const avatar_mood_{part}[] = {{ "
                    + ", ".join(f"&avatar_mood_{n}_{part}" for n in NAMES) + " };\n")
            f.write(f"const int avatar_mood_{part}_xy[][2] = {{ " + ", ".join(xy) + " };\n")
        f.write(f"const int avatar_mood_count = {len(NAMES)};\n")
    print(f"total {total // 1024} KB -> {OUT.relative_to(ROOT)}")

    if a.preview:
        tiles = [b] + [pix(im) for im in faces]
        s = 2
        sheet = Image.new("RGB", ((m.W * s + 8) * len(tiles), m.H * s), (40, 40, 48))
        for i, t in enumerate(tiles):
            sheet.paste(Image.fromarray(np.clip(t, 0, 255).astype(np.uint8)).resize((m.W * s, m.H * s), Image.NEAREST),
                        (i * (m.W * s + 8), 0))
        sheet.save(a.preview)


if __name__ == "__main__":
    main()
