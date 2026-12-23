#!/usr/bin/env python3
"""把工牌韌體用的人物圖（assets/avatar/*.c）轉成網頁版用的圖，寫進 tools/passport-relay/src/webassets.js。

網頁版（/web）跟工牌用同一份圖：直接讀韌體的 C 陣列（RGB565 / RGB565A8），轉成 WebP，
連同位置、尺寸一起包成一個 JS 模組。彩蛋圖（assets/easter_egg）不會被讀，網頁版的彩蛋用替身。
用法：python tools/avatar/make_web_assets.py
"""
import base64, io, json, os, re, sys
from PIL import Image

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
SRC = os.path.join(ROOT, "assets", "avatar")
OUT = os.path.join(ROOT, "tools", "passport-relay", "src", "webassets.js")
FILES = ["avatar_img.c", "avatar_mood.c", "avatar_wink.c", "avatar_glasses.c", "avatar_hearts.c"]

text = "".join(open(os.path.join(SRC, f), encoding="utf-8").read() for f in FILES)
maps = {m.group(1): bytes(int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]{2})", m.group(2)))
        for m in re.finditer(r"static const uint8_t (\w+)_map\[\] = \{(.*?)\};", text, re.S)}
dsc = {m.group(1): (m.group(2), int(m.group(3)), int(m.group(4)))
       for m in re.finditer(r"lv_image_dsc_t (\w+) = \{\s*\.header = \{[^}]*\.cf = LV_COLOR_FORMAT_(\w+), \.w = (\d+), \.h = (\d+)", text)}


def ints(name):
    m = re.search(r"const int " + name + r"(?:\[[^\]]*\])* = (\{.*?\}|-?\d+);", text, re.S)
    if not m:
        sys.exit("missing " + name)
    return json.loads(m.group(1).replace("{", "[").replace("}", "]"))


def img(name, lossless):
    cf, w, h = dsc[name]
    raw = maps[name]
    im = Image.new("RGBA", (w, h))
    px = im.load()
    for y in range(h):
        for x in range(w):
            v = raw[(y * w + x) * 2] | raw[(y * w + x) * 2 + 1] << 8
            r, g, b = (v >> 11) & 31, (v >> 5) & 63, v & 31
            a = raw[w * h * 2 + y * w + x] if cf == "RGB565A8" else 255
            px[x, y] = (r * 255 // 31, g * 255 // 63, b * 255 // 31, a)
    if cf == "RGB565":
        im = im.convert("RGB")
    buf = io.BytesIO()
    if lossless:
        im.save(buf, "WEBP", lossless=True, quality=100, method=6)
    else:
        im.save(buf, "WEBP", quality=90, alpha_quality=100, method=6)
    return {"w": w, "h": h, "d": "data:image/webp;base64," + base64.b64encode(buf.getvalue()).decode()}


A = {}
for n in ["avatar_base"] + ["avatar_idle_%d" % i for i in range(5)] + ["avatar_head_%d" % i for i in range(6)]:
    A[n] = img(n, False)
for n in ["avatar_eyes_open", "avatar_eyes_closed", "avatar_mouth_closed", "avatar_mouth_half", "avatar_mouth_open", "avatar_wink",
          "avatar_heart_lock"] + ["avatar_heart_part_%d" % i for i in range(9)] + ["avatar_heart_part_y_%d" % i for i in range(9)]:
    A[n] = img(n, True)
for k in ["happy", "surprised", "think", "wink"]:
    for p in ["eyes", "mouth"]:
        A["avatar_mood_%s_%s" % (k, p)] = img("avatar_mood_%s_%s" % (k, p), True)
for s in ["gold", "black"]:
    for i in range(5):
        A["avatar_glasses_%s_%d" % (s, i)] = img("avatar_glasses_%s_%d" % (s, i), False)

C = {
    "eyes_xy": ints("avatar_eyes_xy"), "mouth_xy": ints("avatar_mouth_xy"),
    "head_xy": ints("avatar_head_xy"), "egg_head": ints("avatar_egg_head"),
    "mood_eyes_xy": ints("avatar_mood_eyes_xy"), "mood_mouth_xy": ints("avatar_mood_mouth_xy"),
    "wink_head": ints("avatar_wink_head"), "wink_xy": ints("avatar_wink_xy"),
    "glasses_xy": ints("avatar_glasses_xy"),
    "heart_w": int(re.search(r"avatar_heart_w = (\d+)", text).group(1)),
    "heart_h": int(re.search(r"avatar_heart_h = (\d+)", text).group(1)),
}


def font(fname):
    """LVGL lv_font_fmt_txt C 檔 → {lh, bl, bpp, cps（差值）, g（每字 idx,adv16,w,h,ox,oy）, bm（base64 點陣）}"""
    s = open(os.path.join(ROOT, "assets", "fonts", fname), encoding="utf-8").read()
    bm = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]{2})", re.search(r"glyph_bitmap\[\] = \{(.*?)\};", s, re.S).group(1)))
    gl = [tuple(int(v) for v in m) for m in re.findall(
        r"\.bitmap_index = (\d+), \.adv_w = (\d+), \.box_w = (\d+), \.box_h = (\d+), \.ofs_x = (-?\d+), \.ofs_y = (-?\d+)", s)]
    lists = {m.group(1): [int(v, 0) for v in re.findall(r"0x[0-9a-fA-F]+|\d+", m.group(2))]
             for m in re.finditer(r"unicode_list_(\d+)\[\] = \{(.*?)\};", s, re.S)}
    cp2g = {}
    for m in re.finditer(r"\.range_start = (\d+), \.range_length = (\d+), \.glyph_id_start = (\d+), \.unicode_list = (\w+)", s):
        rs, rl, gs, ul = int(m.group(1)), int(m.group(2)), int(m.group(3)), m.group(4)
        if ul == "NULL":
            for k in range(rl):
                cp2g[rs + k] = gs + k
        else:
            for k, o in enumerate(lists[ul.split("_")[-1]]):
                cp2g[rs + o] = gs + k
    cps, g, prev = [], [], 0
    for cp in sorted(cp2g):
        gi = gl[cp2g[cp]]
        cps.append(cp - prev); prev = cp
        g.extend(gi)
    meta = {k: int(re.search(r"\." + k + r" = (\d+)", s).group(1)) for k in ("line_height", "base_line", "bpp")}
    return {"lh": meta["line_height"], "bl": meta["base_line"], "bpp": meta["bpp"], "cps": cps, "g": g,
            "bm": base64.b64encode(bm).decode()}


F = {"cubic": font("app_font_cubic12.c"), "chakra": font("app_font_chakra13.c")}
body = json.dumps({"img": A, "c": C, "font": F}, separators=(",", ":"))
with open(OUT, "w", encoding="utf-8") as f:
    f.write("// 由 tools/avatar/make_web_assets.py 從工牌韌體的圖產生，請勿手改。網頁版（/web）用。\n")
    f.write("export const WEB_ASSETS = " + json.dumps(body) + ";\n")
print("wrote", OUT, len(body), "bytes")

# 網頁本身（tools/passport-relay/web/index.html、app.js、crt.js）也包成 JS 模組，Worker 直接送出。改了這幾個檔要重跑這支。
WEB = os.path.join(ROOT, "tools", "passport-relay", "web")
UI = os.path.join(ROOT, "tools", "passport-relay", "src", "webui.js")
with open(UI, "w", encoding="utf-8") as f:
    f.write("// 由 tools/avatar/make_web_assets.py 從 tools/passport-relay/web/ 產生，請勿手改。\n")
    for name, fn in (("WEB_HTML", "index.html"), ("WEB_APP", "app.js"), ("WEB_CRT", "crt.js")):
        f.write("export const %s = %s;\n" % (name, json.dumps(open(os.path.join(WEB, fn), encoding="utf-8").read(), ensure_ascii=False)))
print("wrote", UI)
