#!/usr/bin/env python3
"""晞亞的眼鏡（金色細框、黑色膠框），寫成 assets/avatar/avatar_glasses.c。

scott 用 Gemini 在基底圖 avatar-v3 上畫了兩種眼鏡（位置跟原圖一樣）。這裡只取「鏡框」：
跟原圖差很多的地方當成不透明，眼睛本身（鏡片後面）一律透明，
所以眨眼、表情換眼睛時，鏡框疊在最上面、眼睛照樣會動。

每種眼鏡存 5 小塊（RGB565A8，透明底）：
  [0] 正面（基本圖、瞇眼笑、噘嘴、吹泡泡都用這塊）
  [1..4] 待機晃頭 -6°, -3°, +3°, +6°（跟 avatar_idle[1..4] 同一個支點轉）

用法：python3 tools/avatar/make_glasses.py 原圖-基底avatar-v3.png 金框.webp 黑框.webp [--preview 預覽.png]
"""
import argparse
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

import make_avatar_one as m
from make_avatar import rgb565

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "assets/avatar/avatar_glasses.c"
NAMES = ["gold", "black"]          # 順序 = 韌體的眼鏡狀態 1、2（0 = 不戴）
BOX = (200, 380, 830, 650)         # 原圖上只在這個範圍裡找鏡框


def eye_hole():
    """兩隻眼睛（鏡片後面）＝透明，稍微放大一點，邊緣羽化。"""
    mk = Image.new("L", (1024, m.CANVAS_H), 0)
    d = ImageDraw.Draw(mk)
    d.polygon(m.EYE_ALL_L, fill=255)
    d.polygon(m.EYE_ALL_R, fill=255)
    return np.asarray(mk.filter(ImageFilter.MaxFilter(7)).filter(ImageFilter.GaussianBlur(2)), np.float32) / 255


def frame_rgba(base_c, path):
    g = m.canvas(Image.open(path))
    dx, dy = m.best_shift(g, base_c)
    if dx or dy:
        g = g.transform(g.size, Image.AFFINE, (1, 0, dx, 0, 1, dy), fillcolor=m.UI_BG)
    print(f"  {path}: shift ({dx},{dy})")
    d = np.abs(np.asarray(g, np.float32) - np.asarray(base_c, np.float32)).sum(2)
    a = np.clip((d - 50) / 90, 0, 1)
    keep = np.zeros_like(a)
    x0, y0, x1, y1 = BOX
    keep[y0:y1, x0:x1] = 1
    a = a * keep * (1 - eye_hole())
    al = Image.fromarray((a * 255).astype(np.uint8)).filter(ImageFilter.MaxFilter(3)).filter(ImageFilter.GaussianBlur(1))
    rgba = g.convert("RGBA")
    rgba.putalpha(al)
    return rgba


def small_rgba(im):
    x, y, w = m.CROP
    return im.crop((x, y, x + w, y + w * m.H // m.W)).resize((m.W, m.H), Image.LANCZOS)


def pieces(rgba):
    out = []
    for ang in (0,) + tuple(m.TILTS):
        r = rgba if ang == 0 else rgba.rotate(ang, resample=Image.BICUBIC, center=m.PIVOT)
        s = np.asarray(small_rgba(r)).astype(np.int32)
        rgb, al = m.crt(s[..., :3]), s[..., 3]
        al = np.where(al < 24, 0, al)
        ys, xs = np.nonzero(al)
        x0, y0, x1, y1 = xs.min(), ys.min(), xs.max() + 1, ys.max() + 1
        out.append((rgb[y0:y1, x0:x1], al[y0:y1, x0:x1], (int(x0), int(y0))))
    return out


def emit_a8(f, name, rgb, al):
    h, w = al.shape
    data = rgb565(rgb).astype("<u2").tobytes() + al.astype(np.uint8).tobytes()
    f.write(f"static const uint8_t {name}_map[] = {{\n")
    for i in range(0, len(data), 24):
        f.write("    " + ", ".join(f"0x{b:02x}" for b in data[i:i + 24]) + ",\n")
    f.write("};\n")
    f.write(f"const lv_image_dsc_t {name} = {{\n"
            f"    .header = {{ .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565A8,"
            f" .w = {w}, .h = {h}, .stride = {w * 2} }},\n"
            f"    .data_size = sizeof({name}_map),\n"
            f"    .data = {name}_map,\n}};\n\n")
    return len(data)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("base")
    ap.add_argument("styles", nargs=2)
    ap.add_argument("--preview")
    o = ap.parse_args()
    base_c = m.canvas(Image.open(o.base))
    sets = [pieces(frame_rgba(base_c, p)) for p in o.styles]
    total = 0
    with open(OUT, "w") as f:
        f.write("// 由 tools/avatar/make_glasses.py 產生，請勿手改。晞亞的眼鏡：鏡框小圖（透明底），疊在人物最上層\n")
        f.write("#include \"lvgl.h\"\n\n")
        refs, xy = [], []
        for name, ps in zip(NAMES, sets):
            row, rxy = [], []
            for i, (rgb, al, (x, y)) in enumerate(ps):
                total += emit_a8(f, f"avatar_glasses_{name}_{i}", rgb, al)
                row.append(f"&avatar_glasses_{name}_{i}")
                rxy.append(f"{{ {x}, {y} }}")
            refs.append("{ " + ", ".join(row) + " }")
            xy.append("{ " + ", ".join(rxy) + " }")
        f.write(f"const int avatar_glasses_count = {len(sets)};\n")
        f.write(f"const int avatar_glasses_frames = {len(sets[0])};\n")
        f.write("const lv_image_dsc_t *const avatar_glasses[][5] = { " + ", ".join(refs) + " };\n")
        f.write("const int avatar_glasses_xy[][5][2] = { " + ", ".join(xy) + " };\n")
    print(f"wrote {OUT} ({total // 1024} KB)")
    if o.preview:
        preview(base_c, sets, o.preview)


def preview(base_c, sets, path):
    """基本圖、閉眼、晃頭 -6°/+6° 各疊一次，給 Claude 檢查對齊用。"""
    pal = m.small(base_c).quantize(m.COLORS, method=Image.Quantize.MEDIANCUT)

    def pix(im):
        return m.crt(np.asarray(m.small(im).quantize(palette=pal, dither=Image.Dither.NONE).convert("RGB")))

    squint = m.squint(base_c)
    bases = [(pix(base_c), 0), (pix(m.blink(base_c)), 0), (pix(m.tilt(squint, m.TILTS[0])), 1), (pix(m.tilt(squint, m.TILTS[-1])), 4)]
    tiles = []
    for ps in sets:
        for fr, k in bases:
            out = fr.astype(np.float32).copy()
            rgb, al, (x, y) = ps[k]
            h, w = al.shape
            a = (al / 255.0)[..., None]
            out[y:y + h, x:x + w] = rgb * a + out[y:y + h, x:x + w] * (1 - a)
            tiles.append(Image.fromarray(np.clip(out, 0, 255).astype(np.uint8)).resize((m.W * 2, m.H * 2), Image.NEAREST))
    sheet = Image.new("RGB", (len(bases) * (m.W * 2 + 8) + 8, len(sets) * (m.H * 2 + 8) + 8), (40, 40, 48))
    for i, t in enumerate(tiles):
        sheet.paste(t, (8 + (i % len(bases)) * (m.W * 2 + 8), 8 + (i // len(bases)) * (m.H * 2 + 8)))
    sheet.save(path)


if __name__ == "__main__":
    main()
