#!/usr/bin/env python3
"""好感度愛心小圖（9x8，RGB565A8，透明底），寫成 assets/avatar/avatar_hearts.c。

  avatar_heart_lock     拿到的心：頭髮的粉色（從人物圖取樣），永久
  avatar_heart_part[k]  還沒拿到的心：青藍色外框，裡面從下往上填 k 列淡粉（k = 0 就是空心）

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
LOCK, LIGHT, CYAN = (0xF0, 0x85, 0xA8), (0xF7, 0xC2, 0xD6), (0x00, 0xF0, 0xFF)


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
        names = []
        for k in range(H + 1):
            n = f"avatar_heart_part_{k}"
            emit(f, n, image(lambda r, c, k=k: CYAN if edge(r, c) else (LIGHT if r >= H - k else None)))
            names.append("&" + n)
        f.write("const lv_image_dsc_t *const avatar_heart_part[] = { " + ", ".join(names) + " };\n")
        f.write(f"const int avatar_heart_w = {W}, avatar_heart_h = {H};\n")
    print("->", OUT.relative_to(ROOT))


if __name__ == "__main__":
    main()
