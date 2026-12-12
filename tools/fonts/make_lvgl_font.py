#!/usr/bin/env python3
"""把 TTF/OTF 字型轉成 LVGL 9 的點陣字型 C 檔（lv_font_fmt_txt 格式，不壓縮）。

用途：這台機器裝不了官方的 lv_font_conv（npm），所以用 Pillow 自己轉。
輸出格式跟 lv_font_conv --no-compress 一樣：每個字的點陣從新的 byte 開始，
字內像素一列接一列連續排（不補齊）。

    python3 make_lvgl_font.py FONT.ttf SIZE BPP CHARS.txt NAME OUT.c

- BPP=1：不反鋸齒（像素字型用這個，邊緣最銳利）
- BPP=4：反鋸齒（一般字型）
- CHARS.txt：要收錄的字（UTF-8，換行會忽略）；字型裡沒有的字會跳過並列出
"""
import sys
from PIL import ImageFont

from fontTools.ttLib import TTFont


def main():
    path, size, bpp, chars_path, name, out = sys.argv[1:7]
    size, bpp = int(size), int(bpp)
    assert bpp in (1, 2, 4, 8)
    cmap = TTFont(path).getBestCmap()
    chars = sorted({ord(c) for c in open(chars_path, encoding="utf-8").read() if c not in "\r\n\t"} | {0x20})
    missing = [c for c in chars if c not in cmap]
    chars = [c for c in chars if c in cmap]
    font = ImageFont.truetype(path, size)
    ascent, descent = font.getmetrics()

    bitmap = bytearray()
    glyphs = []   # (bitmap_index, adv_w, box_w, box_h, ofs_x, ofs_y)
    for cp in chars:
        ch = chr(cp)
        adv = round(font.getlength(ch) * 16)
        mask, (ox, oy) = font.getmask2(ch, mode="1" if bpp == 1 else "L")
        bbox = mask.getbbox() if mask.size[0] and mask.size[1] else None
        if not bbox:
            glyphs.append((len(bitmap), adv, 0, 0, 0, 0))
            continue
        x0, y0, x1, y1 = bbox
        w, h = x1 - x0, y1 - y0
        top = oy + y0
        ofs_x = ox + x0
        ofs_y = ascent - (top + h)
        bits = []
        for y in range(y0, y1):
            for x in range(x0, x1):
                v = mask.getpixel((x, y))
                if bpp == 1:
                    bits.append(1 if v else 0)
                else:
                    bits.append(v >> (8 - bpp))
        idx = len(bitmap)
        acc, n = 0, 0
        for v in bits:
            acc = (acc << bpp) | v
            n += bpp
            if n == 8:
                bitmap.append(acc)
                acc, n = 0, 0
        if n:
            bitmap.append(acc << (8 - n))
        glyphs.append((idx, adv, w, h, ofs_x, ofs_y))

    # cmap：把連續的碼位分段；每段用 SPARSE_TINY（unicode_list 存相對位移）
    ranges = []
    start = 0
    for i in range(1, len(chars) + 1):
        if i == len(chars) or chars[i] - chars[start] > 0xFFFF or i - start >= 60000:
            ranges.append((start, i))
            start = i
    # 再細分：連續區用 FORMAT0_TINY，零散的用 SPARSE_TINY
    segs = []
    i = 0
    while i < len(chars):
        j = i
        while j + 1 < len(chars) and chars[j + 1] == chars[j] + 1:
            j += 1
        if j - i + 1 >= 8:
            segs.append(("full", i, j + 1))
            i = j + 1
        else:
            # 收集零散的，直到遇到長連續區
            k = i
            while k < len(chars):
                m = k
                while m + 1 < len(chars) and chars[m + 1] == chars[m] + 1:
                    m += 1
                if m - k + 1 >= 8 or chars[k] - chars[i] > 0xFFFF:
                    break
                k = m + 1
            segs.append(("sparse", i, k))
            i = k

    o = []
    o.append(f"// {name}: 由 tools/fonts/make_lvgl_font.py 產生（{path.split('/')[-1]}, {size}px, {bpp}bpp, {len(chars)} 字）")
    o.append("// 字型授權見 assets/fonts/LICENSES.md")
    o.append('#include "lvgl.h"\n')
    o.append("static LV_ATTRIBUTE_LARGE_CONST const uint8_t glyph_bitmap[] = {")
    for k in range(0, len(bitmap), 24):
        o.append("    " + ", ".join(f"0x{b:02x}" for b in bitmap[k:k + 24]) + ",")
    o.append("};\n")
    o.append("static const lv_font_fmt_txt_glyph_dsc_t glyph_dsc[] = {")
    o.append("    {.bitmap_index = 0, .adv_w = 0, .box_w = 0, .box_h = 0, .ofs_x = 0, .ofs_y = 0},")
    for g in glyphs:
        o.append("    {.bitmap_index = %d, .adv_w = %d, .box_w = %d, .box_h = %d, .ofs_x = %d, .ofs_y = %d}," % g)
    o.append("};\n")
    cm = []
    for n, (kind, a, b) in enumerate(segs):
        rs = chars[a]
        if kind == "full":
            cm.append(f"    {{.range_start = {rs}, .range_length = {b - a}, .glyph_id_start = {a + 1}, "
                      f".unicode_list = NULL, .glyph_id_ofs_list = NULL, .list_length = 0, .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY}},")
        else:
            lst = [c - rs for c in chars[a:b]]
            o.append(f"static const uint16_t unicode_list_{n}[] = {{")
            for k in range(0, len(lst), 16):
                o.append("    " + ", ".join(str(v) for v in lst[k:k + 16]) + ",")
            o.append("};")
            cm.append(f"    {{.range_start = {rs}, .range_length = {lst[-1] + 1}, .glyph_id_start = {a + 1}, "
                      f".unicode_list = unicode_list_{n}, .glyph_id_ofs_list = NULL, .list_length = {len(lst)}, "
                      f".type = LV_FONT_FMT_TXT_CMAP_SPARSE_TINY}},")
    o.append("\nstatic const lv_font_fmt_txt_cmap_t cmaps[] = {")
    o += cm
    o.append("};\n")
    o.append(f"""static const lv_font_fmt_txt_dsc_t font_dsc = {{
    .glyph_bitmap = glyph_bitmap,
    .glyph_dsc = glyph_dsc,
    .cmaps = cmaps,
    .kern_dsc = NULL,
    .kern_scale = 0,
    .cmap_num = {len(cm)},
    .bpp = {bpp},
    .kern_classes = 0,
    .bitmap_format = 0,
}};

const lv_font_t {name} = {{
    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,
    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,
    .line_height = {ascent + descent},
    .base_line = {descent},
    .subpx = LV_FONT_SUBPX_NONE,
    .underline_position = -1,
    .underline_thickness = 1,
    .dsc = &font_dsc,
    .fallback = NULL,
    .user_data = NULL,
}};
""")
    open(out, "w", encoding="utf-8").write("\n".join(o))
    print(f"{name}: {len(chars)} glyphs, bitmap {len(bitmap)} bytes, {len(cm)} cmaps, line {ascent + descent}")
    if missing:
        print("missing (will use fallback):", "".join(chr(c) for c in missing))


if __name__ == "__main__":
    main()
