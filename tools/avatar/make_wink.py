#!/usr/bin/env python3
"""泡泡吹到最大那格（頭部圖 4）的單眼眨眼小圖。

從 assets/avatar/avatar_img.c 讀出頭部圖 4（泡泡最大、張眼）和頭部圖 5（泡泡破、閉眼），
把圖 5 畫面右邊那隻閉著的眼睛用柔邊橢圓疊到圖 4 上，只輸出有變的那一小塊
（RGB565，和頭部圖同格式），寫成 assets/avatar/avatar_wink.c。
工牌播到泡泡最大那格時，把這塊疊在頭部圖上就是眨單邊眼。

用法：python3 tools/avatar/make_wink.py [--preview out.png]
"""
import argparse
import re
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

ROOT = Path(__file__).resolve().parents[2]
SRC = ROOT / "assets/avatar/avatar_img.c"
OUT = ROOT / "assets/avatar/avatar_wink.c"
EYE_BOX = (138, 104, 208, 156)   # 畫面右邊那隻眼（頭部圖座標，237x238）
FEATHER = 3


def head(src, n):
    m = re.search(rf"avatar_head_{n} = \{{\s*\.header = \{{[^}}]*\.w = (\d+), \.h = (\d+)", src)
    w, h = int(m[1]), int(m[2])
    i = src.index(f"static const uint8_t avatar_head_{n}_map[] = {{")
    j = src.index("};", i)
    b = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]{2})", src[i:j]))
    return np.frombuffer(b, dtype="<u2").reshape(h, w).copy()


def blend(a, b, m):
    """在 RGB565 的各色階裡混合；m = 0 的地方完全等於 a。"""
    out = np.empty_like(a)
    for shift, bits in ((11, 5), (5, 6), (0, 5)):
        mask = (1 << bits) - 1
        ca = (a >> shift) & mask
        cb = (b >> shift) & mask
        c = np.rint(ca * (1 - m) + cb * m).astype(np.uint16)
        out |= (c & mask) << shift if shift else (c & mask)
    out = np.where(m <= 0, a, out)
    return out.astype(np.uint16)


def to_rgb(a):
    r = ((a >> 11) & 31) * 255 // 31
    g = ((a >> 5) & 63) * 255 // 63
    b = (a & 31) * 255 // 31
    return np.dstack([r, g, b]).astype(np.uint8)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--preview")
    args = ap.parse_args()
    src = SRC.read_text()
    a, b = head(src, 4), head(src, 5)
    assert a.shape == b.shape
    h, w = a.shape
    m = Image.new("L", (w, h), 0)
    ImageDraw.Draw(m).ellipse(EYE_BOX, fill=255)
    m = np.array(m.filter(ImageFilter.GaussianBlur(FEATHER))).astype(float) / 255
    out = blend(np.zeros_like(a) | a, b, m)
    ys, xs = np.nonzero(out != a)
    y0, y1, x0, x1 = ys.min(), ys.max() + 1, xs.min(), xs.max() + 1
    patch = out[y0:y1, x0:x1]
    ph, pw = patch.shape
    raw = patch.astype("<u2").tobytes()
    lines = []
    for k in range(0, len(raw), 24):
        lines.append("    " + ", ".join(f"0x{v:02x}" for v in raw[k:k + 24]) + ",")
    OUT.write_text(
        "// 由 tools/avatar/make_wink.py 產生：泡泡最大那格（頭部圖 4）眨畫面右邊那隻眼的小圖\n"
        '#include "lvgl.h"\n\n'
        "static const uint8_t avatar_wink_map[] = {\n" + "\n".join(lines) + "\n};\n\n"
        "const lv_image_dsc_t avatar_wink = {\n"
        f"    .header = {{ .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565, .w = {pw}, .h = {ph}, .stride = {pw * 2} }},\n"
        "    .data_size = sizeof(avatar_wink_map),\n"
        "    .data = avatar_wink_map,\n"
        "};\n"
        f"const int avatar_wink_head = 4;                 // 疊在哪一張頭部圖上\n"
        f"const int avatar_wink_xy[2] = {{ {x0}, {y0} }};   // 在頭部圖裡的位置\n"
    )
    print(f"wink patch {pw}x{ph} at ({x0},{y0}), {len(raw)} bytes -> {OUT.relative_to(ROOT)}")
    if args.preview:
        full = a.copy()
        full[y0:y1, x0:x1] = patch
        im = np.concatenate([to_rgb(a), to_rgb(full)], 1)
        Image.fromarray(im).resize((im.shape[1] * 2, im.shape[0] * 2), Image.NEAREST).save(args.preview)


if __name__ == "__main__":
    main()
