// main/adv_render.c —— v33 工牌冒險的戰鬥畫面：模擬（自動戰鬥）＋畫圖。照網頁版 web/game.html 一段一段移植，
// 函式名稱盡量跟網頁版一樣（step、heroAttack、fire、enemy、enemyFx、drawFx、bg…），之後改網頁版時好對照。
// 省 RAM：圖都從快閃讀（adv_art），畫布只有一張 120×112；省時間：不浮點的地方用整數，旋轉用 Q16。
#include "adv_render.h"
#include "adv_art.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979f
#endif

#define BT 24          // 戰鬥區在大畫面上的 y（背景座標用）
#define HZ 158         // 地平線（大畫面座標）
#define HERO_X 2
#define HERO_Y 46
#define NFX 28
#define NNUM 8

#define HX(c) ((uint16_t)((((c) >> 8) & 0xF800) | (((c) >> 5) & 0x07E0) | (((c) & 0xFF) >> 3)))

typedef enum { A_IDLE, A_ATTACK, A_HURT, A_SPECIAL } anim_t;

typedef enum {
    F_NONE, F_FLASH, F_SHOT, F_BURST, F_PELLET, F_BEAM, F_RAIL, F_LOB, F_SLASH, F_WAVE, F_WHIP, F_SHOCK, F_ZAP,
    F_HITME, F_SK_OVL, F_SK_FRZ, F_SK_BRN, F_SK_FW, F_SK_CHN, F_SK_ICE,
} fxk_t;

typedef struct {
    uint8_t k, r, big, home, thin, bigw;
    float t, cr;
    int16_t x0, y0, x1, y1;
} fx_t;

// 武器外觀表（網頁版 LOOKS）
typedef struct {
    const char *k;
    uint8_t b, fx, len, th;
    uint8_t home : 1, dot : 1, thin : 1, coil : 1, blade : 1, fist : 1, big : 1;
} look_t;
static const look_t LOOKS[] = {
    {"pistol", 1, F_SHOT, 7, 2},
    {"smart", 1, F_SHOT, 8, 2, .home = 1, .dot = 1},
    {"smg", 1, F_BURST, 9, 3},
    {"disruptor", 1, F_ZAP, 9, 3, .dot = 1},
    {"rifle", 2, F_BURST, 15, 2},
    {"shotgun", 2, F_PELLET, 13, 3},
    {"sniper", 2, F_BEAM, 19, 2, .thin = 1},
    {"rail", 2, F_RAIL, 16, 3, .coil = 1},
    {"launcher", 2, F_LOB, 14, 4},
    {"cannon", 2, F_BEAM, 18, 5, .coil = 1},
    {"knife", 3, F_SLASH, 7, 1, .blade = 1},
    {"katana", 3, F_SLASH, 16, 1, .blade = 1, .big = 1},
    {"baton", 3, F_ZAP, 10, 2, .blade = 1, .dot = 1},
    {"wire", 3, F_WHIP, 4, 2},
    {"fist", 3, F_SHOCK, 0, 0, .fist = 1},
    {"saw", 3, F_WAVE, 13, 3, .blade = 1},
    {"glaive", 3, F_WAVE, 20, 1, .blade = 1, .big = 1},
};
static const uint16_t RCOL[5] = {HX(0x9AA6AE), HX(0x00F0FF), HX(0xB26BFF), HX(0xFCEE0A), HX(0xFF3D7F)};
static const char *MOB_K[] = {"punk", "dog", "drone", "bot", "skater", "vendor", "psycho", "agent", "rat", "eel", "diver", "mutant",
                              "crow", "ninja", "spark", "sentry", "crawler", "jelly", "spore", "hound", "crystal", "halo", "cube", "monolith"};
static const char *BOSS_K[] = {"cleaner", "brute", "surgeon", "crab", "volt", "guard", "captain", "mirror", "mech"};
static const char *MOB_FLY[] = {"drone", "crow", "jelly", "spark", "crystal", "halo", "monolith"};
static const char *MOB_FB[][2] = {
    {"skater", "punk"}, {"psycho", "punk"}, {"agent", "punk"}, {"ninja", "punk"}, {"diver", "punk"}, {"vendor", "bot"}, {"sentry", "bot"},
    {"cube", "bot"}, {"monolith", "bot"}, {"rat", "dog"}, {"eel", "dog"}, {"mutant", "dog"}, {"crawler", "dog"}, {"hound", "dog"},
    {"spore", "dog"}, {"crow", "drone"}, {"jelly", "drone"}, {"spark", "drone"}, {"crystal", "drone"}, {"halo", "drone"},
};
typedef struct { uint16_t a, b, c; } mpal_t;
static const mpal_t PALS[4] = {
    {HX(0xFF2A6D), HX(0x2A2F45), HX(0xFCEE0A)}, {HX(0x3FA7A0), HX(0x2C2A24), HX(0xFF8A3D)},
    {HX(0xE8F0F5), HX(0x4A5A70), HX(0x00F0FF)}, {HX(0x9B5CFF), HX(0x121022), HX(0x00FF9C)},
};
static const char *SK_ID[] = {"ovl", "frz", "brn", "fw", "chn", "ice"};
static const uint16_t SKCOL[] = {HX(0x00F0FF), HX(0x9FE8FF), HX(0xFF8A3D), HX(0xFCEE0A), HX(0x00FF9C), HX(0xB26BFF)};
static const uint16_t FX_COL[5] = {HX(0xff2bd6), HX(0x7dff3a), HX(0xff2a2a), HX(0x8a3cff), HX(0x33e6ff)};   // virus bio rogue void volt
static const uint8_t FX_THEME_DEF[10] = {0, 0, 3, 1, 2, 1, 3, 1, 4, 2};
enum { TH_VIRUS, TH_BIO, TH_ROGUE, TH_VOID, TH_VOLT };

static const int8_t PH_HAND[2][4][2][2] = {   // [身體 1、2][idle attack hurt special][格][xy]（3 = 1）
    {{{44, 38}, {44, 39}}, {{49, 15}, {48, 16}}, {{43, 42}, {43, 42}}, {{45, 34}, {45, 34}}},
    {{{40, 36}, {40, 37}}, {{42, 21}, {41, 22}}, {{39, 40}, {39, 40}}, {{43, 32}, {43, 32}}},
};

typedef struct {
    bool has;
    adv_img_t im;
} slot_t;

typedef struct {
    int base, anim, f;
    const adv_img_t *A;      // 這一刻用的圖（身體那套，或受傷／駭客的單張）
    const adv_img_t *set;    // 身體那套（h1/h2/h3）
    const adv_img_t *front;
    bool one, guard, has_aim, has_fore, flip;
    int fw, fh, row, n;
    int offx, offy, hx, hy, cx, cy, fx, fy, ax, ay;
} pose_t;

// v36 飄字：k = 0 白（傷害）、1 紅（爆擊）、2 黃（駭客技能）、3 綠（閃避 MISS）、4 藍（格擋）
typedef struct { int16_t x, y; float t; int32_t v; uint8_t k; } num_t;

typedef struct {
    uint16_t px[ADV_SW * ADV_SH];
    uint16_t hue_pal[256];
    uint16_t tmp_pal[256];
    fx_t fx[NFX];
    num_t num[NNUM];
    adv_world_t w;
    uint32_t rng;
    // 圖（從快閃找好的）
    slot_t h[4], hf[4], hg, hgf, hk, hu, cfg, wpn[3], dpic, bgp;   // bgp：這一區的場景背景圖（v34，bg0~bg9）
    const look_t *look[3];
    // 敵人
    slot_t e_img, e_fit;
    char e_key[20];
    int hue_deg;
    bool e_bigE;
    // 戰鬥狀態（網頁版的 battle）
    float t, hp, next_hit, next_enemy, hero_hp, swing, hurt, enemy_hurt, dead, walk, show, shake, swap, hold, rise;
    float next_skill[6];
    bool sk_init[6];
    int hit_n, hits, kind_i;     // kind_i：world.mob 第幾隻
    bool use_melee, elite, inf, pend, pend_crit, has_hit;
    int pend_w;                  // 0 槍 1 刀 -1 空手
    float hit_t, hit_frac;
    bool hit_crit;
    int cast_id;                 // -1 沒有
    float cast_t;
    int RISE, LEAN, shake_px;
    // BOSS 戰
    bool boss, boss_done, boss_win, boss_rage, boss_fin;
    float boss_t, boss_dur, boss_left, boss_end_t;
    char boss_kind[16];
    uint32_t art_crc;
} ctx_t;

static ctx_t *C;

// ---------------- 小工具 ----------------
static uint32_t rnd32(void)
{
    uint32_t x = C->rng;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    return C->rng = x;
}
static float rndf(void) { return (rnd32() >> 8) * (1.0f / 16777216.0f); }
static float hashf(int32_t n)   // 網頁版 hash()
{
    uint32_t v = (uint32_t)n ^ 0x9e3779b9u;
    v *= 0x85ebca6bu;
    v ^= v >> 13;
    v = (v * 0xc2b2ae35u) ^ (v >> 16);
    return (float)v / 4294967296.0f;
}
static int iround(float v) { return (int)floorf(v + 0.5f); }
static bool in_list(const char *k, const char *const *L, int n)
{
    for (int i = 0; i < n; i++) if (!strcmp(k, L[i])) return true;
    return false;
}
#define IN(k, L) in_list(k, L, (int)(sizeof(L) / sizeof(L[0])))

static inline uint16_t blend(uint16_t s, uint16_t d, int a)   // a：0~32
{
    if (a >= 32) return s;
    if (a <= 0) return d;
    uint32_t fg = (s | ((uint32_t)s << 16)) & 0x07e0f81fu, bg = (d | ((uint32_t)d << 16)) & 0x07e0f81fu;
    uint32_t r = ((((fg - bg) * (uint32_t)a) >> 5) + bg) & 0x07e0f81fu;
    return (uint16_t)(r | (r >> 16));
}
static inline uint16_t mul565(uint16_t a, uint16_t b)   // 兩個顏色相乘（網頁版 multiply 染色）
{
    int r = ((a >> 11) * (b >> 11)) / 31, g = (((a >> 5) & 63) * ((b >> 5) & 63)) / 63, bl = ((a & 31) * (b & 31)) / 31;
    return (uint16_t)((r << 11) | (g << 5) | bl);
}
static inline int A32(float a) { int v = iround(a * 32); return v < 0 ? 0 : v > 32 ? 32 : v; }

// ---------------- 畫在小畫布上 ----------------
static inline void pset(int x, int y, uint16_t c, int a)
{
    if ((unsigned)x >= ADV_SW || (unsigned)y >= ADV_SH) return;
    uint16_t *p = &C->px[y * ADV_SW + x];
    *p = blend(c, *p, a);
}
static void fill(int x, int y, int w, int h, uint16_t c, int a)
{
    if (a <= 0) return;
    int x1 = x + w, y1 = y + h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > ADV_SW) x1 = ADV_SW;
    if (y1 > ADV_SH) y1 = ADV_SH;
    for (int yy = y; yy < y1; yy++) {
        uint16_t *p = &C->px[yy * ADV_SW];
        if (a >= 32) for (int xx = x; xx < x1; xx++) p[xx] = c;
        else for (int xx = x; xx < x1; xx++) p[xx] = blend(c, p[xx], a);
    }
}
static int A0 = 32;   // 網頁版 globalAlpha（敵人淡入淡出）
static void R(float x, float y, int w, int h, uint16_t c) { fill(iround(x), iround(y), w, h, c, A0); }
static void sline(float fx0, float fy0, float fx1, float fy1, uint16_t c, int a, int wdt)
{
    int x0 = iround(fx0), y0 = iround(fy0), x1 = iround(fx1), y1 = iround(fy1);
    int dx = abs(x1 - x0), dy = -abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx + dy;
    for (int n = 0; n < 400; n++) {
        if (wdt <= 1) pset(x0, y0, c, a);
        else fill(x0 - wdt / 2, y0 - wdt / 2, wdt, wdt, c, a);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}
static void arc(float cx, float cy, float r, float a0, float a1, uint16_t c, int a, int wdt)
{
    int n = (int)(r * (a1 - a0)) + 2;
    float px = cx + cosf(a0) * r, py = cy + sinf(a0) * r;
    for (int i = 1; i <= n; i++) {
        float q = a0 + (a1 - a0) * i / n, x = cx + cosf(q) * r, y = cy + sinf(q) * r;
        sline(px, py, x, y, c, a, wdt);
        px = x; py = y;
    }
}

// 背景：網頁版在大畫面（240×224，y 從 24 開始）畫，這裡縮一半畫在小畫布上
static void brect(float X, float Y, float W, float H, uint16_t c, int a)
{
    int x = (int)floorf(X), y = (int)floorf(Y) - BT, w = (int)ceilf(W), h = (int)ceilf(H);
    if (w <= 0 || h <= 0) return;
    int x0 = x >> 1, y0 = y >> 1, x1 = (x + w + 1) >> 1, y1 = (y + h + 1) >> 1;
    if (x1 <= x0) x1 = x0 + 1;
    if (y1 <= y0) y1 = y0 + 1;
    fill(x0, y0, x1 - x0, y1 - y0, c, a);
}
static void bline(int x0, int y0, int x1, int y1, uint16_t c, int a)
{
    int dx = abs(x1 - x0), dy = -abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx + dy;
    int lx = -999, ly = -999;
    for (int n = 0; n < 800; n++) {
        int X = x0 >> 1, Y = (y0 - BT) >> 1;
        if (X != lx || Y != ly) { pset(X, Y, c, a); lx = X; ly = Y; }
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}
static void bpoly(const int16_t (*p)[2], int n, uint16_t c, int a)
{
    for (int i = 1; i < n; i++) bline(p[i - 1][0], p[i - 1][1], p[i][0], p[i][1], c, a);
}

// ---------------- 畫圖（從快閃讀調色盤索引）----------------
enum { M_PAL, M_SIL };
// 原圖 (sx,sy,sw,sh) → 畫布 (dx,dy,dw,dh)，最近鄰縮放；pal = 用哪組顏色（NULL = 原圖）；M_SIL = 整張塗成 col
static void blit(const adv_img_t *im, int sx, int sy, int sw, int sh, int dx, int dy, int dw, int dh, bool flip,
                 int mode, const uint16_t *pal, uint16_t col, int a)
{
    if (!im || !im->pix || sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0 || a <= 0) return;
    if (!pal) pal = im->pal;
    int npal = im->npal;
    for (int yy = 0; yy < dh; yy++) {
        int Y = dy + yy;
        if ((unsigned)Y >= ADV_SH) continue;
        int syy = sy + yy * sh / dh;
        if ((unsigned)syy >= (unsigned)im->h) continue;
        const uint8_t *src = im->pix + syy * im->w;
        uint16_t *row = &C->px[Y * ADV_SW];
        int xa = dx < 0 ? -dx : 0, xb = dx + dw > ADV_SW ? ADV_SW - dx : dw;
        for (int xx = xa; xx < xb; xx++) {
            int k = xx * sw / dw, sxx = flip ? sx + sw - 1 - k : sx + k;
            if ((unsigned)sxx >= (unsigned)im->w) continue;
            uint8_t ix = src[sxx];
            if (!ix || ix >= npal) continue;
            uint16_t c = mode == M_SIL ? col : pal[ix];
            uint16_t *p = &row[dx + xx];
            *p = a >= 32 ? c : blend(c, *p, a);
        }
    }
}
static void blit_all(const adv_img_t *im, int dx, int dy, int dw, int dh, int mode, const uint16_t *pal, uint16_t col, int a)
{
    blit(im, 0, 0, im->w, im->h, dx, dy, dw, dh, false, mode, pal, col, a);
}
static inline bool opaque(const adv_img_t *im, int x, int y)
{
    return (unsigned)x < (unsigned)im->w && (unsigned)y < (unsigned)im->h && im->pix[y * im->w + x];
}
// 武器（和無人機）：outline = 保留原色＋外描一圈 col（圖變成 (w+2)×(h+2)，握把點 +1）；否則整把乘上 col。
// 以握把 (gx,gy) 為中心轉 ang 弧度後，握把對到畫布 (hx,hy)
static void wpix(const adv_img_t *im, bool outline, uint16_t col, int vx, int vy, int X, int Y)
{
    if (outline) {
        int x = vx - 1, y = vy - 1;
        if (opaque(im, x, y)) {
            uint8_t ix = im->pix[y * im->w + x];
            if (ix < im->npal) pset(X, Y, im->pal[ix], 32);
        } else if (opaque(im, x - 1, y) || opaque(im, x + 1, y) || opaque(im, x, y - 1) || opaque(im, x, y + 1)) pset(X, Y, col, 32);
    } else if (opaque(im, vx, vy)) {
        uint8_t ix = im->pix[vy * im->w + vx];
        if (ix < im->npal) pset(X, Y, mul565(im->pal[ix], col), 32);
    }
}
static void draw_rot(const adv_img_t *im, bool outline, uint16_t col, int gx, int gy, float ang, int hx, int hy)
{
    int w = im->w + (outline ? 2 : 0), h = im->h + (outline ? 2 : 0);
    if (outline) { gx++; gy++; }
    ang = roundf(ang / 0.02f) * 0.02f;
    if (fabsf(ang) < 0.001f) {
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) wpix(im, outline, col, x, y, hx - gx + x, hy - gy + y);
        return;
    }
    float ca = cosf(ang), sa = sinf(ang);
    // 四個角轉過去的範圍（跟網頁版 rotNN 一樣）
    float xs[4] = {0, (float)w, 0, (float)w}, ys[4] = {0, 0, (float)h, (float)h}, mnx = 1e9f, mny = 1e9f, mxx = -1e9f, mxy = -1e9f;
    for (int i = 0; i < 4; i++) {
        float px = gx + (xs[i] - gx) * ca - (ys[i] - gy) * sa, py = gy + (xs[i] - gx) * sa + (ys[i] - gy) * ca;
        if (px < mnx) mnx = px;
        if (py < mny) mny = py;
        if (px > mxx) mxx = px;
        if (py > mxy) mxy = py;
    }
    int x0 = (int)floorf(mnx), y0 = (int)floorf(mny), W = (int)ceilf(mxx) - x0, H = (int)ceilf(mxy) - y0;
    int32_t CA = (int32_t)(ca * 65536), SA = (int32_t)(sa * 65536), G0 = gx * 65536, G1 = gy * 65536;
    for (int y = 0; y < H; y++) {
        int32_t dy2 = (y0 + y) * 65536 + 32768 - G1;   // Q16
        for (int x = 0; x < W; x++) {
            int32_t dx2 = (x0 + x) * 65536 + 32768 - G0;
            int64_t sx = (int64_t)G0 + (((int64_t)dx2 * CA + (int64_t)dy2 * SA) / 65536);
            int64_t sy = (int64_t)G1 + ((-(int64_t)dx2 * SA + (int64_t)dy2 * CA) / 65536);
            if (sx < 0 || sy < 0) continue;
            int ix = (int)(sx >> 16), iy = (int)(sy >> 16);
            if (ix < 0 || iy < 0 || ix >= w || iy >= h) continue;
            wpix(im, outline, col, ix, iy, hx - (gx - x0) + x, hy - (gy - y0) + y);
        }
    }
}

// ---------------- 找圖 ----------------
static void get(slot_t *s, const char *k) { s->has = adv_art_get(k, &s->im); }
static int meta(const slot_t *s, int i, int d) { return s->has ? adv_meta(&s->im, i, d) : d; }
static int cfgv(int i, int d) { return meta(&C->cfg, i, d); }

static const look_t *find_look(const char *k)
{
    for (size_t i = 0; i < sizeof(LOOKS) / sizeof(LOOKS[0]); i++) if (!strcmp(LOOKS[i].k, k)) return &LOOKS[i];
    return NULL;
}
static void load_art(void)
{
    char k[40];
    for (int i = 1; i <= 3; i++) {
        snprintf(k, sizeof k, "h%d", i); get(&C->h[i], k);
        snprintf(k, sizeof k, "h%df", i); get(&C->hf[i], k);
        if (C->h[i].has && !C->h[i].im.pix) C->h[i].has = false;
    }
    get(&C->hg, "hg"); get(&C->hgf, "hgf"); get(&C->hk, "hk"); get(&C->hu, "hu"); get(&C->cfg, "cfg");
    snprintf(k, sizeof k, "bg%d", C->w.bg % 10); get(&C->bgp, k);
    if (C->bgp.has && (!C->bgp.im.pix || C->bgp.im.w != ADV_SW || C->bgp.im.h != ADV_SH)) C->bgp.has = false;
    for (int i = 0; i < 3; i++) {
        C->look[i] = C->w.wl[i][0] ? find_look(C->w.wl[i]) : NULL;
        C->wpn[i].has = false;
        if (C->w.wl[i][0] && i < 2) { snprintf(k, sizeof k, "w_%s", C->w.wl[i]); get(&C->wpn[i], k); }
    }
    C->dpic.has = false;
    if (C->w.wl[2][0]) {
        snprintf(k, sizeof k, "d_%s", C->w.wl[2]);
        get(&C->dpic, k);
        if (!C->dpic.has) get(&C->dpic, "d_bee");
    }
    C->art_crc = adv_art_crc();
}

// ---------------- 怪 ----------------
static const char *cur_kind(void) { return C->boss ? C->boss_kind : C->w.nmob ? C->w.mob[C->kind_i].k : "punk"; }
static bool is_big(void) { return C->boss || C->elite; }

static void hue_pal(const adv_img_t *im, int deg)   // 網頁版 hued()：每個顏色的色相轉 deg 度（黑白灰不換）
{
    float h0 = deg / 360.0f;
    for (int i = 0; i < im->npal && i < 256; i++) {
        uint16_t c = im->pal[i];
        float r = ((c >> 11) & 31) / 31.0f, g = ((c >> 5) & 63) / 63.0f, b = (c & 31) / 31.0f;
        float mx = fmaxf(r, fmaxf(g, b)), mn = fminf(r, fminf(g, b)), l = (mx + mn) / 2, dd = mx - mn;
        if (dd < 0.08f || !i) { C->hue_pal[i] = c; continue; }
        float sa = l > 0.5f ? dd / (2 - mx - mn) : dd / (mx + mn);
        float h = mx == r ? (g - b) / dd + (g < b ? 6 : 0) : mx == g ? (b - r) / dd + 2 : (r - g) / dd + 4;
        h = fmodf(h / 6 + h0, 1.0f);
        float q = l < 0.5f ? l * (1 + sa) : l + sa - l * sa, pp = 2 * l - q, rgb[3];
        for (int k = 0; k < 3; k++) {
            float tt = h + (k == 0 ? 1.0f / 3 : k == 1 ? 0 : -1.0f / 3);
            tt = fmodf(tt + 1, 1.0f);
            rgb[k] = tt < 1.0f / 6 ? pp + (q - pp) * 6 * tt : tt < 0.5f ? q : tt < 2.0f / 3 ? pp + (q - pp) * (2.0f / 3 - tt) * 6 : pp;
        }
        C->hue_pal[i] = (uint16_t)((iround(rgb[0] * 31) << 11) | (iround(rgb[1] * 63) << 5) | iround(rgb[2] * 31));
    }
}
// 這隻怪用哪張圖、換多少色（網頁版 enemy() 開頭那段）
static void pick_enemy_art(void)
{
    const char *kind = cur_kind();
    bool big = is_big(), mob = IN(kind, MOB_K);
    int bgi = C->w.bg;
    char k[40];
    slot_t s;
    C->e_img.has = false; C->e_bigE = false; C->e_key[0] = 0;
    if (big) {
        snprintf(k, sizeof k, "e_%s_big_%d", kind, bgi); get(&s, k);
        if (!s.has) {
            slot_t t2; snprintf(k, sizeof k, "e_%s_%d", kind, bgi); get(&t2, k);
            if (!t2.has) { snprintf(k, sizeof k, "e_%s_big", kind); get(&s, k); }
        }
        if (s.has) { C->e_img = s; C->e_bigE = true; }
    }
    if (!C->e_img.has) { snprintf(k, sizeof k, "e_%s_%d", kind, bgi); get(&C->e_img, k); }
    if (!C->e_img.has) { snprintf(k, sizeof k, "e_%s", kind); get(&C->e_img, k); }
    if (C->e_img.has && !C->e_img.im.pix) C->e_img.has = false;
    snprintf(k, sizeof k, big && mob ? "f_%s_big" : "f_%s", kind); get(&C->e_fit, k);
    // 換色
    bool rc_on = cfgv(7, 1) != 0, n2 = C->w.g > 10;
    int loop2 = rc_on ? cfgv(8, 150) : 0, el = rc_on ? cfgv(9, 40) : 0, infc = rc_on ? cfgv(10, 90) : 0;
    bool rc = !C->boss && C->w.nmob && C->w.mob[C->kind_i].rc;
    int deg = mob ? (big ? (C->e_bigE ? 0 : el) + (n2 ? loop2 : 0) : (rc ? loop2 : 0) + (C->inf ? infc : 0)) : 0;
    C->hue_deg = ((deg % 360) + 360) % 360;
    if (C->e_img.has && C->hue_deg) hue_pal(&C->e_img.im, C->hue_deg);
}
static void new_mob(float walk)
{
    if (!C->w.nmob) return;
    C->kind_i = (int)(rndf() * C->w.nmob) % C->w.nmob;
    C->elite = rndf() < C->w.elite_pm / 1000.0f;
    C->inf = !C->elite && rndf() < C->w.inf_pm / 1000.0f;
    C->hp = 1; C->dead = 0; C->enemy_hurt = 0; C->show = 0; C->walk = walk;
    pick_enemy_art();
}

// ---------------- 姿勢（網頁版 heroPose / heroOrigin）----------------
static const look_t *cur_look(void) { int i = C->use_melee ? 1 : 0; return C->w.wl[i][0] ? C->look[i] : NULL; }
static int cur_slot(void) { int i = C->use_melee ? 1 : 0; return C->w.wl[i][0] ? i : -1; }

static void hero_pose(pose_t *P)
{
    memset(P, 0, sizeof *P);
    const look_t *L = cur_look();
    P->base = L && L->b >= 1 && L->b <= 3 ? L->b : 1;
    P->anim = A_IDLE; P->f = (int)floorf(C->t * 2) % 2;
    if (C->hurt > 0) { P->anim = A_HURT; P->f = 0; }
    else if (C->cast_id >= 0) { P->anim = A_SPECIAL; P->f = 0; }
    else if (C->swing > 0) { P->anim = A_ATTACK; P->f = C->swing > 0.24f ? 0 : 1; }
    int si = C->h[P->base].has ? P->base : (P->base == 3 && C->h[1].has) ? 1 : C->h[1].has ? 1 : C->h[2].has ? 2 : C->h[3].has ? 3 : 0;
    const adv_img_t *A = si ? &C->h[si].im : NULL;
    P->set = A; P->A = A;
    P->front = si && C->hf[si].has ? &C->hf[si].im : NULL;
    const slot_t *SH = P->anim == A_HURT ? &C->hg : P->anim == A_SPECIAL ? &C->hk : NULL;
    P->one = SH && SH->has && SH->im.pix;
    int hx = ADV_NONE, hy = ADV_NONE, cx = ADV_NONE, cy = ADV_NONE, fx = ADV_NONE, fy = ADV_NONE, ax = ADV_NONE, ay = ADV_NONE;
    if (P->one) {
        A = &SH->im; P->A = A;
        P->fw = adv_meta(A, 0, 80); P->fh = adv_meta(A, 1, 80);
        if (P->anim == A_HURT) {
            int n = adv_meta(A, 2, 1); if (n < 1) n = 1;
            P->n = n; P->f = C->hits % n; P->flip = adv_meta(A, 3, 0);
            hx = adv_meta(A, 5 + P->f * 4, ADV_NONE); hy = adv_meta(A, 6 + P->f * 4, ADV_NONE);
            ax = adv_meta(A, 7 + P->f * 4, ADV_NONE); ay = adv_meta(A, 8 + P->f * 4, ADV_NONE);
            P->front = C->hgf.has ? &C->hgf.im : NULL;
        } else {
            P->n = 1; P->f = 0; P->flip = adv_meta(A, 4, 0);
            cx = adv_meta(A, 2, ADV_NONE); cy = adv_meta(A, 3, ADV_NONE);
            P->front = NULL;
        }
        P->row = 0;
    } else if (A) {
        P->fw = adv_meta(A, 0, 64); P->fh = adv_meta(A, 1, 64); P->flip = adv_meta(A, 3, 0);
        static const uint8_t ROW[4] = {5, 7, 30, 32};
        int r = adv_meta(A, ROW[P->anim], ADV_NONE), n = adv_meta(A, ROW[P->anim] + 1, 1);
        if (r == ADV_NONE) { r = adv_meta(A, 5, 0); n = adv_meta(A, 6, 1); }
        P->row = r; P->n = n < 1 ? 1 : n;
        if (adv_meta(A, 9, ADV_NONE) != ADV_NONE) {   // 有握把點
            int i = P->anim == A_IDLE ? 9 + P->f * 2 : P->anim == A_ATTACK ? 13 + P->f * 2 : P->anim == A_HURT ? 34 : 36;
            hx = adv_meta(A, i, ADV_NONE); hy = adv_meta(A, i + 1, ADV_NONE);
            if (hx == ADV_NONE) { hx = adv_meta(A, 9, 0); hy = adv_meta(A, 10, 0); }
        }
        int fi = P->anim == A_ATTACK ? 21 + P->f * 2 : P->anim == A_IDLE ? 17 + P->f * 2 : 17;
        fx = adv_meta(A, fi, ADV_NONE); fy = adv_meta(A, fi + 1, ADV_NONE);
        if (fx == ADV_NONE) { fx = adv_meta(A, 17, ADV_NONE); fy = adv_meta(A, 18, ADV_NONE); }
        cx = adv_meta(A, 38, ADV_NONE); cy = adv_meta(A, 39, ADV_NONE);
    } else { P->fw = 64; P->fh = 64; }
    P->offx = iround((64 - P->fw) / 2.0f); P->offy = 64 - P->fh;
    int pb = P->base == 2 ? 1 : 0;
    bool from_art = hx != ADV_NONE;
    if (!from_art && !(P->one && P->anim == A_HURT)) { hx = PH_HAND[pb][P->anim][P->f][0]; hy = PH_HAND[pb][P->anim][P->f][1]; }
    P->guard = P->one && P->anim == A_HURT && from_art;
    P->has_aim = P->guard && ax != ADV_NONE;
    if (hx == ADV_NONE) { hx = PH_HAND[pb][A_HURT][0][0]; hy = PH_HAND[pb][A_HURT][0][1]; }
    if (cx == ADV_NONE) { cx = 52; cy = 9; }
    P->has_fore = fx != ADV_NONE;
    if (P->flip) {
        hx = P->fw - 1 - hx; cx = P->fw - 1 - cx;
        if (P->has_fore) fx = P->fw - 1 - fx;
        if (P->has_aim) ax = P->fw - 1 - ax;
    }
    P->hx = hx + P->offx; P->hy = hy + P->offy; P->cx = cx + P->offx; P->cy = cy + P->offy;
    if (P->has_fore) { P->fx = fx + P->offx; P->fy = fy + P->offy; }
    if (P->has_aim) { P->ax = ax + P->offx; P->ay = ay + P->offy; }
}
static void rise_of(const pose_t *P, float dt)
{
    if (!P->set || !adv_meta(P->set, 2, 0)) { C->RISE = 0; C->LEAN = 0; return; }
    C->hold = C->swing > 0 || C->pend ? 0.35f : fmaxf(0, C->hold - dt);
    bool up = C->hold > 0;
    C->rise = fmaxf(0, fminf(1, C->rise + (up ? dt / 0.12f : -dt / 0.28f)));
    float k = C->rise * C->rise * (3 - 2 * C->rise);
    C->LEAN = iround(adv_meta(P->set, 29, 2) * k);
    C->RISE = iround(adv_meta(P->set, 28, 1) * k);
}
static void hero_origin(const pose_t *P, int *ox, int *oy)
{
    bool au = P->set && adv_meta(P->set, 2, 0), kick = C->swing > 0.16f && C->swing <= 0.24f;
    int x = HERO_X + C->LEAN + (C->swing > 0 && C->swing <= 0.24f ? -1 : 0), y = HERO_Y - C->RISE;
    if (au && kick) {
        if (P->base == 3) x += 3; else { x -= 1; y += 1; }
        if ((int)floorf(C->swing * 60) % 2) y += 1;
    }
    *ox = x + (C->shake > 0 ? (int)(rnd32() % 3) - 1 : 0);
    *oy = y;
}
static const slot_t *wdef(void) { int s = cur_slot(); return s >= 0 && C->wpn[s].has ? &C->wpn[s] : NULL; }
static float tilt_deg(const pose_t *P, const slot_t *def)
{
    int v = def ? adv_meta(&def->im, 6, ADV_NONE) : ADV_NONE;
    if (v == ADV_NONE && P->set && !P->one) v = adv_meta(P->set, 25, ADV_NONE);
    if (v == ADV_NONE && !(P->has_fore && def && adv_meta(&def->im, 4, ADV_NONE) != ADV_NONE)) v = cfgv(0, 20);
    return v == ADV_NONE ? 0 : (float)v;
}
static float grip_angle(const pose_t *P, const slot_t *def)
{
    if (!P->has_fore || !def) return 0;
    int gx = adv_meta(&def->im, 0, 0), gy = adv_meta(&def->im, 1, 0), fx = adv_meta(&def->im, 4, ADV_NONE), fy = adv_meta(&def->im, 5, 0);
    if (fx == ADV_NONE) return 0;
    float a = atan2f((float)(P->fy - P->hy), (float)(P->fx - P->hx)) - atan2f((float)(fy - gy), (float)(fx - gx));
    return fabsf(a) < 0.03f ? 0 : a;
}
static float hero_angle(const pose_t *P, const slot_t *def) { return grip_angle(P, def) - tilt_deg(P, def) * (float)M_PI / 180; }
static void weapon_off(const pose_t *P, const slot_t *def, int *x, int *y)
{
    int ax = ADV_NONE, ay = 0;
    if (P->set) { ax = adv_meta(P->set, 26, ADV_NONE); ay = adv_meta(P->set, 27, 0); }
    if (ax == ADV_NONE) { ax = cfgv(1, 0); ay = cfgv(2, 0); }
    *x = ax + (def ? adv_meta(&def->im, 7, 0) : 0);
    *y = ay + (def ? adv_meta(&def->im, 8, 0) : 0);
}
static void muzzle(int *mx, int *my)
{
    pose_t P; hero_pose(&P);
    int ox, oy, wx, wy; hero_origin(&P, &ox, &oy);
    const slot_t *def = wdef();
    weapon_off(&P, def, &wx, &wy);
    ox += wx; oy += wy;
    if (def) {
        float a = hero_angle(&P, def);
        int dx = adv_meta(&def->im, 2, 0) - adv_meta(&def->im, 0, 0), dy = adv_meta(&def->im, 3, 0) - adv_meta(&def->im, 1, 0);
        *mx = ox + P.hx + iround(dx * cosf(a) - dy * sinf(a));
        *my = oy + P.hy + iround(dx * sinf(a) + dy * cosf(a));
        return;
    }
    const look_t *L = cur_look();
    int len = L ? (L->len ? L->len : 6) : 2;
    float slope = L && L->blade ? 0.8f : 0.35f;
    *mx = ox + P.hx + len; *my = oy + P.hy - iround(len * slope);
}
static void cast_pt(int *x, int *y)
{
    pose_t P; hero_pose(&P);
    int ox, oy; hero_origin(&P, &ox, &oy);
    *x = ox + P.cx; *y = oy + P.cy;
}

// ---------------- 模擬（網頁版 step 那一段）----------------
static fx_t *fx_add(int k)
{
    for (int i = 0; i < NFX; i++) if (!C->fx[i].k) { memset(&C->fx[i], 0, sizeof(fx_t)); C->fx[i].k = (uint8_t)k; C->fx[i].cr = 1; return &C->fx[i]; }
    return NULL;
}
#define BG_FLOOR 10
static void en_pt(int *x, int *y, int *cx, int *cy)
{
    if (is_big()) { *x = 58; *y = 6; *cx = 88; *cy = 40; }
    else { *x = 76; *y = 36; *cx = 92; *cy = 52; }
    if (C->bgp.has) { *y += BG_FLOOR; *cy += BG_FLOOR; }   // 有背景圖：敵人站低一點（背景的地板比較低，跟網頁一樣）
}
// ---- v36 飄字傷害數字（網頁版 addNum）----
static bool s_nums_on = true;
void adv_render_set_nums(bool on) { s_nums_on = on; }
static void add_num(int x, int y, int32_t v, int k)
{
    if (!s_nums_on) return;
    int j = 0;
    for (int i = 0; i < NNUM; i++) {   // 空的格子；都滿了就蓋掉最舊的
        if (C->num[i].t <= 0) { j = i; break; }
        if (C->num[i].t > C->num[j].t) j = i;
    }
    num_t *n = &C->num[j];
    n->x = (int16_t)(x + (int)(rnd32() % 9) - 4); n->y = (int16_t)y; n->t = 0.001f; n->v = v; n->k = (uint8_t)k;
}
static float per_hit(void) { return 1 / fmaxf(0.3f, (C->w.tk100 / 100.0f) * (C->w.aps100 / 100.0f)); }
// 打到敵人：nk = 0 普攻（爆擊自動變紅）、2 駭客技能
static void hit_enemy_n(float frac, bool crit, int nk)
{
    int ex, ey, cx, cy; en_pt(&ex, &ey, &cx, &cy);
    C->enemy_hurt = 0.2f;
    {
        float base = C->w.hitdmg > 0 ? (float)C->w.hitdmg : 10;
        float v = base * frac / per_hit();
        if (crit) v *= (C->w.cdmg > 0 ? C->w.cdmg : 150) / 100.0f;
        add_num(cx, is_big() ? cy : cy - 6, (int32_t)fmaxf(1, v + 0.5f), crit ? 1 : nk);
    }
    if (C->boss) return;
    C->hp = fmaxf(0, C->hp - frac * (crit ? 1.6f : 1) / (C->inf ? 2 : C->elite ? 3 : 1));
    if (C->hp <= 0 && C->dead <= 0) C->dead = 0.8f;
}
static void hit_enemy(float frac, bool crit) { hit_enemy_n(frac, crit, 0); }
static void hero_attack(void)
{
    bool hg = C->w.wl[0][0], hb = C->w.wl[1][0];
    C->hit_n++;
    if ((C->use_melee ? C->hit_n % 2 == 0 : C->hit_n % 4 == 0) && hg && hb) { C->use_melee = !C->use_melee; C->swap = 0.2f; }
    if (!hg) C->use_melee = true;
    if (!hb) C->use_melee = false;
    C->swing = 0.42f;
    C->pend = true;
    C->pend_w = cur_slot();
    C->pend_crit = rndf() < C->w.crit / 100.0f;
}
static void fire(void)
{
    const look_t *L = C->pend_w >= 0 ? C->look[C->pend_w] : NULL;
    int r = C->pend_w >= 0 ? C->w.wr[C->pend_w] : 0;
    int mx, my, ex, ey, cx, cy; muzzle(&mx, &my); en_pt(&ex, &ey, &cx, &cy);
    int k = L ? L->fx : F_SHOCK;
    fx_t *e = fx_add(k);
    if (e) {
        e->r = (uint8_t)r; e->x0 = (int16_t)mx; e->y0 = (int16_t)my; e->x1 = (int16_t)cx; e->y1 = (int16_t)cy;
        e->home = L && L->home; e->thin = L && L->thin; e->bigw = L && L->big; e->cr = C->pend_crit ? 1.6f : 1;
    }
    fx_t *f = fx_add(F_FLASH);
    if (f) { f->x0 = (int16_t)mx; f->y0 = (int16_t)my; f->r = (uint8_t)r; f->big = L && L->b == 2; }
    if ((L && (k == F_BEAM || k == F_RAIL || k == F_LOB) && L->th >= 3) || C->pend_crit) C->shake = 0.18f;
    float tk = C->w.tk100 / 100.0f, aps = C->w.aps100 / 100.0f;
    float per = 1 / fmaxf(0.3f, tk * aps);
    float delay = k == F_BEAM || k == F_RAIL || k == F_ZAP || k == F_WHIP ? 0.02f : k == F_LOB ? 0.35f : 0.16f;
    C->has_hit = true; C->hit_t = delay; C->hit_frac = per * (0.85f + rndf() * 0.3f); C->hit_crit = C->pend_crit;
}
static void cast_skill(int id)
{
    C->cast_id = id; C->cast_t = 0;
    fx_add(F_SK_OVL + id);
    if (id == 3) return;                    // fw 防火牆
    if (id == 1) { C->next_enemy += 2; return; }   // frz
    hit_enemy_n(id == 5 ? 0.5f : id == 4 && C->hp < 0.25f ? 1 : 0.18f / fmaxf(0.3f, C->w.tk100 / 400.0f), false, 2);
}
static int sk_index(const char *id)
{
    for (int i = 0; i < 6; i++) if (!strcmp(id, SK_ID[i])) return i;
    return -1;
}
void adv_render_step(float dt)
{
    if (!C) return;
    if (dt > 0.2f) dt = 0.2f;
    C->t += dt;
    for (int i = 0; i < NNUM; i++) if (C->num[i].t > 0) { C->num[i].t += dt; if (C->num[i].t > 0.8f) C->num[i].t = 0; }
    for (int i = 0; i < NFX; i++) if (C->fx[i].k) C->fx[i].t += dt;
    if (C->boss) {
        if (C->boss_done) {
            if (C->dead > 0) C->dead -= dt;
            C->boss_end_t += dt;
            if (C->boss_end_t >= 1.3f && !C->boss_fin) C->boss_fin = true;
            return;
        }
        C->boss_t += dt;
        float q = fminf(1, C->boss_t / C->boss_dur);
        C->hp = C->boss_win ? 1 - q : 1 - q * (1 - C->boss_left);
        if (!C->boss_rage && C->hp < C->w.rage_pm / 1000.0f && C->hp > 0) { C->boss_rage = true; C->shake = 0.3f; }
        if (q >= 1) {
            C->boss_done = true; C->boss_end_t = 0;
            if (C->boss_win) { C->hp = 0; C->dead = 1.2f; }
        }
    }
    if (C->walk > 0) { C->walk -= dt; return; }
    if (C->dead > 0) {
        C->dead -= dt;
        if (C->dead <= 0 && !C->boss) new_mob(0.9f / (1 + C->w.vehpct / 100.0f));
        return;
    }
    C->show = fminf(1, C->show + dt * 4);
    float aps = fminf(4, fmaxf(0.4f, C->w.aps100 / 100.0f));
    C->next_hit -= dt;
    if (C->next_hit <= 0) { hero_attack(); C->next_hit = 1 / aps + 0.25f; }
    for (int i = 0; i < C->w.nsk; i++) {
        int id = sk_index(C->w.sk[i].id);
        if (id < 0) continue;
        if (!C->sk_init[id]) { C->sk_init[id] = true; C->next_skill[id] = C->w.sk[i].cd * (0.3f + rndf() * 0.5f); }
        C->next_skill[id] -= dt * (C->w.util / 100.0f);
        if (C->next_skill[id] <= 0) { cast_skill(id); C->next_skill[id] = (float)C->w.sk[i].cd; break; }
    }
    C->next_enemy -= dt;
    if (C->next_enemy <= 0) {
        C->next_enemy = C->boss && C->boss_rage ? 0.9f + rndf() * 0.5f : 1.6f + rndf();
        C->hurt = 0.25f; C->hits++;
        float loss = fmaxf(0.03f, fminf(0.5f, (C->w.taken_pm / 1000.0f) / fmaxf(1, C->w.tk100 / 160.0f)));
        // v36 飄字：閃避（綠 MISS，不扣血）、格擋（藍，扣一半）、其他白字。只是演出，不影響數值
        float r = rndf(), hp = C->w.hpmax > 0 ? (float)C->w.hpmax : 100;
        int nk = r < 0.15f ? 3 : r < 0.35f ? 4 : 0;
        if (nk == 4) loss *= 0.5f;
        if (nk != 3) C->hero_hp = fmaxf(0.08f, C->hero_hp - loss);
        add_num(HERO_X + 30, HERO_Y + 8, nk == 3 ? 0 : (int32_t)fmaxf(1, loss * hp + 0.5f), nk);
        fx_add(F_HITME);
    }
    C->hero_hp = fminf(1, C->hero_hp + dt * 0.03f);
    if (C->pend && C->swing <= 0.24f) { fire(); C->pend = false; }
    if (C->has_hit) { C->hit_t -= dt; if (C->hit_t <= 0) { hit_enemy(C->hit_frac, C->hit_crit); C->has_hit = false; } }
    C->shake = fmaxf(0, C->shake - dt); C->swap = fmaxf(0, C->swap - dt);
    C->swing = fmaxf(0, C->swing - dt); C->hurt = fmaxf(0, C->hurt - dt); C->enemy_hurt = fmaxf(0, C->enemy_hurt - dt);
    if (C->cast_id >= 0) { C->cast_t += dt; if (C->cast_t > 0.6f) C->cast_id = -1; }
}

// ---------------- 晞亞 ----------------
static void ph_hero(const pose_t *P, int ox, int oy)   // 沒有美術圖時的暫代圖（網頁版 phHero）
{
#define p(x, y, w, h, c) R(ox + (x), oy + (y), (w), (h), (c))
    const uint16_t suit = HX(0x1A1C2A), line = HX(0x00F0FF), skin = HX(0xE7CFC6), seam = HX(0xB89A94);
    bool up = P->anim == A_ATTACK || P->anim == A_SPECIAL;
    int dy = up ? 0 : P->anim == A_HURT ? 22 : 18 + P->f, lg = 18 - (dy - 6 > 0 ? dy - 6 : 0);
    p(17, 22 + dy, 26, 20, suit); p(18, 23 + dy, 24, 2, line); p(29, 25 + dy, 2, 15, line); p(17, 38 + dy, 26, 2, HX(0x2B2E40));
    p(20, 20 + dy, 20, 3, skin); p(29, 20 + dy, 1, 3, seam);
    p(18, 42 + dy, 10, lg, suit); p(32, 42 + dy, 10, lg, suit);
    if (up && P->anim == A_SPECIAL) {
        uint16_t lc = C->cast_id >= 0 ? SKCOL[C->cast_id] : line;
        p(40, 21, 4, 4, skin); p(43, 18, 4, 4, skin); p(46, 15, 4, 4, skin); p(49, 12, 3, 3, skin); p(51, 8, 3, 4, skin);
        p(42, 21, 1, 1, lc); p(45, 18, 1, 1, lc); p(48, 15, 1, 1, lc);
    } else if (up && P->base != 2) { p(14, 24, 4, 14, skin); p(14, 30, 4, 1, line); p(40, 20, 4, 4, skin); p(44, 17, 4, 4, skin); p(46, 18, 2, 1, line); p(48, 14, 3, 3, skin); }
    else if (up) { p(38, 21, 6, 4, skin); p(28, 20, 12, 3, skin); p(33, 20, 1, 3, line); }
    else if (P->anim == A_HURT) { p(13, 9 + dy, 8, 3, skin); p(39, 9 + dy, 8, 3, skin); p(16, 9 + dy, 1, 1, line); p(43, 9 + dy, 1, 1, line); }
    else { p(36, 34 + (dy - 18), 8, 3, skin); p(40, 35 + (dy - 18), 1, 1, line); if (P->base == 2) p(26, 33 + (dy - 18), 10, 3, skin); }
    int hy = 6 + dy;
    p(20, hy, 20, 8, HX(0xFF8CC4)); p(19, hy + 7, 22, 6, HX(0xC79BE0)); p(19, hy + 12, 22, 4, HX(0x6FB8F0)); p(21, hy + 16, 18, 2, HX(0xF2E6C9));
    p(20, hy + 1, 20, 2, line);
    if (P->anim == A_HURT) p(19, hy - 1, 22, 1, HX(0xFF2A6D));
#undef p
}
static void code_weapon(const look_t *L, int r, int hx, int hy)
{
    uint16_t c = RCOL[r], dk = HX(0x30384A);
    if (L && L->fist) { R(hx - 3, hy - 3, 6, 5, dk); R(hx - 2, hy - 2, 4, 1, c); return; }
    if (L && L->fx == F_WHIP) { R(hx - 1, hy - 1, 3, 3, dk); R(hx, hy, 1, 1, c); if ((int)floorf(C->t * 4) % 2) R(hx + 2, hy - 2, 1, 1, c); return; }
    int len = L && L->len ? L->len : 8, tk = L && L->th ? L->th : 2;
    bool bl = L && L->blade;
    float slope = bl ? 0.8f : 0.35f;
    for (int i = 0; i < len; i++) R(hx + i, hy - iround(i * slope) - (bl ? 0 : tk - 1), 1, bl ? 1 : tk, i < 2 && bl ? dk : bl ? c : i % 4 == 1 ? c : dk);
    if (!bl) R(hx + 1, hy - iround(slope) - tk, len - 2, 1, c);
    if (L && L->coil) for (int i = 3; i < len - 2; i += 3) R(hx + i, hy - iround(i * slope) - tk - 1, 1, 1, c);
    if (L && L->dot && (int)floorf(C->t * 3) % 2) R(hx + len + 2, hy - iround(len * slope) - 1, 1, 1, HX(0xFF2A6D));
}
static void draw_weapon(const pose_t *P, int ox, int oy)
{
    int s = cur_slot();
    if (s < 0) return;
    const look_t *L = C->look[s];
    int r = C->w.wr[s] & 7; if (r > 4) r = 4;
    uint16_t c = RCOL[r];
    int hx = ox + P->hx, hy = oy + P->hy;
    const slot_t *def = wdef();
    if (P->guard) {   // 防禦：握把貼洋紅點，指向綠點；沒有綠點用待機的角度
        float a = 0;
        if (def) {
            int gx = adv_meta(&def->im, 0, 0), gy = adv_meta(&def->im, 1, def->im.h - 1);
            int mx = adv_meta(&def->im, 2, def->im.w - 1), my = adv_meta(&def->im, 3, 0);
            if (P->has_aim) a = atan2f((float)(P->ay - P->hy), (float)(P->ax - P->hx)) - atan2f((float)(my - gy), (float)(mx - gx));
            else if (P->set) {
                pose_t Q = *P;
                Q.hx = adv_meta(P->set, 9, ADV_NONE); Q.hy = adv_meta(P->set, 10, 0);
                Q.fx = adv_meta(P->set, 17, ADV_NONE); Q.fy = adv_meta(P->set, 18, 0); Q.has_fore = Q.fx != ADV_NONE; Q.one = false;
                if (Q.hx != ADV_NONE) a = hero_angle(&Q, def);
            }
            draw_rot(&def->im, adv_meta(&def->im, 9, 0), c, gx, gy, a, hx, hy);
        } else code_weapon(L, r, hx, hy);
        return;
    }
    int wx, wy; weapon_off(P, def, &wx, &wy);
    hx += wx; hy += wy;
    if (def) draw_rot(&def->im, adv_meta(&def->im, 9, 0), c, adv_meta(&def->im, 0, 0), adv_meta(&def->im, 1, def->im.h - 1), hero_angle(P, def), hx, hy);
    else code_weapon(L, r, hx, hy);
    if (r == 4 && (int)floorf(C->t * 6) % 2) R(hx + 4, hy - 6, 1, 1, 0xFFFF);
}
static void hero_sheet(const adv_img_t *im, const pose_t *P, int ox, int oy)
{
    int f = P->f < P->n - 1 ? P->f : P->n - 1;
    blit(im, f * P->fw, P->row * P->fh, P->fw, P->fh, ox + P->offx, oy + P->offy, P->fw, P->fh, P->flip, M_PAL, NULL, 0, 32);
}
static void hack_hud(int x, int y)
{
    uint16_t col = C->cast_id >= 0 ? SKCOL[C->cast_id] : HX(0x00F0FF);
    if (C->hu.has && C->hu.im.pix) {
        const adv_img_t *H = &C->hu.im;
        int fw = adv_meta(H, 0, H->w), fh = adv_meta(H, 1, H->h), n = adv_meta(H, 2, 1), f = (int)floorf(C->t * 8) % (n < 1 ? 1 : n);
        int anx = adv_meta(H, 3, 0), any = adv_meta(H, 4, fh >> 1), ddx = adv_meta(H, 5, 2), ddy = adv_meta(H, 6, 0);
        float skx = adv_meta(H, 7, 0) / 100.0f, sky = adv_meta(H, 8, 0) / 100.0f;
        bool tint = adv_meta(H, 9, 0), flip = adv_meta(H, 10, 1);   /* v34：預設左右翻（斜面朝敵人），帶點透明 */
        float k = fminf(1, C->cast_t * 6);
        int sw = (int)fmaxf(1, iround(fw * k)), a = (int)floorf(C->t * 30) % 9 ? 22 : 14;
        int X0 = x + ddx, Y0 = y + ddy;
        for (int yy = 0; yy < fh; yy++) for (int xx = 0; xx < sw; xx++) {
            int sx = f * fw + (flip ? fw - 1 - xx : xx);
            if (!opaque(H, sx, yy)) continue;
            uint8_t ix = H->pix[yy * H->w + sx];
            if (ix >= H->npal) continue;
            float lx = (float)(xx - anx), ly = (float)(yy - any);
            int X = X0 + iround(lx + skx * ly), Y = Y0 + iround(ly + sky * lx);
            pset(X, Y, tint ? mul565(H->pal[ix], col) : H->pal[ix], a);
        }
        R(x - 1, y - 1, 3, 3, col);
        return;
    }
    float k = fminf(1, C->cast_t * 6);
    int w = iround(22 * k), h = iround(14 * k);
    int hx = x + 3, hy = iround(y - h / 2.0f);
    fill(hx, hy, w, h, col, 8);
    R(hx, hy, w, 1, col); R(hx, hy + h - 1, w, 1, col); R(hx, hy, 1, h, col); R(hx + w - 1, hy, 1, h, col);
    for (int i = 0; i < 3 && k >= 1; i++) R(hx + 3, hy + 3 + i * 3, 4 + (((int)floorf(C->t * 20) + i * 5) % 13), 1, col);
    if (k >= 1) { float a = C->t * 8; R(iround(hx + w - 6 + cosf(a) * 3), iround(hy + h / 2.0f + sinf(a) * 3), 2, 2, 0xFFFF); }
    R(x - 1, y - 1, 3, 3, col);
}
static void glitch(uint16_t col, float p)
{
    int n = 3 + (int)(rnd32() % 3);
    for (int i = 0; i < n; i++) {
        int y = (int)(rnd32() % 108), h = 1 + (int)(rnd32() % 3), dx = iround((rndf() - 0.5f) * 6);
        for (int yy = y; yy < y + h && yy < ADV_SH; yy++) {
            uint16_t *row = &C->px[yy * ADV_SW];
            if (dx > 0) memmove(row + dx, row, (ADV_SW - dx) * 2);
            else if (dx < 0) memmove(row, row - dx, (ADV_SW + dx) * 2);
        }
    }
    int a = A32(0.5f * (1 - p / 0.35f));
    for (int i = 0; i < 2; i++) fill(0, (int)(rnd32() % 108), ADV_SW, 1, i ? HX(0xFF2A6D) : col, a);
}
static void draw_drone(int ox, int oy, const pose_t *P)
{
    if (!C->w.wl[2][0] || !cfgv(4, 1)) return;
    int fh = P->set ? adv_meta(P->set, 1, 64) : 64;
    int bx = ox + 8 > 4 ? ox + 8 : 4, by = oy + 64 - fh + 4;
    int r = C->w.wr[2] > 4 ? 4 : C->w.wr[2];
    uint16_t c = RCOL[r];
    int dx = iround(bx + cfgv(5, 0) + sinf(C->t * 2) * 3), dy = iround(by + cfgv(6, 0) + cosf(C->t * 3) * 2);
    if (C->dpic.has && C->dpic.im.pix) {
        const adv_img_t *im = &C->dpic.im;
        int W = im->w + 2, H = im->h + 2, x0 = dx - (W >> 1) + 3, y0 = dy - (H >> 1) + 1;
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) wpix(im, true, c, x, y, x0 + x, y0 + y);
        return;
    }
    R(dx, dy, 7, 3, HX(0x30384A)); R(dx + 1, dy + 1, 5, 1, c);
    if (!strcmp(C->w.wl[2], "shield")) fill(dx - 1, dy + 3, 9, 1, HX(0x00F0FF), 13);
    if (!strcmp(C->w.wl[2], "turret")) R(dx + 7, dy + 1, 3, 1, HX(0x8A94A6));
    if ((int)floorf(C->t * 10) % 2) fill(dx - 1, dy - 1, 9, 1, 0xFFFF, 9);
}
static void hero(float dt)
{
    pose_t P; hero_pose(&P);
    rise_of(&P, dt);
    int ox, oy; hero_origin(&P, &ox, &oy);
    fill(HERO_X + 6, HERO_Y + 60, 44, 3, 0, 17);
    if (!(C->hurt > 0 && (int)floorf(C->t * 20) % 2)) {
        bool has = P.A && P.A->pix, drawn = false;
        bool free_ = (P.anim == A_HURT && !P.guard) || P.anim == A_SPECIAL;
        int wb = P.A ? adv_meta(P.A, P.one && P.anim == A_SPECIAL ? 99 : 4, -1) : -1;
        if (wb < 0) wb = cfgv(3, -1);
        bool behind = wb < 0 ? true : wb != 0;
        bool back = has && !free_ && !(C->swap > 0) && behind;
        if (back) draw_weapon(&P, ox, oy);
        if (has) { hero_sheet(P.A, &P, ox, oy); drawn = true; }
        if (!drawn) ph_hero(&P, ox, oy);
        if (drawn && !free_ && !(C->swap > 0) && !back) draw_weapon(&P, ox, oy);
        else if (!drawn && P.anim != A_HURT && P.anim != A_SPECIAL && !(C->swap > 0)) draw_weapon(&P, ox, oy);
        if (drawn && !free_ && (!P.one || P.guard) && P.front && P.front->pix) hero_sheet(P.front, &P, ox, oy);
        if (P.anim == A_SPECIAL && C->cast_id >= 0) hack_hud(ox + P.cx, oy + P.cy);
    }
    draw_drone(ox, oy, &P);
    if (C->cast_id >= 0 && C->cast_t < 0.35f) glitch(SKCOL[C->cast_id], C->cast_t);
}

// ---------------- 敵人 ----------------
static void fx_pix(float x, float y, int w, int h, uint16_t c, float a) { fill(iround(x), iround(y), w, h, c, A32(a) * A0 / 32); }
static void fx_line(float x0, float y0, float x1, float y1, uint16_t c, float a)
{
    int n = (int)fmaxf(fmaxf(fabsf(x1 - x0), fabsf(y1 - y0)), 1);
    for (int i = 0; i <= n; i++) fx_pix(x0 + (x1 - x0) * i / n, y0 + (y1 - y0) * i / n, 1, 1, c, a);
}
static void sil_draw(const adv_img_t *im, int dx, int dy, int ew, int eh, uint16_t col, float a)
{
    blit_all(im, dx, dy, ew, eh, M_SIL, NULL, col, A32(a) * A0 / 32);
}
static void eye_pos(const adv_img_t *im, int i, float *fx, float *fy, bool *ok)
{
    *ok = false;
    const slot_t *F = &C->e_fit;
    int n = F->has ? adv_meta(&F->im, 3, 0) : 0;
    if (n > 0) {
        if (i >= n) return;
        int x = adv_meta(&F->im, 4 + i * 2, ADV_NONE), y = adv_meta(&F->im, 5 + i * 2, ADV_NONE);
        if (x == ADV_NONE) return;
        if (y >= 20000) { *fx = (float)x / im->w; *fy = (float)(y - 20000) / im->h; }
        else { *fx = x / 1000.0f; *fy = y / 1000.0f; }
        *ok = true; return;
    }
    n = adv_meta(im, 0, 0);
    if (i >= n) return;
    int x = adv_meta(im, 1 + i * 2, ADV_NONE), y = adv_meta(im, 2 + i * 2, ADV_NONE);
    if (x == ADV_NONE) return;
    *fx = x / 1000.0f; *fy = y / 1000.0f; *ok = true;
}
enum { T_NONE, T_AREA, T_INF, T_ELITE, T_BOSS, T_RAGE };
static void enemy_fx(const adv_img_t *im, const uint16_t *pal, int dx, int dy, int ew, int eh, int tier, int th)
{
    float t = C->t;
    int fm = cfgv(11, 63);
    bool F_elite = fm & 1, F_boss = fm & 2, F_eyes = fm & 4, F_rage = fm & 8, F_inf = fm & 16, F_area = fm & 32;
    bool on = tier == T_AREA ? F_area : tier == T_INF ? F_inf : tier == T_ELITE ? F_elite : (tier == T_BOSS || tier == T_RAGE) ? F_boss : false;
    bool boss = on && (tier == T_RAGE || (tier == T_BOSS && !F_rage));
    bool aura = on && (boss || tier == T_BOSS || tier == T_INF);
    uint16_t col = FX_COL[th];
    int step = (int)floorf(t * 12), seed = step * 977 + dx;
    if (on) {
        if (th == TH_VOID) for (int i = 0, n = boss ? 18 : 7; i < n; i++) {
            float ph = fmodf(t * 0.45f + i * 0.137f, 1), px = dx + ew * (0.1f + 0.8f * hashf(i * 31 + 5)) + sinf(t * 2 + i) * 2, py = dy + eh * (0.95f - ph * 1.05f);
            fx_pix(px, py, ph < 0.5f ? 2 : 1, ph < 0.5f ? 2 : 1, i % 3 == 0 ? 0 : i % 3 == 1 ? HX(0x5a1fb8) : HX(0xb04dff), (1 - ph) * 0.7f);
        }
        if (th == TH_BIO && boss) for (int i = 0; i < 6; i++) {
            float ph = fmodf(t * 0.35f + i * 0.21f, 1), px = dx + ew * (0.15f + 0.7f * hashf(i * 17 + 3)), py = dy + eh * (0.7f - ph * 0.8f);
            fx_pix(px, py, 2, 2, i % 2 ? HX(0xb04dff) : HX(0x7dff3a), (1 - ph) * 0.6f);
        }
        if (aura) {
            uint16_t ac = th == TH_VOID ? HX(0x7a2cff) : col;
            float a = boss ? 0.3f + 0.18f * sinf(t * 3) : 0.16f + 0.08f * sinf(t * 3);
            static const int8_t O[9][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}, {-2, 0}, {2, 0}, {0, -2}, {-1, -1}, {1, -1}};
            static const float AA[9] = {1, 1, 1, 1, 0.45f, 0.45f, 0.45f, 0.6f, 0.6f};
            for (int i = 0; i < 9; i++) sil_draw(im, dx + O[i][0], dy + O[i][1], ew, eh, ac, a * AA[i]);
        }
    }
    float lite = tier == T_AREA ? 0.45f : 1;
    bool burst = on && (th == TH_VIRUS ? hashf(seed) < (boss ? 0.32f : 0.26f) * lite
                                       : (th == TH_ROGUE || th == TH_VOLT) && hashf(seed) < (boss ? 0.1f : 0.05f) * lite);
    if (burst) {
        if (th == TH_VIRUS) { int o = boss ? 2 : 1; sil_draw(im, dx - o, dy, ew, eh, HX(0xff2bd6), 0.55f); sil_draw(im, dx + o, dy, ew, eh, HX(0x22f3ff), 0.55f); }
        for (int yy = 0; yy < eh;) {
            int bh = 2 + (int)floorf(hashf(seed * 13 + yy) * 4), hh = bh < eh - yy ? bh : eh - yy;
            int off = hashf(seed * 7 + yy * 3) < (th == TH_VIRUS ? 0.35f : 0.2f) ? iround((hashf(yy + seed) - 0.5f) * (th == TH_VIRUS ? 8 : 4)) : 0;
            // 這一條：原圖對應的列
            int sy0 = yy * im->h / eh, sy1 = (yy + hh) * im->h / eh;
            if (sy1 > sy0) blit(im, 0, sy0, im->w, sy1 - sy0, dx + off, dy + yy, ew, hh, false, M_PAL, pal, 0, A0);
            yy += bh;
        }
    } else blit_all(im, dx, dy, ew, eh, M_PAL, pal, 0, A0);
    if (on) {
        if (th == TH_VIRUS) for (int i = 0, n = boss ? 10 : 4; i < n; i++) {
            float ph = fmodf(t * 0.8f + i * 0.173f, 1), px = dx + ew * hashf(i * 13 + 1), py = dy + eh * (ph * 1.1f - 0.05f);
            fx_pix(px, py, hashf(i + step) < 0.5f ? 1 : 2, hashf(i * 3 + step) < 0.5f ? 2 : 1, HX(0x39ff14), 0.85f * (1 - ph));
        }
        if (th == TH_BIO) {
            sil_draw(im, dx, dy, ew, eh, hashf(step >> 2) < 0.5f ? HX(0x7dff3a) : HX(0xb04dff), (boss ? 0.14f : 0.12f) + (boss ? 0.1f : 0.08f) * sinf(t * 4));
            for (int i = 0, n = boss ? 7 : 3; i < n; i++) {
                float ph = fmodf(t * 0.6f + i * 0.29f, 1), px = dx + ew * (0.2f + 0.6f * hashf(i * 7 + 2)), py = dy + eh * (0.35f + 0.6f * hashf(i * 5 + 9)) + ph * 10;
                fx_pix(px, py, 1, 2, HX(0x7dff3a), 0.8f * (1 - ph));
            }
        }
        if (th == TH_ROGUE) {
            for (int j = 0, n = boss ? 2 : 1; j < n; j++) {
                int yy = (int)floorf(fmodf(t * 0.7f + j * 0.5f, 1) * eh);
                static const int8_t D[3] = {0, -1, -2};
                static const float AA[3] = {0.9f, 0.45f, 0.2f};
                for (int q = 0; q < 3; q++) {
                    int r2 = yy + D[q];
                    if (r2 < 0 || r2 >= eh) continue;
                    int sy = r2 * im->h / eh;
                    blit(im, 0, sy, im->w, 1, dx, dy + r2, ew, 1, false, M_SIL, NULL, HX(0xff2a2a), A32(AA[q]) * A0 / 32);
                }
            }
            if (boss && hashf(seed + 5) < 0.08f) sil_draw(im, dx, dy, ew, eh, HX(0xff2a2a), 0.25f);
        }
        if (th == TH_VOID && boss) sil_draw(im, dx, dy, ew, eh, 0, 0.18f + 0.08f * sinf(t * 2));
        if (th == TH_VOLT && hashf(seed + 11) < (boss ? 0.45f : 0.18f)) {
            for (int j = 0, n = boss ? 3 : 1; j < n; j++) {
                float px = dx + ew * hashf(seed + j * 41), py = dy + eh * hashf(seed + j * 43);
                for (int s2 = 0; s2 < 4; s2++) {
                    float nx = px + (hashf(seed + j * 7 + s2) - 0.5f) * 10, ny = py + (hashf(seed + j * 9 + s2) - 0.5f) * 10;
                    fx_line(px, py, nx, ny, s2 % 2 ? HX(0xfff6a0) : HX(0x33e6ff), 0.95f);
                    px = nx; py = ny;
                }
            }
            if (boss && hashf(seed + 3) < 0.2f) sil_draw(im, dx, dy, ew, eh, HX(0xe8fbff), 0.3f);
        }
        if (tier == T_ELITE && th == TH_VIRUS && burst && hashf(step + 99) < 0.5f) sil_draw(im, dx, dy, ew, eh, HX(0x39ff14), 0.18f);
    }
    if (boss && F_eyes) {
        float a = 0.75f + 0.25f * sinf(t * 6);
        for (int i = 0; i < 2; i++) {
            float fx3, fy3; bool ok;
            eye_pos(im, i, &fx3, &fy3, &ok);
            if (!ok) continue;
            int ex = iround(dx + fx3 * ew), eyy = iround(dy + fy3 * eh);
            fx_pix(ex - 3, eyy - 2, 7, 5, HX(0xff1a1a), 0.22f * a); fx_pix(ex - 2, eyy - 1, 5, 3, HX(0xff1a1a), 0.5f * a);
            fx_pix(ex - 6, eyy, 4, 1, HX(0xff1a1a), 0.5f * a);
            fx_pix(ex - 1, eyy, 2, 1, HX(0xff4a3a), 1); fx_pix(ex, eyy, 1, 1, HX(0xffd6c8), 1);
        }
    }
}
static void enemy(void)
{
    const char *kind = cur_kind();
    bool big = is_big();
    int x, y, cx, cy; en_pt(&x, &y, &cx, &cy);
    const mpal_t *P = &PALS[(C->w.city > 0 ? 1 : 0) % 4];
    int sc = big ? 2 : 1, bob = iround(sinf(C->t * 2.5f + 1) * (IN(kind, MOB_FLY) ? 2 : 1));
    if (C->enemy_hurt > 0 && (int)floorf(C->t * 20) % 2) return;
    A0 = A32(C->dead > 0 ? fmaxf(0, C->dead / 0.8f) : C->show);
    if (C->e_img.has) {
        const adv_img_t *im = &C->e_img.im;
        int drop = IN(kind, BOSS_K) ? 20 : 0;
        fill(x + 4 * sc, y + drop + (30 + bob) * sc, 24 * sc, 2 * sc, 0, 17 * A0 / 32);
        int fs = meta(&C->e_fit, 2, 100);
        float k2 = (big && !C->e_bigE && im->h <= 40 ? 1.4f : 1) * (fs > 0 ? fs / 100.0f : 1);
        int ew = iround(im->w * k2), eh = iround(im->h * k2);
        int dx = iround(x + 16 * sc - ew / 2.0f) + meta(&C->e_fit, 0, 0), dy = iround(y + drop + (31 + bob) * sc - eh) + meta(&C->e_fit, 1, 0);
        bool n2 = C->w.g > 10, rage = big && C->boss && C->boss_rage;
        int tier = big ? (rage ? T_RAGE : IN(kind, BOSS_K) ? T_BOSS : T_ELITE) : C->inf ? T_INF : n2 ? T_AREA : T_NONE;
        int bgi = C->w.bg >= 0 ? C->w.bg % 10 : 0, th = cfgv(12 + bgi, FX_THEME_DEF[bgi]);
        if (th < 0 || th > 4) th = 0;
        enemy_fx(im, C->hue_deg ? C->hue_pal : NULL, dx, dy, ew, eh, tier, th);
        A0 = 32;
        return;
    }
    // 沒有圖：程式畫的（網頁版的四種形狀）
    for (size_t i = 0; i < sizeof(MOB_FB) / sizeof(MOB_FB[0]); i++) if (!strcmp(kind, MOB_FB[i][0])) { kind = MOB_FB[i][1]; break; }
#define r(px, py, w, h, c) R(x + (px) * sc, y + ((py) + bob) * sc, (w) * sc, (h) * sc, (c))
    const uint16_t gray = HX(0x8A94A6), dark = HX(0x22252F), skin = HX(0xD9B8A8);
    if (!strcmp(kind, "punk") || !strcmp(kind, "brute") || !strcmp(kind, "captain") || !strcmp(kind, "guard") || !strcmp(kind, "surgeon")) {
        r(10, 8, 12, 9, skin); r(10, 5, 12, 4, P->a); r(14, 1, 4, 4, P->a);
        r(12, 11, 3, 2, 0); r(17, 11, 3, 2, P->c);
        r(8, 17, 16, 10, P->b); r(8, 17, 16, 2, P->a);
        r(4, 18, 4, 9, !strcmp(kind, "brute") ? gray : skin); r(24, 18, 4, 9, gray);
        r(10, 27, 5, 4, dark); r(17, 27, 5, 4, dark);
        if (!strcmp(kind, "surgeon")) { r(26, 14, 2, 10, HX(0xE8F0F5)); r(2, 14, 2, 10, HX(0xE8F0F5)); }
        if (!strcmp(kind, "captain")) r(8, 3, 16, 3, HX(0x2C2A24));
        if (!strcmp(kind, "guard")) { r(9, 4, 14, 3, HX(0xE8F0F5)); r(11, 10, 10, 2, HX(0x00F0FF)); }
    } else if (!strcmp(kind, "drone") || !strcmp(kind, "cleaner") || !strcmp(kind, "mirror")) {
        r(8, 10, 16, 10, P->b); r(10, 12, 12, 6, P->a); r(14, 14, 4, 2, P->c);
        r(2, 8, 8, 2, gray); r(22, 8, 8, 2, gray);
        if ((int)floorf(C->t * 12) % 2) { fill(x + 1 * sc, y + (7 + bob) * sc, 10 * sc, sc, 0xFFFF, 11 * A0 / 32); fill(x + 21 * sc, y + (7 + bob) * sc, 10 * sc, sc, 0xFFFF, 11 * A0 / 32); }
        r(15, 20, 2, 5, gray);
        if (!strcmp(kind, "cleaner")) { r(6, 20, 20, 6, P->b); r(8, 26, 4, 3, dark); r(20, 26, 4, 3, dark); }
        if (!strcmp(kind, "mirror")) { r(10, 4, 12, 6, HX(0xFF7AB6)); r(10, 10, 12, 2, HX(0x00F0FF)); }
    } else if (!strcmp(kind, "dog") || !strcmp(kind, "crab")) {
        r(4, 14, 20, 9, P->b); r(20, 9, 9, 8, P->b); r(26, 11, 2, 2, P->c); r(24, 15, 6, 2, P->a);
        r(5, 23, 3, 6, dark); r(19, 23, 3, 6, dark); r(0, 12, 5, 2, P->a);
        if (!strcmp(kind, "crab")) { r(0, 6, 6, 6, P->a); r(26, 4, 6, 6, P->a); }
    } else {
        r(9, 4, 14, 9, P->b); r(11, 7, 10, 3, P->c); r(7, 13, 18, 13, P->b); r(9, 15, 14, 2, P->a);
        r(3, 13, 4, 12, gray); r(25, 13, 4, 12, gray); r(10, 26, 5, 5, dark); r(17, 26, 5, 5, dark);
        if (!strcmp(kind, "volt")) for (int i = 0; i < 3; i++) r(4 + i * 10 + ((int)floorf(C->t * 10) % 3), 0, 1, 4, P->c);
        if (!strcmp(kind, "mech")) { r(5, 0, 22, 4, HX(0xE8F0F5)); r(14, -4, 4, 4, HX(0xFF2A6D)); }
    }
#undef r
    A0 = 32;
}

// ---------------- 攻擊特效（網頁版 drawFx）----------------
static void draw_fx(void)
{
    int ex, ey, ECX, ECY; en_pt(&ex, &ey, &ECX, &ECY);
    for (int i = 0; i < NFX; i++) {
        fx_t *e = &C->fx[i];
        if (!e->k) continue;
        float p = e->t;
        uint16_t c = RCOL[e->r > 4 ? 4 : e->r];
#define LERP(q, X, Y) float X = e->x0 + (e->x1 - e->x0) * (q), Y = e->y0 + (e->y1 - e->y0) * (q)
#define KILL(life) if (p > (life)) { e->k = 0; continue; }
        switch (e->k) {
        case F_FLASH:
            KILL(0.08f);
            R(e->x0 - 2, e->y0 - 2, e->big ? 6 : 4, e->big ? 6 : 4, 0xFFFF); R(e->x0 - 3, e->y0 - 1, e->big ? 8 : 6, 2, HX(0xFCEE0A));
            break;
        case F_SHOT: case F_BURST: case F_PELLET: {
            int n = e->k == F_BURST ? 3 : e->k == F_PELLET ? 4 : 1;
            KILL(0.16f + (e->k == F_BURST ? 0.12f : 0));
            for (int k = 0; k < n; k++) {
                float q = fminf(1, (p - (e->k == F_BURST ? k * 0.05f : 0)) / 0.16f);
                if (q <= 0 || q >= 1) continue;
                float spr = e->k == F_PELLET ? (k - 1.5f) * 4 * q : 0, bend = e->home ? sinf(q * (float)M_PI) * -10 : 0;
                LERP(q, x, y);
                R(x - 3, y + spr + bend, 4, 1, c); R(x, y + spr + bend, 1, 1, 0xFFFF);
            }
            break;
        }
        case F_BEAM: case F_RAIL: {
            KILL(0.22f);
            int wd = (int)fmaxf(1, iround((e->thin ? 1 : e->k == F_RAIL ? 1 : 2) * e->cr)), a = A32(1 - p / 0.22f);
            sline(e->x0, e->y0, e->x1, e->y1, c, a, wd);
            sline(e->x0, e->y0, e->x1, e->y1, 0xFFFF, a, 1);
            if (e->k == F_RAIL) for (float q = 0.1f; q < 1; q += 0.2f) { LERP(q, x, y); arc(x, y, 2, 0, 2 * (float)M_PI, c, a, 1); }
            break;
        }
        case F_LOB:
            KILL(0.6f);
            if (p < 0.35f) { float q = p / 0.35f; LERP(q, x, y); R(x - 1, y - sinf(q * (float)M_PI) * 20 - 1, 2, 2, c); }
            else {
                float q = (p - 0.35f) / 0.25f, rr = 4 + q * 10;
                int a = A32(1 - q);
                for (int yy = (int)-rr; yy <= (int)rr; yy++) { int hw = (int)sqrtf(fmaxf(0, rr * rr - yy * yy)); fill(e->x1 - hw, e->y1 + yy, hw * 2 + 1, 1, c, a); }
            }
            break;
        case F_SLASH: case F_WAVE: {
            KILL(0.26f);
            float q = p / 0.26f, rad = ((e->k == F_WAVE ? 8 : 6) + (e->bigw ? 3 : 0)) * e->cr;
            LERP(q, x, y);
            arc(x - rad / 2, y, rad, -1.1f, 1.1f, c, 32, e->k == F_WAVE ? 2 : 1);
            arc(x - rad / 2 - 1, y, rad - 2, -0.8f, 0.8f, 0xFFFF, 32, 1);
            break;
        }
        case F_WHIP: {
            KILL(0.3f);
            float q = fminf(1, p / 0.12f), qx = (e->x0 + e->x1) / 2.0f, qy = fminf(e->y0, e->y1) - 25 + p * 40;
            float ex2 = e->x0 + (e->x1 - e->x0) * q, ey2 = e->y0 + (e->y1 - e->y0) * q, px = e->x0, py = e->y0;
            for (int s = 1; s <= 12; s++) {
                float u = s / 12.0f, x = (1 - u) * (1 - u) * e->x0 + 2 * (1 - u) * u * qx + u * u * ex2, y = (1 - u) * (1 - u) * e->y0 + 2 * (1 - u) * u * qy + u * u * ey2;
                sline(px, py, x, y, c, 32, 1); px = x; py = y;
            }
            break;
        }
        case F_SHOCK: {
            KILL(0.3f);
            float q = fminf(1, p / 0.2f), rx = (2 + q * 5) * e->cr, ry = (3 + q * 6) * e->cr;
            LERP(q, x, y);
            float px = x + rx, py = y;
            for (int s = 1; s <= 20; s++) { float a = s * 2 * (float)M_PI / 20, nx = x + cosf(a) * rx, ny = y + sinf(a) * ry; sline(px, py, nx, ny, c, 32, 1); px = nx; py = ny; }
            break;
        }
        case F_ZAP: {
            KILL(0.2f);
            uint16_t cc = (int)floorf(p * 40) % 2 ? c : 0xFFFF;
            float px = e->x0, py = e->y0;
            for (int k = 1; k <= 8; k++) { LERP(k / 8.0f, x, y); y += k < 8 ? (rndf() - 0.5f) * 7 : 0; sline(px, py, x, y, cc, 32, 1); px = x; py = y; }
            break;
        }
        case F_HITME:
            KILL(0.2f);
            R(HERO_X + 16 + rndf() * 30, HERO_Y + 14 + rndf() * 24, 2, 2, HX(0xFF2A6D));
            break;
        case F_SK_OVL: {
            KILL(0.5f);
            int x0, y0; cast_pt(&x0, &y0);
            float x = (float)x0, y = (float)y0, sx = (ECX - x) / 8, sy = (ECY - y) / 8;
            for (int k = 0; k < 8; k++) { float nx = x + sx, ny = y + sy + (rndf() - 0.5f) * 8; sline(x, y, nx, ny, HX(0x00F0FF), 32, 1); x = nx; y = ny; }
            break;
        }
        case F_SK_FRZ:
            KILL(0.9f);
            for (int k = 0; k < 10; k++) fill(ECX - 18 + ((k * 13) % 36), ECY - 20 + ((k * 7 + (int)floorf(p * 30)) % 40), 3, 2, k % 2 ? HX(0x00F0FF) : HX(0xE6F9FF), 21);
            break;
        case F_SK_BRN:
            KILL(0.7f);
            for (int k = 0; k < 8; k++) R(ECX - 14 + rndf() * 28, ECY + 12 - rndf() * 30 * p, 1, 3, k % 2 ? HX(0xFF8A3D) : HX(0xFCEE0A));
            break;
        case F_SK_FW: {
            KILL(0.8f);
            int a = A32(1 - p);
            float px = HERO_X + 32 + 30, py = HERO_Y + 34;
            for (int k = 1; k <= 6; k++) { float an = k / 6.0f * 2 * (float)M_PI, x = HERO_X + 32 + cosf(an) * 30, y = HERO_Y + 34 + sinf(an) * 28; sline(px, py, x, y, HX(0x00F0FF), a, 1); px = x; py = y; }
            break;
        }
        case F_SK_CHN: {
            KILL(0.5f);
            int x0, y0; cast_pt(&x0, &y0);
            for (int k = 0; k < 8; k++) R(x0 + (ECX - x0) * k / 8.0f, y0 + (ECY - y0) * k / 8.0f + (k % 2) * 2, 4, 1, HX(0x00FF9C));
            break;
        }
        case F_SK_ICE:
            KILL(0.9f);
            fill(ECX - 26, ECY - 30, 52, 60, 0, 27);
            for (int k = 0; k < 8; k++) { int hh = (int)(((k * 11) % 40) * fminf(1, p * 3)); fill(ECX - 24 + k * 6, ECY + 28 - hh, 3, hh, HX(0x00F0FF), 27); }
            break;
        default: e->k = 0;
        }
#undef LERP
#undef KILL
    }
}

// ---------------- 背景（網頁版 bg / BGS，縮一半）----------------
typedef struct { uint16_t sky0, sky1, far, near, ground, n1, n2, line; } scpal_t;
static const scpal_t SCPAL[2] = {
    {HX(0x120A24), HX(0x2A1546), HX(0x22163A), HX(0x2E1F4A), HX(0x110E20), HX(0x00F0FF), HX(0xFF2A6D), HX(0x00F0FF)},
    {HX(0x0E191C), HX(0x3D2516), HX(0x203130), HX(0x323A2C), HX(0x141816), HX(0x3FE0C8), HX(0xFF8A3D), HX(0xFF8A3D)},
};
#define W 240
#define LINE_A 6    // "#xxxxxx33" ≈ 0.2
static uint32_t sd_s;
static void seeded(int n) { sd_s = (uint32_t)(n * 9301 + 49297); }
static float sr(void) { sd_s = (sd_s * 9301 + 49297) % 233280; return sd_s / 233280.0f; }
static uint16_t mix565(uint16_t a, uint16_t b, float k) { return blend(b, a, A32(k)); }
static void sky(const scpal_t *P) { for (int i = 0; i < 16; i++) brect(0, BT + i * 14, W, 14, mix565(P->sky0, P->sky1, i / 15.0f), 32); }
static void skyline(const scpal_t *P, int seed, int y0, int hMin, int hMax, uint16_t col, float t, float speed)
{
    seeded(seed);
    int off = (int)floorf(fmodf(t * speed, 300));
    for (int x = -40; x < W + 40; x += 18 + (int)floorf(sr() * 12)) {
        int h = hMin + (int)floorf(sr() * (hMax - hMin)), w = 16 + (int)floorf(sr() * 12), xx = (((x - off) % (W + 60)) + W + 60) % (W + 60) - 30;
        brect(xx, y0 - h, w, h, col, 32);
        for (int i = 0; i < 6; i++) if (sr() < 0.7f) {
            int wx = xx + 3 + (int)floorf(sr() * (w - 6)), wy = y0 - h + 5 + (int)floorf(sr() * (h - 8));
            brect(wx, wy, 2, 2, sr() < 0.5f ? P->n1 : P->n2, 13);
        }
    }
}
static void floor_(const scpal_t *P, float t, bool move)
{
    brect(0, HZ, W, BT + 224 - HZ, P->ground, 32);
    for (int i = 0; i < 7; i++) brect(0, HZ + 6 + i * i * 2, W, 1, P->line, LINE_A);
    int off = move ? (int)fmodf(t * 40, 24) : 0;
    for (int x = -24; x < W + 24; x += 24) bline(x - off + 12, HZ, iround((x - off) * 1.8f - 96), BT + 223, P->line, LINE_A);
}
static void neon(int x, int y, int w, int h, uint16_t c, float t, int k)
{
    bool on = ((int)floorf(t * 2 + k) % 7) != 0;
    brect(x, y, w, h, c, on ? 32 : 6); brect(x + 2, y + 2, w - 4, h - 4, HX(0x05060A), 32);
    if (on) brect(x + 3, y + h / 2 - 1, w - 6, 2, c, 32);
}
static void bg(float t)
{
    if (C->bgp.has) {   // v34：有場景背景圖就直接畫圖；第二座城（第 11 關起）蓋一層暗紅，跟網頁一樣
        blit_all(&C->bgp.im, 0, 0, ADV_SW, ADV_SH, M_PAL, NULL, 0, 32);
        if (C->w.city) fill(0, 0, ADV_SW, ADV_SH, HX(0x3A0018), 11);
        return;
    }
    const scpal_t *P = &SCPAL[C->w.city ? 1 : 0];
    brect(0, BT, W, 224, P->sky0, 32);
    const uint16_t G8 = HX(0x8A94A6);
    switch (C->w.bg) {
    default:
    case 0:
        skyline(P, 3, HZ, 50, 110, P->far, t, 3); brect(0, BT, 34, HZ - BT, P->near, 32); brect(206, BT, 34, HZ - BT, P->near, 32);
        neon(8, 60, 18, 30, P->n2, t, 0); neon(212, 76, 20, 14, P->n1, t, 3); floor_(P, t, true);
        for (int i = 0; i < 4; i++) brect(30 + i * 52, 200 + (i % 2) * 18, 26, 2, P->n1, 9);
        break;
    case 1:
        skyline(P, 5, HZ, 40, 80, P->far, t, 2);
        for (int i = 0; i < 4; i++) {
            int x = 6 + i * 60; brect(x, 112, 48, 44, P->near, 32);
            for (int k = 0; k < 48; k += 8) brect(x + k, 108, 6, 6, k % 16 ? P->n2 : P->n1, 32);
            brect(x + 20, 120 + sinf(t * 2 + i) * 2, 4, 6, HX(0xFCEE0A), 32);
        }
        floor_(P, t, true);
        break;
    case 2: {
        brect(0, BT, W, HZ - BT, HX(0x07070C), 32);
        for (int r = 0; r < 4; r++) {
            int k = r * 14;
            int16_t pp[6][2] = {{k, HZ}, {k, 70 + k}, {40 + k, 40 + k}, {W - 40 - k, 40 + k}, {W - k, 70 + k}, {W - k, HZ}};
            bpoly(pp, 6, r ? P->far : P->n1, r ? 32 : 17);
        }
        for (int i = 0; i < 6; i++) brect(fmodf(fmodf(i * 50 - t * 60, 300) + 300, 300) - 30, 64, 14, 2, P->n2, 17);
        floor_(P, t, true); brect(0, 196, W, 2, G8, 32); brect(0, 220, W, 2, G8, 32);
        break;
    }
    case 3:
        skyline(P, 9, HZ, 60, 100, P->far, t, 3); brect(20, 70, 90, 86, P->near, 32); brect(130, 82, 90, 74, P->near, 32);
        neon(48, 78, 26, 18, P->n1, t, 1); brect(58, 81, 6, 12, P->n1, 32); brect(55, 84, 12, 6, P->n1, 32);
        for (int i = 0; i < 5; i++) brect(132, 90 + i * 12, 86, 1, G8, 13);
        floor_(P, t, true);
        break;
    case 4:
        sky(P); skyline(P, 11, 150, 20, 60, P->far, t, 6);
        for (int i = 0; i < 40; i++) brect((i * 53) % W, BT + 4 + (i * 29) % 60, 1, 1, 0xFFFF, 17);
        brect(26, 88, 4, 68, G8, 32); brect(18, 88, 20, 2, G8, 32);
        if ((int)floorf(t * 2) % 2) brect(27, 84, 2, 2, P->n2, 32);
        brect(196, 110, 30, 46, P->near, 32); brect(196, 106, 30, 4, HX(0x3A3F52), 32); floor_(P, t, true);
        break;
    case 5:
        brect(0, BT, W, HZ - BT, HX(0x0D1218), 32);
        for (int x = 0; x < W; x += 16) for (int y = BT; y < HZ; y += 16) brect(x, y, 15, 15, HX(0x121A22), 32);
        for (int i = 0; i < 3; i++) {
            brect(30 + i * 70, 70, 36, 24, HX(0x05060A), 32); brect(32 + i * 70, 72, 32, 20, P->n1, 6);
            brect(34 + i * 70, 76 + (((int)floorf(t * 8) + i * 3) % 12), 20, 1, P->n1, 32);
        }
        for (int i = 0; i < 2; i++) { brect(20 + i * 180, 100, 18, 56, HX(0x9FE8FF), 4); brect(20 + i * 180, 100 + fmodf(t * 20 + i * 30, 50), 18, 3, HX(0x9FE8FF), 11); }
        floor_(P, t, false);
        break;
    case 6: {
        sky(P); brect(170, 40, 4, 90, G8, 32); brect(110, 40, 90, 4, G8, 32); brect(140, 44, 1, 30, G8, 32);
        const uint16_t cc[4] = {P->n2, P->n1, HX(0xFF8A3D), HX(0x3A3F52)};
        for (int i = 0; i < 8; i++) brect((i % 4) * 54 + 4, 116 - (i / 4) * 20, 50, 18, cc[(i * 3) % 4], 21);
        brect(0, 136, W, 22, HX(0x0A1A22), 32);
        for (int x = 0; x < W; x += 6) brect(x, 140 + sinf(x / 9.0f + t * 2) * 2, 4, 1, HX(0x1E4A55), 32);
        floor_(P, t, true);
        break;
    }
    case 7: {
        brect(0, BT, W, HZ - BT, HX(0x0A0C0E), 32);
        for (int i = 0; i < 4; i++) {
            int k = i * 10;
            int16_t pp[5][2] = {{k, HZ}, {k, 60 + k}, {W / 2, 34 + k}, {W - k, 60 + k}, {W - k, HZ}};
            bpoly(pp, 5, i ? P->far : HX(0x3A3F52), 32);
        }
        for (int y = 60; y < HZ; y += 10) for (int x = (y % 20) / 2; x < W; x += 20) brect(x, y, 18, 1, HX(0x1A1F24), 32);
        brect(0, HZ - 14, W, 14, HX(0x0E2A22), 32);
        for (int x = 0; x < W; x += 8) brect(x, HZ - 10 + sinf(x / 7.0f + t * 3), 5, 1, P->n1, 11);
        floor_(P, t, false);
        break;
    }
    case 8:
        sky(P);
        for (int i = 0; i < 3; i++) {
            int x = 20 + i * 80; brect(x + 14, 50, 3, 106, G8, 32);
            int16_t pp[3][2] = {{x, 60}, {x + 15, 50}, {x + 31, 60}}; bpoly(pp, 3, G8, 32);
        }
        bline(0, 64, W, 58, G8, 17); bline(0, 72, W, 66, G8, 17);
        for (int i = 0; i < 3; i++) { brect(10 + i * 80, 120, 40, 36, P->near, 32); brect(16 + i * 80, 126, 28, 4, P->n1, 13); }
        if (rndf() < 0.15f) { int x = (int)(rndf() * W); bline(x, 60, x + (int)((rndf() - 0.5f) * 20), 90, HX(0xFCEE0A), 32); }
        floor_(P, t, true);
        break;
    case 9:
        sky(P);
        for (int i = 0; i < 4; i++) {
            int x = 10 + i * 58, h = 90 + (i % 2) * 30;
            brect(x, HZ - h, 48, h, HX(0x0F1626), 32);
            for (int y = HZ - h + 4; y < HZ; y += 8) for (int k = 4; k < 44; k += 8) {
                if ((y + k + i) % 3) brect(x + k, y, 4, 4, HX(0x16223A), 32);
                else brect(x + k, y, 4, 4, P->n1, 11);
            }
        }
        neon(92, 40, 56, 16, P->n2, t, 2); floor_(P, t, true);
        break;
    }
    brect(150, 156, 76, 5, 0, 13); brect(156, 160, 64, 2, P->n1, 9);   // platform
}
#undef W

// ---------------- 對外 ----------------
bool adv_render_open(void)
{
    if (C) return true;
    C = calloc(1, sizeof(ctx_t));
    if (!C) return false;
    C->rng = 0x12345678u ^ (uint32_t)(uintptr_t)C;
    C->hero_hp = 1; C->next_enemy = 1.5f; C->hp = 1; C->cast_id = -1;
    return true;
}
void adv_render_close(void) { free(C); C = NULL; }
bool adv_render_is_open(void) { return C != NULL; }
size_t adv_render_ctx_size(void) { return sizeof(ctx_t); }
void adv_render_world(const adv_world_t *w, bool nm)
{
    if (!C) return;
    bool sk_changed = w->nsk != C->w.nsk;
    C->w = *w;
    if (!C->w.util) C->w.util = 100;
    if (sk_changed) memset(C->sk_init, 0, sizeof C->sk_init);
    load_art();
    if (C->kind_i >= C->w.nmob) C->kind_i = 0;
    if (nm || !C->w.nmob) new_mob(nm ? 0.6f : 0);
    else pick_enemy_art();
}
void adv_render_art_changed(void)
{
    if (!C) return;
    load_art();
    pick_enemy_art();
}
void adv_render_boss(bool win, int left_pm, int dur_ms, const char *kind)
{
    if (!C) return;
    C->boss = true; C->boss_done = false; C->boss_fin = false; C->boss_rage = false;
    C->boss_win = win; C->boss_left = left_pm / 1000.0f; C->boss_dur = dur_ms > 500 ? dur_ms / 1000.0f : 3;
    C->boss_t = 0; C->hp = 1; C->dead = 0; C->show = 1; C->walk = 0; C->elite = false; C->inf = false;
    snprintf(C->boss_kind, sizeof C->boss_kind, "%s", kind);
    pick_enemy_art();
}
bool adv_render_in_boss(void) { return C && C->boss; }
bool adv_render_boss_finished(void)
{
    if (!C || !C->boss || !C->boss_fin) return false;
    C->boss = false; C->boss_fin = false;
    new_mob(0.8f);
    return true;
}
// 3×5 的小數字（M、K 寬一點），畫在小畫布上，放大兩倍就是 6×10 點
static const char *const GLY[] = {
    "###", "#.#", "#.#", "#.#", "###",   "##.", ".#.", ".#.", ".#.", "###",   "###", "..#", "###", "#..", "###",
    "###", "..#", "###", "..#", "###",   "#.#", "#.#", "###", "..#", "..#",   "###", "#..", "###", "..#", "###",
    "###", "#..", "###", "#.#", "###",   "###", "..#", "..#", ".#.", ".#.",   "###", "#.#", "###", "#.#", "###",
    "###", "#.#", "###", "..#", "###",
    "#.#", "#.#", "##.", "#.#", "#.#",   ".##", "#..", ".#.", "..#", "##.",   "###", ".#.", ".#.", ".#.", "###",
};
static const char *const GLY_M[5] = { "#...#", "##.##", "#.#.#", "#...#", "#...#" };   // M（MISS、百萬）
static const char *gly(char c, int r)   // 一列；不認得的字 → NULL
{
    if (c >= '0' && c <= '9') return GLY[(c - '0') * 5 + r];
    if (c == 'K') return GLY[50 + r];
    if (c == 'S') return GLY[55 + r];
    if (c == 'I') return GLY[60 + r];
    if (c == 'M') return GLY_M[r];
    return NULL;
}
static int str_w(const char *s) { int w = 0; for (; *s; s++) { const char *g = gly(*s, 0); if (g) w += (int)strlen(g) + 1; } return w > 0 ? w - 1 : 0; }
static void num_text(char *b, size_t n, const num_t *e)
{
    if (e->k == 3) { snprintf(b, n, "MISS"); return; }
    long v = e->v;
    if (v >= 10000000) snprintf(b, n, "%ldM", v / 1000000);
    else if (v >= 10000) snprintf(b, n, "%ldK", v / 1000);
    else snprintf(b, n, "%ld", v);
}
static void draw_nums(void)
{
    static const uint32_t NC[5] = { 0xFFFFFF, 0xFF2A6D, 0xFCEE0A, 0x00FF9C, 0x3D8BFF };
    for (int i = 0; i < NNUM; i++) {
        const num_t *e = &C->num[i];
        if (e->t <= 0) continue;
        char b[12];
        num_text(b, sizeof b, e);
        int w = str_w(b), x0 = e->x - w / 2, y0 = e->y - 5 - iround(e->t * 12);   // 0.8 秒往上飄 10 格
        int a = e->t > 0.6f ? A32((0.8f - e->t) / 0.2f) : 32;
        uint32_t cc = NC[e->k < 5 ? e->k : 0];
        uint16_t col = HX(cc), sh = HX(0x05060A);
        for (int pass = 0; pass < 2; pass++) {   // 先畫一圈暗邊，再畫字（小字在亮背景上也看得清楚）
            int x = x0;
            for (const char *p = b; *p; p++) {
                if (!gly(*p, 0)) continue;
                int gw = (int)strlen(gly(*p, 0));
                for (int r = 0; r < 5; r++) {
                    const char *g = gly(*p, r);
                    for (int k = 0; k < gw; k++) {
                        if (g[k] != '#') continue;
                        if (pass) pset(x + k, y0 + r, col, a);
                        else { pset(x + k - 1, y0 + r, sh, a); pset(x + k + 1, y0 + r, sh, a); pset(x + k, y0 + r - 1, sh, a); pset(x + k, y0 + r + 1, sh, a); }
                    }
                }
                x += gw + 1;
            }
        }
    }
}
void adv_render_draw(void)
{
    if (!C) return;
    static float last_t = -1;
    float dt = last_t < 0 ? 0 : C->t - last_t;
    last_t = C->t;
    bg(C->t);
    enemy();
    hero(dt);
    draw_fx();
    draw_nums();
    C->shake_px = C->shake > 0 ? ((int)(rnd32() % 3) - 1) * 2 : 0;
}
const uint16_t *adv_render_px(void) { return C ? C->px : NULL; }
int adv_render_shake(void) { return C ? C->shake_px : 0; }
void adv_render_info(adv_info_t *o)
{
    memset(o, 0, sizeof *o);
    if (!C) return;
    o->enemy_hp = C->hp; o->hero_hp = C->hero_hp; o->boss = C->boss; o->rage = C->boss_rage;
    o->dead = C->dead > 0; o->mob = C->boss ? -1 : C->kind_i; o->prefix = C->inf ? 1 : C->elite ? 2 : 0;
}
// v36：HP 條旁的小圖示＝現在這隻敵人的圖，等比縮進 s×s（照敵人圖的調色盤和換色）
bool adv_render_enemy_icon(uint16_t *px, uint8_t *a, int s)
{
    memset(a, 0, (size_t)s * s);
    if (!C || !C->e_img.has || !C->e_img.im.pix || C->e_img.im.w <= 0) return false;
    const adv_img_t *im = &C->e_img.im;
    const uint16_t *pal = C->hue_deg ? C->hue_pal : im->pal;
    // 只看有東西的範圍（圖四周的透明邊不算）
    int x0 = im->w, y0 = im->h, x1 = -1, y1 = -1;
    for (int y = 0; y < im->h; y++) for (int x = 0; x < im->w; x++) {
        uint8_t ix = im->pix[y * im->w + x];
        if (!ix || ix >= im->npal) continue;
        if (x < x0) x0 = x;
        if (x > x1) x1 = x;
        if (y < y0) y0 = y;
        if (y > y1) y1 = y;
    }
    if (x1 < 0) return false;
    int bw = x1 - x0 + 1, bh = y1 - y0 + 1, m = bw > bh ? bw : bh;
    int ox = (m - bw) / 2, oy = m - bh;   // 置中、貼底
    for (int y = 0; y < s; y++) for (int x = 0; x < s; x++) {
        int sx = x * m / s - ox, sy = y * m / s - oy;
        if (sx < 0 || sy < 0 || sx >= bw || sy >= bh) continue;
        uint8_t ix = im->pix[(y0 + sy) * im->w + x0 + sx];
        if (!ix || ix >= im->npal) continue;
        px[y * s + x] = pal[ix];
        a[y * s + x] = 1;
    }
    return true;
}
uint32_t adv_render_enemy_sig(void)
{
    if (!C) return 0;
    uint32_t h = 2166136261u;
    const char *k = C->e_key;
    for (; *k; k++) h = (h ^ (uint8_t)*k) * 16777619u;
    h = (h ^ (uint32_t)C->hue_deg) * 16777619u;
    return (h ^ (C->e_img.has ? 1u : 0u) ^ (C->boss ? 2u : 0u)) * 16777619u;
}
