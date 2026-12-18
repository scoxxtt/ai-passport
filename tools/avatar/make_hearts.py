#!/usr/bin/env python3
"""好感度愛心小圖（9x8，RGB565A8，透明底），寫成 assets/avatar/avatar_hearts.c。

  avatar_heart_lock     拿到的心：頭髮的粉色（從人物圖取樣），永久
  avatar_heart_part[k]  還沒拿到的心：青藍色外框，裡面從下往上填 k 列淡粉（k = 0 就是空心）
  avatar_heart_part_y[k] 同上，黃色外框（冒險）
  avatar_heart_part_p[k] 同上，粉紅外框、深粉填色（劇情模式）

用法：python3 tools/avatar/make_hearts.py
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "assets/avatar/avatar_hearts.c"
HEART = [".##...##.",
         "####.####",
         "#########",
         "#########",
         ".#######.",
         "..#####..",
         "...###...",
         "....#...."]
W, H = 9, 8
LOCK, LIGHT, CYAN, YELLOW = (0xF0, 0x85, 0xA8), (0xF7, 0xC2, 0xD6), (0x00, 0xF0, 0xFF), (0xFC, 0xEE, 0x0A)
PINK, DEEP = (0xEE, 0xAE, 0xD8), (0xFF, 0x4F, 0x9A)   # 跟網頁劇情模式一樣：外框粉紅，裡面填深一點的粉紅


def is_h(r, c):
    return 0 <= r < H and 0 <= c < W and HEART[r][c] == "#"


def rgb565(c):
    r, g, b = c
    return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)


def image(color_at):
    px, alpha = bytearray(), bytearray()
    for r in range(H):
        for c in range(W):
            col = color_at(r, c) if is_h(r, c) else None
            v = rgb565(col) if col else 0
            px += bytes((v & 255, v >> 8))
            alpha.append(255 if col else 0)
    return bytes(px + alpha)


def edge(r, c):
    return not (is_h(r - 1, c) and is_h(r + 1, c) and is_h(r, c - 1) and is_h(r, c + 1))


def emit(f, name, data):
    f.write(f"static const uint8_t {name}_map[] = {{\n")
    for i in range(0, len(data), 24):
        f.write("    " + ", ".join(f"0x{b:02x}" for b in data[i:i + 24]) + ",\n")
    f.write("};\n")
    f.write(f"const lv_image_dsc_t {name} = {{\n"
            f"    .header = {{ .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565A8,"
            f" .w = {W}, .h = {H}, .stride = {W * 2} }},\n"
            f"    .data_size = sizeof({name}_map),\n"
            f"    .data = {name}_map,\n}};\n\n")


def main():
    with open(OUT, "w") as f:
        f.write("// 由 tools/avatar/make_hearts.py 產生，請勿手改。好感度愛心（9x8，透明底）\n#include \"lvgl.h\"\n\n")
        emit(f, "avatar_heart_lock", image(lambda r, c: LOCK))
        for suffix, line, fill in (("", CYAN, LIGHT), ("_y", YELLOW, LIGHT), ("_p", PINK, DEEP)):
            names = []
            for k in range(H + 1):
                n = f"avatar_heart_part{suffix}_{k}"
                emit(f, n, image(lambda r, c, k=k, line=line, fill=fill: line if edge(r, c) else (fill if r >= H - k else None)))
                names.append("&" + n)
            f.write(f"const lv_image_dsc_t *const avatar_heart_part{suffix}[] = {{ " + ", ".join(names) + " };\n")
        f.write(f"const int avatar_heart_w = {W}, avatar_heart_h = {H};\n")
    print("->", OUT.relative_to(ROOT))


if __name__ == "__main__":
    main()
