// main/ui_draw.c —— 見 ui_draw.h
#include "ui_draw.h"

#include <string.h>

static bool out_of_view(const ud_t *u, int x1, int y1, int x2, int y2)
{
    const lv_area_t *a = &u->l->_clip_area;   // 這一條畫面緩衝以外的不用畫
    return x2 < a->x1 || x1 > a->x2 || y2 < a->y1 || y1 > a->y2;
}

void ud_rect(ud_t *u, int x, int y, int w, int h, uint32_t c)
{
    if (w <= 0 || h <= 0 || out_of_view(u, x, y, x + w - 1, y + h - 1)) return;
    lv_draw_fill_dsc_t d;
    lv_draw_fill_dsc_init(&d);
    d.color = lv_color_hex(c);
    lv_area_t a = { x, y, x + w - 1, y + h - 1 };
    lv_draw_fill(u->l, &d, &a);
}

void ud_line(ud_t *u, int x0, int y0, int x1, int y1, uint32_t c)
{
    if (x0 == x1) { ud_rect(u, x0, LV_MIN(y0, y1), 1, LV_ABS(y1 - y0) + 1, c); return; }
    if (y0 == y1) { ud_rect(u, LV_MIN(x0, x1), y0, LV_ABS(x1 - x0) + 1, 1, c); return; }
    if (out_of_view(u, LV_MIN(x0, x1) - 1, LV_MIN(y0, y1) - 1, LV_MAX(x0, x1) + 1, LV_MAX(y0, y1) + 1)) return;
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = lv_color_hex(c);
    d.width = 1;
    d.p1.x = x0; d.p1.y = y0;
    d.p2.x = x1; d.p2.y = y1;
    lv_draw_line(u->l, &d);
}

void ud_circle(ud_t *u, int cx, int cy, int r, uint32_t c)
{
    // 中點畫圓：跟網頁版同一組像素，也不用圓弧遮罩的記憶體
    int x = r, y = 0, e = 1 - r;
    while (x >= y) {
        const int p[8][2] = { {x, y}, {y, x}, {-x, y}, {-y, x}, {x, -y}, {y, -x}, {-x, -y}, {-y, -x} };
        for (int i = 0; i < 8; i++) ud_rect(u, cx + p[i][0], cy + p[i][1], 1, 1, c);
        y++;
        if (e < 0) e += 2 * y + 1;
        else { x--; e += 2 * (y - x) + 1; }
    }
}

static int text_w(const lv_font_t *f, const char *s)
{
    lv_point_t p;
    lv_text_get_size(&p, s, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return p.x;
}

int ud_w(ud_t *u, const char *s) { return text_w(u->f, s); }

static int draw_text(ud_t *u, const lv_font_t *f, int x, int y, int w, const char *s, uint32_t c, bool wrap)
{
    if (!s || !s[0]) return x;
    int tw = wrap ? w : text_w(f, s), h = lv_font_get_line_height(f);
    if (wrap) {
        lv_point_t p;
        lv_text_get_size(&p, s, f, 0, 2, w, LV_TEXT_FLAG_NONE);
        h = p.y;
    }
    if (out_of_view(u, x, y, x + tw + 1, y + h)) return x + tw;
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.font = f;
    d.color = lv_color_hex(c);
    d.text = s;
    d.text_local = 1;
    d.line_space = wrap ? 2 : 0;
    d.flag = wrap ? LV_TEXT_FLAG_NONE : LV_TEXT_FLAG_EXPAND;
    lv_area_t a = { x, y, x + tw + 1, y + h };
    lv_draw_label(u->l, &d, &a);
    return x + tw;
}

int ud_text(ud_t *u, int x, int y, const char *s, uint32_t c) { return draw_text(u, u->f, x, y, 0, s, c, false); }
void ud_bold(ud_t *u, int x, int y, const char *s, uint32_t c) { ud_text(u, x, y, s, c); ud_text(u, x + 1, y, s, c); }
void ud_right(ud_t *u, int r, int y, const char *s, uint32_t c) { ud_text(u, r - ud_w(u, s), y, s, c); }
void ud_center(ud_t *u, int cx, int y, const char *s, uint32_t c) { ud_text(u, cx - ud_w(u, s) / 2, y, s, c); }
void ud_wrap(ud_t *u, int x, int y, int w, const char *s, uint32_t c) { draw_text(u, u->f, x, y, w, s, c, true); }

void ud_chip(ud_t *u, int x, int y, int w, int h, int k, uint32_t c)
{
    for (int r = 0; r < k; r++) {
        ud_rect(u, x + k - r, y + r, w - (k - r), 1, c);
        ud_rect(u, x, y + h - 1 - r, w - (k - r), 1, c);
    }
    ud_rect(u, x, y + k, w, h - 2 * k, c);
}

void ud_chip_line(ud_t *u, int x, int y, int w, int h, int k, uint32_t c)
{
    int r = x + w - 1, b = y + h - 1;
    ud_line(u, x + k, y, r, y, c);
    ud_line(u, r, y, r, b - k, c);
    ud_line(u, r - k, b, x, b, c);
    ud_line(u, x, b, x, y + k, c);
    for (int i = 1; i < k; i++) { ud_rect(u, x + k - i, y + i, 1, 1, c); ud_rect(u, r - k + i, b - i, 1, 1, c); }
}

void ud_brackets(ud_t *u, int x, int y, int w, int h, int n, uint32_t c)
{
    int r = x + w - 1, b = y + h - 1;
    ud_rect(u, x + 4, y, n - 3, 1, c);      ud_rect(u, r - n, y, n - 3, 1, c);
    ud_rect(u, x + 4, b, n - 3, 1, c);      ud_rect(u, r - n, b, n - 3, 1, c);
    ud_rect(u, x, y + 4, 1, n - 3, c);      ud_rect(u, r, y + 4, 1, n - 3, c);
    ud_rect(u, x, b - n, 1, n - 3, c);      ud_rect(u, r, b - n, 1, n - 3, c);
    for (int i = 1; i < 4; i++) {
        ud_rect(u, x + 4 - i, y + i, 1, 1, c); ud_rect(u, r - 4 + i, y + i, 1, 1, c);
        ud_rect(u, x + 4 - i, b - i, 1, 1, c); ud_rect(u, r - 4 + i, b - i, 1, 1, c);
    }
}

void ud_pix(ud_t *u, int x, int y, const char *const *rows, int n, uint32_t c)
{
    for (int r = 0; r < n; r++)
        for (int k = 0; rows[r][k];) {
            if (rows[r][k] != '#') { k++; continue; }
            int k0 = k;
            while (rows[r][k] == '#') k++;
            ud_rect(u, x + k0, y + r, k - k0, 1, c);
        }
}

void ud_header(ud_t *u, const char *title, const char *right)
{
    int tw = ud_w(u, title) + 25;
    ud_chip(u, 8, 6, tw, 18, 5, u->frame);
    ud_bold(u, 20, 8, title, u->sel_ink);
    ud_rect(u, 8 + tw + 4, 23, 240 - tw - 20, 1, u->line);
    ud_rect(u, 8 + tw + 4, 23, 18, 1, u->frame);
    if (right && right[0]) draw_text(u, u->en, 231 - text_w(u->en, right), 6, 0, right, u->dim, false);
}

void ud_footer(ud_t *u, const char *const *kv, int n)
{
    int gap = n > 2 ? 8 : 14, w = -gap;
    for (int i = 0; i < n; i++) w += ud_w(u, kv[i * 2]) + 9 + ud_w(u, kv[i * 2 + 1]) + gap;
    int x = (240 - w) / 2;
    for (int i = 0; i < n; i++) {
        int kw = ud_w(u, kv[i * 2]) + 5;
        ud_rect(u, x, 302, kw, 14, u->line);
        ud_text(u, x + 3, 303, kv[i * 2], u->frame);
        x = ud_text(u, x + kw + 4, 303, kv[i * 2 + 1], u->dim) + gap;
    }
}
