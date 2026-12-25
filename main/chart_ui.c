// main/chart_ui.c —— 見 chart_ui.h
// 資料格式（passport-relay 的 chartBadge）：一行一筆，欄位用 tab 分開，第一欄是種類。
#include "chart_ui.h"
#include "page_ui.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RAW_MAX 6000
#define YEL 0xFCEE0A
#define SAFE(s) ((s) ? (s) : "")

typedef struct { const char *name, *gz, *eb, *range, *maj[2], *main, *min[3]; uint8_t cell, mut[2]; bool soul, body, borrow; uint8_t tags; } pal_t;
typedef struct {
    uint8_t page, sel;
    bool has_zw, has_asc, has_day;
    const char *date, *pal, *day, *stars, *moon;
    struct { const char *k, *star, *at; uint8_t i; } mut[4];
    const char *sky[3], *retro[8];
    uint8_t n_mut, n_sky, n_retro, n_pl, n_asp, n_pal;
    float asc, mc;
    const char *sun_s, *moon_s, *asc_s, *foot;
    struct { const char *k; float lon; bool retro; uint8_t ring; } pl[10];
    struct { uint8_t a, b, soft; } asp[45];
    pal_t p[12];
} chart_t;

static char *s_raw;
static int s_len;
static chart_t *s_c;

static const uint32_t MUT_C[4] = { 0x00FF9C, 0x00F0FF, YEL, 0xFF2A6D };   // 祿權科忌
static const char *const MUT_N[4] = { "祿", "權", "科", "忌" };

void chart_ui_free(void)
{
    page_ui_free();
    free(s_raw); free(s_c);
    s_raw = NULL; s_c = NULL; s_len = 0;
}

void chart_ui_feed(const char *data, int len)
{
    if (!data) { chart_ui_free(); return; }
    if (s_c || page_ui_active() || len <= 0 || s_len + len > RAW_MAX) return;
    char *n = realloc(s_raw, s_len + len + 1);
    if (!n) { chart_ui_free(); return; }
    s_raw = n;
    memcpy(s_raw + s_len, data, len);
    s_len += len;
    s_raw[s_len] = '\0';
}

static int num(const char *s) { return s ? atoi(s) : 0; }

static void parse_line(chart_t *c, char **f, int n)
{
    #define F(i) ((i) < n ? f[i] : "")
    switch (f[0][0]) {
    case 'V':
        c->page = (uint8_t)LV_CLAMP(0, num(F(1)), 2);
        c->has_zw = num(F(2)); c->has_asc = num(F(3)); c->has_day = num(F(4));
        break;
    case 'T': c->date = F(1); c->pal = F(2); c->day = F(3); c->stars = F(4); c->moon = F(5); break;
    case 'M':
        if (c->n_mut < 4) { c->mut[c->n_mut].i = (uint8_t)(num(F(1)) & 3); c->mut[c->n_mut].star = F(2); c->mut[c->n_mut++].at = F(3); }
        break;
    case 'S': if (c->n_sky < 3) c->sky[c->n_sky++] = F(1); break;
    case 'R': for (int i = 1; i < n && c->n_retro < 8; i++) c->retro[c->n_retro++] = f[i]; break;
    case 'W': c->asc = num(F(1)) / 10.0f; c->mc = num(F(2)) / 10.0f; c->sun_s = F(3); c->moon_s = F(4); c->asc_s = F(5); break;
    case 'P':
        if (c->n_pl < 10) { c->pl[c->n_pl].k = F(1); c->pl[c->n_pl].lon = num(F(2)) / 10.0f; c->pl[c->n_pl].retro = num(F(3)); c->pl[c->n_pl++].ring = (uint8_t)LV_CLAMP(0, num(F(4)), 2); }
        break;
    case 'A':
        if (c->n_asp < 45) { c->asp[c->n_asp].a = (uint8_t)LV_CLAMP(0, num(F(1)), 9); c->asp[c->n_asp].b = (uint8_t)LV_CLAMP(0, num(F(2)), 9); c->asp[c->n_asp++].soft = (uint8_t)num(F(3)); }
        break;
    case 'Z': c->foot = F(1); break;
    case 'C':   // cell name gz eb flags tags range maj1 mut1 maj2 mut2 main min1 min2 min3
        if (c->n_pal < 12) {
            pal_t *p = &c->p[c->n_pal++];
            int fl = num(F(5));
            p->cell = (uint8_t)LV_CLAMP(0, num(F(1)), 15); p->name = F(2); p->gz = F(3); p->eb = F(4);
            p->soul = fl & 1; p->body = fl & 2; p->borrow = fl & 4; p->tags = (uint8_t)num(F(6)); p->range = F(7);
            p->maj[0] = F(8); p->mut[0] = (uint8_t)num(F(9)); p->maj[1] = F(10); p->mut[1] = (uint8_t)num(F(11));
            p->main = F(12); p->min[0] = F(13); p->min[1] = F(14); p->min[2] = F(15);
        }
        break;
    default: break;
    }
    #undef F
}

bool chart_ui_ready(void)
{
    if (s_c || page_ui_active()) return true;
    if (s_raw && s_len > 2 && strchr("DKPW", s_raw[0])) {   // v0.0.58：日記、Podcast
        if (page_ui_parse(s_raw)) return true;
        chart_ui_free();
        return false;
    }
    if (!s_raw || s_len < 4 || s_raw[0] != 'V') { chart_ui_free(); return false; }
    s_c = calloc(1, sizeof(*s_c));
    if (!s_c) { chart_ui_free(); return false; }
    for (char *ln = s_raw; ln && *ln;) {
        char *nl = strchr(ln, '\n');
        if (nl) *nl = '\0';
        char *f[18];
        int n = 0;
        for (char *q = ln; q && n < 18;) { f[n++] = q; q = strchr(q, '\t'); if (q) *q++ = '\0'; }
        if (n > 0) parse_line(s_c, f, n);
        ln = nl ? nl + 1 : NULL;
    }
    if (s_c->n_pl != 10 || (s_c->has_zw && s_c->n_pal != 12)) { chart_ui_free(); return false; }   // 沒收完整：不開
    for (int i = 0; i < s_c->n_pal; i++) if (s_c->p[i].soul) s_c->sel = (uint8_t)i;   // 先停在命宮
    return true;
}

void chart_ui_move(int d)
{
    if (page_ui_active()) { page_ui_move(d); return; }
    if (!s_c) return;
    if (s_c->page == 2 && s_c->has_zw && s_c->sel + d >= 0 && s_c->sel + d < 12) { s_c->sel = (uint8_t)(s_c->sel + d); return; }
    s_c->page = (uint8_t)((s_c->page + d + 3) % 3);
    if (s_c->page == 2) s_c->sel = d > 0 ? 0 : 11;
}

void chart_ui_question(char *out, size_t cap)
{
    if (page_ui_active()) { page_ui_question(out, cap); return; }
    if (!s_c || s_c->page == 0) snprintf(out, cap, "我今天運勢怎樣？");
    else if (s_c->page == 1) snprintf(out, cap, "我的星盤怎麼看？");
    else if (s_c->has_zw) snprintf(out, cap, "我命盤的%s怎麼看？", s_c->p[s_c->sel].name);
    else snprintf(out, cap, "我的命盤怎麼看？");
}

static void foot(ud_t *u, const char *a)
{
    const char *kv[] = { "▲▼", a, "確認", "聽她說", "按住▼", "離開" };
    ud_footer(u, kv, 3);
}

static int section(ud_t *u, int y, const char *t)
{
    int w = ud_w(u, t);
    ud_text(u, 10, y, t, u->frame);
    ud_rect(u, 16 + w, y + 7, 214 - w, 1, u->line);
    return y + 18;
}

static void draw_today(ud_t *u, chart_t *c)
{
    ud_header(u, "今日運勢", SAFE(c->date));
    foot(u, "換頁");
    if (!c->has_day) {
        ud_text(u, 17, 44, "今天的資料用完了。", u->ink);
        ud_text(u, 17, 62, "打開網頁的命盤頁就會更新。", u->dim);
        return;
    }
    int y = 32;
    ud_rect(u, 8, y, 224, 42, u->card);
    ud_rect(u, 8, y, 2, 42, YEL);
    if (c->has_zw) {
        ud_text(u, 17, y + 3, "命宮走到", u->dim);
        ud_bold(u, 71, y + 3, SAFE(c->pal), YEL);
        ud_right(u, 225, y + 3, SAFE(c->day), u->dim);
        ud_text(u, 17, y + 22, SAFE(c->stars), u->ink);
        ud_right(u, 225, y + 22, SAFE(c->moon), u->ink);
        y += 49;
        for (int i = 0; i < c->n_mut; i++) {
            int x = 8 + (i % 2) * 113, yy = y + (i / 2) * 27, k = c->mut[i].i;
            ud_rect(u, x, yy, 111, 23, u->card);
            ud_chip(u, x, yy, 21, 23, 5, MUT_C[k]);
            ud_center(u, x + 11, yy + 5, MUT_N[k], u->bg);
            ud_text(u, x + 27, yy + 5, SAFE(c->mut[i].star), u->ink);
            ud_right(u, x + 106, yy + 5, SAFE(c->mut[i].at), MUT_C[k]);
        }
        y += 61;
    } else {
        ud_text(u, 17, y + 3, "今天的月亮", u->dim);
        ud_text(u, 17, y + 22, SAFE(c->moon), u->ink);
        y += 52;
    }
    y = section(u, y, "星象");
    if (!c->n_sky) { ud_text(u, 20, y, "今天沒有特別的相位", u->dim); y += 17; }
    for (int i = 0; i < c->n_sky; i++) { ud_rect(u, 11, y + 6, 3, 3, u->frame); ud_text(u, 20, y, c->sky[i], u->ink); y += 17; }
    if (c->n_retro) {
        y = section(u, y + 5, "逆行中");
        int x = 10;
        for (int i = 0; i < c->n_retro; i++) {
            int w = ud_w(u, c->retro[i]) + 12;
            if (x + w > 232) { x = 10; y += 21; }
            ud_chip_line(u, x, y, w, 18, 4, u->rec);
            ud_text(u, x + 6, y + 2, c->retro[i], u->rec);
            x += w + 5;
        }
    }
}

typedef struct { int x, y; } pt_t;
static pt_t at(float lon, float ref, float r)
{
    float q = (180.0f + lon - ref) * 3.14159265f / 180.0f;
    return (pt_t){ (int)lroundf(120.0f + r * cosf(q)), (int)lroundf(139.0f - r * sinf(q)) };
}
static void ray(ud_t *u, float lon, float ref, int r1, int r2, uint32_t c)
{
    pt_t a = at(lon, ref, r1), b = at(lon, ref, r2);
    ud_line(u, a.x, a.y, b.x, b.y, c);
}

static void draw_wheel(ud_t *u, chart_t *c)
{
    static const char *const SG[12] = { "羊", "牛", "雙", "蟹", "獅", "處", "秤", "蠍", "射", "摩", "瓶", "魚" };
    const uint32_t G = 0x2B3A4C;
    float ref = c->has_asc ? c->asc : 0;
    ud_header(u, "西洋星盤", "2 / 3");
    ud_circle(u, 120, 139, 108, G);
    ud_circle(u, 120, 139, 90, G);
    ud_circle(u, 120, 139, 50, G);
    for (int i = 0; i < 12; i++) {
        ray(u, i * 30, ref, 108, 50, G);
        pt_t p = at(i * 30 + 15, ref, 99);
        ud_center(u, p.x, p.y - 8, SG[i], u->frame);
    }
    for (int i = 0; i < c->n_asp; i++) {
        pt_t a = at(c->pl[c->asp[i].a].lon, ref, 49), b = at(c->pl[c->asp[i].b].lon, ref, 49);
        ud_line(u, a.x, a.y, b.x, b.y, c->asp[i].soft ? 0x0A7F88 : 0x8A1B40);
    }
    if (c->has_asc) { ray(u, c->mc, ref, 90, 50, u->ink); ray(u, c->asc, ref, 90, 50, YEL); }
    for (int i = 0; i < c->n_pl; i++) {
        pt_t p = at(c->pl[i].lon, ref, 82 - c->pl[i].ring * 13);
        ud_rect(u, p.x - 6, p.y - 7, 13, 14, u->bg);
        ud_center(u, p.x, p.y - 8, c->pl[i].k, c->pl[i].retro ? u->rec : u->ink);
    }
    const char *t[3] = { "太陽", "月亮", "上升" }, *v[3] = { c->sun_s, c->moon_s, c->asc_s };
    for (int i = 0; i < 3; i++) {
        int x = 8 + i * 75;
        uint32_t k = i == 2 ? YEL : u->ink;
        ud_rect(u, x, 254, 74, 40, u->card);
        ud_rect(u, x, 254, 2, 40, k);
        ud_text(u, x + 8, 257, t[i], u->dim);
        ud_text(u, x + 8, 274, SAFE(v[i]), i == 2 && !c->has_asc ? u->dim : k);
    }
    foot(u, "換頁");
}

static void draw_ziwei(ud_t *u, chart_t *c)
{
    if (!c->has_zw) {
        ud_header(u, "紫微十二宮", "3 / 3");
        ud_text(u, 17, 44, "沒有出生時間，排不出紫微。", u->ink);
        ud_text(u, 17, 62, "到網頁的命盤頁補上時間就有。", u->dim);
        foot(u, "換頁");
        return;
    }
    static const char *const TN[4] = { "限", "年", "月", "日" };
    static const uint32_t TC[4] = { 0x6B8794, 0xFF2A6D, 0x00F0FF, YEL };
    for (int i = 0; i < 12; i++) {
        const pal_t *p = &c->p[i];
        int x = (p->cell % 4) * 60, y = (p->cell / 4) * 74 + 2;
        bool on = i == c->sel;
        ud_rect(u, x + 1, y + 1, 58, 72, on ? 0x0B2A33 : 0x0A0D15);
        if (p->soul || on) {
            uint32_t k = on ? u->frame : u->rec;
            ud_rect(u, x + 1, y + 1, 58, 1, k); ud_rect(u, x + 1, y + 72, 58, 1, k);
            ud_rect(u, x + 1, y + 1, 1, 72, k); ud_rect(u, x + 58, y + 1, 1, 72, k);
        }
        if (!p->maj[0][0]) ud_text(u, x + 5, y + 4, "空宮", u->dim);
        for (int j = 0; j < 2; j++) {
            if (!p->maj[j][0]) continue;
            int e = ud_text(u, x + 5, y + 4 + j * 16, p->maj[j], YEL), m = p->mut[j];
            if (m >= 1 && m <= 4) { ud_rect(u, e + 2, y + 5 + j * 16, 14, 14, MUT_C[m - 1]); ud_text(u, e + 3, y + 4 + j * 16, MUT_N[m - 1], u->bg); }
        }
        int rx = x + 56;
        for (int j = 0; j < 4; j++) if (p->tags & (1 << j)) {
            ud_rect(u, rx - 14, y + 39, 14, 14, TC[j]);
            ud_text(u, rx - 13, y + 38, TN[j], u->bg);
            rx -= 16;
        }
        char nm[16];   // 格子裡只寫兩個字（命宮照寫）
        snprintf(nm, sizeof(nm), "%s", p->name);
        if (strlen(nm) > 6) nm[6] = '\0';
        ud_text(u, x + 5, y + 56, nm, on ? u->frame : u->ink);
        ud_text(u, x + 43, y + 56, p->eb, u->dim);
    }
    const pal_t *p = &c->p[c->sel];
    char nm[24];
    snprintf(nm, sizeof(nm), "%s%s", p->name, p->body ? " 身" : "");
    ud_rect(u, 62, 78, 116, 144, u->card);
    ud_brackets(u, 62, 78, 116, 144, 9, u->frame);
    ud_bold(u, 70, 84, nm, u->frame);
    ud_right(u, 171, 84, p->gz, u->dim);
    ud_rect(u, 70, 101, 100, 1, u->line);
    ud_text(u, 70, 106, p->borrow ? "借星" : "主星", u->dim);
    ud_text(u, 100, 106, p->main, YEL);
    ud_text(u, 70, 124, "輔星", u->dim);
    if (!p->min[0][0]) ud_text(u, 100, 124, "無", u->dim);
    for (int j = 0; j < 3; j++) ud_text(u, 100, 124 + j * 16, p->min[j], u->ink);
    ud_text(u, 70, 175, "大限", u->dim);
    ud_text(u, 100, 175, p->range, u->ink);
    ud_rect(u, 70, 194, 100, 1, u->line);
    ud_text(u, 70, 199, SAFE(c->foot), u->dim);
    foot(u, "換宮");
}

void chart_ui_draw(ud_t *u)
{
    if (page_ui_active()) { page_ui_draw(u); return; }
    if (!s_c) return;
    if (s_c->page == 0) draw_today(u, s_c);
    else if (s_c->page == 1) draw_wheel(u, s_c);
    else draw_ziwei(u, s_c);
}
