// main/adv_ui.c —— v33 工牌冒險畫面（照網頁版 web/game.html 的 drawBox／nameBox／heroBox／iconStrip／drawProgress 移植）。
//
// 省記憶體的做法：整個冒險畫面只用「一張」LVGL 圖片，圖片內容由自訂解碼器一行一行即時算出來
// （戰鬥小畫布放大兩倍＋掃描線，再疊上框線、血條、小圖示等「操作清單」），不另外配置整張畫面的緩衝區。
// 文字用 LVGL label 疊在圖片上面（字型跟對話頁一樣）。
//
// 執行緒：畫面和按鍵處理都在 LVGL 的計時器（拿著 LVGL 鎖）；連網路在 app task（adv_ui_service），
// 兩邊用 s_mx 這把鎖交換「伺服器回來的文字」和「要送的動作」。
#include "adv_ui.h"

#include "adv_art.h"
#include "adv_render.h"
#include "bsp_display.h"
#include "chat_relay.h"
#include "chat_settings.h"
#include "chat_ui.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "lvgl.h"
#include "lvgl_private.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "adv";

// ---- 版面（跟 chat_ui.c 的對話頁、網頁版 game.html 一樣）----
#define SCR_W     240
#define IMG_Y     22               // 圖片從狀態列下面開始
#define IMG_H     298
#define BT        24               // 戰鬥畫面上緣
#define BH        224              // 戰鬥畫面高（小畫布 112 行 ×2）
#define BOX_X     6
#define BOX_Y     250
#define BOX_W     228
#define BOX_H     66
#define BOX_PAD   8
#define LINE_PX   16
#define ROWS      3
#define LABEL_W   (BOX_W - 2 * BOX_PAD - 2)
#define PAGES     5
#define ROWMAX    48   /* v34：線索頁要列出全部關鍵字（目前 41 個） */
#define TOASTMAX  8
#define TICKMAX   9    /* v35：跑馬燈最多幾段（三則通知，每則最多三段） */
#define TICK_SHOW 3000000
#define TK_Y      59        /* v35：跑馬燈框的上緣（敵人名牌 30~55 的下面） */
#define HIDE_US   5000000   /* v35：沒按鍵這麼久，游標自己收起來 */
#define SCROLL_US 2500000   /* v35：沒有游標、內容超過三行：每隔這麼久往下捲一行 */
#define SETPG     PAGES   /* v36：長按下鍵的「設定」頁（不是伺服器送的頁） */
#define NSROW     5
#define FACE_S    22      /* v36：HP 條旁的小頭像 22×22 */
#define HOLD_DN_US 2000000   /* v36：按住下鍵 2 秒 = 冒險設定（跟對話頁打開設定一樣） */
#define TICK_MS   100
#define POLL_MS   30000

// 冒險模式的顏色（黃色主題，跟網頁版 th 一樣）
#define C_BG      0x05060A
#define C_CARD    0x0E1018
#define C_INK     0xE6F9FF
#define C_DIM     0x4F6A75
#define C_ACC     0xFCEE0A
#define C_REC     0xFF2A6D
#define C_GREEN   0x00FF9C
#define C_CYAN    0x00F0FF
#define C_PINK    0xFF7AB6
#define C_ORANGE  0xFF8A3D
#define C_BAR     0x1A2230
static const uint32_t RCOL[5] = { 0x9AA6AE, 0x00F0FF, 0xB26BFF, 0xFCEE0A, 0xFF3D7F };

static inline uint16_t c565(uint32_t c)
{
    return (uint16_t)(((c >> 8) & 0xF800) | ((c >> 5) & 0x07E0) | ((c >> 3) & 0x001F));
}
static inline uint16_t blend(uint16_t d, uint16_t s, int a)   // a: 0..32
{
    if (a >= 32) return s;
    if (a <= 0) return d;
    uint32_t dd = (d | ((uint32_t)d << 16)) & 0x07E0F81F, ss = (s | ((uint32_t)s << 16)) & 0x07E0F81F;
    uint32_t r = ((dd * (32 - a) + ss * a) >> 5) & 0x07E0F81F;
    return (uint16_t)(r | (r >> 16));
}
static inline uint16_t dark(uint16_t c)   // 掃描線：奇數行 ×0.62（約 20/32）
{
    uint32_t cc = (c | ((uint32_t)c << 16)) & 0x07E0F81F;
    cc = ((cc * 20) >> 5) & 0x07E0F81F;
    return (uint16_t)(cc | (cc >> 16));
}

// ---- 8×8 小圖示（網頁版 ICON）----
static const char *const IC_GUN[8] = { "........", "########", "#######.", "###.....", "##......", "##......", "........", "........" };
static const char *const IC_BLADE[8] = { ".......#", "......#.", ".....#..", "....#...", "...#....", ".##.....", ".#......", "#......." };
static const char *const IC_VEH[8] = { "........", "....##..", "..####..", ".######.", "#.#..#.#", "###..###", ".#....#.", "........" };

// ---- 操作清單：每一格畫面要疊的東西（解碼器每一行掃一遍）----
enum { OP_RECT, OP_FRAME, OP_LINE, OP_ICON, OP_BLOCK, OP_IMG };
typedef struct {
    uint8_t k, a;              // 種類、透明度 0..32
    uint16_t c, c2;            // 顏色（BLOCK：c = 填色、c2 = 外框，0 = 不畫）
    int16_t x0, y0, x1, y1;    // RECT/FRAME：左上、右下（含）；LINE：兩端；ICON/BLOCK：左上
    uint16_t v;                // BLOCK：填滿程度 0..1000；BLOCK 外框的 flag 放在 a 以外的 v 高位
    const char *const *ic;
    const uint16_t *px;        // IMG：FACE_S×FACE_S 的圖
    const uint8_t *msk;        // IMG：每點要不要畫（NULL = 全畫）
} op_t;
#define MAXOP 140

typedef struct { const char *t, *act; uint32_t col; } row_t;
#define C_HOT 0x01000000u   /* v35：不是顏色，是「閃」（黃紅交替）：黑市開新等級、還沒抽過 */
typedef struct { char *s, *act; uint32_t col; int ms; } toast_t;
typedef struct { const char *t; uint32_t col; int g; } tick_t;   // v35：跑馬燈一段（g = 第幾則通知）
static const char *const PNAME[6] = { "挑戰", "黑市", "裝備", "載具", "線索", "設定" };   /* v36：伺服器照這個順序送頁 */

// 打開時才配置的東西
typedef struct {
    lv_obj_t *cont, *img;
    lv_obj_t *lb[ROWS], *tag, *lv, *name;
    lv_obj_t *ptag, *tkbox, *tkl;   // v35：頁名、跑馬燈（框＋字）
    lv_timer_t *timer;
    const lv_font_t *font;
    int lh, tag_w, ptag_w;
    op_t op[MAXOP];
    int nop;
    int shake;
    // 伺服器狀態
    char *txt;                 // 目前這份文字（列的字串指到這裡面）
    char *pend;                // BOSS 戰演完才套用的下一份
    bool have;
    int g, pm, lv_n, xpm, flags, max, lit, keys;
    long cr;
    char boss_name[48];
    adv_world_t w;
    row_t row[PAGES][ROWMAX];
    int nrow[PAGES];
    row_t srow[NSROW];         // v36：冒險設定的列
    char sval[3][32];
    int set_prev;              // 打開設定前在哪一頁
    uint16_t eic[FACE_S * FACE_S];   // v36：敵人小圖示
    uint8_t eia[FACE_S * FACE_S];
    bool eic_has;
    uint32_t eic_sig;
    tick_t tk[TICKMAX];
    int ntk, tk_i;
    int64_t tk_at;             // 這一段開始顯示的時間（往上滑進來）
    char tk_first[64];         // 最新一則的第一段：變了就從頭播
    // 下面框
    int page, sel, top;
    int confirm_row;
    bool open;                 // v36：確定鍵打開這一頁的選項（下面框），關著時下面框顯示挑戰頁的戰況
    int64_t confirm_until;
    toast_t tq[TOASTMAX];
    int ntq;
    toast_t cur;               // 正在顯示的（s == NULL：沒有）
    int64_t cur_start;
    char tl[ROWS][160];        // 提示框切好的行
    // 按鍵
    int64_t down_at[3];
    bool down[3], held_fired[3], ate[3];
    bool leave;                // v34：「離開」列按下去：這一輪按鍵處理完就關掉冒險（目前沒用到：冒險頁的離開改成收起游標）
    int64_t key_at;            // v35：最後一次按鍵（沒按鍵 5 秒游標收起來）
    int64_t scroll_at;         // v35：沒有游標時自動往下捲
    int64_t calm_until;        // 提示剛關掉：確認鍵先不做事（連按關提示時不會誤按到下面的列）
    // 演出
    int64_t flash_w, flash_v, flash_s;
    char last_wl[2][16];
    int last_wr[2], last_veh, last_keys;
    bool screen_on;
    int64_t last_us;
    int tick;
    adv_info_t info;
} ui_t;
static ui_t *U;

// 跟 app task 共用（小東西，常駐）
static SemaphoreHandle_t s_mx;
static QueueHandle_t s_keys;
static void (*s_wake)(void);
static void (*s_cmd)(int);
extern const uint16_t adv_face_px[];
static struct {
    bool open, screen;
    char *in;                  // app task 拿回來、還沒給畫面的文字
    char act[4][96];
    int nact;
    long long since;
    bool want_poll;
    int64_t next_poll;
    // 美術包
    char art_hash[12];
    uint32_t art_len;
    bool art_need, art_released, art_done;
    int art_pct;               // -1 = 沒在下載
    char art_failed[12];
    bool art_logged;           // v34：這次打開冒險已經記過「沒下載」的原因
    bool net_fail;
} W;

// ---------------- 自訂解碼器 ----------------
static lv_image_dsc_t s_img_dsc;
static lv_image_decoder_t *s_dec;
static lv_draw_buf_t s_line_buf;
static uint16_t *s_line;

static lv_result_t dec_info(lv_image_decoder_t *d, lv_image_decoder_dsc_t *dsc, lv_image_header_t *header)
{
    (void)d;
    if (dsc->src_type != LV_IMAGE_SRC_VARIABLE || dsc->src != &s_img_dsc) return LV_RESULT_INVALID;
    *header = s_img_dsc.header;
    return LV_RESULT_OK;
}
static lv_result_t dec_open(lv_image_decoder_t *d, lv_image_decoder_dsc_t *dsc)
{
    (void)d;
    if (dsc->src != &s_img_dsc || !U || !s_line) return LV_RESULT_INVALID;
    dsc->decoded = NULL;   // 不整張解碼：用 get_area 一行一行給
    return LV_RESULT_OK;
}
static void dec_close(lv_image_decoder_t *d, lv_image_decoder_dsc_t *dsc) { (void)d; (void)dsc; }

static bool line_span(const op_t *o, int Y, int *xa, int *xb)
{
    int x0 = o->x0, y0 = o->y0, x1 = o->x1, y1 = o->y1;
    if (y0 > y1) { int t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; }
    if (Y < y0 || Y > y1) return false;
    if (y0 == y1) { *xa = x0 < x1 ? x0 : x1; *xb = x0 < x1 ? x1 : x0; return true; }
    int dx = x1 - x0, dy = y1 - y0;
    if ((dx < 0 ? -dx : dx) <= dy) {   // 比較陡：每行一點
        int x = x0 + (2 * dx * (Y - y0) + (dx >= 0 ? dy : -dy)) / (2 * dy);
        *xa = *xb = x;
        return true;
    }
    float t0 = (Y - 0.5f - y0) / dy, t1 = (Y + 0.5f - y0) / dy;
    if (t0 < 0) t0 = 0;
    if (t1 > 1) t1 = 1;
    float a = x0 + dx * t0, b = x0 + dx * t1;
    if (a > b) { float t = a; a = b; b = t; }
    int ia = (int)(a + 0.5f), ib = (int)(b + 0.5f);
    if (t1 < 1 && ib > ia) ib--;
    if (Y == y0) { if (dx > 0) ia = x0; else ib = x0; }
    if (Y == y1) { if (dx > 0) ib = x1; else ia = x1; }
    if (ib < ia) ib = ia;
    *xa = ia; *xb = ib;
    return true;
}

static void compose(int Y, int xa, int xb, uint16_t *out)
{
    uint16_t bg = c565(C_BG);
    if (Y >= BT && Y < BT + BH && adv_render_is_open()) {
        const uint16_t *px = adv_render_px() + ((Y - BT) >> 1) * ADV_SW;
        bool dk = Y & 1;
        for (int x = xa; x <= xb; x++) {
            int sx = x - U->shake;
            uint16_t c = (sx >= 0 && sx < SCR_W) ? px[sx >> 1] : bg;
            out[x - xa] = dk ? dark(c) : c;
        }
    } else {
        for (int x = xa; x <= xb; x++) out[x - xa] = bg;
    }
    for (int i = 0; i < U->nop; i++) {
        const op_t *o = &U->op[i];
        int a, b;
        switch (o->k) {
        case OP_RECT:
            if (Y < o->y0 || Y > o->y1) continue;
            a = o->x0; b = o->x1;
            break;
        case OP_FRAME:
            if (Y < o->y0 || Y > o->y1) continue;
            if (Y == o->y0 || Y == o->y1) { a = o->x0; b = o->x1; break; }
            if (o->x0 >= xa && o->x0 <= xb) out[o->x0 - xa] = blend(out[o->x0 - xa], o->c, o->a);
            if (o->x1 >= xa && o->x1 <= xb) out[o->x1 - xa] = blend(out[o->x1 - xa], o->c, o->a);
            continue;
        case OP_LINE:
            if (!line_span(o, Y, &a, &b)) continue;
            break;
        case OP_ICON: {
            int r = Y - o->y0;
            if (r < 0 || r >= 16) continue;
            const char *m = o->ic[r >> 1];
            for (int k = 0; k < 16; k++) {
                int x = o->x0 + k;
                if (x < xa || x > xb || m[k >> 1] != '#') continue;
                out[x - xa] = o->c;
            }
            continue;
        }
        case OP_IMG: {   // v36：小頭像、敵人小圖示
            int r = Y - o->y0;
            if (r < 0 || r >= FACE_S) continue;
            for (int k = 0; k < FACE_S; k++) {
                int x = o->x0 + k;
                if (x < xa || x > xb || (o->msk && !o->msk[r * FACE_S + k])) continue;
                out[x - xa] = o->px[r * FACE_S + k];
            }
            continue;
        }
        case OP_BLOCK: {   // 往右斜的平行四邊形（9×8）：網頁版 block()
            int r = Y - o->y0;
            if (r < 0 || r >= 8) continue;
            int sh = (7 - r) / 2, x0 = o->x0 + sh, w = 6;
            if (o->v > 0) {
                int fw = (o->v * 9 + 500) / 1000 - sh;
                if (fw > w) fw = w;
                for (int k = 0; k < fw; k++) {
                    int x = x0 + k;
                    if (x >= xa && x <= xb) out[x - xa] = blend(out[x - xa], o->c, o->a);
                }
            }
            if (o->c2) {
                for (int k = 0; k < w; k++) {
                    if (r != 0 && r != 7 && k != 0 && k != w - 1) continue;
                    int x = x0 + k;
                    if (x >= xa && x <= xb) out[x - xa] = o->c2;
                }
            }
            continue;
        }
        default:
            continue;
        }
        if (a < xa) a = xa;
        if (b > xb) b = xb;
        for (int x = a; x <= b; x++) out[x - xa] = blend(out[x - xa], o->c, o->a);
    }
}

static volatile uint32_t s_draw_us;   // 合成畫面花的時間（記憶體紀錄一起印，看速度）
static lv_result_t dec_get_area(lv_image_decoder_t *d, lv_image_decoder_dsc_t *dsc, const lv_area_t *full, lv_area_t *dec)
{
    (void)d;
    if (!U || !s_line) return LV_RESULT_INVALID;
    int w = lv_area_get_width(full);
    if (dec->y1 == LV_COORD_MIN) {
        uint32_t stride = lv_draw_buf_width_to_stride(w, LV_COLOR_FORMAT_RGB565);
        lv_draw_buf_init(&s_line_buf, w, 1, LV_COLOR_FORMAT_RGB565, stride, s_line, SCR_W * 2 + 64);
        *dec = *full;
        dec->y2 = dec->y1;
    } else {
        dec->y1++;
        dec->y2++;
    }
    if (dec->y1 > full->y2) return LV_RESULT_INVALID;
    int64_t t0 = esp_timer_get_time();
    compose(IMG_Y + dec->y1, full->x1, full->x2, (uint16_t *)s_line_buf.data);
    s_draw_us += (uint32_t)(esp_timer_get_time() - t0);
    dsc->decoded = &s_line_buf;
    return LV_RESULT_OK;
}

// ---------------- 畫「操作清單」----------------
static op_t *op_add(int k, int x0, int y0, int x1, int y1, uint32_t c, int a)
{
    if (U->nop >= MAXOP) return NULL;
    op_t *o = &U->op[U->nop++];
    memset(o, 0, sizeof *o);
    o->k = k; o->x0 = x0; o->y0 = y0; o->x1 = x1; o->y1 = y1; o->c = c565(c); o->a = a;
    return o;
}
static void rect(int x, int y, int w, int h, uint32_t c, int a)
{
    if (w > 0 && h > 0) op_add(OP_RECT, x, y, x + w - 1, y + h - 1, c, a);
}
static void frame(int x, int y, int w, int h, uint32_t c) { op_add(OP_FRAME, x, y, x + w - 1, y + h - 1, c, 32); }
static void line(int x0, int y0, int x1, int y1, uint32_t c) { op_add(OP_LINE, x0, y0, x1, y1, c, 32); }
static void icon(const char *const *ic, int x, int y, uint32_t c)
{
    op_t *o = op_add(OP_ICON, x, y, x + 15, y + 15, c, 32);
    if (o) o->ic = ic;
}
static void pic(const uint16_t *px, const uint8_t *msk, int x, int y)
{
    op_t *o = op_add(OP_IMG, x, y, x + FACE_S - 1, y + FACE_S - 1, 0, 32);
    if (o) { o->px = px; o->msk = msk; }
}
static void block(int x, int y, int fill_pm, uint32_t c, int a, uint32_t outline)
{
    op_t *o = op_add(OP_BLOCK, x, y, x + 9, y + 7, c, a);
    if (!o) return;
    o->v = fill_pm < 0 ? 0 : fill_pm > 1000 ? 1000 : fill_pm;
    o->c2 = outline ? c565(outline) : 0;
}

// ---------------- 文字 ----------------
static uint32_t utf8_next(const char *s, int *i)
{
    const unsigned char *p = (const unsigned char *)s + *i;
    uint32_t c = p[0];
    int n = 1;
    if (c >= 0xF0 && p[1] && p[2] && p[3]) { c = ((c & 7) << 18) | ((p[1] & 63) << 12) | ((p[2] & 63) << 6) | (p[3] & 63); n = 4; }
    else if (c >= 0xE0 && p[1] && p[2]) { c = ((c & 15) << 12) | ((p[1] & 63) << 6) | (p[2] & 63); n = 3; }
    else if (c >= 0xC0 && p[1]) { c = ((c & 31) << 6) | (p[1] & 63); n = 2; }
    *i += n;
    return c;
}
static int text_w(const char *s)
{
    int w = 0, i = 0;
    while (s[i]) {
        uint32_t c = utf8_next(s, &i);
        w += lv_font_get_glyph_width(U->font, c, 0);
    }
    return w;
}
// 切成最多 3 行（每行不超過 LABEL_W），寫進 U->tl
static void wrap3(const char *s)
{
    for (int k = 0; k < ROWS; k++) U->tl[k][0] = 0;
    int ln = 0, w = 0, o = 0, i = 0;
    while (s[i] && ln < ROWS) {
        int st = i;
        uint32_t c = utf8_next(s, &i);
        if (c == '\n') { U->tl[ln][o] = 0; ln++; o = 0; w = 0; continue; }
        int cw = lv_font_get_glyph_width(U->font, c, 0);
        if (w + cw > LABEL_W && o > 0) { U->tl[ln][o] = 0; ln++; o = 0; w = 0; if (ln >= ROWS) break; }
        int n = i - st;
        if (o + n >= (int)sizeof(U->tl[0])) continue;
        memcpy(&U->tl[ln][o], s + st, n);
        o += n;
        U->tl[ln][o] = 0;
        w += cw;
    }
}
static void set_text(lv_obj_t *l, const char *s)
{
    if (!l) return;
    const char *old = lv_label_get_text(l);
    if (old && strcmp(old, s) == 0) return;
    lv_label_set_text(l, s);
}
static void show(lv_obj_t *o, bool on)
{
    if (!o) return;
    if (on == lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) {
        if (on) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
}
static void text_color(lv_obj_t *l, uint32_t c)
{
    lv_color_t cc = lv_color_hex(c);
    if (lv_color_to_u32(lv_obj_get_style_text_color(l, 0)) == lv_color_to_u32(cc)) return;
    lv_obj_set_style_text_color(l, cc, 0);
}
static uint32_t col_of(const char *c)
{
    switch (c ? c[0] : 0) {
    case 'a': return C_ACC;
    case 'd': return C_DIM;
    case 'r': return C_REC;
    case 'h': return C_HOT;
    case 'g': return C_GREEN;
    case 'c': return C_CYAN;
    case 'p': return C_PINK;
    case '0': case '1': case '2': case '3': case '4': return RCOL[c[0] - '0'];
    default: return C_INK;
    }
}

// ---------------- 提示框 ----------------
static void toast_push(uint32_t col, const char *text, const char *act, int ms)
{
    if (!U) return;
    if (U->ntq >= TOASTMAX) {   // 太多：丟掉最舊的（第一則以外）
        free(U->tq[1].s);
        memmove(&U->tq[1], &U->tq[2], sizeof(toast_t) * (TOASTMAX - 2));
        U->ntq--;
    }
    size_t a = act && strcmp(act, "-") ? strlen(act) + 1 : 0, t = strlen(text) + 1;
    char *p = malloc(t + a);
    if (!p) return;
    memcpy(p, text, t);
    toast_t *q = &U->tq[U->ntq++];
    q->s = p;
    q->act = a ? p + t : NULL;
    if (a) memcpy(q->act, act, a);
    q->col = col;
    q->ms = ms;
}
static void do_act(const char *act, int row);
static void set_act(char c);
static void toast_done(void)
{
    if (!U->cur.s) return;
    const char *act = U->cur.act;
    bool dup = false;
    if (act) for (int i = 0; i < U->ntq; i++) if (U->tq[i].act && !strcmp(U->tq[i].act, act)) dup = true;   // 同一則切成好幾頁：最後一頁才送
    if (act && !dup) do_act(act, -1);
    free(U->cur.s);
    U->cur.s = NULL;
    U->calm_until = esp_timer_get_time() + 500000;
}
static void toast_tick(int64_t now)
{
    if (U->cur.s && now - U->cur_start >= (int64_t)U->cur.ms * 1000) toast_done();
    if (!U->cur.s && U->ntq) {
        U->cur = U->tq[0];
        memmove(&U->tq[0], &U->tq[1], sizeof(toast_t) * (U->ntq - 1));
        U->ntq--;
        U->cur_start = now;
        wrap3(U->cur.s);
    }
}

// ---------------- 動作 ----------------
static void close_list(void);
static bool pressable(int pg, int i);
static bool page_has(int pg);
static void queue_act(const char *json)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    if (W.nact < 4 && strlen(json) < sizeof(W.act[0])) snprintf(W.act[W.nact++], sizeof(W.act[0]), "%s", json);
    xSemaphoreGive(s_mx);
    if (s_wake) s_wake();
}
static void do_act(const char *act, int row)
{
    if (!act || !act[0] || !strcmp(act, "-") || !strcmp(act, ".")) return;   // "."：只給上下看
    if (!strcmp(act, "<")) {   // v34「離開」：其他頁回冒險頁，冒險頁回對話
        close_list();   // v35 起伺服器不送「離開」了（相容用）：收起選項
        return;
    }
    if (act[0] == '?') { toast_push(C_ACC, act + 1, NULL, 3500); return; }
    if (act[0] == '#') { set_act(act[1]); return; }   // v36：冒險設定
    if (act[0] == '!') {   // 要按兩次：第一次先提醒
        int64_t now = esp_timer_get_time();
        if (row >= 0 && U->confirm_row == row && now < U->confirm_until) {
            U->confirm_row = -1;
            queue_act(act + 1);
        } else {
            U->confirm_row = row;
            U->confirm_until = now + 3000000;
        }
        return;
    }
    queue_act(act);
}

// ---------------- 伺服器文字 ----------------
static int split(char *s, char sep, char **f, int max)
{
    int n = 0;
    f[n++] = s;
    for (char *p = s; *p && n < max; p++) if (*p == sep) { *p = 0; f[n++] = p + 1; }
    return n;
}
static void cpy(char *d, size_t n, const char *s) { snprintf(d, n, "%s", (s && strcmp(s, "-")) ? s : ""); }

// 只看有沒有 BOSS 戰（f 行）；有的話開演，整份留到演完再套用
static bool boss_line(const char *txt)
{
    const char *p = txt;
    while (p && *p) {
        if (p[0] == 'f' && p[1] == '\t') {
            char tmp[128];
            const char *e = strchr(p, '\n');
            size_t n = e ? (size_t)(e - p) : strlen(p);
            if (n >= sizeof tmp) n = sizeof tmp - 1;
            memcpy(tmp, p, n);
            tmp[n] = 0;
            char *f[8];
            int k = split(tmp, '\t', f, 8);
            if (k >= 5) {
                adv_render_boss(atoi(f[1]) == 1, atoi(f[2]), atoi(f[3]), f[4]);
                if (k >= 6) cpy(U->boss_name, sizeof U->boss_name, f[5]);
                return true;
            }
            return false;
        }
        p = strchr(p, '\n');
        if (p) p++;
    }
    return false;
}

static void apply(char *txt)
{
    adv_world_t w = U->w;
    bool got_s = false, got_m = false;
    int old_g = U->g;
    row_t (*row)[ROWMAX] = malloc(sizeof U->row);   // v35：新的一份先寫這裡（只在解析時借，平常省 2.9 KB）
    if (!row) { free(txt); return; }
    int nrow[PAGES] = { 0 };
    tick_t tk[TICKMAX];
    int ntk = 0;
    for (char *ln = txt; ln && *ln; ) {
        char *nx = strchr(ln, '\n');
        if (nx) *nx++ = 0;
        char *f[16];
        int n = split(ln, '\t', f, 16);
        switch (f[0][0]) {
        case 's':
            if (n >= 10) {
                got_s = true;
                U->g = atoi(f[1]); U->pm = atoi(f[2]); U->lv_n = atoi(f[4]); U->xpm = atoi(f[5]);
                U->flags = atoi(f[6]); U->cr = atol(f[7]); U->max = atoi(f[9]);
                long long t = atoll(f[8]);
                xSemaphoreTake(s_mx, portMAX_DELAY);
                if (t > W.since) W.since = t;
                xSemaphoreGive(s_mx);
            }
            break;
        case 'h':
            if (n >= 3 && strcmp(f[1], "-")) {
                char cur[12];
                snprintf(cur, sizeof cur, "%08x", (unsigned)adv_art_crc());
                uint32_t len = (uint32_t)atol(f[2]);
                uint32_t capa = adv_art_capacity();
                const char *why = NULL;
                xSemaphoreTake(s_mx, portMAX_DELAY);
                if (!strcmp(cur, f[1])) why = NULL;   // 已經是這一份
                else if (!strcmp(W.art_failed, f[1])) why = "failed earlier this time";
                else if (len <= 16) why = "too small";
                else if (len > capa) why = "bigger than the game partition";
                else if (W.art_pct >= 0 || W.art_need) why = NULL;   // 正在下載
                else {
                    snprintf(W.art_hash, sizeof W.art_hash, "%s", f[1]);
                    W.art_len = len;
                    W.art_need = true;
                }
                bool log = why && !W.art_logged;
                if (log) W.art_logged = true;
                xSemaphoreGive(s_mx);
                // v34：沒下載的原因記一次（每次打開冒險最多一行），燒機記錄看得到
                if (log) ESP_LOGW(TAG, "art pack %s not downloaded: %s (have %s, %u bytes, room %u)", f[1], why, cur, (unsigned)len, (unsigned)capa);
            }
            break;
        case 'b':
            if (n >= 6) {
                w.bg = atoi(f[1]); w.city = atoi(f[2]);
                cpy(w.boss_k, sizeof w.boss_k, f[3]);
                cpy(U->boss_name, sizeof U->boss_name, f[4]);
            }
            break;
        case 'x':
            if (n >= 9) {
                w.elite_pm = atoi(f[1]); w.inf_pm = atoi(f[2]); w.rage_pm = atoi(f[3]); w.aps100 = atoi(f[4]);
                w.crit = atoi(f[5]); w.tk100 = atoi(f[6]); w.taken_pm = atoi(f[7]); w.vehpct = atoi(f[8]);
                if (n >= 12) { w.hitdmg = atoi(f[9]); w.cdmg = atoi(f[10]); w.hpmax = atoi(f[11]); }   // v36 飄字
            }
            break;
        case 'm':
            if (!got_m) { got_m = true; w.nmob = 0; }
            if (n >= 4 && w.nmob < 8) {
                adv_mob_t *m = &w.mob[w.nmob++];
                cpy(m->k, sizeof m->k, f[1]);
                cpy(m->n, sizeof m->n, f[2]);
                m->rc = (uint8_t)atoi(f[3]);
            }
            break;
        case 'y':
            if (n >= 2) {
                w.util = atoi(f[1]);
                w.nsk = 0;
                for (int i = 2; i < n && w.nsk < 6; i++) {
                    char *c = strchr(f[i], ',');
                    if (!c) continue;
                    *c = 0;
                    cpy(w.sk[w.nsk].id, sizeof w.sk[0].id, f[i]);
                    w.sk[w.nsk].cd = atoi(c + 1);
                    w.nsk++;
                }
            }
            break;
        case 'w':
            if (n >= 7) for (int i = 0; i < 3; i++) { cpy(w.wl[i], sizeof w.wl[0], f[1 + i * 2]); w.wr[i] = atoi(f[2 + i * 2]); }
            break;
        case 'k':
            if (n >= 3) { U->lit = atoi(f[1]); U->keys = atoi(f[2]); }
            break;
        case 't':
            if (n >= 5 && f[4][0] == 'n') break;   // v35：新消息改用跑馬燈（舊韌體才跳提示）
            if (n >= 4) toast_push(col_of(f[1]), f[3], f[2], f[1][0] == 'r' ? 2500 : 3500);
            break;
        case 'n':   // v35：跑馬燈一段：顏色、第幾則、字
            if (n >= 4 && ntk < TICKMAX) { tk[ntk].col = col_of(f[1]); tk[ntk].g = atoi(f[2]); tk[ntk].t = f[3]; ntk++; }
            break;
        case 'r':
            if (n >= 5) {
                int pg = atoi(f[1]);
                if (pg >= 0 && pg < PAGES && nrow[pg] < ROWMAX) {
                    row_t *r = &row[pg][nrow[pg]++];
                    r->col = col_of(f[2]);
                    r->act = f[3];
                    r->t = f[4];
                }
            }
            break;
        default:
            break;
        }
        ln = nx;
    }
    if (got_s) {
        memcpy(U->row, row, sizeof U->row);
        memcpy(U->nrow, nrow, sizeof nrow);
        {   // 跑馬燈：最新一則變了就從它開始播
            int64_t t0 = esp_timer_get_time();
            const char *f0 = ntk ? tk[0].t : "";
            bool fresh = strncmp(U->tk_first, f0, sizeof U->tk_first - 1) != 0;
            memcpy(U->tk, tk, sizeof tk);
            U->ntk = ntk;
            snprintf(U->tk_first, sizeof U->tk_first, "%s", f0);
            if (fresh || U->tk_i >= ntk) { U->tk_i = 0; U->tk_at = t0; }
        }
        free(U->txt);
        U->txt = txt;
        bool first = !U->have;
        U->have = true;
        // 換武器／載具：右上角小圖示閃 3 秒
        int64_t now = esp_timer_get_time();
        if (!first) {
            for (int i = 0; i < 2; i++) if (strcmp(U->last_wl[i], w.wl[i]) || U->last_wr[i] != w.wr[i]) U->flash_w = now + 3000000;
            if (U->last_veh != w.vehpct) U->flash_v = now + 3000000;
            if (U->keys > U->last_keys) U->flash_s = now + 3000000;
        }
        for (int i = 0; i < 2; i++) { snprintf(U->last_wl[i], sizeof U->last_wl[0], "%s", w.wl[i]); U->last_wr[i] = w.wr[i]; }
        U->last_veh = w.vehpct;
        U->last_keys = U->keys;
        U->w = w;
        adv_render_world(&w, first || old_g != U->g);
        if (U->open && U->page < PAGES && !page_has(U->page)) close_list();   // v36：這頁沒東西了（或變成直接按的一列）：收起選項
        else if (U->open && U->page < PAGES && U->sel > U->nrow[U->page]) U->sel = U->nrow[U->page];   // 列變少了：游標停在「返回」
    } else {
        free(txt);   // 只有提示（例如錯誤訊息），列不變
    }
    free(row);
}

// ---------------- 按鍵 ----------------
// v36：▲／▼ 先選名牌旁的頁名（挑戰、黑市、裝備、載具、線索）。
//      那頁有選項（能按的列，或裝備、線索這種可以上下看的清單）：下面框照樣顯示戰況，確定鍵打開那頁的選項，▲／▼ 走過每一列（最後一列是「返回」），
//      按「返回」或 5 秒沒按鍵就收起。那頁沒有能按的（例如載具）：選到就直接在下面框顯示那頁，不用確定鍵。
//      那頁只有一列能按的（例如挑戰頁可以打 BOSS 時）：直接顯示，確定鍵直接按那列
static int nrow_of(int pg) { return pg == SETPG ? NSROW : pg >= 0 && pg < PAGES ? U->nrow[pg] : 0; }
static const row_t *row_of(int pg, int i) { return pg == SETPG ? &U->srow[i] : &U->row[pg][i]; }
static bool pressable(int pg, int i)
{
    if (pg < 0 || pg > SETPG || i < 0 || i >= nrow_of(pg)) return false;
    const char *a = row_of(pg, i)->act;
    return a && a[0] && strcmp(a, "-") && strcmp(a, "<") && strcmp(a, ".");
}
// 這頁只有一列、那列又能按（例如挑戰頁的「挑戰 BOSS」）：確定鍵直接按那列，不開清單、沒有「返回」
static bool page_direct(int pg)
{
    return pg >= 0 && pg < PAGES && U->nrow[pg] == 1 && pressable(pg, 0);
}
// 這頁要不要用確定鍵打開清單：有能按的列，或伺服器標成「可以上下看」的列（動作 "."，例如裝備、線索）
static bool page_has(int pg)
{
    if (pg == SETPG) return true;
    if (page_direct(pg)) return false;
    for (int i = 0; i < nrow_of(pg); i++) {
        const char *a = row_of(pg, i)->act;
        if (a && a[0] && strcmp(a, "-")) return true;
    }
    return false;
}
static int disp_page(void) { return U->open || !page_has(U->page) ? U->page : 0; }   // 下面框現在顯示哪一頁
static void close_list(void)
{
    if (U->page == SETPG) U->page = U->set_prev;   // v36：設定收起來：回到原本那頁
    U->open = false;
    U->sel = -1;
    U->top = 0;
    U->confirm_row = -1;
    U->scroll_at = esp_timer_get_time();
}
static void open_list(void)
{
    int n = nrow_of(U->page);
    if (!n || !page_has(U->page)) return;
    U->open = true;
    U->sel = 0;
    for (int i = 0; i < n; i++) if (pressable(U->page, i)) { U->sel = i; break; }   // 先停在能按的那列
    U->top = 0;
    U->confirm_row = -1;
}
static void move_sel(int d)
{
    U->confirm_row = -1;
    if (U->open) {
        int n = nrow_of(U->page) + 1;   // 加上「返回」
        U->sel = ((U->sel < 0 ? 0 : U->sel) + d + n) % n;
        return;
    }
    for (int k = 1; k <= PAGES; k++) {   // 選頁：跳過沒有內容的頁
        int pg = ((U->page + d * k) % PAGES + PAGES) % PAGES;
        if (U->nrow[pg]) { U->page = pg; U->top = 0; U->scroll_at = esp_timer_get_time(); return; }
    }
}
// ---- v36 冒險設定（按住下鍵 2 秒）：跑馬燈、傷害數字、亮度、關螢幕、離開冒險，最後是「返回」----
static void set_rows(void)
{
    snprintf(U->sval[0], sizeof U->sval[0], "跑馬燈：%s", settings_value(SET_ADV_TICK));
    snprintf(U->sval[1], sizeof U->sval[1], "傷害數字：%s", settings_value(SET_ADV_NUM));
    snprintf(U->sval[2], sizeof U->sval[2], "亮度：%s", settings_value(SET_BRIGHT));
    static const char *const ACT[NSROW] = { "#t", "#n", "#b", "#o", "#x" };
    for (int i = 0; i < NSROW; i++) { U->srow[i].act = ACT[i]; U->srow[i].col = C_INK; }
    U->srow[0].t = U->sval[0]; U->srow[1].t = U->sval[1]; U->srow[2].t = U->sval[2];
    U->srow[3].t = "關螢幕"; U->srow[4].t = "離開冒險";
}
static void open_settings(void)
{
    if (U->page != SETPG) U->set_prev = U->page;
    set_rows();
    U->page = SETPG;
    U->open = true;
    U->sel = 0;
    U->top = 0;
    U->confirm_row = -1;
}
static bool s_leave;   // 「離開冒險」：這一輪按鍵處理完就關掉
static void set_act(char c)
{
    switch (c) {
    case 't': settings_next(SET_ADV_TICK); if (s_cmd) s_cmd(3); break;
    case 'n': settings_next(SET_ADV_NUM); adv_render_set_nums(settings_get(SET_ADV_NUM) == 0); if (s_cmd) s_cmd(3); break;
    case 'b': settings_next(SET_BRIGHT); if (s_cmd) s_cmd(2); break;
    case 'o': close_list(); if (s_cmd) s_cmd(1); return;
    case 'x': s_leave = true; return;
    default: return;
    }
    set_rows();
}
static void close_locked(void);

static void keys_tick(int64_t now)
{
    uint8_t k;
    while (xQueueReceive(s_keys, &k, 0) == pdTRUE) {
        int b = k >> 1;
        bool press = k & 1;
        if (b < 0 || b > 2) continue;
        if (press) {
            U->down[b] = true;
            U->down_at[b] = now;
            U->held_fired[b] = false;
            U->ate[b] = false;
            U->key_at = now;
            if (U->cur.s) { toast_done(); U->ate[b] = true; continue; }   // 任何鍵先關掉提示
            if (b == 0) move_sel(-1);
            else if (b == 2) {}   // v36：下鍵放開時才動（按住 2 秒是冒險設定）
            else if (now < U->calm_until) {}
            else if (!U->open && page_direct(U->page)) do_act(U->row[U->page][0].act, 0);   // 一列能按的頁：直接按
            else if (!U->open) open_list();
            else if (U->sel >= nrow_of(U->page)) close_list();   // 「返回」
            else if (U->sel >= 0) do_act(row_of(U->page, U->sel)->act, U->sel);
        } else {
            if (b == 2 && U->down[2] && !U->held_fired[2] && !U->ate[2]) move_sel(1);
            U->down[b] = false;
        }
        if (s_leave) break;
    }
    if (s_leave) { s_leave = false; close_locked(); return; }   // 「離開冒險」：U 沒了，呼叫端要檢查
    if (U->open && now - U->key_at > HIDE_US && !(U->confirm_row >= 0 && now < U->confirm_until)) close_list();   // 沒按鍵 5 秒：收起選項
    if (U->down[2] && !U->held_fired[2] && !U->ate[2] && now - U->down_at[2] >= HOLD_DN_US) {   // 按住下鍵 2 秒：冒險設定
        U->held_fired[2] = true;
        U->key_at = now;
        open_settings();
    }
    if (U->down[0] && !U->held_fired[0] && now - U->down_at[0] >= 2000000) {   // 按住上鍵 2 秒：回對話
        U->held_fired[0] = true;
        close_locked();   // U 沒了：呼叫端要檢查
        return;
    }
}

// ---------------- 每一格 ----------------
static void build_hud(int64_t now)
{
    adv_info_t *in = &U->info;
    bool boss = in->boss;
    // 敵人名牌
    rect(6, 30, 146, 26, C_CARD, 27);
    frame(6, 30, 146, 26, boss ? C_REC : C_ACC);
    // v36：名牌左邊的敵人小圖示（敵人換了才重做）
    uint32_t sig = adv_render_enemy_sig();
    if (sig != U->eic_sig) { U->eic_sig = sig; U->eic_has = adv_render_enemy_icon(U->eic, U->eia, FACE_S); }
    if (U->eic_has) pic(U->eic, U->eia, 8, 32);
    float f = in->enemy_hp < 0 ? 0 : in->enemy_hp > 1 ? 1 : in->enemy_hp;
    rect(34, 49, 112, 3, C_BAR, 32);
    rect(34, 49, (int)(112 * f + 0.5f), 3, f < 0.25f ? C_REC : f < 0.5f ? C_ORANGE : C_ACC, 32);
    // v35：跑馬燈（最近三則重點通知），跟敵人名牌同一款框，放在名牌下面（v36：冒險設定可以關掉）
    if (U->have && U->ntk && settings_get(SET_ADV_TICK) == 0) {
        rect(6, TK_Y, 228, U->lh + 4, C_CARD, 27);
        frame(6, TK_Y, 228, U->lh + 4, C_ACC);
    }
    // v36：血條左邊的晞亞小頭像
    rect(106, 213, 24, 24, C_CARD, 27);
    pic(adv_face_px, NULL, 107, 214);
    frame(106, 213, 24, 24, C_ACC);
    // 自己的血條
    rect(132, 228, 102, 9, C_CARD, 27);
    frame(132, 228, 102, 9, C_ACC);
    float h = in->hero_hp < 0 ? 0 : in->hero_hp > 1 ? 1 : in->hero_hp;
    rect(136, 231, 94, 3, C_BAR, 32);
    rect(136, 231, (int)(94 * h + 0.5f), 3, h < 0.3f ? C_REC : C_GREEN, 32);
    // 右上：武器、載具小格
    bool blink = (now / 150000) & 1;
    const adv_world_t *w = &U->w;
    bool hw = w->wl[0][0] || w->wl[1][0];
    int wr = w->wl[0][0] ? w->wr[0] : w->wr[1];
    uint32_t cw = hw ? RCOL[wr < 0 ? 0 : wr > 4 ? 4 : wr] : C_DIM, cv = w->vehpct ? C_ACC : C_DIM;
    for (int i = 0; i < 2; i++) {
        int x = 196 + i * 20, y = 34;
        uint32_t c = i ? cv : cw;
        bool on = (i ? U->flash_v : U->flash_w) > now && blink;
        rect(x, y, 18, 18, on ? c : C_CARD, on ? 32 : 27);
        frame(x, y, 18, 18, c);
        icon(i ? IC_VEH : (w->wl[0][0] || !w->wl[1][0] ? IC_GUN : IC_BLADE), x + 1, y + 1, on ? C_BG : c);
    }
    // 線索碎片星星
    static const int8_t ST[10][2] = { { 0, -7 }, { 2, -2 }, { 7, -2 }, { 3, 1 }, { 4, 6 }, { 0, 3 }, { -4, 6 }, { -3, 1 }, { -7, -2 }, { -2, -2 } };
    int x = 176, y = 34;
    bool fl = U->flash_s > now, on = fl && blink;
    int lit = fl ? 5 : U->lit;
    rect(x, y, 18, 18, on ? C_GREEN : C_CARD, on ? 32 : 27);
    frame(x, y, 18, 18, lit ? C_GREEN : C_DIM);
    int cx = x + 9, cy = y + 9;
    uint32_t ink = on ? C_BG : C_GREEN;
    for (int i = 0; i < 10; i++) line(cx + ST[i][0], cy + ST[i][1], cx + ST[(i + 1) % 10][0], cy + ST[(i + 1) % 10][1], C_DIM);
    for (int k = 0; k < lit && k < 5; k++) {
        const int8_t *tip = ST[k * 2], *l = ST[(k * 2 + 9) % 10], *r = ST[k * 2 + 1];
        line(cx + l[0], cy + l[1], cx + tip[0], cy + tip[1], ink);
        line(cx + tip[0], cy + tip[1], cx + r[0], cy + r[1], ink);
        int tx = tip[0] >= 0 ? (tip[0] + 1) / 3 : -((-tip[0] + 1) / 3), ty = tip[1] >= 0 ? (tip[1] + 1) / 3 : -((-tip[1] + 1) / 3);
        line(cx + tip[0], cy + tip[1], cx + tx, cy + ty, ink);
    }
}

static void build_box(int64_t now, float t)
{
    rect(BOX_X, BOX_Y, BOX_W, BOX_H, C_CARD, 27);
    int pg = disp_page();   // v36：選項關著時，下面框顯示戰況（或沒有選項的那頁本身）
    if (U->cur.s) {
        float k = 1.0f - (float)((int64_t)U->cur.ms * 1000 - (now - U->cur_start)) / ((float)U->cur.ms * 1000);
        if (k < 0) k = 0;
        if (k > 1) k = 1;
        rect(BOX_X + 2, BOX_Y + BOX_H - 3, (int)((BOX_W - 4) * k + 0.5f), 1, U->cur.col, 19);
    } else if (nrow_of(pg)) {
        int n = nrow_of(pg) + (U->open ? 1 : 0);
        if (U->sel < 0 && n > ROWS && now - U->scroll_at >= SCROLL_US) {   // v35：沒有游標、超過三行：自己慢慢往下捲，到底再回頂
            U->scroll_at = now;
            U->top = U->top >= n - ROWS ? 0 : U->top + 1;
        }
        if (U->sel >= 0) {
            if (U->sel < U->top) U->top = U->sel;
            if (U->sel >= U->top + ROWS) U->top = U->sel - ROWS + 1;
        }
        if (U->top > n - ROWS) U->top = n - ROWS;
        if (U->top < 0) U->top = 0;
        for (int i = 0; i < ROWS; i++) {
            int ri = U->top + i;
            if (ri >= n || (ri != U->sel && !(U->confirm_row == ri && now < U->confirm_until))) continue;   // 直接按的頁沒有游標：要按兩次的列也亮
            bool back = ri >= nrow_of(pg);
            const row_t *r = row_of(pg, back ? 0 : ri);
            bool conf = U->confirm_row == ri && now < U->confirm_until;
            bool hot = !back && (conf || ((r->col == C_REC || r->col == C_HOT) && strcmp(r->act, "-")));
            bool pulse = hot && ((int)(t * 2) & 1);
            rect(BOX_X + 4, BOX_Y + BOX_PAD + i * LINE_PX - 1, BOX_W - 8, LINE_PX, pulse ? C_REC : C_ACC, 32);
        }
        if (n > ROWS) {   // 捲軸
            int hh = (BOX_H - 12) * ROWS / n;
            if (hh < 6) hh = 6;
            int yy = BOX_Y + 6 + (BOX_H - 12 - hh) * U->top / (n - ROWS);
            rect(BOX_X + BOX_W - 3, yy, 1, hh, C_ACC, 32);
        }
    }
    // 外框（右上、左下切角）、右邊細線、底下斜紋
    uint32_t c = C_ACC;
    line(BOX_X, BOX_Y, BOX_X + BOX_W - 9, BOX_Y, c);
    line(BOX_X + BOX_W - 9, BOX_Y, BOX_X + BOX_W - 1, BOX_Y + 8, c);
    line(BOX_X + BOX_W - 1, BOX_Y + 8, BOX_X + BOX_W - 1, BOX_Y + BOX_H - 1, c);
    line(BOX_X + BOX_W - 1, BOX_Y + BOX_H - 1, BOX_X + 8, BOX_Y + BOX_H - 1, c);
    line(BOX_X + 8, BOX_Y + BOX_H - 1, BOX_X, BOX_Y + BOX_H - 9, c);
    line(BOX_X, BOX_Y + BOX_H - 9, BOX_X, BOX_Y, c);
    line(BOX_X + BOX_W + 2, BOX_Y + 12, BOX_X + BOX_W + 2, BOX_Y + BOX_H - 20, c);
    for (int k = 0; k < 5; k++) line(BOX_X + 150 + k * 6, BOX_Y + BOX_H + 3, BOX_X + 150 + k * 6 + 2, BOX_Y + BOX_H + 1, c);
    // 名牌「晞亞811」＋頁名（v35，同樣大小，外框款）＋五個頁數小格
    rect(BOX_X + 8, BOX_Y - 9, U->tag_w + 12, U->lh + 2, C_ACC, 32);
    int qx = BOX_X + 8 + U->tag_w + 12 + 4;
    rect(qx, BOX_Y - 9, U->ptag_w + 12, U->lh + 2, C_CARD, 32);
    frame(qx, BOX_Y - 9, U->ptag_w + 12, U->lh + 2, c);
    lv_obj_set_pos(U->ptag, qx + 6, BOX_Y - 8);
    int px0 = qx + U->ptag_w + 12 + 4;
    for (int p = 0; p < PAGES; p++) {
        bool hotp = false;   // v36：這頁有閃的列（例如黑市新開一級）：小格跟著閃
        for (int i = 0; i < U->nrow[p] && !hotp; i++) hotp = U->row[p][i].col == C_HOT;
        uint32_t pc = hotp && ((now / 400000) & 1) ? C_REC : C_ACC;
        if (p == U->page) rect(px0 + p * 6, BOX_Y - 5, 4, 4, pc, 32);
        else frame(px0 + p * 6, BOX_Y - 5, 4, 4, hotp ? pc : U->nrow[p] ? C_DIM : C_BAR);
    }
    // 右邊：等級、經驗條
    if (U->have) {
        char st[16];
        snprintf(st, sizeof st, "Lv.%d", U->lv_n);
        int sw = text_w(st), bw = sw + 12 > 52 ? sw + 12 : 52, bh = U->lh + 4, right = BOX_X + BOX_W - 8, bx = right - bw, by = BOX_Y - 9;
        rect(bx, by, bw, bh, C_CARD, 32);
        frame(bx, by, bw, bh, c);
        rect(bx + 4, by + 14, bw - 8, 2, C_BAR, 32);
        rect(bx + 4, by + 14, (bw - 8) * U->xpm / 1000, 2, C_ACC, 32);
        lv_obj_set_pos(U->lv, bx + 6, by);
        set_text(U->lv, st);
        show(U->lv, true);
    } else {
        show(U->lv, false);
    }
    // 最底下 10 格關卡進度
    if (U->have) {
        bool ready = U->flags & 1, cleared = U->flags & 2, open = U->flags & 4, locked = ready && !open;
        int p = ready || cleared ? 1000 : U->pm < 0 ? 0 : U->pm > 1000 ? 1000 : U->pm;
        int full = p / 100, part = (p % 100) * 10;
        const int PBX = SCR_W / 2 - (10 * 9 + 9 * 2) / 2, PBY = 306;
        for (int i = 0; i < 10; i++) {
            int bx = PBX + i * 11;
            if (i < full) {
                bool bl = ready && !locked && sinf(t * 3) < -0.2f;
                block(bx, PBY, 1000, bl ? C_DIM : C_ACC, 32, locked && i == 9 ? C_REC : 0);
            } else if (i == full) {
                int a = (int)((0.55f + 0.45f * sinf(t * 2.2f)) * 32);
                block(bx, PBY, part, C_ACC, a, C_ACC);
            } else {
                block(bx, PBY, 0, C_ACC, 32, C_DIM);
            }
        }
    }
}

static void build_labels(int64_t now)
{
    // v35：頁名、跑馬燈（每段 3 秒，往上滑進來）
    set_text(U->ptag, PNAME[U->page]);
    bool tk_on = U->have && U->ntk && settings_get(SET_ADV_TICK) == 0;
    show(U->tkbox, tk_on);
    if (tk_on) {
        if (U->tk_i >= U->ntk) U->tk_i = 0;
        if (now - U->tk_at >= TICK_SHOW && U->ntk > 1) { U->tk_i = (U->tk_i + 1) % U->ntk; U->tk_at = now; }
        const tick_t *k = &U->tk[U->tk_i];
        set_text(U->tkl, k->t);
        text_color(U->tkl, k->col);
        int64_t el = now - U->tk_at;
        int off = el >= 250000 ? 0 : (int)(U->lh * (250000 - el) / 250000);
        lv_obj_set_pos(U->tkl, 4, off);
    }
    // 下面框的三行（v36：選項打開時是那一頁＋「返回」，關著時是挑戰頁的戰況）
    int pg = disp_page(), nn = nrow_of(pg) + (U->open ? 1 : 0);
    for (int i = 0; i < ROWS; i++) {
        lv_obj_t *l = U->lb[i];
        if (U->cur.s) {
            set_text(l, U->tl[i]);
            text_color(l, i ? C_INK : U->cur.col);
            show(l, U->tl[i][0] != 0);
            continue;
        }
        if (W.art_pct >= 0 && i == 0) {
            char b[40];
            snprintf(b, sizeof b, "下載美術包 %d%%", W.art_pct);
            set_text(l, b);
            text_color(l, C_ACC);
            show(l, true);
            continue;
        }
        int ri = U->top + i;
        if (U->have && U->open && ri == nrow_of(pg)) {
            set_text(l, "返回");
            text_color(l, ri == U->sel ? C_BG : C_ACC);
            show(l, true);
            continue;
        }
        if (!U->have || ri >= nn) {
            if (!U->have && i == 0) { set_text(l, "讀取冒險進度…"); text_color(l, C_DIM); show(l, true); }
            else show(l, false);
            continue;
        }
        const row_t *r = row_of(pg, ri);
        bool cur = ri == U->sel;
        if (cur && U->confirm_row == ri && now < U->confirm_until) {
            char b[200];
            snprintf(b, sizeof b, "再按一次確認：%s", r->t);
            set_text(l, b);
        } else {
            set_text(l, r->t);
        }
        uint32_t rc = r->col == C_HOT ? (((now / 400000) & 1) ? C_REC : C_ACC) : r->col;
        text_color(l, cur ? C_BG : rc);
        show(l, true);
    }
    // 敵人名字
    adv_info_t *in = &U->info;
    char nm[64] = "";
    if (in->boss) snprintf(nm, sizeof nm, "BOSS %s", U->boss_name);
    else if (in->mob >= 0 && in->mob < U->w.nmob)
        snprintf(nm, sizeof nm, "%s%s", in->prefix == 1 ? "感染的" : in->prefix == 2 ? "精英" : "", U->w.mob[in->mob].n);
    set_text(U->name, nm);
    text_color(U->name, in->boss ? C_REC : C_INK);
}

static void tick(lv_timer_t *tm)
{
    (void)tm;
    if (!U) return;
    int64_t now = esp_timer_get_time();
    float dt = (now - U->last_us) / 1e6f;
    U->last_us = now;
    if (dt > 0.25f) dt = 0.25f;
    if (dt < 0) dt = 0;
    float t = now / 1e6f;
    // 伺服器回來的
    char *in = NULL;
    bool art_rel = false, art_done = false;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    if (W.in && !adv_render_in_boss() && !U->pend) { in = W.in; W.in = NULL; }
    if (W.art_need && !W.art_released) art_rel = true;
    if (W.art_done) { art_done = true; W.art_done = false; }
    xSemaphoreGive(s_mx);
    if (art_rel) {   // 要下載美術包：先放掉對映（之後用程式畫的暫代圖），再讓 app task 開始寫
        adv_art_unmap();
        adv_render_art_changed();
        xSemaphoreTake(s_mx, portMAX_DELAY);
        W.art_released = true;
        xSemaphoreGive(s_mx);
    }
    if (art_done) {
        adv_art_map();
        adv_render_art_changed();
    }
    if (in) {
        if (boss_line(in)) U->pend = in;   // BOSS 戰：先演，演完再套用
        else apply(in);
    }
    if (adv_render_boss_finished() && U->pend) {
        char *p = U->pend;
        U->pend = NULL;
        // f 行已經演過：改成別的字母，避免再演一次
        for (char *q = p; q && *q; ) { if (q[0] == 'f' && q[1] == '\t') q[0] = '#'; q = strchr(q, '\n'); if (q) q++; }
        apply(p);
    }
    keys_tick(now);
    if (!U) return;   // 按住上鍵關掉了
    toast_tick(now);
    if (!U->screen_on) return;
    adv_render_step(dt);
    adv_render_draw();
    adv_render_info(&U->info);
    U->shake = adv_render_shake();
    U->nop = 0;
    build_hud(now);
    build_box(now, t);
    build_labels(now);
    // 戰鬥畫面每格重畫；下面的框每兩格一次（閃爍、進度格的呼吸效果）
    lv_area_t a = { 0, BT, SCR_W - 1, BOX_Y - 10 };
    if ((U->tick++ & 1) == 0) a.y2 = IMG_Y + IMG_H - 1;
    lv_obj_invalidate_area(U->img, &a);
}

// ---------------- 打開／關掉 ----------------
static lv_obj_t *mk_label(lv_obj_t *p, uint32_t c)
{
    lv_obj_t *l = lv_label_create(p);
    lv_obj_set_style_text_font(l, U->font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(c), 0);
    lv_label_set_text(l, "");
    return l;
}

static void free_all(void)
{
    if (!U) return;
    if (U->timer) lv_timer_delete(U->timer);
    free(U->cur.s);
    for (int i = 0; i < U->ntq; i++) free(U->tq[i].s);
    free(U->txt);
    free(U->pend);
    free(U);
    U = NULL;
    free(s_line);
    s_line = NULL;
    adv_render_close();
    adv_art_unmap();
    xSemaphoreTake(s_mx, portMAX_DELAY);
    W.open = false;
    free(W.in);
    W.in = NULL;
    W.nact = 0;
    xSemaphoreGive(s_mx);
}

// 對話主畫面被換掉（設定選單、休眠畫面…）：物件已經跟著畫面刪掉了，這裡只收記憶體
static void on_lost(void)
{
    if (!U) return;
    U->cont = U->img = NULL;
    free_all();
    ESP_LOGI(TAG, "closed (screen replaced)");
}

static void close_locked(void)
{
    if (!U) return;
    free_all();
    chat_ui_adv_end();
    ESP_LOGI(TAG, "closed, free %u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT));
}

void adv_ui_set_cmd(void (*cmd)(int)) { s_cmd = cmd; }

void adv_ui_init(void (*wake)(void))
{
    s_wake = wake;
    if (!s_mx) s_mx = xSemaphoreCreateMutex();
    if (!s_keys) s_keys = xQueueCreate(8, 1);
    W.art_pct = -1;
}

bool adv_ui_open(void)
{
    if (!s_mx || !s_keys) return false;
    if (!bsp_lvgl_lock(1000)) return false;
    if (U) { bsp_lvgl_unlock(); return true; }
    size_t before = heap_caps_get_free_size(MALLOC_CAP_8BIT);
    U = calloc(1, sizeof(ui_t));
    s_line = heap_caps_malloc(SCR_W * 2 + 64, MALLOC_CAP_8BIT);
    if (!U || !s_line || !adv_render_open()) {
        free(U); U = NULL; free(s_line); s_line = NULL; adv_render_close();
        bsp_lvgl_unlock();
        ESP_LOGW(TAG, "no memory to open");
        return false;
    }
    lv_obj_t *cont = chat_ui_adv_begin(on_lost);
    if (!cont) {
        free(U); U = NULL; free(s_line); s_line = NULL; adv_render_close();
        bsp_lvgl_unlock();
        return false;
    }
    adv_art_map();
    adv_render_art_changed();
    U->cont = cont;
    U->font = chat_ui_font();
    U->lh = lv_font_get_line_height(U->font);
    U->tag_w = text_w("晞亞811");
    U->ptag_w = text_w("冒險");
    U->confirm_row = -1;
    U->sel = -1;
    U->screen_on = true;
    U->eic_sig = 0xFFFFFFFFu;
    adv_render_set_nums(settings_get(SET_ADV_NUM) == 0);
    U->last_us = esp_timer_get_time();
    xQueueReset(s_keys);

    if (!s_dec) {
        s_dec = lv_image_decoder_create();
        lv_image_decoder_set_info_cb(s_dec, dec_info);
        lv_image_decoder_set_open_cb(s_dec, dec_open);
        lv_image_decoder_set_get_area_cb(s_dec, dec_get_area);
        lv_image_decoder_set_close_cb(s_dec, dec_close);
        s_img_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
        s_img_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
        s_img_dsc.header.w = SCR_W;
        s_img_dsc.header.h = IMG_H;
        s_img_dsc.header.stride = SCR_W * 2;
        static const uint8_t dummy[4];
        s_img_dsc.data = dummy;   // 不會被讀；只是讓 LVGL 認得這是一張圖
        s_img_dsc.data_size = sizeof dummy;
    }
    U->img = lv_image_create(cont);
    lv_image_set_src(U->img, &s_img_dsc);
    lv_obj_set_pos(U->img, 0, IMG_Y);

    U->name = mk_label(cont, C_INK);
    lv_obj_set_pos(U->name, 34, 32);   // v36：左邊讓給敵人小圖示
    lv_obj_set_size(U->name, 114, U->lh);
    lv_label_set_long_mode(U->name, LV_LABEL_LONG_MODE_DOTS);
    for (int i = 0; i < ROWS; i++) {
        U->lb[i] = mk_label(cont, C_INK);
        lv_obj_set_pos(U->lb[i], BOX_X + BOX_PAD, BOX_Y + BOX_PAD + i * LINE_PX);
        lv_obj_set_size(U->lb[i], LABEL_W, U->lh);
        lv_label_set_long_mode(U->lb[i], LV_LABEL_LONG_MODE_DOTS);
    }
    U->tag = mk_label(cont, C_BG);
    lv_label_set_text(U->tag, "晞亞811");
    lv_obj_set_pos(U->tag, BOX_X + 14, BOX_Y - 8);
    U->ptag = mk_label(cont, C_ACC);
    // 跑馬燈：一個裁切用的小容器，裡面一行字（滑進來時超出的部分看不到）
    U->tkbox = lv_obj_create(cont);
    lv_obj_remove_style_all(U->tkbox);
    lv_obj_remove_flag(U->tkbox, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(U->tkbox, 8, TK_Y + 2);
    lv_obj_set_size(U->tkbox, 224, U->lh);
    U->tkl = mk_label(U->tkbox, C_INK);
    lv_obj_set_width(U->tkl, 216);
    lv_label_set_long_mode(U->tkl, LV_LABEL_LONG_MODE_CLIP);
    show(U->tkbox, false);
    U->lv = mk_label(cont, C_ACC);
    show(U->lv, false);

    U->timer = lv_timer_create(tick, TICK_MS, NULL);
    xSemaphoreTake(s_mx, portMAX_DELAY);
    W.open = true;
    W.screen = true;
    W.want_poll = true;
    W.nact = 0;
    W.art_need = W.art_released = W.art_done = false;
    W.art_pct = -1;
    W.art_failed[0] = 0;   // v34：每次打開冒險都可以再試一次下載美術包（之前失敗會擋到重開機）
    W.art_logged = false;
    xSemaphoreGive(s_mx);
    tick(U->timer);
    bsp_lvgl_unlock();
    ESP_LOGI(TAG, "opened: ui %u + render %u bytes, free %u -> %u", (unsigned)sizeof(ui_t), (unsigned)adv_render_ctx_size(),
             (unsigned)before, (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT));
    if (s_wake) s_wake();
    return true;
}

void adv_ui_close(void)
{
    if (!bsp_lvgl_lock(1000)) return;
    close_locked();
    bsp_lvgl_unlock();
}

bool adv_ui_active(void) { return U != NULL; }

void adv_ui_key(int btn, bool press)
{
    if (!s_keys || !U) return;
    uint8_t k = (uint8_t)((btn << 1) | (press ? 1 : 0));
    xQueueSend(s_keys, &k, 0);
}

void adv_ui_screen(bool on)
{
    if (!U || !bsp_lvgl_lock(500)) return;
    if (U) {
        if (on && !U->screen_on) U->last_us = esp_timer_get_time();
        U->screen_on = on;
        if (on) lv_timer_resume(U->timer);
        else lv_timer_pause(U->timer);
        xSemaphoreTake(s_mx, portMAX_DELAY);
        if (on && !W.screen) W.want_poll = true;
        W.screen = on;
        xSemaphoreGive(s_mx);
    }
    bsp_lvgl_unlock();
}

// ---------------- app task：連網路 ----------------
static bool art_cb(const uint8_t *data, int len, void *arg)
{
    uint32_t *got = arg;
    if (adv_art_dl_write(data, len) != ESP_OK) return false;
    *got += len;
    int pct = (int)((uint64_t)*got * 100 / (W.art_len ? W.art_len : 1));
    xSemaphoreTake(s_mx, portMAX_DELAY);
    W.art_pct = pct > 100 ? 100 : pct;
    bool open = W.open;
    xSemaphoreGive(s_mx);
    return open;
}

void adv_ui_service(void)
{
    if (!s_mx) return;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    bool open = W.open, screen = W.screen;
    int64_t now = esp_timer_get_time();
    bool dl = W.art_need && W.art_released;
    char act[96] = "";
    if (W.nact) { snprintf(act, sizeof act, "%s", W.act[0]); memmove(W.act[0], W.act[1], sizeof(W.act[0]) * 3); W.nact--; }
    bool poll = act[0] || W.want_poll || now >= W.next_poll;
    long long since = W.since;
    xSemaphoreGive(s_mx);
    if (!open || !screen) return;
    static int64_t s_heap_log;   // 每 10 秒記一次記憶體（燒機看有沒有漏）
    if (now - s_heap_log >= 10000000) {
        uint32_t us = s_draw_us;
        s_draw_us = 0;
        int pct = s_heap_log ? (int)((uint64_t)us * 100 / (uint64_t)(now - s_heap_log)) : 0;
        s_heap_log = now;
        ESP_LOGI(TAG, "heap free %u min %u largest %u draw %d%%", (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
                 (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT), pct);
    }

    if (dl) {   // 下載美術包
        uint32_t len, got = 0;
        char hash[12];
        xSemaphoreTake(s_mx, portMAX_DELAY);
        len = W.art_len;
        snprintf(hash, sizeof hash, "%s", W.art_hash);
        W.art_pct = 0;
        xSemaphoreGive(s_mx);
        ESP_LOGI(TAG, "art download %s, %u bytes", hash, (unsigned)len);
        esp_err_t r = adv_art_dl_begin(len);
        if (r == ESP_OK) r = chat_relay_game_art(art_cb, &got);
        if (r == ESP_OK) r = adv_art_dl_end();
        ESP_LOGI(TAG, "art download %s (%u bytes)", esp_err_to_name(r), (unsigned)got);
        xSemaphoreTake(s_mx, portMAX_DELAY);
        W.art_need = W.art_released = false;
        W.art_pct = -1;
        W.art_done = true;   // 成功或失敗都重新對映（失敗 = 沒有美術包，用暫代圖）
        if (r != ESP_OK) snprintf(W.art_failed, sizeof W.art_failed, "%s", hash);
        xSemaphoreGive(s_mx);
        return;
    }
    if (!poll) return;

    char json[160];
    if (act[0]) snprintf(json, sizeof json, "{\"t\":\"ga\",\"a\":%s,\"since\":%lld}", act, since);
    else snprintf(json, sizeof json, "{\"t\":\"g\",\"since\":%lld}", since);
    char *out = NULL;
    size_t n = 0;
    esp_err_t r = chat_relay_game(json, &out, &n);
    xSemaphoreTake(s_mx, portMAX_DELAY);
    W.want_poll = false;
    W.next_poll = esp_timer_get_time() + (r == ESP_OK ? POLL_MS : 10000) * 1000LL;
    if (r == ESP_OK && W.open) {
        if (W.in) {   // 畫面還沒拿走上一份（BOSS 戰演出中）：新的蓋掉舊的，但舊的裡面的提示不能丟 → 接在一起
            size_t a = strlen(W.in), b = strlen(out);
            char *m = malloc(a + b + 2);
            if (m) { memcpy(m, W.in, a); m[a] = '\n'; memcpy(m + a + 1, out, b + 1); free(out); out = m; }
            free(W.in);
        }
        W.in = out;
        out = NULL;
    } else if (r != ESP_OK && act[0] && W.nact < 4) {
        memmove(W.act[1], W.act[0], sizeof(W.act[0]) * 3);   // 失敗：動作放回去等一下再送
        snprintf(W.act[0], sizeof W.act[0], "%s", act);
        W.nact++;
    }
    xSemaphoreGive(s_mx);
    free(out);
    if (r != ESP_OK) ESP_LOGW(TAG, "game request failed: %s", esp_err_to_name(r));
}
