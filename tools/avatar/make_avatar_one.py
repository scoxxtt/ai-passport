#!/usr/bin/env python3
"""用「一張」頭像圖產生工牌滿版人物的全部圖（基本、閉眼、嘴微張、嘴張大、瞇眼笑、晃頭）。

用法：python3 tools/avatar/make_avatar_one.py 頭像.png [預覽.png]
      [--blink 閉眼.png] [--half 嘴微張.png] [--open 嘴張大.png] [--squint 瞇眼笑.png]
      [--head 轉頭A 轉頭B 噘嘴 小泡泡 大泡泡 泡泡破] [--egg 隱藏表情.png]
輸出：assets/avatar/avatar_img.c（變數名稱和 make_avatar.py 一樣，畫面程式不用改讀法）

* 人物佔滿狀態列以下的 240×298，頭髮左右不切到；AVG 對話框只蓋到下巴以下。
* 有用 --blink 等參數給「同一張圖改出來的表情圖」時，就用那張：先對齊原圖，
  只取跟原圖不一樣的臉部那一塊（眼睛、嘴巴、臉頰）貼回原圖，其他地方保持原圖，畫面不會抖。
* --head 給的是待機動作圖（轉頭、吹泡泡糖），整顆頭會變：用肩膀對齊原圖，只取脖子以上
  貼回原圖（身體固定），再只存頭部有變的那一塊（avatar_head_*），省空間、畫面也只重畫那塊。
* 沒給的表情由程式在原圖上畫出來：把眼睛塗成皮膚（閉眼）、畫 ∩ 形笑眼
  （瞇眼笑）、畫張嘴。座標是照 avatar-v3（1024×1024、黑底）量的，換別張圖要重量。
* 黑色背景換成介面底色；圖的下緣漸漸變暗，不會有一條切線。
* 全部共用一組 48 色調色盤（像素感），再加上原本的電子螢幕掃描線。
"""
import argparse
import numpy as np
from PIL import Image, ImageDraw, ImageFilter

from make_avatar import crt, emit   # 掃描線效果、輸出 LVGL 圖

W, H = 240, 298                 # 人物區：螢幕 240×320 扣掉上方 22px 狀態列
UI_BG = (0x05, 0x06, 0x0A)      # 賽博主題底色
SKIN = (252, 216, 189)
INK = (24, 16, 28)
COLORS = 48
CANVAS_H = 1320                 # 原圖下面補底色，讓 3:4 的裁切放得下
CROP = (122, 71, 771)           # 在畫布上取的範圍：左、上、寬（高 = 寬 × H/W）。左右剛好含住頭髮（含轉頭圖），頭頂不碰狀態列
PIVOT = (512, 760)              # 晃頭支點：下巴下方的脖子
TILTS = (-6, -3, 3, 6)
OUT = "assets/avatar/avatar_img.c"


def canvas(src):
    """原圖放在 1024×CANVAS_H 的底色畫布上；黑背景換成底色；下緣淡出。"""
    a = np.asarray(src.convert("RGB").resize((1024, 1024), Image.LANCZOS)).astype(np.float32)
    dark = Image.fromarray(((a.max(2) < 40) * 255).astype(np.uint8))
    for seed in ((0, 0), (1023, 0), (0, 1023), (1023, 1023)):
        if dark.getpixel(seed) == 255:
            ImageDraw.floodfill(dark, seed, 128)
    a[np.asarray(dark) == 128] = UI_BG
    k = np.clip((1024 - np.arange(1024)) / 140.0, 0, 1)[:, None, None]   # 最下面 140px 淡出
    a = a * k + np.array(UI_BG, np.float32) * (1 - k)
    c = np.zeros((CANVAS_H, 1024, 3), np.float32) + np.array(UI_BG, np.float32)
    c[:1024] = a
    return Image.fromarray(c.astype(np.uint8))


# ---- 表情（原圖座標）----
EYE_OPEN_L = [(322, 512), (360, 511), (420, 510), (478, 508), (484, 530), (462, 554), (420, 568),
              (370, 568), (330, 558), (314, 535)]
EYE_OPEN_R = [(584, 499), (640, 498), (700, 497), (730, 501), (724, 526), (702, 548), (650, 552),
              (604, 548), (584, 526)]
EYE_ALL_L = [(286, 497), (330, 492), (400, 490), (470, 486), (488, 496), (488, 530), (464, 556),
             (420, 570), (370, 570), (328, 560), (300, 530)]
EYE_ALL_R = [(578, 488), (640, 482), (700, 479), (738, 484), (740, 505), (726, 530), (704, 550),
             (650, 554), (602, 550), (580, 528)]
MOUTH_AREA = (498, 648, 562, 674)


def arc(d, x0, x1, y_end, y_mid, width):
    pts = [(x0 + (x1 - x0) * t, y_end + (y_mid - y_end) * (1 - (2 * t - 1) ** 2))
           for t in (i / 40 for i in range(41))]
    d.line(pts, fill=INK, width=width, joint="curve")


def blink(im):
    im = im.copy()
    d = ImageDraw.Draw(im)
    d.polygon(EYE_OPEN_L, fill=SKIN)
    d.polygon(EYE_OPEN_R, fill=SKIN)
    return im


def squint(im):
    im = im.copy()
    d = ImageDraw.Draw(im)
    d.polygon(EYE_ALL_L, fill=SKIN)
    d.polygon(EYE_ALL_R, fill=SKIN)
    arc(d, 318, 482, 550, 512, 12)      # ∩ 形笑眼
    arc(d, 588, 734, 534, 498, 12)
    d.line([(320, 550), (300, 541)], fill=INK, width=8)
    d.line([(732, 534), (752, 522)], fill=INK, width=8)
    d.rectangle(MOUTH_AREA, fill=SKIN)
    arc(d, 498, 562, 655, 674, 8)       # 微笑
    return im


def mouth(im, h):
    im = im.copy()
    d = ImageDraw.Draw(im)
    d.rectangle(MOUTH_AREA, fill=SKIN)
    cx, cy = 530, 664
    w = 22 if h < 12 else 26
    d.ellipse((cx - w, cy - h, cx + w, cy + h), fill=(120, 36, 58), outline=INK, width=6)
    if h >= 12:
        d.ellipse((cx - 14, cy + h - 16, cx + 14, cy + h - 3), fill=(232, 112, 124))
    return im


FACE_BOX = (250, 430, 800, 730)   # 表情圖只在這個範圍內取差異（眼睛、臉頰、嘴巴）


def best_shift(src, ref, r=6, rows=(100, 420)):
    """找表情圖相對原圖的位移（AI 改圖有時會整張偏幾個像素）。預設用頭髮那一區，轉頭圖用肩膀。"""
    y0, y1 = rows
    a = np.asarray(src.convert("L"), np.float32)[y0:y1, 150:870]
    b = np.asarray(ref.convert("L"), np.float32)
    best = (1e9, 0, 0)
    for dy in range(-r, r + 1):
        for dx in range(-r, r + 1):
            e = np.abs(a - b[y0 - dy:y1 - dy, 150 - dx:870 - dx]).mean()
            if e < best[0]:
                best = (e, dx, dy)
    return best[1], best[2]


def from_frame(base_c, path):
    """把一張表情圖對齊原圖，只把臉部有變的地方（羽化邊緣）貼回原圖。"""
    fr = canvas(Image.open(path))
    dx, dy = best_shift(fr, base_c)
    if dx or dy:
        fr = fr.transform(fr.size, Image.AFFINE, (1, 0, dx, 0, 1, dy), fillcolor=UI_BG)
    a = np.asarray(fr, np.int32)
    b = np.asarray(base_c, np.int32)
    d = np.abs(a - b).sum(2) > 60
    x0, y0, x1, y1 = FACE_BOX
    keep = np.zeros_like(d)
    keep[y0:y1, x0:x1] = True
    m = Image.fromarray(((d & keep) * 255).astype(np.uint8))
    m = m.filter(ImageFilter.MaxFilter(9)).filter(ImageFilter.MaxFilter(9)).filter(ImageFilter.GaussianBlur(5))
    print(f"  {path}: shift ({dx},{dy})")
    return Image.composite(fr, base_c, m)


def head_mask():
    """脖子以上（含兩側頭髮）＝1，身體＝0，邊緣羽化。"""
    yy, xx = np.mgrid[0:CANVAS_H, 0:1024]
    head = (yy < 745) | ((np.abs(xx - PIVOT[0]) > 160) & (yy < 835))
    return Image.fromarray((head * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(8))


def tilt(im, angle):
    rot = im.rotate(angle, resample=Image.BICUBIC, center=PIVOT, fillcolor=UI_BG)
    return Image.composite(rot, im, head_mask())


def from_head_frame(base_c, path):
    """待機動作圖：用肩膀對齊原圖，脖子以上用新圖、身體用原圖。"""
    fr = canvas(Image.open(path))
    dx, dy = best_shift(fr, base_c, rows=(800, 1000))
    if dx or dy:
        fr = fr.transform(fr.size, Image.AFFINE, (1, 0, dx, 0, 1, dy), fillcolor=UI_BG)
    print(f"  {path}: shift ({dx},{dy})")
    return Image.composite(fr, base_c, head_mask())


def bbox(diff, pad=2):
    ys, xs = np.where(diff)
    return (int(max(0, xs.min() - pad)), int(max(0, ys.min() - pad)),
            int(min(W, xs.max() + pad + 1)), int(min(H, ys.max() + pad + 1)))


def small(im):
    x, y, w = CROP
    return im.crop((x, y, x + w, y + w * H // W)).resize((W, H), Image.LANCZOS)


def make(src_path, preview=None, frames=None, heads=(), egg=None):
    base_c = canvas(Image.open(src_path))
    v = {"base": base_c, "blink": blink(base_c), "half": mouth(base_c, 10), "open": mouth(base_c, 20),
         "squint": squint(base_c)}
    for k, path in (frames or {}).items():
        if path:
            v[k] = from_frame(base_c, path)
    pal = small(v["base"]).quantize(COLORS, method=Image.Quantize.MEDIANCUT)

    def pix(im):
        q = small(im).quantize(palette=pal, dither=Image.Dither.NONE).convert("RGB")
        return crt(np.asarray(q))

    base, blk, half, opn = (pix(v[k]) for k in ("base", "blink", "half", "open"))
    idle = [pix(v["squint"])] + [pix(tilt(v["squint"], a)) for a in TILTS]

    head = []
    heads = list(heads) + ([egg] if egg else [])
    for path in heads:
        fr = pix(from_head_frame(base_c, path))
        hb = bbox(np.abs(fr - base).sum(2) > 40, pad=2)
        head.append((fr, hb))

    eye_diff = np.abs(blk - base).sum(2) > 30
    eyes = bbox(eye_diff)
    md = (np.abs(half - base).sum(2) > 30) | (np.abs(opn - base).sum(2) > 30)
    md[: eyes[3]] = False
    mouth_box = bbox(md)

    with open(OUT, "w") as f:
        f.write("// 由 tools/avatar/make_avatar_one.py 產生，請勿手改。\n#include \"lvgl.h\"\n\n")
        emit(f, "avatar_base", base)
        x0, y0, x1, y1 = eyes
        emit(f, "avatar_eyes_closed", blk[y0:y1, x0:x1])
        emit(f, "avatar_eyes_open", base[y0:y1, x0:x1])
        mx0, my0, mx1, my1 = mouth_box
        emit(f, "avatar_mouth_half", half[my0:my1, mx0:mx1])
        emit(f, "avatar_mouth_open", opn[my0:my1, mx0:mx1])
        emit(f, "avatar_mouth_closed", base[my0:my1, mx0:mx1])
        f.write(f"const int avatar_eyes_xy[2] = {{ {x0}, {y0} }};\n")
        f.write(f"const int avatar_mouth_xy[2] = {{ {mx0}, {my0} }};\n")
        f.write("const uint32_t avatar_bg_rgb = 0x%02X%02X%02X;\n" % UI_BG)
        f.write(f"const int avatar_w = {W}, avatar_h = {H};\n\n")
        names = []
        for i, fr in enumerate(idle):
            emit(f, f"avatar_idle_{i}", fr)
            names.append(f"&avatar_idle_{i}")
        f.write("const lv_image_dsc_t *const avatar_idle[] = { " + ", ".join(names) + " };\n")
        f.write(f"const int avatar_idle_count = {len(names)};\n")
        f.write(f"const int avatar_idle_angles[] = {{ 0, {', '.join(str(a) for a in TILTS)} }};\n\n")
        names, xy = [], []
        for i, (fr, (x0, y0, x1, y1)) in enumerate(head):
            emit(f, f"avatar_head_{i}", fr[y0:y1, x0:x1])
            names.append(f"&avatar_head_{i}")
            xy.append(f"{{ {x0}, {y0} }}")
        if names:
            f.write("const lv_image_dsc_t *const avatar_head[] = { " + ", ".join(names) + " };\n")
            f.write("const int avatar_head_xy[][2] = { " + ", ".join(xy) + " };\n")
        else:
            f.write("const lv_image_dsc_t *const avatar_head[1] = { 0 };\n")
            f.write("const int avatar_head_xy[1][2] = { { 0, 0 } };\n")
        f.write(f"const int avatar_head_count = {len(names)};\n")
        # 上下鍵隱藏表情：有 --egg 用那張；沒有就先借「泡泡破掉」那張
        egg_i = len(names) - 1 if egg else (5 if len(names) >= 6 else -1)
        f.write(f"const int avatar_egg_head = {egg_i};\n")
    print("eyes", eyes, "mouth", mouth_box)
    for i, (_, hb) in enumerate(head):
        print(f"head {i} box {hb} = {(hb[2] - hb[0]) * (hb[3] - hb[1]) * 2 // 1024} KB")

    if preview:
        frames = [base, blk, half, opn] + idle + [fr for fr, _ in head]
        s = 2
        sheet = Image.new("RGB", ((W * s + 12) * len(frames) + 12, H * s + 24), (40, 40, 48))
        for i, fr in enumerate(frames):
            im = Image.fromarray(np.clip(fr, 0, 255).astype(np.uint8)).resize((W * s, H * s), Image.NEAREST)
            sheet.paste(im, (12 + i * (W * s + 12), 12))
        sheet.save(preview)


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("src")
    ap.add_argument("preview", nargs="?")
    for k in ("blink", "half", "open", "squint"):
        ap.add_argument("--" + k)
    ap.add_argument("--head", nargs="*", default=[])
    ap.add_argument("--egg")
    o = ap.parse_args()
    make(o.src, o.preview, {k: getattr(o, k) for k in ("blink", "half", "open", "squint")}, o.head, o.egg)
