#!/usr/bin/env python3
"""把 4 張頭像（基本、閉眼、嘴微張、嘴張大）轉成工牌用的 LVGL RGB565 圖。

用法：python3 tools/avatar/make_avatar.py base.png blink.png half.png open.png
輸出：assets/avatar/avatar_img.c

做法：基本圖整張存；閉眼、嘴巴只存「跟基本圖不同的那一塊」，播放時疊在上面，
這樣每次換表情只要重畫一小塊螢幕，也省快閃記憶體。
"""
import sys
import numpy as np
from PIL import Image

SIZE = 140                 # 螢幕上頭像大小（px）
CROP = (157, 40, 710)      # 在 1024×1024 原圖上取的正方形：左、上、邊長
OUT = "assets/avatar/avatar_img.c"


def load(path):
    im = Image.open(path).convert("RGB")
    if im.size != (1024, 1024):
        im = im.resize((1024, 1024), Image.LANCZOS)
    x, y, s = CROP
    im = im.crop((x, y, x + s, y + s)).resize((SIZE, SIZE), Image.LANCZOS)
    return np.asarray(im).astype(np.int32)


def bbox(diff, pad=2):
    ys, xs = np.where(diff)
    x0, x1 = max(0, xs.min() - pad), min(SIZE, xs.max() + pad + 1)
    y0, y1 = max(0, ys.min() - pad), min(SIZE, ys.max() + pad + 1)
    return x0, y0, x1, y1


def rgb565(a):
    r, g, b = a[..., 0], a[..., 1], a[..., 2]
    v = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
    return v.astype(np.uint16)


def emit(f, name, arr):
    h, w = arr.shape[:2]
    data = rgb565(arr).astype("<u2").tobytes()
    f.write(f"static const uint8_t {name}_map[] = {{\n")
    for i in range(0, len(data), 24):
        f.write("    " + ", ".join(f"0x{b:02x}" for b in data[i:i + 24]) + ",\n")
    f.write("};\n")
    f.write(f"const lv_image_dsc_t {name} = {{\n"
            f"    .header = {{ .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565,"
            f" .w = {w}, .h = {h}, .stride = {w * 2} }},\n"
            f"    .data_size = sizeof({name}_map),\n"
            f"    .data = {name}_map,\n}};\n\n")


def main():
    base, blink, half, opn = (load(p) for p in sys.argv[1:5])
    eyes = bbox(np.abs(blink - base).sum(2) > 60)
    mouth_diff = (np.abs(half - base).sum(2) > 60) | (np.abs(opn - base).sum(2) > 60)
    # 只看下半張臉，避開頭髮的雜訊
    mouth_diff[: int(SIZE * 0.6)] = False
    mouth = bbox(mouth_diff)
    bg = base[2:8, 2:8].reshape(-1, 3).mean(0).astype(int)

    with open(OUT, "w") as f:
        f.write("// 由 tools/avatar/make_avatar.py 產生，請勿手改。\n#include \"lvgl.h\"\n\n")
        emit(f, "avatar_base", base)
        x0, y0, x1, y1 = eyes
        emit(f, "avatar_eyes_closed", blink[y0:y1, x0:x1])
        mx0, my0, mx1, my1 = mouth
        emit(f, "avatar_mouth_half", half[my0:my1, mx0:mx1])
        emit(f, "avatar_mouth_open", opn[my0:my1, mx0:mx1])
        emit(f, "avatar_mouth_closed", base[my0:my1, mx0:mx1])
        emit(f, "avatar_eyes_open", base[y0:y1, x0:x1])
        f.write(f"const int avatar_eyes_xy[2] = {{ {x0}, {y0} }};\n")
        f.write(f"const int avatar_mouth_xy[2] = {{ {mx0}, {my0} }};\n")
        f.write(f"const uint32_t avatar_bg_rgb = 0x{bg[0]:02X}{bg[1]:02X}{bg[2]:02X};\n")
    print("eyes", eyes, "mouth", mouth, "bg", bg)


if __name__ == "__main__":
    main()
