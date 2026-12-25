// main/page_ui.c —— 見 page_ui.h。資料一行一筆、欄位用 tab 分開（passport-relay 的 diary.js、pod.js）
#include "page_ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define YEL  0xFCEE0A
#define PINK 0xFF2A6D
#define ROWS_MAX 110
#define WAVE 32

typedef struct { char k; const char *a, *b, *c, *d; } row_t;
typedef struct {
    char kind;                 // D 日記、K 清單、P 播放器
    int n, sel, count;         // count：可以選的有幾個（日記＝幾篇）
    row_t r[ROWS_MAX];
    const char *p[10];         // 播放器的欄位
} page_t;

static page_t *s_p;
static int s_state, s_ms, s_vol = 50;
static uint8_t s_wave[WAVE], s_wi;

static const char *str(const char *s) { return s ? s : ""; }
static int num(const char *s) { return s ? atoi(s) : 0; }

static bool s_typing;
static char s_tname[40], s_tst[64], s_ttx[400];

bool page_ui_typing(void) { return s_typing; }
void page_ui_typing_end(void) { s_typing = false; }
void page_ui_typing_text(const char *status, const char *text)
{
    if (status) snprintf(s_tst, sizeof(s_tst), "%s", status);
    if (!text) return;
    size_t n = strlen(text);
    if (n < sizeof(s_ttx)) { memcpy(s_ttx, text, n + 1); return; }
    const char *p = text + n - (sizeof(s_ttx) - 4);   // 太長：只留最後面，看得到剛講的
    while (((uint8_t)*p & 0xC0) == 0x80) p++;
    snprintf(s_ttx, sizeof(s_ttx), "…%s", p);
}

bool page_ui_active(void) { return s_p != NULL || s_typing; }
bool page_ui_player(void) { return s_p && s_p->kind == 'P'; }

void page_ui_free(void) { free(s_p); s_p = NULL; }

bool page_ui_parse(char *raw)
{
    page_ui_free();
    if (raw[0] == 'W') {
        const char *n = strchr(raw, '\t');
        snprintf(s_tname, sizeof(s_tname), "%.*s", n ? (int)strcspn(n + 1, "\t\n") : 0, n ? n + 1 : "");
        page_ui_typing_text("按住確認說話", "");
        s_typing = true;
        return true;
    }
    s_p = calloc(1, sizeof(*s_p));
    if (!s_p) return false;
    s_p->kind = raw[0];
    for (char *ln = raw; ln && *ln;) {
        char *nl = strchr(ln, '\n');
        if (nl) *nl = '\0';
        char *f[11] = { 0 };
        int n = 0;
        for (char *q = ln; q && n < 11;) { f[n++] = q; q = strchr(q, '\t'); if (q) *q++ = '\0'; }
        if (s_p->kind == 'P' && ln == raw) { for (int i = 0; i < 10; i++) s_p->p[i] = str(f[i + 1]); break; }
        if (s_p->n < ROWS_MAX) {
            s_p->r[s_p->n++] = (row_t){ .k = f[0][0], .a = str(f[1]), .b = str(f[2]), .c = str(f[3]), .d = str(f[4]) };
            char k = f[0][0];
            if (k == 'e' || k == 's' || k == 'i' || k == 'r') s_p->count++;
        }
        ln = nl ? nl + 1 : NULL;
    }
    if (s_p->kind != 'P' && s_p->count == 0) { page_ui_free(); return false; }
    s_state = 1; s_ms = 0; s_wi = 0;
    memset(s_wave, 0, sizeof(s_wave));
    return true;
}

void page_ui_move(int d)
{
    if (!s_p || s_p->kind == 'P') return;
    s_p->sel = (s_p->sel + d + s_p->count) % s_p->count;
}

static int pos_s(void) { return num(s_p->p[5]) + s_ms / 1000; }

void page_ui_question(char *out, size_t cap)
{
    out[0] = '\0';
    if (!s_p) return;
    if (s_p->kind == 'D') snprintf(out, cap, "#diary %d", s_p->sel);
    else if (s_p->kind == 'K') snprintf(out, cap, num(s_p->r[0].a) ? "#pod play %d" : "#pod open %d", s_p->sel);
    else if (s_state == 2) snprintf(out, cap, "#pod list");
    else snprintf(out, cap, "#pod at %d", pos_s());
}

void page_ui_play_state(int st) { s_state = st; }
void page_ui_play_ms(int ms) { s_ms = ms; }
void page_ui_volume(int pct) { s_vol = pct; }
void page_ui_level(int lv) { s_wave[s_wi] = (uint8_t)LV_CLAMP(0, lv, 100); s_wi = (uint8_t)((s_wi + 1) % WAVE); }

static void heart(ud_t *u, int x, int y, uint32_t c)
{
    static const char *const H[] = { ".##.##.", "#######", "#######", ".#####.", "..###..", "...#..." };
    ud_pix(u, x, y, H, 6, c);
}

static void draw_diary(ud_t *u)
{
    static const uint32_t MC[4] = { 0x00FF9C, 0x00F0FF, YEL, PINK };
    int i = 0, k = -1;
    for (; i < s_p->n; i++) if (s_p->r[i].k == 'e' && ++k == s_p->sel) break;
    if (i >= s_p->n) return;
    const row_t *e = &s_p->r[i];
    int lock = num(e->d);
    ud_header(u, "晞亞的日記", "");
    ud_right(u, 231, 6, e->a, u->dim);   // 有中文，不能用英數字型
    ud_rect(u, 8, 31, 224, 264, u->card);
    ud_rect(u, 8, 31, 2, 264, u->frame);
    for (int j = 0; j < 12; j++) ud_rect(u, 18, 71 + j * 17, 206, 1, 0x18232F);
    ud_text(u, 18, 36, "心情", u->dim);
    ud_chip(u, 46, 35, ud_w(u, e->b) + 12, 17, 4, MC[num(e->c) & 3]);
    ud_text(u, 52, 36, e->b, u->bg);
    for (int j = 0; ++i < s_p->n && j < 12; j++) {
        const row_t *r = &s_p->r[i];
        int y = 56 + j * 17;
        if (r->k == 'x') ud_rect(u, 18, y + 1, LV_CLAMP(12, num(r->a), 206), 13, 0x2A3644);   // 塗黑：伺服器沒有送內容
        else if (r->k == 'l' || r->k == 'y') ud_text(u, 18, y, r->a, r->k == 'y' ? PINK : u->ink);
        else break;
    }
    if (lock) {
        char t[40];
        snprintf(t, sizeof(t), "好感度 %d 解鎖", lock);
        heart(u, 18, 265, PINK);
        ud_text(u, 29, 261, t, PINK);
    }
    char t[24];
    snprintf(t, sizeof(t), "%d / %d 篇", s_p->sel + 1, s_p->count);
    ud_text(u, 18, 277, t, u->dim);
    const char *kv[] = { "▲▼", "換天", "確認", "聽她念", "按住▼", "離開" };
    ud_footer(u, kv, 3);
}

static void draw_list(ud_t *u)
{
    const row_t *h = &s_p->r[0];
    bool eps = num(h->a);
    int rh = eps ? 53 : 54, vis = 5, sel = s_p->sel;
    const row_t *res = s_p->r[s_p->n - 1].k == 'r' ? &s_p->r[s_p->n - 1] : NULL;   // 最下面固定一格：接著聽
    int items = s_p->count - (res ? 1 : 0);
    if (!eps && (res || items <= 4)) vis = 4;
    int first = LV_CLAMP(0, sel - vis + 1, LV_MAX(0, items - vis));
    if (sel >= items) first = LV_MAX(0, items - vis);
    ud_header(u, h->b, "");
    ud_right(u, 231, 6, h->c, u->dim);
    if (items > vis) {
        int track = vis * rh - 5, th = track * vis / items;
        ud_rect(u, 235, 32, 1, track, u->line);
        ud_rect(u, 234, 32 + (track - th) * first / (items - vis), 3, th, u->frame);
    }
    for (int j = first; j < items && j < first + vis; j++) {
        const row_t *r = &s_p->r[j + 1];
        int y = 32 + (j - first) * rh, bh = rh - 5;
        bool on = j == sel;
        uint32_t ink = on ? u->bg : u->ink, sub = on ? 0x0B3A42 : u->dim;
        if (on) ud_chip(u, 8, y, 224, bh, 7, u->frame); else ud_rect(u, 8, y, 224, bh, u->card);
        if (eps) {
            int pc = num(r->c);
            ud_text(u, 18, y + 6, r->a, pc >= 100 && !on ? u->dim : ink);
            ud_text(u, 18, y + 25, r->b, sub);
            if (pc >= 100) ud_right(u, 222, y + 25, "聽過", sub);
            else if (pc > 0) { ud_rect(u, 162, y + 31, 60, 4, on ? 0x0B8A96 : u->line); ud_rect(u, 162, y + 31, LV_MAX(2, 60 * pc / 100), 4, on ? u->bg : YEL); }
        } else {
            if (on) ud_bold(u, 20, y + 7, r->a, ink); else ud_text(u, 20, y + 7, r->a, ink);
            ud_text(u, 20, y + 27, r->b, sub);
            if (strcmp(r->c, "新集") == 0) { ud_chip(u, 186, y + 6, 34, 17, 4, PINK); ud_text(u, 191, y + 7, r->c, 0xE8F6FF); }
            else ud_right(u, 222, y + 7, r->c, sub);
        }
    }
    if (res) {
        bool on = sel == items;
        if (on) ud_chip(u, 8, 252, 224, 43, 7, YEL); else { ud_rect(u, 8, 252, 224, 43, u->card); ud_rect(u, 8, 252, 2, 43, YEL); }
        ud_text(u, 17, 256, "接著聽", on ? u->bg : YEL);
        ud_right(u, 225, 256, res->b, on ? u->bg : u->dim);
        ud_text(u, 17, 275, res->a, on ? u->bg : u->ink);
    }
    const char *kv[] = { "▲▼", "選擇", "確認", eps || (res && sel == items) ? "播放" : "打開", "按住▼", "離開" };
    ud_footer(u, kv, 3);
}

static void hms(char *o, size_t cap, int s)
{
    if (s < 0) s = 0;
    if (s >= 3600) snprintf(o, cap, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    else snprintf(o, cap, "%02d:%02d", s / 60, s % 60);
}

static void draw_player(ud_t *u)
{
    const char *const *p = s_p->p;   // 節目 標題1 標題2 說明 長度 起點 播放時的話 暫停時的話
    int len = num(p[4]), pos = pos_s();
    if (len > 0 && pos > len) pos = len;
    ud_header(u, s_state == 1 ? "播放中" : s_state == 2 ? "播完了" : "暫停", "");
    for (int i = 0; i < 10; i++) ud_rect(u, 172 + i * 6, 18 - i, 4, 3 + i, s_vol > i * 10 ? u->frame : u->line);   // 音量
    ud_brackets(u, 12, 34, 216, 112, 12, u->frame);
    for (int i = 0; i < WAVE; i++) {
        int v = s_state == 1 ? s_wave[(s_wi + i) % WAVE] : 0, h = 3 + v * 84 / 100;
        uint32_t c = s_state != 1 ? u->line : i > WAVE - 6 ? u->ink : u->frame;
        for (int k = 0; k < h; k += 5) ud_rect(u, 24 + i * 6, 90 - h / 2 + k, 4, 3, c);
    }
    ud_bold(u, 16, 156, p[1], YEL);
    ud_text(u, 16, 175, p[2], u->ink);
    ud_text(u, 16, 193, p[3], u->dim);
    int w = len > 0 ? (int)((int64_t)208 * pos / len) : 0;
    ud_rect(u, 16, 220, 208, 4, u->line);
    ud_rect(u, 16, 220, w, 4, u->frame);
    ud_rect(u, 14 + w, 216, 5, 12, u->ink);
    char t[16];
    hms(t, sizeof(t), pos);
    ud_text(u, 16, 230, t, u->ink);
    if (len > 0) { hms(t, sizeof(t), len); ud_right(u, 224, 230, t, u->dim); }
    ud_rect(u, 8, 254, 224, 40, u->card);
    ud_rect(u, 8, 254, 2, 40, PINK);
    ud_text(u, 17, 258, s_state == 1 ? p[6] : s_state == 2 ? "「播完了。換一個？」" : p[7], u->ink);
    ud_text(u, 17, 276, "按住確認鍵可以跟我說話", u->dim);
    const char *kv[] = { "▲▼", "音量", "確認", s_state == 1 ? "暫停" : s_state == 2 ? "選節目" : "繼續", "按住▼", "離開" };
    ud_footer(u, kv, 3);
}

// v0.0.60 語音輸入：固定用綠色（不跟主題），看顏色就知道狀態。綠＝正常、紅＝錄音中、黃＝沒成功，要人處理
#define TY_GRN 0x2BFF6A
#define TY_YEL 0xFCEE0A
static bool st_is(const char *head) { return strncmp(s_tst, head, strlen(head)) == 0; }
static void draw_typing(ud_t *t)
{
    ud_t v = *t, *u = &v;
    u->frame = TY_GRN; u->ink = 0xE4FFEC; u->dim = 0x5F9A74; u->line = 0x15361F;
    static const char *const OK_ST[] = { "按住確認", "連線中", "傳送中", "聽寫中", "送出", "已送出", "已輸入" };
    bool rec = st_is("錄音中"), typed = st_is("已輸入"), good = false;
    for (size_t i = 0; i < sizeof(OK_ST) / sizeof(OK_ST[0]); i++) good |= st_is(OK_ST[i]);
    bool warn = !rec && !good, idle = st_is("按住確認");
    uint32_t c = rec ? u->rec : warn ? TY_YEL : TY_GRN;

    int tw = ud_w(u, "語音輸入") + 24;
    ud_chip(u, 8, 6, tw, 18, 5, u->frame);
    ud_text(u, 20, 8, "語音輸入", u->bg);
    ud_rect(u, 12 + tw, 23, 220 - tw, 1, u->line);
    ud_rect(u, 12 + tw, 23, 18, 1, u->frame);
    ud_right(u, 231, 6, s_tname, u->dim);
    ud_brackets(u, 8, 32, 224, 264, 26, c);

    // 「狀態，下一步」：下一步要按鍵或再說一次的，才放到下面的大按鈕
    char head[64];
    const char *k = strstr(s_tst, "，"), *next = NULL;
    if (idle) next = s_tst;
    else if (k && (strstr(k, "按") || strstr(k, "，再"))) next = k + strlen("，");
    snprintf(head, sizeof(head), "%.*s", next && !idle ? (int)(k - s_tst) : (int)strlen(s_tst), s_tst);
    ud_rect(u, 20, 47, 8, 8, c);
    ud_text(u, 34, 43, idle ? "待命" : head, c);
    ud_rect(u, 20, 64, 200, 1, u->line);
    if (rec) {
        int sec = LV_CLAMP(0, num(s_tst + strlen("錄音中 ")), 60);
        ud_right(u, 220, 43, "最長 60 秒", u->dim);
        ud_rect(u, 20, 63, 200 * sec / 60, 3, c);
    }
    if (s_ttx[0]) ud_wrap(u, 20, 74, 202, s_ttx, typed || warn ? u->ink : u->dim);   // 還沒送出是亮的，送出後變暗
    else ud_wrap(u, 20, 74, 202, "先在電腦點一下輸入框，再開始說話。", u->dim);
    if (next) {
        if (idle) ud_chip_line(u, 20, 256, 200, 28, 7, c);
        else ud_chip(u, 20, 256, 200, 28, 7, c);
        ud_center(u, 120, 262, next, idle ? c : u->bg);
    }
    const char *kr[] = { "放開", "打到電腦" }, *kv[] = { "按住", typed ? "接著說" : "說話", "按住▼", "離開" };
    if (rec) ud_footer(u, kr, 1);
    else ud_footer(u, kv, 2);
}

void page_ui_draw(ud_t *u)
{
    if (s_typing) { draw_typing(u); return; }
    if (!s_p) return;
    if (s_p->kind == 'D') draw_diary(u);
    else if (s_p->kind == 'K') draw_list(u);
    else draw_player(u);
}
