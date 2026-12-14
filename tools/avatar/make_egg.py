#!/usr/bin/env python3
"""把 assets/easter_egg/ 裡的彩蛋表情圖轉成工牌用的圖（assets/avatar/egg_img.c）。

用法：python3 tools/avatar/make_egg.py [資料夾] [輸出.c]
      預設讀 assets/easter_egg/，輸出 assets/avatar/egg_img.c。

* 圖檔名用 1、2、3…（例如 1.png、2.webp、3.jpg），照數字順序播放，最多 6 張。
  png、jpg、webp、bmp、gif（只取第一格）都可以，大小不限；不是正方形會補黑邊再處理。
* 跟待機圖一樣的裁切和像素風：黑背景換成介面底色、48 色、掃描線，滿版 240×298。
  圖最好跟原本的人物圖同樣構圖（人物在正中間、黑背景）。
* 播放順序寫在同一個資料夾的 order.txt（可以不放）：
    用數字寫第幾張，例如 12321；「|」後面那段會一直重複，直到按任何一個鍵。
    例如 1234|45 = 1 2 3 4 之後 4 5 4 5 4 5… 一直循環。
    另外可以寫一行 ms=300 改每張停多久（毫秒，預設 300）；寫 fx=scan 會在播的時候疊上青色掃描線。
    沒有 order.txt：照檔名順序播一次。
* 資料夾裡沒有圖：輸出 0 張，工牌繼續用原本的替身表情。
* 推到 gemini-chat 分支時，GitHub Actions 編譯前會自動跑這支程式。
"""
import os
import re
import sys

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from make_avatar import crt, emit                      # noqa: E402  掃描線效果、輸出 LVGL 圖
from make_avatar_one import COLORS, canvas, small      # noqa: E402  同樣的畫布、裁切

EXTS = (".png", ".jpg", ".jpeg", ".webp", ".bmp", ".gif")
MAX_FRAMES = 6
MAX_STEPS = 200
DEFAULT_MS = 300


def read_order(folder, count):
    """讀 order.txt：回傳（播放順序[從 0 算], 從第幾步開始循環[-1 = 不循環], 每張毫秒, 特效）。"""
    seq, loop, ms, fx = list(range(count)), -1, DEFAULT_MS, 0
    path = os.path.join(folder, "order.txt")
    if count == 0 or not os.path.isfile(path):
        return seq, loop, ms, fx
    text = open(path, encoding="utf-8-sig", errors="replace").read()
    m = re.search(r"fx\s*[=:：]\s*scan", text, re.I)
    if m:
        fx = 1
        text = text[:m.start()] + text[m.end():]
    m = re.search(r"ms\s*[=:：]?\s*(\d+)", text, re.I)
    if m:
        ms = max(60, min(5000, int(m.group(1))))
        text = text[:m.start()] + text[m.end():]
    seq, loop = [], -1
    for ch in text:
        if ch == "|" and loop < 0:
            loop = len(seq)
        elif ch.isdigit():
            n = int(ch)
            if 1 <= n <= count:
                seq.append(n - 1)
            else:
                print(f"注意：order.txt 裡的 {n} 沒有對應的圖（只有 {count} 張），略過")
    if len(seq) > MAX_STEPS:
        print(f"注意：order.txt 太長，只用前 {MAX_STEPS} 步")
        seq = seq[:MAX_STEPS]
    if not seq:
        print("注意：order.txt 裡沒有可用的數字，改成照檔名順序播一次")
        return list(range(count)), -1, ms, fx
    if loop >= len(seq):
        loop = -1   # 「|」後面沒東西：不循環
    return seq, loop, ms, fx


def frame_files(folder):
    """資料夾裡的圖，照檔名開頭的數字排序（1、2、…、10）。"""
    if not os.path.isdir(folder):
        return []
    out = []
    for name in os.listdir(folder):
        if not name.lower().endswith(EXTS) or name.startswith("."):
            continue
        m = re.match(r"\s*(\d+)", name)
        out.append((int(m.group(1)) if m else 10 ** 6, name.lower(), name))
    out.sort()
    files = [os.path.join(folder, n) for _, _, n in out]
    if len(files) > MAX_FRAMES:
        print(f"注意：最多 {MAX_FRAMES} 張，只用前 {MAX_FRAMES} 張：", ", ".join(os.path.basename(f) for f in files[:MAX_FRAMES]))
        files = files[:MAX_FRAMES]
    return files


def square(path):
    """讀圖（透明的地方當黑色），不是正方形就補黑邊。"""
    im = Image.open(path)
    im.seek(0)
    im = im.convert("RGBA")
    bg = Image.new("RGBA", im.size, (0, 0, 0, 255))
    im = Image.alpha_composite(bg, im).convert("RGB")
    s = max(im.size)
    sq = Image.new("RGB", (s, s), (0, 0, 0))
    sq.paste(im, ((s - im.width) // 2, (s - im.height) // 2))
    return sq


def main():
    folder = sys.argv[1] if len(sys.argv) > 1 else "assets/easter_egg"
    out = sys.argv[2] if len(sys.argv) > 2 else "assets/avatar/egg_img.c"
    files = frame_files(folder)
    frames = []
    pal = None   # 所有彩蛋圖共用第一張的調色盤，換格時顏色不會跳
    for path in files:
        sm = small(canvas(square(path)))
        if pal is None:
            pal = sm.quantize(COLORS, method=Image.Quantize.MEDIANCUT)
        q = sm.quantize(palette=pal, dither=Image.Dither.NONE).convert("RGB")
        frames.append(crt(np.asarray(q)))
        print("彩蛋第", len(frames), "張：", os.path.basename(path))
    tmp = out + ".tmp"   # 先寫暫存檔，成功才換上去，轉到一半出錯也不會留下壞掉的檔案
    with open(tmp, "w") as f:
        f.write("// 由 tools/avatar/make_egg.py 產生（來源：assets/easter_egg/），請勿手改。\n#include \"lvgl.h\"\n\n")
        names = []
        for i, fr in enumerate(frames):
            emit(f, f"avatar_egg_{i}", fr)
            names.append(f"&avatar_egg_{i}")
        if names:
            f.write("const lv_image_dsc_t *const avatar_egg[] = { " + ", ".join(names) + " };\n")
        else:
            f.write("const lv_image_dsc_t *const avatar_egg[1] = { 0 };\n")
        f.write(f"const int avatar_egg_count = {len(names)};\n")
        seq, loop, ms, fx = read_order(folder, len(frames))
        f.write("const int8_t avatar_egg_seq[] = { " + (", ".join(str(i) for i in seq) or "0") + " };\n")
        f.write(f"const int avatar_egg_seq_len = {len(seq)};\n")
        f.write(f"const int avatar_egg_loop_from = {loop};\n")
        f.write(f"const int avatar_egg_ms = {ms};\n")
        f.write(f"const int avatar_egg_fx = {fx};\n")
    os.replace(tmp, out)
    print(f"彩蛋表情：{len(frames)} 張 → {out}" + ("（沒有圖，用原本的替身表情）" if not frames else ""))
    if frames:
        print("播放順序：", "".join(str(i + 1) for i in seq[:loop] if loop >= 0) if loop >= 0 else "".join(str(i + 1) for i in seq),
              ("，接著一直重複 " + "".join(str(i + 1) for i in seq[loop:]) + " 直到按鍵") if loop >= 0 else "（播一次）",
              f"，每張 {ms} 毫秒" + ("，加掃描線" if fx else ""))


if __name__ == "__main__":
    main()
