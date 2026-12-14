// main/text_fix.h —— 顯示前把字型裡沒有的標點換成長得一樣、字型裡有的字。
// AI 回答常用一些特殊的連字號、空白（例如 CX‑00 裡的「‑」是 U+2011 不斷行連字號），
// 工牌的字型沒有這些字，螢幕上就會變成方框。這裡把它們換成一般的 -、空白等等。
// 只換下面列出的字，其他字原樣保留。純 C、不碰 LVGL，可以在電腦上直接測。
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

// 回傳替換用的字串；NULL 表示不用換。"" 表示整個拿掉（看不見的控制字）。
static inline const char *text_fix_map(uint32_t cp)
{
    switch (cp) {
    case 0x2010: case 0x2011: case 0x2012: case 0x2015:   // 各種連字號、橫線
    case 0x2212: case 0xFE58: case 0x2043:                // 減號、小破折號、項目符號橫線
        return "-";
    case 0x00A0: case 0x2002: case 0x2003: case 0x2004: case 0x2005: case 0x2006:
    case 0x2007: case 0x2008: case 0x2009: case 0x200A: case 0x202F: case 0x205F:
        return " ";                                       // 各種寬度的空白
    case 0x200B: case 0x200C: case 0x200D: case 0x2060: case 0xFEFF:
    case 0x00AD:                                          // 看不見的字（零寬空白、軟連字號）
        return "";
    case 0x30FB: case 0x2027: case 0x2219:                // 中間點
        return "\xC2\xB7";                                // ·
    case 0x301C:                                          // 波浪號
        return "\xEF\xBD\x9E";                            // ～
    case 0x2033: return "\"";
    case 0x2264: return "<=";
    case 0x2265: return ">=";
    case 0x2122: return "TM";
    case 0x00AE: return "(R)";
    case 0x00A9: return "(C)";
    case 0x2116: return "No.";
    default: return NULL;
    }
}

// 把 in 轉好寫進 out（out_cap 至少 2 倍 in 的長度 + 1 就一定放得下）。回傳寫入長度。
static inline size_t text_fix(const char *in, char *out, size_t out_cap)
{
    size_t o = 0;
    if (out_cap == 0) return 0;
    const uint8_t *p = (const uint8_t *)in;
    while (*p) {
        uint32_t cp;
        int n;
        if (p[0] < 0x80) { cp = p[0]; n = 1; }
        else if ((p[0] & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) {
            cp = ((uint32_t)(p[0] & 0x1F) << 6) | (p[1] & 0x3F); n = 2;
        } else if ((p[0] & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
            cp = ((uint32_t)(p[0] & 0x0F) << 12) | ((uint32_t)(p[1] & 0x3F) << 6) | (p[2] & 0x3F); n = 3;
        } else { cp = 0; n = 1; }   // 其他（4 byte 字、壞掉的字）：原樣照抄
        const char *rep = cp ? text_fix_map(cp) : NULL;
        const char *src = rep ? rep : (const char *)p;
        size_t len = rep ? strlen(rep) : (size_t)n;
        if (o + len >= out_cap) break;
        memcpy(out + o, src, len);
        o += len;
        p += n;
    }
    out[o] = '\0';
    return o;
}
