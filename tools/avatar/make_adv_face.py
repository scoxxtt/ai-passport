#!/usr/bin/env python3
"""v36：冒險畫面 HP 條旁的晞亞小頭像。從對話頁的人物圖（assets/avatar/avatar_img.c 的 avatar_base）裁頭、縮成 22×22。
寫出 assets/avatar/adv_face.c（工牌用的 RGB565）和網頁版 game.html 裡 ADV_FACE 那一行（PNG data URL）。
用法：python tools/avatar/make_adv_face.py
"""
import base64, io, os, re
from PIL import Image

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
SRC = os.path.join(ROOT, "assets", "avatar", "avatar_img.c")
OUT_C = os.path.join(ROOT, "assets", "avatar", "adv_face.c")
GAME = os.path.join(ROOT, "tools", "passport-relay", "web", "game.html")
S = 22
CROP = (30, 20, 210, 200)   # 頭（含頭髮）在 240×298 人物圖裡的範圍

text = open(SRC, encoding="utf-8").read()
m = re.search(r"static const uint8_t avatar_base_map\[\] = \{(.*?)\};", text, re.S)
raw = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]{2})", m.group(1)))
d = re.search(r"lv_image_dsc_t avatar_base = \{\s*\.header = \{[^}]*\.cf = LV_COLOR_FORMAT_(\w+), \.w = (\d+), \.h = (\d+)", text)
cf, w, h = d.group(1), int(d.group(2)), int(d.group(3))
im = Image.new("RGB", (w, h))
px = im.load()
for y in range(h):
    for x in range(w):
        v = raw[(y * w + x) * 2] | raw[(y * w + x) * 2 + 1] << 8
        px[x, y] = (((v >> 11) & 31) * 255 // 31, ((v >> 5) & 63) * 255 // 63, (v & 31) * 255 // 31)
face = im.crop(CROP).resize((S, S), Image.LANCZOS)

vals = []
for y in range(S):
    for x in range(S):
        r, g, b = face.getpixel((x, y))
        vals.append(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3))
with open(OUT_C, "w", encoding="utf-8") as f:
    f.write("// 由 tools/avatar/make_adv_face.py 從 avatar_base 產生，請勿手改。冒險畫面 HP 條旁的晞亞小頭像（RGB565）。\n")
    f.write("#include <stdint.h>\n\n")
    f.write("const int adv_face_size = %d;\n" % S)
    f.write("const uint16_t adv_face_px[%d] = {\n" % (S * S))
    for i in range(0, len(vals), 11):
        f.write("    " + ", ".join("0x%04X" % v for v in vals[i:i + 11]) + ",\n")
    f.write("};\n")
print("wrote", OUT_C)

buf = io.BytesIO()
face.save(buf, "PNG", optimize=True)
url = "data:image/png;base64," + base64.b64encode(buf.getvalue()).decode()
g = open(GAME, encoding="utf-8").read()
line = 'const ADV_FACE = "%s";   // 晞亞小頭像：tools/avatar/make_adv_face.py 產生' % url
g2, n = re.subn(r'^const ADV_FACE = ".*?";.*$', lambda _: line, g, flags=re.M)
if n != 1:
    raise SystemExit("game.html: ADV_FACE line not found")
open(GAME, "w", encoding="utf-8").write(g2)
print("updated", GAME, len(url), "chars")
