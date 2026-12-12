#!/usr/bin/env python3
"""把頭像（基本、閉眼、嘴微張、嘴張大、瞇眼笑）轉成工牌用的 LVGL RGB565 圖。

用法：python3 tools/avatar/make_avatar.py base.png blink.png half.png open.png [squint.png]
有第 5 張（瞇眼笑）時，另外產生待機晃頭的整張圖：用程式把頭以脖子為支點
左右轉 3°、6°（身體不動），所以每一格都對得很準。
輸出：assets/avatar/avatar_img.c

做法：基本圖整張存；閉眼、嘴巴只存「跟基本圖不同的那一塊」，播放時疊在上面，
這樣每次換表情只要重畫一小塊螢幕，也省快閃記憶體。
"""
import sys
import numpy as np
from PIL import Image, ImageFilter

SIZE = 140                 # 螢幕上頭像大小（px）
CROP = (92, 36, 840)      # 在 1024×1024 原圖上取的正方形：左、上、邊長
PIVOT = (512, 790)         # 晃頭的支點（原圖座標，大約在下巴下方的脖子）
TILTS = (-6, -3, 3, 6)     # 晃頭角度（度，正值＝往畫面左邊歪）
OUT = "assets/avatar/avatar_img.c"


def open1024(path):
    im = Image.open(path).convert("RGB")
    if im.size != (1024, 1024):
        im = im.resize((1024, 1024), Image.LANCZOS)
    return im


# 電子螢幕格柵：每隔一列變暗（掃描線），每 3 欄稍微變暗（像素格），整體略帶青色。
# 所有圖用同一套格柵（依頭像內的座標），疊上去的眼睛／嘴巴小圖才不會對不齊。
CRT_ROW = 0.62      # 暗列亮度
CRT_COL = 0.88      # 暗欄亮度
CRT_TINT = (0.96, 1.0, 1.04)


def crt(arr):
    a = arr.astype(np.float32)
    yy, xx = np.mgrid[0:a.shape[0], 0:a.shape[1]]
    k = np.where(yy % 2 == 1, CRT_ROW, 1.0) * np.where(xx % 3 == 2, CRT_COL, 1.0)
    a = a * k[..., None] * np.array(CRT_TINT)[None, None, :]
    return np.clip(a, 0, 255).astype(np.int32)


def shrink(im):
    x, y, s = CROP
    im = im.crop((x, y, x + s, y + s)).resize((SIZE, SIZE), Image.LANCZOS)
    return crt(np.asarray(im))


def tilt(im, angle, bg):
    """只轉頭：頭和兩側髮尾跟著轉，脖子以下的身體不動，交界處柔和混合。"""
    rot = im.rotate(angle, resample=Image.BICUBIC, center=PIVOT, fillcolor=tuple(bg))
    yy, xx = np.mgrid[0:1024, 0:1024]
    head = (yy < 780) | ((np.abs(xx - PIVOT[0]) > 190) & (yy < 845))
    mask = Image.fromarray((head * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(8))
    return Image.composite(rot, im, mask)


def load(path):
    return shrink(open1024(path))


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
    squint_src = open1024(sys.argv[5]) if len(sys.argv) > 5 else None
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
        # 待機晃頭：[0]=正面瞇眼笑，其餘依 TILTS 順序
        frames = []
        if squint_src is not None:
            bg_full = np.asarray(squint_src)[4:20, 4:20].reshape(-1, 3).mean(0).astype(int)
            f.write("\n")
            emit(f, "avatar_idle_0", shrink(squint_src))
            frames.append("avatar_idle_0")
            for i, a in enumerate(TILTS):
                nm = f"avatar_idle_{i + 1}"
                emit(f, nm, shrink(tilt(squint_src, a, bg_full)))
                frames.append(nm)
        f.write("const lv_image_dsc_t *const avatar_idle[] = { " + ", ".join(f"&{n}" for n in frames) +
                (" " if frames else "NULL ") + "};\n")
        f.write(f"const int avatar_idle_count = {len(frames)};\n")
        f.write(f"const int avatar_idle_angles[] = {{ 0, {', '.join(str(a) for a in TILTS)} }};\n")
    print("eyes", eyes, "mouth", mouth, "bg", bg)


if __name__ == "__main__":
    main()
