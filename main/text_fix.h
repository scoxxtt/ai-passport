// main/text_fix.h —— 顯示前把字型畫不出來的字換掉，免得螢幕上出現方框。
// 依序：1. 特殊連字號、空白、引號等換成長得一樣的字（text_fix_map）
//       2. 字型有的字（text_cover.h）原樣保留
//       3. 簡體字換成字型裡的繁體字（text_s2t，取自 OpenCC）
//       4. 表情符號、裝飾符號直接拿掉
//       5. 其他畫不出來的字（罕用字、日文假名等）拿掉，並記下字碼給除錯紀錄用
// 純 C、不碰 LVGL，可以在電腦上直接測。
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "text_cover.h"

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
    case 0x22EF: return "\xE2\x80\xA6";                   // ⋯ → …
    case 0xFF02: case 0x201E: case 0x201F: return "\"";
    case 0xFF07: case 0x02BC: return "'";
    case 0x201A: return ",";
    case 0xFF3E: return "^";
    case 0xFF40: return "`";
    case 0xFF3B: return "[";
    case 0xFF3D: return "]";
    case 0x00AB: return "\xE3\x80\x8A";                   // « → 《
    case 0x00BB: return "\xE3\x80\x8B";                   // » → 》
    case 0x2039: return "\xE3\x80\x88";                   // ‹ → 〈
    case 0x203A: return "\xE3\x80\x89";                   // › → 〉
    case 0x2236: return ":";
    case 0x20AC: return "EUR";
    case 0x2248: return "~";
    case 0x21D2: return "\xE2\x86\x92";                   // ⇒ → →
    case 0x21D0: return "\xE2\x86\x90";                   // ⇐ → ←
    case 0x2194: return "<->";
    case 0x2713: case 0x2714: return "\xE2\x88\x9A";      // ✓ → √
    case 0x2717: case 0x2718: return "\xC3\x97";           // ✗ → ×
    case 0x26A0: return "!";
    case 0x00A1: return "!";
    case 0x00BF: return "?";
    default: break;
    }
    if (cp >= 0x2460 && cp <= 0x2473) {                    // ①..⑳ → (1)..(20)
        static char buf[5];
        unsigned n = (unsigned)(cp - 0x2460 + 1);
        buf[0] = '(';
        if (n >= 10) { buf[1] = (char)('0' + n / 10); buf[2] = (char)('0' + n % 10); buf[3] = ')'; buf[4] = 0; }
        else { buf[1] = (char)('0' + n); buf[2] = ')'; buf[3] = 0; }
        return buf;
    }
    if (cp >= 0xC0 && cp <= 0xFF && cp != 0xD7 && cp != 0xF7) {   // 帶重音的拉丁字母 → 一般字母（× ÷ 字型有，不換）
        static const char plain[] = "AAAAAAACEEEEIIII" "DNOOOOOxOUUUUYTs" "aaaaaaaceeeeiiii" "dnooooo/ouuuuyty";
        static char one[2];
        one[0] = plain[cp - 0xC0]; one[1] = 0;
        return one;
    }
    return NULL;
}

static inline int text_fix_bsearch16(const uint16_t *a, int n, uint32_t cp)
{
    int lo = 0, hi = n - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (a[mid] == cp) return mid;
        if (a[mid] < cp) lo = mid + 1; else hi = mid - 1;
    }
    return -1;
}

// 字型畫得出來嗎（ASCII 一定可以）
static inline int text_fix_drawable(uint32_t cp)
{
    if (cp < 0x80) return 1;
    if (cp > 0xFFFF) return 0;
    return text_fix_bsearch16(text_cover, TEXT_COVER_N, cp) >= 0;
}

// 簡體 → 字型裡的繁體；沒有就回傳 0
static inline uint32_t text_fix_s2t(uint32_t cp)
{
    if (cp > 0xFFFF) return 0;
    int lo = 0, hi = TEXT_S2T_N - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (text_s2t[mid][0] == cp) return text_s2t[mid][1];
        if (text_s2t[mid][0] < cp) lo = mid + 1; else hi = mid - 1;
    }
    return 0;
}

// 表情符號、裝飾用的符號、看不見的組合字：直接拿掉，不算「缺字」
static inline int text_fix_is_emoji(uint32_t cp)
{
    return (cp >= 0x1F000 && cp <= 0x1FAFF) || (cp >= 0xE0000 && cp <= 0xE007F) ||                       // 表情符號、國旗、撲克牌等
           (cp >= 0x2600 && cp <= 0x27BF) ||      // 雜項符號、裝飾符號（☀ ❤ ✨ …）
           (cp >= 0x2B00 && cp <= 0x2BFF) ||      // ⭐ ⬆ 等
           (cp >= 0xFE00 && cp <= 0xFE0F) ||      // 變體選擇符（表情後面常跟著）
           (cp >= 0xE000 && cp <= 0xF8FF) ||      // 私用區
           cp == 0x20E3 || cp == 0x3030 || cp == 0x303D ||
           (cp >= 0x2190 && cp <= 0x21FF && !text_fix_drawable(cp));   // 其他箭頭
}

// 記錄被拿掉的字（給除錯紀錄用）
typedef struct {
    int count;              // 總共拿掉幾個畫不出來的字（不含表情符號）
    int n;                  // codes 裡記了幾個（不重複，最多 8 個）
    uint32_t codes[8];
} text_fix_missing_t;

static inline size_t text_utf8_put(char *out, uint32_t cp)
{
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) { out[0] = (char)(0xC0 | (cp >> 6)); out[1] = (char)(0x80 | (cp & 0x3F)); return 2; }
    out[0] = (char)(0xE0 | (cp >> 12)); out[1] = (char)(0x80 | ((cp >> 6) & 0x3F)); out[2] = (char)(0x80 | (cp & 0x3F));
    return 3;
}

// 把 in 轉好寫進 out（out_cap 至少 2 倍 in 的長度 + 1 就一定放得下）。回傳寫入長度。
// miss 可以是 NULL。
static inline size_t text_fix2(const char *in, char *out, size_t out_cap, text_fix_missing_t *miss)
{
    size_t o = 0;
    if (miss) memset(miss, 0, sizeof(*miss));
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
        } else if ((p[0] & 0xF8) == 0xF0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80 && (p[3] & 0xC0) == 0x80) {
            cp = ((uint32_t)(p[0] & 0x07) << 18) | ((uint32_t)(p[1] & 0x3F) << 12) |
                 ((uint32_t)(p[2] & 0x3F) << 6) | (p[3] & 0x3F); n = 4;
        } else { p += 1; continue; }   // 壞掉的 UTF-8：跳過這個 byte

        char tmp[4];
        const char *src = (const char *)p;
        size_t len = (size_t)n;
        const char *rep = (cp >= 0x80) ? text_fix_map(cp) : NULL;
        if (rep) { src = rep; len = strlen(rep); }
        else if (!text_fix_drawable(cp)) {
            uint32_t t = text_fix_s2t(cp);
            if (t) { len = text_utf8_put(tmp, t); src = tmp; }
            else {
                len = 0;   // 拿掉
                if (!text_fix_is_emoji(cp) && miss) {
                    miss->count++;
                    int seen = 0;
                    for (int i = 0; i < miss->n; i++) if (miss->codes[i] == cp) seen = 1;
                    if (!seen && miss->n < 8) miss->codes[miss->n++] = cp;
                }
            }
        }
        if (o + len >= out_cap) break;
        memcpy(out + o, src, len);
        o += len;
        p += n;
    }
    out[o] = '\0';
    return o;
}

static inline size_t text_fix(const char *in, char *out, size_t out_cap)
{
    return text_fix2(in, out, out_cap, NULL);
}
