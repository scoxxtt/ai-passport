// main/chat_ui.c —— 對講工牌的畫面（240×320 直式）。
//
// 版面（日式 AVG 冒險遊戲風）：
//   人物     240×320 滿版：待機會眨眼、偶爾瞇眼笑晃頭，說話時嘴巴跟著音量開合
//   頂列     Wi-Fi …… 音量 …… 電量（疊在人物上，底下墊一條半透明暗條）
//   狀態字   「按住確認鍵說話」「錄音中 3 秒」…，在對話框上方，顏色代表狀態
//   對話框   半透明暗底＋霓虹細框，左上角名字標籤；AI 的回答寫在裡面
//            （太長時會慢慢往下捲），整頁顯示完右下角閃 ▼
//
// 人物圖檔由 tools/avatar/make_avatar_one.py 產生（assets/avatar/avatar_img.c）：
// 基本圖整張，閉眼、嘴巴只存不同的那一小塊，疊在上面換，重畫範圍很小。
#include "chat_ui.h"
#include "text_fix.h"

#include <stdlib.h>

#include "bsp_display.h"
#include "lvgl.h"
#include <stdio.h>
#include <string.h>

LV_FONT_DECLARE(app_font_tc16);
LV_FONT_DECLARE(app_font_cubic12);    // 俐方體 11 號（像素字，中文主字型）
LV_FONT_DECLARE(app_font_chakra13);   // Chakra Petch（英數：狀態列、ID）
LV_IMAGE_DECLARE(avatar_base);
LV_IMAGE_DECLARE(avatar_eyes_open);
LV_IMAGE_DECLARE(avatar_eyes_closed);
LV_IMAGE_DECLARE(avatar_mouth_closed);
LV_IMAGE_DECLARE(avatar_mouth_half);
LV_IMAGE_DECLARE(avatar_mouth_open);
extern const int avatar_eyes_xy[2];
extern const int avatar_mouth_xy[2];
extern const lv_image_dsc_t *const avatar_idle[];   // 待機晃頭：[0] 正面瞇眼笑，[1..4] = -6°, -3°, +3°, +6°
extern const int avatar_idle_count;
extern const lv_image_dsc_t *const avatar_head[];   // 待機動作（只換頭部那塊）：轉頭A、轉頭B、噘嘴、小泡泡、大泡泡、泡泡破
extern const int avatar_head_xy[][2];
extern const int avatar_head_count;

// ---- 主題 ----
// 賽博：近黑底，主色螢光黃、副色青藍、警示粉紅；直角、細線框、左側色條。
// 經典：原本的深藍圓角風格。
typedef struct {
    uint32_t bg, card, ink, dim;
    uint32_t idle, rec, think, speak, error, offline;
    uint32_t title;       // 頁面標題
    uint32_t accent;      // 回答卡左側色條、頂列分隔線
    uint32_t frame;       // 頭像外框（0 = 不畫）
    uint32_t sel_bg, sel_ink, value;   // 選單：選中列底色／字色、設定值字色
    uint8_t radius;
    bool cyber;
} theme_t;

static const theme_t THEMES[] = {
    {   // 賽博
        .bg = 0x05060A, .card = 0x0E1018, .ink = 0xE6F9FF, .dim = 0x4F6A75,
        .idle = 0xFCEE0A, .rec = 0xFF2A6D, .think = 0xFCEE0A, .speak = 0x00F0FF,
        .error = 0xFF2A6D, .offline = 0x4F6A75,
        .title = 0xFF2A6D, .accent = 0xFCEE0A, .frame = 0x00F0FF,
        .sel_bg = 0xFCEE0A, .sel_ink = 0x05060A, .value = 0x00F0FF,
        .radius = 0, .cyber = true,
    },
    {   // 經典
        .bg = 0x0E1731, .card = 0x18233F, .ink = 0xE8EEF2, .dim = 0x7D8A96,
        .idle = 0x3FA97A, .rec = 0xE5484D, .think = 0xF0A63A, .speak = 0x46C2F0,
        .error = 0x9C3A3A, .offline = 0x55606B,
        .title = 0x46C2F0, .accent = 0, .frame = 0,
        .sel_bg = 0x46C2F0, .sel_ink = 0x0B0F14, .value = 0xF0A63A,
        .radius = 14, .cyber = false,
    },
};
static const theme_t *s_th = &THEMES[0];

#define COL_BG       (s_th->bg)
#define COL_CARD     (s_th->card)
#define COL_INK      (s_th->ink)
#define COL_DIM      (s_th->dim)
#define COL_IDLE     (s_th->idle)
#define COL_REC      (s_th->rec)
#define COL_THINK    (s_th->think)
#define COL_SPEAK    (s_th->speak)
#define COL_ERROR    (s_th->error)
#define COL_OFFLINE  (s_th->offline)

void chat_ui_set_theme(int theme)
{
    s_th = &THEMES[(theme >= 0 && theme < (int)(sizeof(THEMES) / sizeof(THEMES[0]))) ? theme : 0];
}

// 卡片／方塊的共用樣式：賽博＝直角＋左側黃條，經典＝圓角無框
static void style_card(lv_obj_t *o)
{
    lv_obj_set_style_bg_color(o, lv_color_hex(COL_CARD), 0);
    lv_obj_set_style_radius(o, s_th->radius, 0);
    if (s_th->accent) {
        lv_obj_set_style_border_color(o, lv_color_hex(s_th->accent), 0);
        lv_obj_set_style_border_width(o, 3, 0);
        lv_obj_set_style_border_side(o, LV_BORDER_SIDE_LEFT, 0);
    } else {
        lv_obj_set_style_border_width(o, 0, 0);
    }
}

// 細線（分隔線、裝飾）
static lv_obj_t *hline(lv_obj_t *parent, int x, int y, int w, int h, uint32_t color)
{
    lv_obj_t *l = lv_obj_create(parent);
    lv_obj_remove_style_all(l);
    lv_obj_set_size(l, w, h);
    lv_obj_set_pos(l, x, y);
    lv_obj_set_style_bg_color(l, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
    lv_obj_remove_flag(l, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return l;
}

#define SCR_W        240
#define BOX_X        6       // 對話框
#define BOX_Y        212
#define BOX_W        228
#define BOX_H        102
#define BOX_PAD      10
#define STATUS_Y     (BOX_Y - 34)
#define NAME_TEXT    "AI PASSPORT"

static lv_font_t s_font;          // 像素中文字型；缺字時用思源黑體，再缺用 Montserrat（符號）
static lv_font_t s_font_tc;       // 思源黑體（備援）
static lv_font_t s_font_en;       // 英數字型 + Montserrat 備援（Wi-Fi、電池等符號）
static bool s_font_ready;
static char s_device_id[24];

static lv_obj_t *s_scr;
static lv_obj_t *s_wifi;           // Wi-Fi 圖示（4 格訊號）的容器
static lv_obj_t *s_wifi_bar[4];
static lv_obj_t *s_volume;         // 音量數字（反白）
static lv_obj_t *s_spk_wave[2];    // 喇叭圖示的聲波（靜音時藏起來）
static lv_obj_t *s_battery;        // 電量數字（反白）
static lv_obj_t *s_batt_icon, *s_batt_fill;
static int s_wifi_bars = 3;        // 訊號格數 1～4
static lv_obj_t *s_face;
#define GLITCH_BARS 3
static lv_obj_t *s_glitch[GLITCH_BARS];
static lv_obj_t *s_eyes;
static lv_obj_t *s_mouth;
static lv_obj_t *s_status;
static lv_obj_t *s_answer;
static lv_obj_t *s_card;
static lv_obj_t *s_arrow;          // 對話框右下角的 ▼
static lv_obj_t *s_dlg;            // 對話框整組（狀態字、框、名字、▼），閒置時整組藏起來
#define DLG_IDLE_TICKS (5000 / 60)   // 回答完閒置 5 秒（face_tick 每 60ms 一次）
static int s_idle_ticks;
static volatile bool s_poke;      // 有按鍵：叫回對話框（按鍵 task 寫，畫面 timer 讀）
static bool s_page_done;           // 這一頁字已經全部顯示（捲完了）
static int s_arrow_tick;
static lv_timer_t *s_face_timer;
static volatile int s_level;      // 播放中的音量 0～100（播放 task 寫，畫面 timer 讀）
static int s_blink_left;          // 還要閉眼幾格
static int s_blink_wait = 40;     // 距離下次眨眼幾格
static int s_battery_soc = -1;
static bool s_charging;
static chat_ui_state_t s_state = CHAT_UI_OFFLINE;
static bool s_wifi_ok;
static int s_volume_pct = 70;

static void fonts_init(void)
{
    if (s_font_ready) return;
    s_font_tc = app_font_tc16;
    s_font_tc.fallback = &lv_font_montserrat_14;
    s_font = app_font_cubic12;
    s_font.fallback = &s_font_tc;
    s_font_en = app_font_chakra13;
    s_font_en.fallback = &lv_font_montserrat_14;
    s_font_ready = true;
}

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    return l;
}

// 先把舊畫面的指標清掉（新畫面載入後才刪舊畫面，不刪正在顯示的 screen）。
static lv_obj_t *detach_screen(void)
{
    if (s_face_timer) { lv_timer_delete(s_face_timer); s_face_timer = NULL; }
    if (s_card) lv_anim_delete(s_card, NULL);
    lv_obj_t *old = s_scr;
    s_scr = NULL;
    for (int i = 0; i < GLITCH_BARS; i++) s_glitch[i] = NULL;
    s_wifi = s_volume = s_battery = s_face = s_eyes = s_mouth = s_status = s_answer = s_card = NULL;
    s_arrow = s_dlg = s_head = NULL;
    s_sway = NULL;
    s_batt_icon = s_batt_fill = NULL;
    for (int i = 0; i < 4; i++) s_wifi_bar[i] = NULL;
    s_spk_wave[0] = s_spk_wave[1] = NULL;
    return old;
}

static void load_screen(lv_obj_t *old)
{
    lv_screen_load(s_scr);
    if (old) lv_obj_delete(old);
}

static lv_obj_t *new_screen(void)
{
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, lv_color_hex(COL_BG), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    return scr;
}

static uint32_t state_color(chat_ui_state_t st)
{
    switch (st) {
    case CHAT_UI_RECORDING: return COL_REC;
    case CHAT_UI_THINKING:  return COL_THINK;
    case CHAT_UI_SPEAKING:  return COL_SPEAK;
    case CHAT_UI_ERROR:     return COL_ERROR;
    case CHAT_UI_OFFLINE:   return COL_OFFLINE;
    default:                return COL_IDLE;
    }
}

static const char *state_icon(chat_ui_state_t st)
{
    switch (st) {
    case CHAT_UI_RECORDING: return LV_SYMBOL_AUDIO;
    case CHAT_UI_THINKING:  return LV_SYMBOL_REFRESH;
    case CHAT_UI_SPEAKING:  return LV_SYMBOL_VOLUME_MAX;
    case CHAT_UI_ERROR:     return LV_SYMBOL_WARNING;
    case CHAT_UI_OFFLINE:   return LV_SYMBOL_WIFI;
    default:                return LV_SYMBOL_PLAY;
    }
}

static void apply_state(void)
{
    if (!s_status) return;
    uint32_t c = s_state == CHAT_UI_IDLE ? (s_th->cyber ? COL_IDLE : COL_INK) : state_color(s_state);
    lv_obj_set_style_text_color(s_status, lv_color_hex(c), 0);
}

// ---- 待機動作 ----
// 對話框藏起來（待機）時，每隔 4～8 秒隨機做一個動作：
//   歪頭：瞇眼笑 → 往左歪 → 回正 → 往右歪 → 回正（整張圖）
//   左右看：轉頭看一邊 → 正面 → 看另一邊 → 正面（只換頭部那塊）
//   泡泡糖：噘嘴 → 小泡泡 → 大泡泡 → 破掉 → 正面（只換頭部那塊）
// 每一步是（第幾張圖, 停幾格），一格 60ms。-1 = 原本的臉，0～4 = 整張待機圖，10 以上 = 頭部圖。
// 開始錄音／說話、按確認鍵叫出對話框會立刻中斷。
typedef struct { int8_t frame; uint8_t ticks; } sway_step_t;
static const sway_step_t SWAY_TILT[] = {
    {0, 3}, {2, 2}, {1, 6}, {2, 2}, {0, 2}, {3, 2}, {4, 6}, {3, 2}, {0, 4}, {-1, 0},
};
static const sway_step_t SWAY_LOOK[] = {
    {10, 25}, {-1, 4}, {11, 25}, {-1, 0},
};
static const sway_step_t SWAY_BUBBLE[] = {
    {12, 12}, {13, 12}, {14, 22}, {15, 18}, {-1, 0},
};
static const sway_step_t *s_sway;  // 正在做的動作（NULL = 沒在做）
static int s_sway_step;
static int s_sway_left;           // 這一步還要停幾格
static int s_sway_wait = 40;      // 距離下次動作幾格
static lv_obj_t *s_head;          // 頭部圖（疊在人物上面）

static void sway_show(int frame)
{
    bool full = frame >= 0 && frame < 10;
    bool head = frame >= 10 && s_head;
    lv_image_set_src(s_face, full ? avatar_idle[frame] : &avatar_base);
    if (head) {
        int i = frame - 10;
        lv_image_set_src(s_head, avatar_head[i]);
        lv_obj_set_pos(s_head, avatar_head_xy[i][0], avatar_head_xy[i][1]);
        lv_obj_remove_flag(s_head, LV_OBJ_FLAG_HIDDEN);
    } else if (s_head) {
        lv_obj_add_flag(s_head, LV_OBJ_FLAG_HIDDEN);
    }
    if (full || head) {
        lv_obj_add_flag(s_eyes, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_mouth, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_remove_flag(s_eyes, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_mouth, LV_OBJ_FLAG_HIDDEN);
    }
}

static bool dlg_hidden(void);

// 回傳 true 表示這格由待機動作接手（不做眨眼、對嘴）
static bool sway_tick(void)
{
    bool ok = (s_state == CHAT_UI_IDLE || s_state == CHAT_UI_OFFLINE) && dlg_hidden();
    if (!ok) {
        if (s_sway) { s_sway = NULL; sway_show(-1); }
        s_sway_wait = 35 + (int)lv_rand(0, 30);   // 回到待機 2～4 秒後開始
        return false;
    }
    if (!s_sway) {
        if (--s_sway_wait > 0) return false;
        const sway_step_t *pick[3];
        int n = 0;
        if (avatar_idle_count >= 5) pick[n++] = SWAY_TILT;
        if (avatar_head_count >= 6) { pick[n++] = SWAY_LOOK; pick[n++] = SWAY_BUBBLE; }
        if (n == 0) { s_sway_wait = 1000; return false; }
        s_sway = pick[lv_rand(0, n - 1)];
        s_sway_step = 0;
    } else if (--s_sway_left > 0) {
        return true;
    } else {
        s_sway_step++;
    }
    const sway_step_t *st = &s_sway[s_sway_step];
    sway_show(st->frame);
    if (st->ticks == 0) {          // 最後一步：回到原本的臉，結束
        s_sway = NULL;
        s_sway_wait = 65 + (int)lv_rand(0, 70);   // 4～8 秒後再做下一個
        return false;
    }
    s_sway_left = st->ticks;
    return true;
}

// ---- 螢幕雜訊（glitch）----
// 每隔 8～20 秒閃一下約 0.3 秒：頭像左右抖動幾像素，加上幾條青色／粉紅色的掃描雜訊線。
static int s_glitch_left;         // 還要閃幾格
static int s_glitch_wait = 150;   // 距離下次雜訊幾格
static int s_face_x;              // 頭像正常的 x

static void glitch_tick(void)
{
    if (!s_glitch[0]) return;
    if (s_glitch_left <= 0) {
        if (--s_glitch_wait > 0) return;
        s_glitch_left = 4 + (int)lv_rand(0, 3);
        s_glitch_wait = 130 + (int)lv_rand(0, 200);
    }
    if (--s_glitch_left <= 0) {   // 結束：歸位、藏起雜訊線
        lv_obj_set_x(s_face, s_face_x);
        for (int i = 0; i < GLITCH_BARS; i++) lv_obj_add_flag(s_glitch[i], LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_set_x(s_face, s_face_x + (int)lv_rand(0, 8) - 4);
    for (int i = 0; i < GLITCH_BARS; i++) {
        if (lv_rand(0, 2) == 0) { lv_obj_add_flag(s_glitch[i], LV_OBJ_FLAG_HIDDEN); continue; }
        int w = 30 + (int)lv_rand(0, 110);
        lv_obj_set_size(s_glitch[i], w, 1 + (int)lv_rand(0, 2));
        lv_obj_set_pos(s_glitch[i], (int)lv_rand(0, SCR_W - 40) - 10, 22 + (int)lv_rand(0, STATUS_Y - 30));
        lv_obj_set_style_bg_color(s_glitch[i], lv_color_hex(lv_rand(0, 1) ? COL_SPEAK : COL_REC), 0);
        lv_obj_remove_flag(s_glitch[i], LV_OBJ_FLAG_HIDDEN);
    }
}

// 對話框右下角的 ▼：這一頁字顯示完了才出現，一閃一閃（錄音、思考時不顯示）
static void arrow_tick(void)
{
    if (!s_arrow) return;
    bool want = s_page_done && s_state != CHAT_UI_RECORDING && s_state != CHAT_UI_THINKING &&
                s_answer && lv_label_get_text(s_answer)[0];
    bool on = want && (s_arrow_tick++ / 8) % 2 == 0;
    if (on == lv_obj_has_flag(s_arrow, LV_OBJ_FLAG_HIDDEN)) {
        if (on) lv_obj_remove_flag(s_arrow, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_arrow, LV_OBJ_FLAG_HIDDEN);
    }
}

// 待機一段時間沒對話：把對話框藏起來，只剩滿版人物；有按鍵、新狀態或新回答就叫回來
static void dlg_tick(void)
{
    if (!s_dlg) return;
    if (s_poke) { s_poke = false; s_idle_ticks = 0; }
    bool idle = (s_state == CHAT_UI_IDLE || s_state == CHAT_UI_OFFLINE) && s_page_done;
    if (!idle) s_idle_ticks = 0;
    else if (s_idle_ticks < DLG_IDLE_TICKS) s_idle_ticks++;
    bool hide = s_idle_ticks >= DLG_IDLE_TICKS;
    if (hide != lv_obj_has_flag(s_dlg, LV_OBJ_FLAG_HIDDEN)) {
        if (hide) lv_obj_add_flag(s_dlg, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_remove_flag(s_dlg, LV_OBJ_FLAG_HIDDEN);
    }
}

static bool dlg_hidden(void)
{
    return !s_dlg || lv_obj_has_flag(s_dlg, LV_OBJ_FLAG_HIDDEN);
}

void chat_ui_poke(void)
{
    s_poke = true;
}

// 每 60ms 一次：雜訊、待機晃頭、眨眼、對嘴
static void face_tick(lv_timer_t *t)
{
    (void)t;
    if (!s_eyes || !s_mouth || !s_face) return;
    glitch_tick();
    arrow_tick();
    dlg_tick();
    if (sway_tick()) return;

    // 眨眼：隨機 2.5～5 秒一次，閉 2 格（約 120ms）；思考中眨得比較慢
    if (s_blink_left > 0) {
        if (--s_blink_left == 0) lv_image_set_src(s_eyes, &avatar_eyes_open);
    } else if (--s_blink_wait <= 0) {
        s_blink_left = s_state == CHAT_UI_THINKING ? 5 : 2;
        s_blink_wait = 40 + (int)(lv_rand(0, 40));
        lv_image_set_src(s_eyes, &avatar_eyes_closed);
    }

    // 嘴巴：只有在念回答時才動
    const void *m = &avatar_mouth_closed;
    if (s_state == CHAT_UI_SPEAKING) {
        int lv = s_level;
        if (lv >= 30) m = &avatar_mouth_open;
        else if (lv >= 8) m = &avatar_mouth_half;
    }
    if (lv_image_get_src(s_mouth) != m) lv_image_set_src(s_mouth, m);
}

// 回答太長時，慢慢把卡片往下捲到底
static void card_scroll_cb(void *obj, int32_t v)
{
    lv_obj_scroll_to_y(obj, v, LV_ANIM_OFF);
}

static void card_scroll_done(lv_anim_t *a)
{
    (void)a;
    s_page_done = true;
}

static void start_card_scroll(void)
{
    if (!s_card || !s_answer) return;
    lv_anim_delete(s_card, card_scroll_cb);
    lv_obj_scroll_to_y(s_card, 0, LV_ANIM_OFF);
    lv_obj_update_layout(s_card);
    int32_t extra = lv_obj_get_height(s_answer) - (BOX_H - 2 * BOX_PAD);
    s_page_done = extra <= 0;
    s_arrow_tick = 0;
    if (extra <= 0) return;
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_card);
    lv_anim_set_exec_cb(&a, card_scroll_cb);
    lv_anim_set_values(&a, 0, extra);
    lv_anim_set_delay(&a, 2500);
    lv_anim_set_duration(&a, (uint32_t)extra * 120);   // 大約跟念的速度差不多
    lv_anim_set_completed_cb(&a, card_scroll_done);
    lv_anim_start(&a);
}

// 反白數字：色塊底、深色字
static void set_badge(lv_obj_t *l, uint32_t bg)
{
    lv_obj_set_style_bg_color(l, lv_color_hex(bg), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(s_th->sel_ink), 0);
}

static void refresh_topbar(void)
{
    if (!s_wifi) return;
    uint32_t icon = s_th->cyber ? COL_SPEAK : COL_INK;
    uint32_t badge = s_th->cyber ? s_th->accent : s_th->title;
    // Wi-Fi：亮幾格看訊號強弱；斷線時全暗、第一格紅色
    for (int i = 0; i < 4; i++) {
        uint32_t c = !s_wifi_ok ? (i == 0 ? COL_REC : COL_DIM) : (i < s_wifi_bars ? icon : COL_DIM);
        lv_obj_set_style_bg_color(s_wifi_bar[i], lv_color_hex(c), 0);
    }
    // 音量
    lv_label_set_text_fmt(s_volume, "%d", s_volume_pct);
    set_badge(s_volume, badge);
    for (int i = 0; i < 2; i++) {
        bool show = s_volume_pct > (i == 0 ? 0 : 50);
        if (show) lv_obj_remove_flag(s_spk_wave[i], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_spk_wave[i], LV_OBJ_FLAG_HIDDEN);
    }
    // 電量：電池外框裡的填充跟著電量變；充電青色、低電量紅色
    bool low = s_battery_soc >= 0 && s_battery_soc < 15 && !s_charging;
    uint32_t bc = s_charging ? COL_SPEAK : low ? COL_REC : badge;
    if (s_battery_soc < 0) lv_label_set_text(s_battery, "--");
    else lv_label_set_text_fmt(s_battery, "%d", s_battery_soc);
    set_badge(s_battery, bc);
    int soc = s_battery_soc < 0 ? 0 : s_battery_soc > 100 ? 100 : s_battery_soc;
    int fw = (13 * soc + 50) / 100;
    if (s_battery_soc > 0 && fw < 1) fw = 1;
    lv_obj_set_width(s_batt_fill, fw);
    lv_obj_set_style_bg_color(s_batt_fill, lv_color_hex(s_charging ? COL_SPEAK : low ? COL_REC : icon), 0);
    lv_obj_align(s_battery, LV_ALIGN_TOP_RIGHT, -8, 3);
    lv_obj_update_layout(s_battery);
    lv_obj_align_to(s_batt_icon, s_battery, LV_ALIGN_OUT_LEFT_MID, -5, 0);
}

void chat_ui_init(const char *device_id)
{
    snprintf(s_device_id, sizeof(s_device_id), "%s", device_id ? device_id : "?");
    if (!bsp_lvgl_lock(1000)) return;
    fonts_init();
    bsp_lvgl_unlock();
}

void chat_ui_show_main(void)
{
    if (!bsp_lvgl_lock(1000)) return;
    lv_obj_t *old = detach_screen();
    s_scr = new_screen();

    // 人物（滿版）：基本圖 + 眼睛、嘴巴兩塊可替換的小圖
    lv_obj_t *face = lv_image_create(s_scr);
    s_face = face;
    lv_image_set_src(face, &avatar_base);
    s_face_x = 0;
    lv_obj_set_pos(face, s_face_x, 0);
    s_eyes = lv_image_create(face);
    lv_image_set_src(s_eyes, &avatar_eyes_open);
    lv_obj_set_pos(s_eyes, avatar_eyes_xy[0], avatar_eyes_xy[1]);
    s_mouth = lv_image_create(face);
    lv_image_set_src(s_mouth, &avatar_mouth_closed);
    lv_obj_set_pos(s_mouth, avatar_mouth_xy[0], avatar_mouth_xy[1]);
    s_head = NULL;
    if (avatar_head_count > 0) {   // 待機動作的頭部圖，平常藏著
        s_head = lv_image_create(face);
        lv_image_set_src(s_head, avatar_head[0]);
        lv_obj_add_flag(s_head, LV_OBJ_FLAG_HIDDEN);
    }
    for (int i = 0; i < GLITCH_BARS; i++) {
        s_glitch[i] = lv_obj_create(s_scr);
        lv_obj_remove_style_all(s_glitch[i]);
        lv_obj_set_style_bg_opa(s_glitch[i], LV_OPA_80, 0);
        lv_obj_remove_flag(s_glitch[i], LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(s_glitch[i], LV_OBJ_FLAG_HIDDEN);
    }
    s_glitch_left = 0;

    // 頂列：Wi-Fi（左）、音量（中）、電量（右），底下墊一條半透明暗條才看得清楚
    lv_obj_t *bar = lv_obj_create(s_scr);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, SCR_W, 22);
    lv_obj_set_style_bg_color(bar, lv_color_hex(COL_BG), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_60, 0);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    // Wi-Fi：4 格由矮到高的訊號柱
    s_wifi = lv_obj_create(s_scr);
    lv_obj_remove_style_all(s_wifi);
    lv_obj_set_size(s_wifi, 16, 13);
    lv_obj_set_pos(s_wifi, 9, 4);
    lv_obj_remove_flag(s_wifi, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    for (int i = 0; i < 4; i++) {
        int h = 4 + i * 3;
        s_wifi_bar[i] = hline(s_wifi, i * 4, 13 - h, 3, h, COL_DIM);
    }
    // 音量：像素喇叭 + 反白數字
    lv_obj_t *spk = lv_obj_create(s_scr);
    lv_obj_remove_style_all(spk);
    lv_obj_set_size(spk, 10, 11);
    lv_obj_set_pos(spk, 92, 5);
    lv_obj_remove_flag(spk, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    {
        uint32_t c = s_th->cyber ? COL_SPEAK : COL_INK;
        hline(spk, 0, 4, 2, 3, c);
        hline(spk, 2, 3, 1, 5, c);
        hline(spk, 3, 2, 1, 7, c);
        hline(spk, 4, 1, 1, 9, c);
        s_spk_wave[0] = hline(spk, 6, 4, 1, 3, c);
        s_spk_wave[1] = hline(spk, 8, 2, 1, 7, c);
    }
    s_volume = label(s_scr, &s_font_en, s_th->sel_ink);
    lv_obj_set_style_bg_opa(s_volume, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(s_volume, 3, 0);
    lv_obj_set_pos(s_volume, 106, 3);
    // 電量：像素電池（外框＋凸點＋填充）+ 反白數字
    s_battery = label(s_scr, &s_font_en, s_th->sel_ink);
    lv_obj_set_style_bg_opa(s_battery, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(s_battery, 3, 0);
    s_batt_icon = lv_obj_create(s_scr);
    lv_obj_remove_style_all(s_batt_icon);
    lv_obj_set_size(s_batt_icon, 19, 9);
    lv_obj_remove_flag(s_batt_icon, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    {
        uint32_t c = s_th->cyber ? COL_SPEAK : COL_INK;
        lv_obj_t *box = lv_obj_create(s_batt_icon);
        lv_obj_remove_style_all(box);
        lv_obj_set_size(box, 17, 9);
        lv_obj_set_style_border_color(box, lv_color_hex(c), 0);
        lv_obj_set_style_border_width(box, 1, 0);
        lv_obj_set_style_border_opa(box, LV_OPA_COVER, 0);
        lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        hline(s_batt_icon, 17, 3, 2, 3, c);
        s_batt_fill = hline(s_batt_icon, 2, 2, 13, 5, c);
    }

    // 對話框整組放在一個透明容器裡，閒置時一次藏起來（上面的狀態列不在裡面）
    lv_obj_t *dlg = lv_obj_create(s_scr);
    s_dlg = dlg;
    s_idle_ticks = DLG_IDLE_TICKS;   // 一進來就是待機：對話框先藏著，按確認鍵才出來
    lv_obj_remove_style_all(dlg);
    lv_obj_set_size(dlg, SCR_W, LV_PCT(100));
    lv_obj_set_pos(dlg, 0, 0);
    lv_obj_remove_flag(dlg, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(dlg, LV_OBJ_FLAG_HIDDEN);

    // 狀態字：對話框上方，半透明暗底
    s_status = label(dlg, &s_font, COL_INK);
    lv_obj_set_width(s_status, BOX_W);
    lv_obj_set_style_text_align(s_status, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_bg_color(s_status, lv_color_hex(COL_BG), 0);
    lv_obj_set_style_bg_opa(s_status, LV_OPA_70, 0);
    lv_obj_set_style_pad_ver(s_status, 2, 0);
    lv_obj_set_pos(s_status, BOX_X, STATUS_Y);

    // 對話框：半透明暗底＋霓虹細框
    lv_obj_t *card = lv_obj_create(dlg);
    s_card = card;
    lv_obj_set_size(card, BOX_W, BOX_H);
    lv_obj_set_pos(card, BOX_X, BOX_Y);
    lv_obj_set_style_bg_color(card, lv_color_hex(COL_CARD), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_80, 0);
    lv_obj_set_style_radius(card, s_th->radius ? 8 : 0, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(s_th->frame ? s_th->frame : s_th->title), 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(card, BOX_PAD, 0);
    lv_obj_set_scrollbar_mode(card, LV_SCROLLBAR_MODE_OFF);
    s_answer = label(card, &s_font, COL_INK);
    lv_obj_set_width(s_answer, BOX_W - 2 * BOX_PAD - 2);
    lv_label_set_long_mode(s_answer, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(s_answer, 4, 0);
    lv_label_set_text_fmt(s_answer, "想問什麼都可以問我！\n上下鍵調音量；按住下鍵 2 秒打開設定，按住上鍵 2 秒關螢幕。");
    if (s_th->cyber) {   // 四角黃色小角標
        const int k = 10;
        hline(dlg, BOX_X - 2, BOX_Y + BOX_H - k + 2, 3, k, s_th->accent);
        hline(dlg, BOX_X - 2, BOX_Y + BOX_H - 1, k, 3, s_th->accent);
        hline(dlg, BOX_X + BOX_W - k + 2, BOX_Y + BOX_H - 1, k, 3, s_th->accent);
        hline(dlg, BOX_X + BOX_W - 1, BOX_Y + BOX_H - k + 2, 3, k, s_th->accent);
    }

    // 名字標籤：壓在對話框左上角的框線上
    lv_obj_t *tab = label(dlg, &s_font_en, s_th->sel_ink);
    lv_label_set_text(tab, NAME_TEXT);
    lv_obj_set_style_bg_color(tab, lv_color_hex(s_th->cyber ? s_th->accent : s_th->title), 0);
    lv_obj_set_style_bg_opa(tab, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(tab, 6, 0);
    lv_obj_set_style_pad_ver(tab, 1, 0);
    lv_obj_set_style_radius(tab, s_th->radius ? 4 : 0, 0);
    lv_obj_set_pos(tab, BOX_X + 8, BOX_Y - 9);

    // 右下角 ▼（一頁顯示完才閃）
    s_arrow = label(dlg, &s_font, s_th->cyber ? s_th->accent : s_th->title);
    lv_label_set_text(s_arrow, "\xE2\x96\xBC");   // ▼
    lv_obj_set_pos(s_arrow, BOX_X + BOX_W - 18, BOX_Y + BOX_H - 18);
    lv_obj_add_flag(s_arrow, LV_OBJ_FLAG_HIDDEN);
    s_page_done = true;
    s_arrow_tick = 0;

    s_face_timer = lv_timer_create(face_tick, 60, NULL);

    refresh_topbar();
    lv_label_set_text(s_status, "");
    apply_state();
    load_screen(old);
    bsp_lvgl_unlock();
}

void chat_ui_set_state(chat_ui_state_t state, const char *status)
{
    if (!bsp_lvgl_lock(500)) return;
    s_state = state;
    if (s_status && status) lv_label_set_text(s_status, status);
    apply_state();
    bsp_lvgl_unlock();
}

void chat_ui_set_answer(const char *text)
{
    if (!bsp_lvgl_lock(500)) return;
    if (s_answer) {
        // 字型裡沒有的連字號、空白先換掉，不然會變成方框
        size_t n = text ? strlen(text) : 0;
        char *fixed = n ? malloc(n * 2 + 1) : NULL;
        if (fixed) text_fix(text, fixed, n * 2 + 1);
        lv_label_set_text(s_answer, fixed ? fixed : (text ? text : ""));
        free(fixed);
        s_idle_ticks = 0;
        start_card_scroll();
    }
    bsp_lvgl_unlock();
}

void chat_ui_set_seconds(int seconds)
{
    if (!bsp_lvgl_lock(200)) return;
    if (s_status) lv_label_set_text_fmt(s_status, "錄音中 %d 秒，放開送出", seconds);
    bsp_lvgl_unlock();
}

void chat_ui_set_volume(int percent)
{
    if (!bsp_lvgl_lock(200)) return;
    s_volume_pct = percent;
    refresh_topbar();
    bsp_lvgl_unlock();
}

void chat_ui_set_wifi(bool connected)
{
    if (!bsp_lvgl_lock(500)) return;
    s_wifi_ok = connected;
    refresh_topbar();
    bsp_lvgl_unlock();
}

void chat_ui_set_rssi(int rssi)
{
    int b = rssi >= -55 ? 4 : rssi >= -67 ? 3 : rssi >= -78 ? 2 : 1;
    if (b == s_wifi_bars) return;
    if (!bsp_lvgl_lock(200)) return;
    s_wifi_bars = b;
    refresh_topbar();
    bsp_lvgl_unlock();
}

void chat_ui_show_setup(const char *ap_name, const char *status)
{
    if (!bsp_lvgl_lock(1000)) return;
    lv_obj_t *old = detach_screen();
    s_scr = new_screen();

    lv_obj_t *title = label(s_scr, &s_font, s_th->title);
    lv_label_set_text(title, LV_SYMBOL_WIFI "  設定 Wi-Fi");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 18);

    lv_obj_t *card = lv_obj_create(s_scr);
    lv_obj_set_size(card, 220, 196);
    lv_obj_align(card, LV_ALIGN_TOP_MID, 0, 48);
    style_card(card);
    lv_obj_set_style_pad_all(card, 10, 0);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *steps = label(card, &s_font, COL_INK);
    lv_obj_set_width(steps, 200);
    lv_label_set_long_mode(steps, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(steps, 4, 0);
    lv_label_set_text_fmt(steps,
        "1. 手機連上 Wi-Fi：\n   %s\n"
        "2. 瀏覽器開啟：\n   192.168.4.1\n"
        "3. 點選要連的網路\n   （只支援 2.4GHz，已儲存的不用再打密碼）\n"
        "按確認鍵返回",
        ap_name);

    s_status = label(s_scr, &s_font, COL_THINK);
    lv_obj_set_width(s_status, 210);
    lv_label_set_long_mode(s_status, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(s_status, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_status, LV_ALIGN_TOP_MID, 0, 252);
    lv_label_set_text(s_status, status ? status : "");

    lv_obj_t *id = label(s_scr, &s_font_en, COL_DIM);
    lv_label_set_text_fmt(id, "ID %s", s_device_id);
    lv_obj_align(id, LV_ALIGN_BOTTOM_MID, 0, -4);

    load_screen(old);
    bsp_lvgl_unlock();
}

void chat_ui_set_level(int level)
{
    s_level = level;   // 不拿鎖：畫面 timer 自己會來讀
}

void chat_ui_set_battery(int soc, bool charging)
{
    if (!bsp_lvgl_lock(200)) return;
    s_battery_soc = soc;
    s_charging = charging;
    refresh_topbar();
    bsp_lvgl_unlock();
}

// ---- 設定選單 ----
// 每次變動整個重畫（只有十幾個 label，很快）。上下鍵移動、OK 切換。
#define MENU_ROW_H  23
#define MENU_TOP    32

void chat_ui_show_menu(const char *title, int n, const char *const *names, const char *const *values,
                       int sel, const char *footer)
{
    if (!bsp_lvgl_lock(1000)) return;
    lv_obj_t *old = detach_screen();
    s_scr = new_screen();

    lv_obj_t *t = label(s_scr, &s_font, s_th->title);
    lv_label_set_text(t, title);
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 6);
    if (s_th->cyber) {
        hline(s_scr, 0, 28, 240, 1, s_th->frame);
        hline(s_scr, 0, 27, 46, 3, s_th->accent);
    }

    for (int i = 0; i < n; i++) {
        lv_obj_t *row = lv_obj_create(s_scr);
        lv_obj_set_size(row, 228, MENU_ROW_H - 2);
        lv_obj_set_pos(row, 6, MENU_TOP + i * MENU_ROW_H);
        lv_obj_set_style_radius(row, s_th->cyber ? 0 : 8, 0);
        lv_obj_set_style_border_width(row, 0, 0);
        lv_obj_set_style_pad_all(row, 0, 0);
        lv_obj_set_style_bg_color(row, lv_color_hex(i == sel ? s_th->sel_bg : COL_CARD), 0);
        lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        uint32_t ink = i == sel ? s_th->sel_ink : COL_INK;
        lv_obj_t *nm = label(row, &s_font, ink);
        lv_label_set_text(nm, names[i]);
        lv_obj_align(nm, LV_ALIGN_LEFT_MID, 10, 0);
        if (values && values[i] && values[i][0]) {
            lv_obj_t *v = label(row, &s_font, i == sel ? s_th->sel_ink : s_th->value);
            lv_label_set_text(v, values[i]);
            lv_obj_align(v, LV_ALIGN_RIGHT_MID, -10, 0);
        }
    }

    if (footer) {
        lv_obj_t *f = label(s_scr, &s_font, COL_DIM);
        lv_obj_set_width(f, 230);
        lv_obj_set_style_text_align(f, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_text(f, footer);
        lv_obj_align(f, LV_ALIGN_BOTTOM_MID, 0, -4);
    }
    load_screen(old);
    bsp_lvgl_unlock();
}

// 整個畫面只顯示一句話（例如「休眠中，按任意鍵喚醒」）
void chat_ui_show_message(const char *text)
{
    if (!bsp_lvgl_lock(1000)) return;
    lv_obj_t *old = detach_screen();
    s_scr = new_screen();
    lv_obj_t *l = label(s_scr, &s_font, COL_INK);
    lv_obj_set_width(l, 220);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(l, text);
    lv_obj_center(l);
    load_screen(old);
    bsp_lvgl_unlock();
}
