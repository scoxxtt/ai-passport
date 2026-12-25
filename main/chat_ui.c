// main/chat_ui.c —— 對講工牌的畫面（240×320 直式）。
//
// 版面（日式 AVG 冒險遊戲風）：
//   人物     240×320 滿版：待機會眨眼、偶爾瞇眼笑晃頭，說話時嘴巴跟著音量開合
//   頂列     Wi-Fi …… 音量 …… 電量（疊在人物上，底下墊一條半透明暗條）
//   狀態字   「按住確認鍵說話」「錄音中 3 秒」…，在對話框右上角，顏色代表狀態
//   對話框   半透明暗底＋霓虹細框，左上角名字標籤；AI 的回答寫在裡面
//            （太長時會慢慢往下捲），整頁顯示完右下角閃 ▼
//
// 人物圖檔由 tools/avatar/make_avatar_one.py 產生（assets/avatar/avatar_img.c）：
// 基本圖整張，閉眼、嘴巴只存不同的那一小塊，疊在上面換，重畫範圍很小。
#include "chat_ui.h"
#include "text_fix.h"
#include "chart_ui.h"
#include "ui_draw.h"

#include <stdlib.h>

#include "bsp_display.h"
#include "lvgl.h"
#include <stdio.h>
#include "esp_log.h"
#include "esp_random.h"
#include <string.h>

static const char *TAG = "chat_ui";

LV_FONT_DECLARE(app_font_tc16);
LV_FONT_DECLARE(app_font_cur);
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
LV_IMAGE_DECLARE(avatar_wink);                        // 泡泡最大那格眨單邊眼的小圖（見 tools/avatar/make_wink.py）
extern const int avatar_wink_head;
extern const int avatar_wink_xy[2];
// 回答時的表情（見 tools/avatar/make_mood.py）：[0] 開心、[1] 驚訝、[2] 思考／冷淡、[3] 眨眼；眼睛、嘴巴各一小塊
extern const lv_image_dsc_t *const avatar_mood_eyes[];
extern const lv_image_dsc_t *const avatar_mood_mouth[];
extern const int avatar_mood_eyes_xy[][2];
extern const int avatar_mood_mouth_xy[][2];
extern const int avatar_mood_count;
// 眼鏡（tools/avatar/make_glasses.py）：[款式][0 正面, 1..4 = 晃頭 -6°, -3°, +3°, +6°]
extern const lv_image_dsc_t *const avatar_glasses[][5];
extern const int avatar_glasses_xy[][5][2];
extern const int avatar_glasses_count;
// 好感度愛心（見 tools/avatar/make_hearts.py）
LV_IMAGE_DECLARE(avatar_heart_lock);
extern const lv_image_dsc_t *const avatar_heart_part[];   // [0] 空心 … [8] 整顆淡粉
extern const lv_image_dsc_t *const avatar_heart_part_y[]; // 同上，黃色外框（冒險）
extern const lv_image_dsc_t *const avatar_heart_part_p[]; // 同上，粉紅外框（劇情模式）
extern const int avatar_heart_w, avatar_heart_h;
extern const int avatar_egg_head;                   // 隱藏表情的替身：用哪一張頭部圖（-1 = 沒有）
extern const lv_image_dsc_t *const avatar_egg[];    // 隱藏表情：使用者放進 assets/easter_egg/ 的圖（整張）
extern const int avatar_egg_count;
extern const int8_t avatar_egg_seq[];               // 播放順序（order.txt；第幾張，從 0 算）
extern const int avatar_egg_seq_len;
extern const int avatar_egg_loop_from;              // 從第幾步開始一直重複到按鍵（-1 = 播一次）
extern const int avatar_egg_ms;                     // 每張停幾毫秒
extern const int avatar_w, avatar_h;
extern const int avatar_egg_fx;                     // 1 = 播的時候疊青色掃描線（order.txt 寫 fx=scan）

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
        .idle = 0x00F0FF, .rec = 0xFF2A6D, .think = 0x00F0FF, .speak = 0x00F0FF,
        .error = 0xFF2A6D, .offline = 0x4F6A75,
        .title = 0x00F0FF, .accent = 0x00F0FF, .frame = 0x00F0FF,
        .sel_bg = 0x00F0FF, .sel_ink = 0x05060A, .value = 0x00F0FF,
        .radius = 0, .cyber = true,
    },
    {   // 賽博・劇情模式：青藍色的線全部換成黃色
        .bg = 0x05060A, .card = 0x0E1018, .ink = 0xE6F9FF, .dim = 0x4F6A75,
        .idle = 0xFCEE0A, .rec = 0xFF2A6D, .think = 0xFCEE0A, .speak = 0xFCEE0A,
        .error = 0xFF2A6D, .offline = 0x4F6A75,
        .title = 0xFCEE0A, .accent = 0xFCEE0A, .frame = 0xFCEE0A,
        .sel_bg = 0xFCEE0A, .sel_ink = 0x05060A, .value = 0xFCEE0A,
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
    {   // 賽博・劇情模式：粉紅（晞亞的髮色），跟網頁一樣
        .bg = 0x05060A, .card = 0x0E1018, .ink = 0xE6F9FF, .dim = 0x4F6A75,
        .idle = 0xEEAED8, .rec = 0xFF2A6D, .think = 0xEEAED8, .speak = 0xEEAED8,
        .error = 0xFF2A6D, .offline = 0x4F6A75,
        .title = 0xEEAED8, .accent = 0xEEAED8, .frame = 0xEEAED8,
        .sel_bg = 0xEEAED8, .sel_ink = 0x05060A, .value = 0xEEAED8,
        .radius = 0, .cyber = true,
    },
};
#define TH_STORY 3   // 粉紅（劇情模式）；1 = 黃色（冒險），2 = 經典（設定裡的編號不變）
static const theme_t *s_th = &THEMES[0];

// v33 冒險畫面（adv_ui.c）：開著的時候人物、對話框、愛心藏起來，主題換成黃色
static bool s_adv;
static void (*s_adv_lost)(void);
static lv_obj_t *s_adv_cont;
static const theme_t *s_adv_prev;   // 關掉冒險後要回到的主題（冒險中切劇情模式也記在這裡）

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

// 整個畫面的物件，把舊主題的顏色換成新主題的（不用重建畫面，回答到一半也能換）
static void recolor_tree(lv_obj_t *o, const theme_t *from, const theme_t *to)
{
    static const lv_style_prop_t PROPS[] = {
        LV_STYLE_BG_COLOR, LV_STYLE_BORDER_COLOR, LV_STYLE_TEXT_COLOR, LV_STYLE_LINE_COLOR, LV_STYLE_OUTLINE_COLOR,
    };
    const uint32_t pairs[][2] = {
        { from->speak, to->speak }, { from->ink, to->ink }, { from->dim, to->dim },
    };
    for (size_t i = 0; i < sizeof(PROPS) / sizeof(PROPS[0]); i++) {
        lv_style_value_t v;
        if (lv_obj_get_local_style_prop(o, PROPS[i], &v, 0) != LV_STYLE_RES_FOUND) continue;
        uint32_t c = lv_color_to_u32(v.color) & 0xFFFFFF;
        for (size_t k = 0; k < sizeof(pairs) / sizeof(pairs[0]); k++) {
            if (pairs[k][0] == pairs[k][1] || c != pairs[k][0]) continue;
            v.color = lv_color_hex(pairs[k][1]);
            lv_obj_set_local_style_prop(o, PROPS[i], v, 0);
            break;
        }
    }
    uint32_t n = lv_obj_get_child_count(o);
    for (uint32_t i = 0; i < n; i++) recolor_tree(lv_obj_get_child(o, i), from, to);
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
#define TOP_H        22      // 上方狀態列（不蓋人物）
#define BOX_X        6       // 對話框：名字標籤上緣（BOX_Y-9=241）在下巴（所有表情最低約 y235）下面留 6px
#define BOX_Y        250
#define BOX_W        228
#define BOX_H        66      // 一頁 3 行
#define BOX_PAD      8
#define LINE_PX      16      // 一行字高（字型 14 + 行距 2）
#define PAGE_LINES   ((BOX_H - 2 * BOX_PAD - 2) / LINE_PX)
#define PAGE_PX      (PAGE_LINES * LINE_PX)
#define MS_PER_CHAR  190     // 翻頁速度：大約每秒念 5 個字
#define NAME_TEXT    "晞亞811"

static lv_font_t s_font;          // 像素中文字型；缺字時用思源黑體，再缺用 Montserrat（符號）
static lv_font_t s_font_tc;       // 思源黑體（備援）
static lv_font_t s_font_cur;      // ₳ 一個字（思源黑體缺字時用，再缺用 Montserrat）
static lv_font_t s_font_en;       // 英數字型 + Montserrat 備援（Wi-Fi、電池等符號）
static bool s_font_ready;
static char s_device_id[24];

static lv_obj_t *s_scr;
static lv_obj_t *s_wifi;           // Wi-Fi 圖示（4 格訊號）的容器
static lv_obj_t *s_wifi_bar[4];    // 扇形的 4 段：圓點、內弧、中弧、外弧
static lv_obj_t *s_vol_bar[5];     // 音量五格
static lv_obj_t *s_low;            // 對話框收起來時，畫面下緣的兩個角
static ud_page_t s_page;           // 現在是整頁自己畫的畫面（選單、訊息、命盤）；NULL = 不是
#define COL_LINE 0x1D2A36           // 淡線（每個主題一樣）
static lv_obj_t *s_battery;        // 電量數字（粗體）
static lv_obj_t *s_bat_lbl[2];
static lv_obj_t *s_batt_icon, *s_batt_fill;
static lv_obj_t *s_bolt[2];        // 充電閃電：[0] 空的地方用青藍色，[1] 疊在電量填充上用底色（挖空）
static lv_obj_t *s_clock;          // 時間（粗體，網路對時）
static lv_obj_t *s_clk_lbl[2];
static char s_clock_txt[8] = "--:--";
static int s_wifi_bars = 3;        // 訊號格數 1～4
static lv_obj_t *s_face;
#define GLITCH_BARS 3
static lv_obj_t *s_glitch[GLITCH_BARS];
static lv_obj_t *s_eyes;
static lv_obj_t *s_mouth;
static lv_obj_t *s_mood_eyes;      // 回答時的表情：眼睛那塊、嘴巴那塊（疊在基本圖上）
static lv_obj_t *s_mood_mouth;
static int s_mood;                 // 0 = 平常，1～4 = avatar_mood_*[mood - 1]
#define MOOD_IDLE_TICKS 50         // 念完回答約 3 秒後（60ms × 50）表情回到平常
static bool s_mood_spoke;          // 這個表情已經開口念過
static int s_mood_idle;
#define HEARTS 10
#define HEART_Y 306                // 愛心在螢幕最底部（對話框下緣的留白裡）
static lv_obj_t *s_heart[HEARTS];
static int s_aff_score = -1;       // 好感度 0～100（-1 = 還不知道，不顯示愛心）
static int s_aff_floor;            // 保底：已經拿到的整顆心（10 的倍數，不會掉）
static lv_obj_t *s_status;
static lv_obj_t *s_answer;
static lv_obj_t *s_card;
static lv_obj_t *s_glyph;          // 打字效果：下一個字還在「解碼」時閃的亂碼
static lv_obj_t *s_cursor;         // 打字效果：方塊游標
static lv_obj_t *s_scan;           // 打字效果：掃過對話框的一條淡掃描線
static lv_obj_t *s_egg_fx;        // 彩蛋掃描線特效（疊在人物上面的淡青色橫線，不動到人物圖）
static lv_obj_t *s_egg_bar;       // 特效裡往下掃的那條亮線
static int s_egg_bar_y;
static lv_obj_t *s_dev;          // 開發者模式的記憶體小字
static char s_dev_txt[24];
static lv_obj_t *s_dlg;            // 對話框整組（狀態字、框、名字），閒置時整組藏起來
#define DLG_IDLE_TICKS (5000 / 60)   // 回答完閒置 5 秒（face_tick 每 60ms 一次）
static int s_idle_ticks;
static volatile bool s_poke;      // 有按鍵：叫回對話框（按鍵 task 寫，畫面 timer 讀）
// 字幕打字機：回答文字先收進 s_type_buf，再一個字一個字（大約跟念的速度一樣）打到對話框上，
// 打到新的一行就往上捲一行，不用等整頁念完
// 緩衝都是固定大小（不從堆積拿），回答時不會跟加密連線、MP3 解碼搶記憶體。
#define TYPE_CAP 1280   // 伺服器的回答最多 1024 byte，再留一點給字元替換
static char s_type_buf[TYPE_CAP];
static char s_type_show[TYPE_CAP];   // 目前打出來的部分，label 直接指著它
static char s_fix_buf[TYPE_CAP];     // 字元替換的輸出
static size_t s_type_len;
static size_t s_type_pos;          // 已經打出來的 byte 數
static uint32_t s_type_chars;      // 已經打出來的字數
static size_t s_type_q_end;        // 「你問：…」那一行的結尾（這一行快速打出來）
static int s_type_acc;             // 累積的毫秒數
static int s_type_tick;
static int32_t s_type_scroll;
static bool s_type_done = true;    // 全部打完了
typedef struct { int8_t frame; uint8_t ticks; } sway_step_t;
static const sway_step_t *s_sway;  // 正在做的待機動作（NULL = 沒在做）
static lv_obj_t *s_head;           // 待機動作的頭部圖（疊在人物上面）
static lv_obj_t *s_wink;           // 疊在頭部圖上的單眼眨眼小圖
static lv_obj_t *s_glasses;        // 眼鏡（疊在最上層，眨眼、表情都在它下面）
static int s_glasses_style = -1;   // 0 = 不戴，1 = 金框，2 = 黑框；-1 = 還沒抽
static int s_face_frame = -1;      // 現在人物顯示哪一格（sway_show 的 frame，-1 = 基本圖）
static lv_timer_t *s_glasses_timer;
static lv_timer_t *s_face_timer;
static volatile int s_level;      // 播放中的音量 0～100（播放 task 寫，畫面 timer 讀）
static int s_blink_left;          // 還要閉眼幾格
static int s_blink_wait = 20;     // 距離下次眨眼幾格
static int s_battery_soc = -1;
static bool s_charging;
static chat_ui_state_t s_state = CHAT_UI_OFFLINE;
static bool s_wifi_ok;
static int s_volume_pct = 70;

static void fonts_init(void)
{
    if (s_font_ready) return;
    s_font_cur = app_font_cur;                     // v34：₳（Acronym幣）只有這個字型有
    s_font_cur.fallback = &lv_font_montserrat_14;
    s_font_tc = app_font_tc16;
    s_font_tc.fallback = &s_font_cur;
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

// 角落的括號：框住畫面，不整圈壓在臉上。dy = 1 上面兩個角，-1 下面兩個角；y 是橫線的位置
static void corners(lv_obj_t *parent, int x, int y, int w, int n, int dy, uint32_t c)
{
    int r = x + w - 1;
    hline(parent, x + 4, y, n - 3, 1, c);
    hline(parent, r - n, y, n - 3, 1, c);
    hline(parent, x, dy > 0 ? y + 4 : y - n, 1, n - 3, c);
    hline(parent, r, dy > 0 ? y + 4 : y - n, 1, n - 3, c);
    for (int i = 1; i < 4; i++) {
        hline(parent, x + 4 - i, y + i * dy, 1, 1, c);
        hline(parent, r - 4 + i, y + i * dy, 1, 1, c);
    }
}

// ---- 整頁自己畫 ----
static uint32_t state_color(chat_ui_state_t st);
static void ud_fill(ud_t *u, lv_layer_t *l)
{
    *u = (ud_t){ .l = l, .f = &s_font, .en = &s_font_en, .bg = COL_BG, .card = COL_CARD, .ink = COL_INK, .dim = 0x6B8794,
                 .line = COL_LINE, .frame = s_th->frame ? s_th->frame : s_th->title, .rec = COL_REC, .sel_ink = s_th->sel_ink };
}

static void page_draw(lv_event_t *e)
{
    ud_t u;
    ud_fill(&u, lv_event_get_layer(e));
    if (s_page) s_page(&u);
}

// 名字標籤、狀態標籤的切角底（畫在字的下面）
static void name_chip_draw(lv_event_t *e)
{
    ud_t u;
    lv_area_t a;
    ud_fill(&u, lv_event_get_layer(e));
    lv_obj_get_coords(lv_event_get_target_obj(e), &a);
    ud_chip(&u, a.x1, a.y1, lv_area_get_width(&a), lv_area_get_height(&a), 5, s_th->accent ? s_th->accent : s_th->title);
}

static int s_eq[4];
static void status_chip_draw(lv_event_t *e)
{
    ud_t u;
    lv_area_t a;
    ud_fill(&u, lv_event_get_layer(e));
    lv_obj_get_coords(lv_event_get_target_obj(e), &a);
    int x = a.x1, y = a.y1, w = lv_area_get_width(&a), h = lv_area_get_height(&a);
    uint32_t c = state_color(s_state);
    ud_chip(&u, x, y, w, h, 5, COL_CARD);
    ud_chip_line(&u, x, y, w, h, 5, c);
    if (s_state == CHAT_UI_RECORDING || s_state == CHAT_UI_SPEAKING) {        // 聽、說：四條音量
        for (int i = 0; i < 4; i++) ud_rect(&u, x + 7 + i * 3, y + 8 - s_eq[i] / 2, 2, s_eq[i] < 1 ? 1 : s_eq[i], c);
    } else if (s_state == CHAT_UI_THINKING) {                                 // 想：三個點輪流亮
        for (int i = 0; i < 3; i++) ud_rect(&u, x + 7 + i * 4, y + 7, 3, 3, (s_type_tick / 4) % 3 == i ? c : COL_LINE);
    } else {
        ud_rect(&u, x + 10, y + 7, 4, 4, (s_type_tick / 10) % 2 == 0 ? c : COL_LINE);
    }
}

// 狀態標籤的小動畫：只重畫那一小塊
static void status_tick(void)
{
    if (!s_status || !s_dlg || lv_obj_has_flag(s_dlg, LV_OBJ_FLAG_HIDDEN)) return;
    int step = s_state == CHAT_UI_RECORDING || s_state == CHAT_UI_SPEAKING ? 2 : s_state == CHAT_UI_THINKING ? 4 : 10;
    if (s_type_tick % step) return;
    for (int i = 0; i < 4; i++) {
        int v = s_state == CHAT_UI_RECORDING ? 2 + (int)lv_rand(0, 7) : 1 + s_level * (6 + (int)lv_rand(0, 7)) / 90;
        s_eq[i] = v > 9 ? 9 : v;
    }
    lv_area_t a;
    lv_obj_get_coords(s_status, &a);
    a.x2 = a.x1 + 20;
    lv_obj_invalidate_area(s_status, &a);
}

// 先把舊畫面的指標清掉（新畫面載入後才刪舊畫面，不刪正在顯示的 screen）。
static lv_obj_t *detach_screen(void)
{
    s_page = NULL;
    if (s_adv) {   // 冒險畫面開著：容器會跟著舊畫面刪掉，通知 adv_ui 收拾
        void (*cb)(void) = s_adv_lost;
        s_adv = false;
        s_adv_lost = NULL;
        s_adv_cont = NULL;
        if (s_adv_prev) s_th = s_adv_prev;
        if (cb) cb();
    }
    if (s_face_timer) { lv_timer_delete(s_face_timer); s_face_timer = NULL; }
    lv_obj_t *old = s_scr;
    s_scr = NULL;
    for (int i = 0; i < GLITCH_BARS; i++) s_glitch[i] = NULL;
    s_wifi = s_low = s_battery = s_face = s_eyes = s_mouth = s_status = s_answer = s_card = NULL;
    s_glyph = s_cursor = s_scan = s_dlg = s_head = s_wink = s_glasses = NULL;
    s_mood_eyes = s_mood_mouth = NULL;
    for (int i = 0; i < HEARTS; i++) s_heart[i] = NULL;
    s_egg_fx = s_egg_bar = NULL;
    s_dev = NULL;
    s_sway = NULL;
    s_batt_icon = s_batt_fill = NULL;
    s_bolt[0] = s_bolt[1] = NULL;
    s_clock = NULL;
    s_clk_lbl[0] = s_clk_lbl[1] = NULL;
    for (int i = 0; i < 4; i++) s_wifi_bar[i] = NULL;
    for (int i = 0; i < 5; i++) s_vol_bar[i] = NULL;
    s_bat_lbl[0] = s_bat_lbl[1] = NULL;
    return old;
}

static lv_obj_t *new_screen(void);
static void load_screen(lv_obj_t *old);
static void show_page(ud_page_t page)
{
    if (s_page == page && s_scr) { lv_obj_invalidate(s_scr); return; }   // 同一頁：重畫就好，不重建畫面
    lv_obj_t *old = detach_screen();
    s_scr = new_screen();
    s_page = page;
    lv_obj_t *o = lv_obj_create(s_scr);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, SCR_W, LV_PCT(100));
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(o, page_draw, LV_EVENT_DRAW_MAIN, NULL);
    load_screen(old);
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

static void apply_state(void)
{
    if (!s_status) return;
    uint32_t c = s_state == CHAT_UI_IDLE ? COL_INK : state_color(s_state);
    lv_obj_set_style_text_color(s_status, lv_color_hex(c), 0);
    lv_obj_invalidate(s_status);
}

// ---- 回答時的表情、好感度愛心 ----
static void apply_mood(void)
{
    if (!s_mood_eyes || !s_mood_mouth) return;
    if (s_mood > 0 && s_mood <= avatar_mood_count) {
        int i = s_mood - 1;
        lv_image_set_src(s_mood_eyes, avatar_mood_eyes[i]);
        lv_obj_set_pos(s_mood_eyes, avatar_mood_eyes_xy[i][0], avatar_mood_eyes_xy[i][1]);
        lv_image_set_src(s_mood_mouth, avatar_mood_mouth[i]);
        lv_obj_set_pos(s_mood_mouth, avatar_mood_mouth_xy[i][0], avatar_mood_mouth_xy[i][1]);
        lv_obj_remove_flag(s_mood_eyes, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_mood_mouth, LV_OBJ_FLAG_HIDDEN);
        if (s_eyes) lv_obj_add_flag(s_eyes, LV_OBJ_FLAG_HIDDEN);   // 表情自己有眼睛：不眨眼
    } else {
        lv_obj_add_flag(s_mood_eyes, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_mood_mouth, LV_OBJ_FLAG_HIDDEN);
        if (s_eyes) lv_obj_remove_flag(s_eyes, LV_OBJ_FLAG_HIDDEN);
        if (s_mouth) lv_obj_remove_flag(s_mouth, LV_OBJ_FLAG_HIDDEN);
    }
}

// 每顆心 10 分：保底以下 = 粉色（永久）；保底以上 = 青框空心，分數有到的部分從下往上填淡粉
static void refresh_hearts(void)
{
    if (s_adv) return;   // 冒險畫面：愛心藏著，關掉時再畫
    for (int i = 0; i < HEARTS; i++) {
        if (!s_heart[i]) continue;
        if (s_aff_score < 0) { lv_obj_add_flag(s_heart[i], LV_OBJ_FLAG_HIDDEN); continue; }
        int lo = i * 10, hi = lo + 10;
        const void *src;
        if (hi <= s_aff_floor) {
            src = &avatar_heart_lock;
        } else {
            int part = s_aff_score - lo;
            if (part < 0) part = 0;
            if (part > 10) part = 10;
            src = (s_th == &THEMES[1] ? avatar_heart_part_y : s_th == &THEMES[TH_STORY] ? avatar_heart_part_p : avatar_heart_part)[(part * avatar_heart_h + 5) / 10];
        }
        lv_image_set_src(s_heart[i], src);
        lv_obj_remove_flag(s_heart[i], LV_OBJ_FLAG_HIDDEN);
    }
}

void chat_ui_set_story(bool on)
{
    const theme_t *to = &THEMES[on ? TH_STORY : 0];
    if (!bsp_lvgl_lock(500)) return;
    if (s_adv) {   // 冒險中：關掉冒險時再換
        if (s_adv_prev && s_adv_prev->cyber) s_adv_prev = to;
        bsp_lvgl_unlock();
        return;
    }
    if (s_th == to || !s_th->cyber) { bsp_lvgl_unlock(); return; }
    const theme_t *from = s_th;
    s_th = to;
    if (s_scr) recolor_tree(s_scr, from, to);
    refresh_hearts();
    bsp_lvgl_unlock();
}

void chat_ui_set_mood(int mood)
{
    if (!bsp_lvgl_lock(500)) return;
    s_mood = mood > 0 && mood <= avatar_mood_count ? mood : 0;
    s_mood_spoke = false;
    s_mood_idle = 0;
    apply_mood();
    bsp_lvgl_unlock();
}

void chat_ui_set_affection(int score, int floor)
{
    if (!bsp_lvgl_lock(500)) return;
    s_aff_score = score < 0 ? -1 : score > 100 ? 100 : score;
    s_aff_floor = floor < 0 ? 0 : floor > 100 ? 100 : floor;
    refresh_hearts();
    bsp_lvgl_unlock();
}

// ---- 待機動作 ----
// 對話框藏起來（待機）時，每隔 4～8 秒隨機做一個動作：
//   歪頭：瞇眼笑 → 往左歪 → 回正 → 往右歪 → 回正（整張圖）
//   左右看：轉頭看一邊 → 正面 → 看另一邊 → 正面（只換頭部那塊）
//   泡泡糖：噘嘴 → 小泡泡 → 大泡泡 → 破掉 → 正面（只換頭部那塊）
// 每一步是（第幾張圖, 停幾格），一格 60ms。-1 = 原本的臉，0～4 = 整張待機圖，10 以上 = 頭部圖，
// 19 = 泡泡最大那張再眨單邊眼。
// 開始錄音／說話、按確認鍵叫出對話框會立刻中斷。
static const sway_step_t SWAY_TILT[] = {
    {0, 3}, {2, 2}, {1, 6}, {2, 2}, {0, 2}, {3, 2}, {4, 6}, {3, 2}, {0, 4}, {-1, 0},
};
static const sway_step_t SWAY_LOOK[] = {
    {10, 25}, {-1, 4}, {11, 25}, {-1, 0},
};
static const sway_step_t SWAY_BUBBLE[] = {
    {12, 12}, {13, 12}, {14, 7}, {19, 9}, {14, 6}, {15, 18}, {-1, 0},
};
static sway_step_t s_egg_steps[] = { {-1, 50}, {-1, 0} };   // 隱藏表情替身：停約 3 秒（第一格按下去時填入）
static int s_egg_i = -1;          // 使用者彩蛋圖播到第幾步（-1 = 沒在播）
static int s_egg_left;            // 這一步還要停幾格
static volatile bool s_any_key;   // 有按任何鍵：停掉一直循環的彩蛋
static volatile bool s_egg;       // 按了上下上下（按鍵 task 寫，畫面 timer 讀）
static int s_sway_step;
static int s_sway_left;           // 這一步還要停幾格
static int s_sway_wait = 40;      // 距離下次動作幾格

// 眼鏡跟著現在這一格：正面、晃頭用對應的那塊；轉頭、彩蛋沒有眼鏡圖就先收起來
static void glasses_place(void)
{
    if (!s_glasses) return;
    int st = s_glasses_style, f = s_face_frame, k = -1;
    if (st > 0 && st <= avatar_glasses_count) {
        if (f < 0 || (f >= 12 && f < 20)) k = 0;   // 基本圖、噘嘴、吹泡泡、眨單眼：臉在原位
        else if (f < 5) k = f;                     // 瞇眼笑、晃頭
    }
    if (k < 0) { lv_obj_add_flag(s_glasses, LV_OBJ_FLAG_HIDDEN); return; }
    lv_image_set_src(s_glasses, avatar_glasses[st - 1][k]);
    lv_obj_set_pos(s_glasses, avatar_glasses_xy[st - 1][k][0], avatar_glasses_xy[st - 1][k][1]);
    lv_obj_remove_flag(s_glasses, LV_OBJ_FLAG_HIDDEN);
}

// 每過 10～30 分鐘隨機換一次：不戴 / 金框 / 黑框（換成另外兩種之一）
static void glasses_tick(lv_timer_t *t)
{
    int n = avatar_glasses_count + 1;
    if (s_glasses_style < 0) s_glasses_style = (int)(esp_random() % n);
    else s_glasses_style = (s_glasses_style + 1 + (int)(esp_random() % (n - 1))) % n;
    lv_timer_set_period(t, (10 + esp_random() % 21) * 60 * 1000);
    glasses_place();
}

static void sway_show(int frame)
{
    s_face_frame = frame;
    bool egg = frame >= 20 && frame - 20 < avatar_egg_count;   // 20 以上：使用者的彩蛋圖（整張）
    bool full = (frame >= 0 && frame < 10) || egg;
    bool wink = frame == 19 && s_wink;
    if (frame == 19) frame = 10 + avatar_wink_head;   // 沒有眨眼小圖時就停在原本那張
    bool head = frame >= 10 && frame < 20 && s_head;
    lv_image_set_src(s_face, egg ? avatar_egg[frame - 20] : full ? avatar_idle[frame] : &avatar_base);
    if (s_wink) {
        if (wink) lv_obj_remove_flag(s_wink, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_wink, LV_OBJ_FLAG_HIDDEN);
    }
    if (head) {
        int i = frame - 10;
        lv_image_set_src(s_head, avatar_head[i]);
        lv_obj_set_pos(s_head, avatar_head_xy[i][0], avatar_head_xy[i][1]);
        lv_obj_remove_flag(s_head, LV_OBJ_FLAG_HIDDEN);
    } else if (s_head) {
        lv_obj_add_flag(s_head, LV_OBJ_FLAG_HIDDEN);
    }
    glasses_place();
    if (full || head) {
        lv_obj_add_flag(s_eyes, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_mouth, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_remove_flag(s_eyes, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_mouth, LV_OBJ_FLAG_HIDDEN);
    }
}

static bool dlg_hidden(void);
static void type_tick(void);

// 回傳 true 表示這格由待機動作接手（不做眨眼、對嘴）
// 彩蛋掃描線特效：開關，和每格把亮線往下移 4px（只重畫那兩條細線）
static void egg_fx(bool on)
{
    if (!s_egg_fx) return;
    if (!on) {
        if (!lv_obj_has_flag(s_egg_fx, LV_OBJ_FLAG_HIDDEN)) lv_obj_add_flag(s_egg_fx, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    if (lv_obj_has_flag(s_egg_fx, LV_OBJ_FLAG_HIDDEN)) lv_obj_remove_flag(s_egg_fx, LV_OBJ_FLAG_HIDDEN);
    s_egg_bar_y = (s_egg_bar_y + 4) % avatar_h;
    lv_obj_set_y(s_egg_bar, s_egg_bar_y);
}

static bool sway_tick(void)
{
    bool calm = s_state == CHAT_UI_IDLE || s_state == CHAT_UI_OFFLINE;
    if (s_any_key) {   // 按了任何鍵：彩蛋停下來回到正面
        s_any_key = false;
        if (s_egg_i >= 0) { s_egg_i = -1; egg_fx(false); sway_show(-1); }
    }
    if (s_egg) {   // 隱藏表情：只在待機時做；對話框開著就先收起來
        s_egg = false;
        if (calm && (avatar_egg_seq_len > 0 || avatar_egg_head >= 0)) {
            s_idle_ticks = DLG_IDLE_TICKS;
            if (s_dlg) lv_obj_add_flag(s_dlg, LV_OBJ_FLAG_HIDDEN);
            s_sway = NULL;
            if (avatar_egg_seq_len > 0) {   // 使用者自己的彩蛋圖：照 order.txt 的順序播
                s_egg_i = 0;
                s_egg_left = 0;
            } else {                          // 還沒放圖：先用替身（泡泡破那張）
                s_egg_i = -1;
                s_egg_steps[0].frame = (int8_t)(10 + avatar_egg_head);
                s_sway = s_egg_steps;
                s_sway_step = 0;
                sway_show(s_egg_steps[0].frame);
                s_sway_left = s_egg_steps[0].ticks;
                return true;
            }
        }
    }
    egg_fx(s_egg_i >= 0 && avatar_egg_fx && calm && dlg_hidden());
    if (s_egg_i >= 0) {
        if (!calm || !dlg_hidden()) {   // 開始錄音、叫出對話框：停掉
            s_egg_i = -1;
            sway_show(-1);
        } else {
            if (s_egg_left <= 0) {
                if (s_egg_i >= avatar_egg_seq_len) {
                    if (avatar_egg_loop_from < 0) {   // 播完一次：回到待機
                        s_egg_i = -1;
                        egg_fx(false);
                        sway_show(-1);
                        s_sway_wait = 35 + (int)lv_rand(0, 30);
                        return false;
                    }
                    s_egg_i = avatar_egg_loop_from;   // 循環那段：一直重複到按鍵
                }
                sway_show(20 + avatar_egg_seq[s_egg_i]);
                s_egg_i++;
                s_egg_left = (avatar_egg_ms + 30) / 60;
                if (s_egg_left < 1) s_egg_left = 1;
            }
            s_egg_left--;
            return true;
        }
    }
    bool ok = calm && dlg_hidden();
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
        if (avatar_head_count >= 6) {
            if (s_glasses_style <= 0) pick[n++] = SWAY_LOOK;   // 轉頭沒有眼鏡圖：戴眼鏡時不轉頭
            pick[n++] = SWAY_BUBBLE;
        }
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
        // 雜訊會讓整張人物重畫：只在待機（對話框收起來）時做，對話中不搶 CPU
        if (!((s_state == CHAT_UI_IDLE || s_state == CHAT_UI_OFFLINE) && dlg_hidden())) return;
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
        lv_obj_set_pos(s_glitch[i], (int)lv_rand(0, SCR_W - 40) - 10, TOP_H + (int)lv_rand(0, BOX_Y - TOP_H - 30));
        lv_obj_set_style_bg_color(s_glitch[i], lv_color_hex(lv_rand(0, 1) ? COL_SPEAK : COL_REC), 0);
        lv_obj_remove_flag(s_glitch[i], LV_OBJ_FLAG_HIDDEN);
    }
}

// 待機一段時間沒對話：把對話框藏起來，只剩滿版人物；有按鍵、新狀態或新回答就叫回來
static void dlg_tick(void)
{
    if (!s_dlg) return;
    if (s_poke) { s_poke = false; s_idle_ticks = 0; }
    bool idle = (s_state == CHAT_UI_IDLE || s_state == CHAT_UI_OFFLINE) && s_type_done;
    if (!idle) s_idle_ticks = 0;
    else if (s_idle_ticks < DLG_IDLE_TICKS) s_idle_ticks++;
    bool hide = s_idle_ticks >= DLG_IDLE_TICKS;
    if (hide != lv_obj_has_flag(s_dlg, LV_OBJ_FLAG_HIDDEN)) {
        if (hide) {
            lv_obj_add_flag(s_dlg, LV_OBJ_FLAG_HIDDEN);
            if (s_low) lv_obj_remove_flag(s_low, LV_OBJ_FLAG_HIDDEN);
            if (s_mood) { s_mood = 0; apply_mood(); }   // 對話框收起來：表情回到平常（待機動作接手）
        } else {
            lv_obj_remove_flag(s_dlg, LV_OBJ_FLAG_HIDDEN);
            if (s_low) lv_obj_add_flag(s_low, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static bool dlg_hidden(void)
{
    return !s_dlg || lv_obj_has_flag(s_dlg, LV_OBJ_FLAG_HIDDEN);
}

void chat_ui_easter_egg(void)
{
    s_egg = true;
}

void chat_ui_any_key(void)
{
    s_any_key = true;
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
    type_tick();
    dlg_tick();
    status_tick();
    if (sway_tick()) return;

    // 眨眼：隨機 1.2～3 秒一次（v0.0.40 起，原本 2.4～4.8 秒），閉 2 格（約 120ms）；思考中眨得比較慢
    if (s_blink_left > 0) {
        if (--s_blink_left == 0) lv_image_set_src(s_eyes, &avatar_eyes_open);
    } else if (--s_blink_wait <= 0) {
        s_blink_left = s_state == CHAT_UI_THINKING ? 5 : 2;
        s_blink_wait = 20 + (int)(lv_rand(0, 30));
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
    if (s_mood) {   // 有表情時：嘴巴閉著就讓表情的嘴露出來，說話張嘴時才蓋上一般的嘴
        bool hide = m == &avatar_mouth_closed;
        if (hide != lv_obj_has_flag(s_mouth, LV_OBJ_FLAG_HIDDEN)) {
            if (hide) lv_obj_add_flag(s_mouth, LV_OBJ_FLAG_HIDDEN);
            else lv_obj_remove_flag(s_mouth, LV_OBJ_FLAG_HIDDEN);
        }
        // 張嘴時把表情的嘴藏起來，免得微笑的嘴角線留在一般的嘴後面（殘影）
        if (s_mood_mouth && hide == lv_obj_has_flag(s_mood_mouth, LV_OBJ_FLAG_HIDDEN)) {
            if (hide) lv_obj_remove_flag(s_mood_mouth, LV_OBJ_FLAG_HIDDEN);
            else lv_obj_add_flag(s_mood_mouth, LV_OBJ_FLAG_HIDDEN);
        }
        // 念完幾秒後表情回到平常
        if (s_state == CHAT_UI_SPEAKING) { s_mood_spoke = true; s_mood_idle = 0; }
        else if (s_mood_spoke && s_type_done && ++s_mood_idle >= MOOD_IDLE_TICKS) {
            s_mood = 0;
            s_mood_spoke = false;
            s_mood_idle = 0;
            apply_mood();
            return;
        }
        if (!lv_obj_has_flag(s_eyes, LV_OBJ_FLAG_HIDDEN)) lv_obj_add_flag(s_eyes, LV_OBJ_FLAG_HIDDEN);
    }
}

// ---- 字幕打字機（駭客風）----
// 已經確定的字放在 s_answer；正在「解碼」的下一個字用 s_glyph 閃亂碼，後面跟一個方塊游標。
// 每 60ms 只改一個小亂碼字和游標的位置；s_answer 只有真的多一個字時才重排，對話框外的畫面不會重畫。
#define TYPE_FAST_MS   30          // 問題那一行、錯誤訊息、念完後剩下的字：很快打完
static const char TYPE_NOISE[] = "#$%&*+/<=>?@0123456789ABCDEFXZ";

static void type_commit(void)
{
    // 每 60ms 都 lv_label_set_text 的話，LVGL 會一直重新配置文字記憶體，
    // 剛好跟加密連線、MP3 解碼搶堆積，久了切得太碎就配不到大塊記憶體。
    memcpy(s_type_show, s_type_buf, s_type_pos);
    s_type_show[s_type_pos] = '\0';
    lv_label_set_text_static(s_answer, s_type_show);
}

// 現在一個字要多少毫秒；0 = 先停著等（還在思考、聲音還沒出來）
static int type_pace(void)
{
    if (s_type_pos < s_type_q_end) return TYPE_FAST_MS;
    if (s_state == CHAT_UI_SPEAKING) return MS_PER_CHAR;
    if (s_state == CHAT_UI_THINKING) return 0;
    return TYPE_FAST_MS;
}

static void type_place(lv_obj_t *o, int32_t x, int32_t y, bool show)
{
    if (show) {
        lv_obj_set_pos(o, x, y);
        if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    } else if (!lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
}

static void type_tick(void)
{
    if (!s_answer || !s_card) return;
    s_type_tick++;
    bool typing = s_type_pos < s_type_len;
    int pace = typing ? type_pace() : 0;
    if (pace > 0) {
        s_type_acc += 60;
        bool moved = false;
        while (s_type_acc >= pace && s_type_pos < s_type_len) {
            s_type_acc -= pace;
            s_type_pos++;
            while (s_type_pos < s_type_len && ((uint8_t)s_type_buf[s_type_pos] & 0xC0) == 0x80) s_type_pos++;
            s_type_chars++;
            moved = true;
        }
        if (moved) type_commit();
        typing = s_type_pos < s_type_len;
        if (!typing) { s_type_done = true; s_idle_ticks = 0; }
    }

    // 游標位置：已經打出來的字後面（字數變了才重算）
    static lv_point_t pos;
    static uint32_t pos_chars = UINT32_MAX;
    if (pos_chars != s_type_chars || s_type_scroll < 0) {
        lv_label_get_letter_pos(s_answer, s_type_chars, &pos);
        pos_chars = s_type_chars;
    }
    lv_point_t p = pos;
    int32_t w = lv_obj_get_width(s_answer);
    bool decoding = typing && pace > 0 && s_type_buf[s_type_pos] != '\n';
    if (decoding && p.x + 16 > w) { p.x = 0; p.y += LINE_PX; }   // 下一個字會換行：亂碼直接放下一行開頭
    if (decoding) {
        static char g[2];
        g[0] = TYPE_NOISE[lv_rand(0, sizeof(TYPE_NOISE) - 2)];
        lv_label_set_text_static(s_glyph, g);
    }
    type_place(s_glyph, p.x, p.y, decoding);
    bool blink_on = typing || (s_type_tick / 8) % 2 == 0;   // 打字中常亮，打完一閃一閃
    type_place(s_cursor, p.x + (decoding ? 8 : 1), p.y + 1, blink_on && s_state != CHAT_UI_RECORDING);

    // 打到新的一行：整段往上捲一行（只捲對話框裡面）
    int32_t line = p.y / LINE_PX;
    int32_t want = line >= PAGE_LINES ? (line - (PAGE_LINES - 1)) * LINE_PX : 0;
    if (want != s_type_scroll) {
        s_type_scroll = want;
        lv_obj_update_layout(s_card);
        lv_obj_scroll_to_y(s_card, want, LV_ANIM_OFF);
    }

    // 掃描線：打字時從上往下慢慢掃過對話框
    if (s_scan) {
        int32_t sy = BOX_Y + 2 + (s_type_tick * 2) % (BOX_H - 4);
        type_place(s_scan, BOX_X + 1, sy, typing);
    }
}

// 換一段字幕。新文字接在原本後面（一句一句收到）就從目前打到的地方繼續；不然從頭打。
// now = true：直接全部顯示（開機說明文字）
// ---- 自己先斷行（避免「。」「，」一個人掉到下一行開頭）----
#define WRAP_PX 206        // 比 label 寬度（210）少一點，LVGL 就不會再自己折一次
#define WRAP_LINE_MAX 96   // 一行最多記幾個字（最窄的英文字也塞不到這麼多）

static uint32_t utf8_next(const char **p)
{
    const uint8_t *s = (const uint8_t *)*p;
    uint32_t c = s[0];
    int n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
    if (n == 2) c &= 0x1F; else if (n == 3) c &= 0x0F; else if (n == 4) c &= 0x07;
    for (int i = 1; i < n; i++) {
        if ((s[i] & 0xC0) != 0x80) { n = i; break; }
        c = (c << 6) | (s[i] & 0x3F);
    }
    *p += n;
    return c;
}

// 不能放在行首的字（標點、收尾括號）
static bool wrap_no_start(uint32_t c)
{
    static const uint32_t L[] = {
        0xFF0C, 0x3002, 0x3001, 0xFF01, 0xFF1F, 0xFF1B, 0xFF1A, 0x300D, 0x300F, 0xFF09, 0x3011, 0x300B, 0x3009,
        0x2026, 0x2014, 0xFF5E, 0xFF0E, 0x3015, 0x2019, 0x201D, 0x00B7, 0xFF05, 0x30FC,
        ',', '.', '!', '?', ';', ':', ')', ']', '}', '%',
    };
    for (size_t i = 0; i < sizeof(L) / sizeof(L[0]); i++) if (L[i] == c) return true;
    return false;
}

// 不能放在行尾的字（開頭括號、引號）
static bool wrap_no_end(uint32_t c)
{
    static const uint32_t L[] = { 0x300C, 0x300E, 0xFF08, 0x3010, 0x300A, 0x3008, 0x3014, 0x2018, 0x201C, '(', '[', '{' };
    for (size_t i = 0; i < sizeof(L) / sizeof(L[0]); i++) if (L[i] == c) return true;
    return false;
}

static bool wrap_word(uint32_t c)
{
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '\'' || c == '-';
}

// text 斷好行寫進 out（cap 含結尾 0）。q_nl：原文第一個換行在 out 裡的位置（沒有就 -1）
static size_t wrap_text(const char *text, size_t n, char *out, size_t cap, int *q_nl)
{
    static uint16_t off[WRAP_LINE_MAX];   // 這一行每個字在 out 裡的起點
    static uint8_t wid[WRAP_LINE_MAX];
    static uint32_t cps[WRAP_LINE_MAX];
    int cnt = 0, w = 0;
    size_t o = 0;
    *q_nl = -1;
    const char *p = text, *end = text + n;
    while (p < end && *p) {
        const char *c0 = p;
        uint32_t c = utf8_next(&p);
        size_t len = (size_t)(p - c0);
        if (c == '\n') {
            if (o + 1 >= cap) break;
            if (*q_nl < 0) *q_nl = (int)o;
            out[o++] = '\n';
            cnt = 0; w = 0;
            continue;
        }
        int cw = lv_font_get_glyph_width(&s_font, c, 0);
        if (cw < 0) cw = 0;
        if (cnt > 0 && w + cw > WRAP_PX && o + 1 < cap) {
            int b = cnt;   // 在第 b 個字前面斷（cnt = 新字自己去下一行）
            for (int k = 0; k < 3 && b > 1 && wrap_no_start(b == cnt ? c : cps[b]); k++) b--;
            for (int k = 0; k < 2 && b > 1 && wrap_no_end(cps[b - 1]); k++) b--;
            if (wrap_word(b == cnt ? c : cps[b])) {   // 英文單字、數字不要從中間切開
                int a = b;
                while (a > 0 && wrap_word(cps[a - 1]) && b - a < 20) a--;
                if (a > 0 && (a == 0 || !wrap_word(cps[a - 1]))) b = a;
            }
            size_t at = b < cnt ? off[b] : o;
            memmove(out + at + 1, out + at, o - at);
            out[at] = '\n';
            o++;
            int nc = 0;
            w = 0;
            for (int i = b; i < cnt; i++) {
                off[nc] = (uint16_t)(off[i] + 1);
                wid[nc] = wid[i];
                cps[nc] = cps[i];
                w += wid[nc];
                nc++;
            }
            cnt = nc;
        }
        if (o + len >= cap) break;
        if (cnt < WRAP_LINE_MAX) {
            off[cnt] = (uint16_t)o;
            wid[cnt] = (uint8_t)(cw > 255 ? 255 : cw);
            cps[cnt] = c;
            cnt++;
        } else {   // 不會發生：保險起見當成新的一行
            cnt = 0; w = 0;
        }
        memcpy(out + o, c0, len);
        o += len;
        w += cw;
    }
    out[o] = '\0';
    return o;
}

static void type_set(const char *text, bool now)
{
    if (!s_answer) return;
    size_t n = strlen(text);
    if (n > TYPE_CAP - 1) {   // 太長：切掉多的，不要切在字的中間
        n = TYPE_CAP - 1;
        while (n > 0 && ((uint8_t)text[n] & 0xC0) == 0x80) n--;
    }
    // 先斷行到 s_type_show 當暫存（下面 type_commit 會再把它寫回目前打出來的部分）
    int q_nl;
    n = wrap_text(text, n, s_type_show, TYPE_CAP, &q_nl);
    // 接著打：新的字串開頭跟舊的一樣（最後幾個字可能因為標點被移到下一行，退回那裡重打）
    size_t same = 0;
    size_t lim = s_type_pos < n ? s_type_pos : n;
    while (same < lim && s_type_show[same] == s_type_buf[same]) same++;
    while (same > 0 && ((uint8_t)s_type_show[same] & 0xC0) == 0x80) same--;
    bool cont = s_type_len > 0 && same > 0 && same + 16 >= s_type_pos;
    memcpy(s_type_buf, s_type_show, n);
    s_type_buf[n] = '\0';
    s_type_len = n;
    if (!cont) {
        s_type_pos = 0;
        s_type_chars = 0;
        s_type_acc = 0;
    } else if (same < s_type_pos) {
        s_type_pos = same;
        s_type_chars = 0;
        for (size_t i = 0; i < same; i++)
            if (((unsigned char)s_type_buf[i] & 0xC0) != 0x80) s_type_chars++;
    }
    s_type_q_end = 0;
    if (strncmp(s_type_buf, "你問：", strlen("你問：")) == 0) {
        s_type_q_end = q_nl >= 0 ? (size_t)q_nl + 1 : n;
    }
    if (now) {
        s_type_scroll = -1;
        s_type_pos = n;
        s_type_chars = 0;
        for (const char *q = s_type_buf; *q; q++)
            if (((unsigned char)*q & 0xC0) != 0x80) s_type_chars++;
    }
    s_type_done = s_type_pos >= s_type_len;
    type_commit();
    if (!cont) {
        s_type_scroll = -1;   // 下一格重新算捲動位置
    }
}

// 狀態字：空字串就藏起來
static void status_set(const char *text)
{
    if (!s_status) return;
    lv_label_set_text(s_status, text);
    if (text[0]) lv_obj_remove_flag(s_status, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s_status, LV_OBJ_FLAG_HIDDEN);
}

// 一組像素：rows 是點陣圖，key 那個字元的地方畫成小方塊，全部放進一個容器（方便一起換色、藏起來）
static lv_obj_t *pix_group(lv_obj_t *parent, int x, int y, const char *const *rows, int n, char key, uint32_t color)
{
    lv_obj_t *g = lv_obj_create(parent);
    lv_obj_remove_style_all(g);
    lv_obj_set_size(g, (int)strlen(rows[0]), n);
    lv_obj_set_pos(g, x, y);
    lv_obj_remove_flag(g, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    for (int r = 0; r < n; r++) {
        for (int c = 0; rows[r][c];) {
            if (rows[r][c] != key) { c++; continue; }
            int c0 = c;
            while (rows[r][c] == key) c++;
            hline(g, c0, r, c - c0, 1, color);
        }
    }
    return g;
}

static void group_color(lv_obj_t *g, uint32_t color)
{
    uint32_t n = lv_obj_get_child_count(g);
    for (uint32_t i = 0; i < n; i++) lv_obj_set_style_bg_color(lv_obj_get_child(g, i), lv_color_hex(color), 0);
}

// 粗體數字：同一段字疊兩次，第二次往右 1px
static lv_obj_t *bold_num(lv_obj_t *lbl[2])
{
    lv_obj_t *box = lv_obj_create(s_scr);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    for (int i = 0; i < 2; i++) {
        lbl[i] = label(box, &s_font_en, COL_SPEAK);
        lv_obj_set_pos(lbl[i], i, 0);
    }
    return box;
}

static void bold_set(lv_obj_t *lbl[2], const char *text, uint32_t color)
{
    for (int i = 0; i < 2; i++) {
        lv_label_set_text(lbl[i], text);
        lv_obj_set_style_text_color(lbl[i], lv_color_hex(color), 0);
    }
}

static void refresh_topbar(void)
{
    if (!s_wifi) return;
    uint32_t c = COL_SPEAK;   // 圖示、數字統一青藍色
    // Wi-Fi 扇形：亮幾段看訊號強弱；斷線時全暗、圓點紅色
    for (int i = 0; i < 4; i++) {
        uint32_t k = !s_wifi_ok ? (i == 0 ? COL_REC : COL_DIM) : (i < s_wifi_bars ? c : COL_DIM);
        group_color(s_wifi_bar[i], k);
    }
    // 音量：五格
    char buf[12];
    for (int i = 0; i < 5; i++) lv_obj_set_style_bg_color(s_vol_bar[i], lv_color_hex(s_volume_pct > i * 20 ? c : COL_LINE), 0);
    // 電量：電池外框裡的填充跟著電量變；低電量時數字和填充變紅
    bool low = s_battery_soc >= 0 && s_battery_soc < 15 && !s_charging;
    uint32_t bc = low ? COL_REC : c;
    if (s_battery_soc < 0) snprintf(buf, sizeof(buf), "--");
    else snprintf(buf, sizeof(buf), "%d", s_battery_soc);
    bold_set(s_bat_lbl, buf, low ? COL_REC : COL_INK);
    int soc = s_battery_soc < 0 ? 0 : s_battery_soc > 100 ? 100 : s_battery_soc;
    int fw = (13 * soc + 50) / 100;
    if (s_battery_soc > 0 && fw < 1) fw = 1;
    lv_obj_set_width(s_batt_fill, fw);
    lv_obj_set_style_bg_color(s_batt_fill, lv_color_hex(bc), 0);
    // 充電中：電池裡面畫閃電（不加寬度）。沒被填滿的地方是青藍色，蓋在填充上的地方挖成底色
    for (int i = 0; i < 2; i++) {
        if (!s_bolt[i]) continue;
        if (s_charging) lv_obj_remove_flag(s_bolt[i], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_bolt[i], LV_OBJ_FLAG_HIDDEN);
        group_color(s_bolt[i], i == 0 ? c : COL_BG);
    }
    lv_obj_align(s_battery, LV_ALIGN_TOP_RIGHT, -33, 4);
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
    lv_obj_set_pos(face, s_face_x, TOP_H);
    s_eyes = lv_image_create(face);
    lv_image_set_src(s_eyes, &avatar_eyes_open);
    lv_obj_set_pos(s_eyes, avatar_eyes_xy[0], avatar_eyes_xy[1]);
    s_mood_eyes = lv_image_create(face);
    s_mood_mouth = lv_image_create(face);
    lv_obj_add_flag(s_mood_eyes, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_mood_mouth, LV_OBJ_FLAG_HIDDEN);
    s_mouth = lv_image_create(face);
    lv_image_set_src(s_mouth, &avatar_mouth_closed);
    lv_obj_set_pos(s_mouth, avatar_mouth_xy[0], avatar_mouth_xy[1]);
    s_head = NULL;
    if (avatar_head_count > 0) {   // 待機動作的頭部圖，平常藏著
        s_head = lv_image_create(face);
        lv_image_set_src(s_head, avatar_head[0]);
        lv_obj_add_flag(s_head, LV_OBJ_FLAG_HIDDEN);
        if (avatar_wink_head >= 0 && avatar_wink_head < avatar_head_count) {
            s_wink = lv_image_create(s_head);   // 跟著頭部圖移動
            lv_image_set_src(s_wink, &avatar_wink);
            lv_obj_set_pos(s_wink, avatar_wink_xy[0], avatar_wink_xy[1]);
            lv_obj_add_flag(s_wink, LV_OBJ_FLAG_HIDDEN);
        }
    }
    s_glasses = lv_image_create(face);   // 最後建立 = 疊在最上面
    lv_obj_add_flag(s_glasses, LV_OBJ_FLAG_HIDDEN);
    s_face_frame = -1;
    if (!s_glasses_timer && avatar_glasses_count > 0) {
        s_glasses_timer = lv_timer_create(glasses_tick, 1000, NULL);
        glasses_tick(s_glasses_timer);   // 開機先抽一次
    }
    glasses_place();
    if (avatar_egg_count > 0 && avatar_egg_fx) {   // 彩蛋掃描線：每 12px 一條很淡的青線＋一條往下掃的亮線，平常藏著
        s_egg_fx = lv_obj_create(s_scr);
        lv_obj_remove_style_all(s_egg_fx);
        lv_obj_set_size(s_egg_fx, avatar_w, avatar_h);
        lv_obj_set_pos(s_egg_fx, 0, TOP_H);
        lv_obj_remove_flag(s_egg_fx, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        for (int y = 6; y < avatar_h; y += 12) {
            lv_obj_t *l = lv_obj_create(s_egg_fx);
            lv_obj_remove_style_all(l);
            lv_obj_set_size(l, avatar_w, 1);
            lv_obj_set_pos(l, 0, y);
            lv_obj_set_style_bg_color(l, lv_color_hex(COL_SPEAK), 0);
            lv_obj_set_style_bg_opa(l, LV_OPA_10, 0);
        }
        s_egg_bar = lv_obj_create(s_egg_fx);
        lv_obj_remove_style_all(s_egg_bar);
        lv_obj_set_size(s_egg_bar, avatar_w, 2);
        lv_obj_set_style_bg_color(s_egg_bar, lv_color_hex(COL_SPEAK), 0);
        lv_obj_set_style_bg_opa(s_egg_bar, LV_OPA_40, 0);
        lv_obj_add_flag(s_egg_fx, LV_OBJ_FLAG_HIDDEN);
    }
    for (int i = 0; i < GLITCH_BARS; i++) {
        s_glitch[i] = lv_obj_create(s_scr);
        lv_obj_remove_style_all(s_glitch[i]);
        lv_obj_set_style_bg_opa(s_glitch[i], LV_OPA_80, 0);
        lv_obj_remove_flag(s_glitch[i], LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(s_glitch[i], LV_OBJ_FLAG_HIDDEN);
    }
    s_glitch_left = 0;

    // 頂列（左到右）：Wi-Fi、記憶體（開發者模式）、時間、音量、電量，自己一條，不蓋到人物
    lv_obj_t *bar = lv_obj_create(s_scr);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, SCR_W, TOP_H);
    lv_obj_set_style_bg_color(bar, lv_color_hex(COL_BG), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    // 圖示都是 9px 高的像素圖，統一青藍色
    // Wi-Fi：扇形（圓點＋三段弧）
    static const char *const WIFI[] = {
        "..333333333..",
        ".3.........3.",
        "3...22222...3",
        "...2.....2...",
        "..2..111..2..",
        "....1...1....",
        ".............",
        ".....000.....",
        ".....000.....",
    };
    s_wifi = lv_obj_create(s_scr);
    lv_obj_remove_style_all(s_wifi);
    lv_obj_set_size(s_wifi, 13, 9);
    lv_obj_set_pos(s_wifi, 9, 7);
    lv_obj_remove_flag(s_wifi, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    for (int i = 0; i < 4; i++) s_wifi_bar[i] = pix_group(s_wifi, 0, 0, WIFI, 9, (char)('0' + i), COL_DIM);
    // 音量：像素喇叭＋五格
    static const char *const SPK[] = {
        "...#......",
        "..##....2.",
        "####..1..2",
        "####...1.2",
        "####...1.2",
        "####...1.2",
        "####..1..2",
        "..##....2.",
        "...#......",
    };
    pix_group(s_scr, 30, 7, SPK, 9, '#', COL_SPEAK);
    for (int i = 0; i < 5; i++) s_vol_bar[i] = hline(s_scr, 39 + i * 3, 14 - i, 2, 2 + i, COL_LINE);
    // 時間：正中間，下面一小段亮線
    s_clock = bold_num(s_clk_lbl);
    bold_set(s_clk_lbl, s_clock_txt, COL_INK);
    lv_obj_align(s_clock, LV_ALIGN_TOP_MID, 0, 4);
    hline(s_scr, 0, TOP_H - 1, SCR_W, 1, COL_LINE);
    hline(s_scr, 96, TOP_H - 1, 48, 1, COL_SPEAK);
    // 電量：像素電池（外框＋凸點＋填充）+ 粗體數字
    s_battery = bold_num(s_bat_lbl);
    s_batt_icon = lv_obj_create(s_scr);
    lv_obj_remove_style_all(s_batt_icon);
    lv_obj_set_size(s_batt_icon, 19, 9);
    lv_obj_set_pos(s_batt_icon, SCR_W - 9 - 19, 7);
    lv_obj_remove_flag(s_batt_icon, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    {
        lv_obj_t *box = lv_obj_create(s_batt_icon);
        lv_obj_remove_style_all(box);
        lv_obj_set_size(box, 17, 9);
        lv_obj_set_style_border_color(box, lv_color_hex(COL_SPEAK), 0);
        lv_obj_set_style_border_width(box, 1, 0);
        lv_obj_set_style_border_opa(box, LV_OPA_COVER, 0);
        lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        hline(s_batt_icon, 17, 3, 2, 3, COL_SPEAK);
        // 閃電 5x5，放在電池裡面正中間（填充區 x 2～14、y 2～6）
        static const char *const BOLT[] = {
            "...##",
            "..##.",
            ".####",
            "..##.",
            ".##..",
        };
        s_bolt[0] = pix_group(s_batt_icon, 6, 2, BOLT, 5, '#', COL_SPEAK);
        s_batt_fill = hline(s_batt_icon, 2, 2, 13, 5, COL_SPEAK);
        s_bolt[1] = pix_group(s_batt_fill, 4, 0, BOLT, 5, '#', COL_BG);   // 只露出填充範圍內的部分
        lv_obj_add_flag(s_bolt[0], LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_bolt[1], LV_OBJ_FLAG_HIDDEN);
    }
    // 開發者模式：狀態列下面、左上角顯示剩多少記憶體
    s_dev = label(s_scr, &s_font_en, COL_SPEAK);
    lv_obj_set_style_bg_color(s_dev, lv_color_hex(COL_BG), 0);
    lv_obj_set_style_bg_opa(s_dev, LV_OPA_COVER, 0);
    lv_obj_set_pos(s_dev, 10, TOP_H + 8);
    lv_label_set_text_static(s_dev, s_dev_txt);
    if (!s_dev_txt[0]) lv_obj_add_flag(s_dev, LV_OBJ_FLAG_HIDDEN);
    corners(s_scr, 4, TOP_H + 4, SCR_W - 8, 14, 1, COL_SPEAK);
    s_low = lv_obj_create(s_scr);
    lv_obj_remove_style_all(s_low);
    lv_obj_set_size(s_low, SCR_W, LV_PCT(100));
    lv_obj_remove_flag(s_low, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    corners(s_low, 4, 288, SCR_W - 8, 14, -1, COL_SPEAK);   // 螢幕是圓角，再低會被切掉

    // 對話框整組放在一個透明容器裡，閒置時一次藏起來（上面的狀態列不在裡面）
    lv_obj_t *dlg = lv_obj_create(s_scr);
    s_dlg = dlg;
    s_idle_ticks = DLG_IDLE_TICKS;   // 一進來就是待機：對話框先藏著，按確認鍵才出來
    lv_obj_remove_style_all(dlg);
    lv_obj_set_size(dlg, SCR_W, LV_PCT(100));
    lv_obj_set_pos(dlg, 0, 0);
    lv_obj_remove_flag(dlg, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(dlg, LV_OBJ_FLAG_HIDDEN);

    // 對話框：半透明暗底＋霓虹細框
    lv_obj_t *card = lv_obj_create(dlg);
    s_card = card;
    lv_obj_set_size(card, BOX_W, BOX_H - 4);
    lv_obj_set_pos(card, BOX_X, BOX_Y);
    lv_obj_set_style_bg_color(card, lv_color_hex(COL_CARD), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_80, 0);
    lv_obj_set_style_radius(card, s_th->radius ? 8 : 0, 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_pad_all(card, BOX_PAD, 0);
    lv_obj_set_style_pad_bottom(card, 5, 0);
    lv_obj_set_scrollbar_mode(card, LV_SCROLLBAR_MODE_OFF);
    s_answer = label(card, &s_font, COL_INK);
    lv_obj_set_width(s_answer, BOX_W - 2 * BOX_PAD - 2);
    lv_label_set_long_mode(s_answer, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(s_answer, LINE_PX - 14, 0);
    lv_obj_set_style_pad_bottom(s_answer, PAGE_PX, 0);   // 墊一頁空白，最後一頁才能整頁對齊
    s_glyph = label(card, &s_font, COL_SPEAK);
    lv_obj_add_flag(s_glyph, LV_OBJ_FLAG_HIDDEN);
    s_cursor = lv_obj_create(card);
    lv_obj_remove_style_all(s_cursor);
    lv_obj_set_size(s_cursor, 6, 12);
    lv_obj_set_style_bg_color(s_cursor, lv_color_hex(COL_SPEAK), 0);
    lv_obj_set_style_bg_opa(s_cursor, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_cursor, LV_OBJ_FLAG_HIDDEN);
    type_set("想問什麼都可以問我！\n上下鍵調音量；按住下鍵 2 秒打開設定，按住上鍵 2 秒進冒險。", true);
    {   // 對話框外框：左邊一條主色，右邊中段淡掉，下緣在愛心的位置留缺口；上面人物的角也畫在這裡
        uint32_t c = s_th->frame ? s_th->frame : s_th->title;
        int x1 = BOX_X + BOX_W - 1, y1 = BOX_Y + BOX_H - 5, hx = HEARTS * (avatar_heart_w + 2) / 2 + 5;
        hline(dlg, BOX_X, BOX_Y, 2, y1 - BOX_Y + 1, c);
        hline(dlg, BOX_X, BOX_Y, BOX_W, 1, c);
        hline(dlg, x1, BOX_Y, 1, 16, c);
        hline(dlg, x1, BOX_Y + 16, 1, y1 - BOX_Y - 24, COL_LINE);
        hline(dlg, x1, y1 - 8, 1, 9, c);
        hline(dlg, BOX_X, y1, SCR_W / 2 - hx - BOX_X, 1, c);
        hline(dlg, SCR_W / 2 + hx, y1, x1 - SCR_W / 2 - hx + 1, 1, c);
        hline(dlg, SCR_W / 2 - hx, y1 - 3, 1, 7, c);
        hline(dlg, SCR_W / 2 + hx, y1 - 3, 1, 7, c);
        corners(dlg, 4, BOX_Y - 19, SCR_W - 8, 14, -1, c);
    }

    // 名字標籤：壓在對話框左上角的框線上
    lv_obj_t *tab = label(dlg, &s_font, s_th->sel_ink);
    lv_label_set_text(tab, NAME_TEXT);
    lv_obj_set_style_pad_left(tab, 9, 0);
    lv_obj_set_style_pad_right(tab, 7, 0);
    lv_obj_set_style_pad_top(tab, 2, 0);
    lv_obj_set_style_pad_bottom(tab, 1, 0);
    lv_obj_set_height(tab, 17);
    lv_obj_add_event_cb(tab, name_chip_draw, LV_EVENT_DRAW_MAIN_BEGIN, NULL);
    lv_obj_set_pos(tab, BOX_X, BOX_Y - 11);

    // 狀態字：壓在對話框右上角的框線上（「按住確認鍵說話」「錄音中 3 秒」…），顏色代表狀態
    s_status = label(dlg, &s_font, COL_INK);
    lv_obj_set_style_pad_left(s_status, 22, 0);
    lv_obj_set_style_pad_right(s_status, 9, 0);
    lv_obj_set_style_pad_top(s_status, 2, 0);
    lv_obj_set_style_pad_bottom(s_status, 1, 0);
    lv_obj_set_height(s_status, 17);
    lv_obj_add_event_cb(s_status, status_chip_draw, LV_EVENT_DRAW_MAIN_BEGIN, NULL);
    lv_obj_align(s_status, LV_ALIGN_TOP_RIGHT, -(SCR_W - BOX_X - BOX_W), BOX_Y - 11);

    // 打字時掃過對話框的淡掃描線（壓在字上面）
    s_scan = lv_obj_create(dlg);
    lv_obj_remove_style_all(s_scan);
    lv_obj_set_size(s_scan, BOX_W - 2, 1);
    lv_obj_set_style_bg_color(s_scan, lv_color_hex(COL_SPEAK), 0);
    lv_obj_set_style_bg_opa(s_scan, LV_OPA_30, 0);
    lv_obj_add_flag(s_scan, LV_OBJ_FLAG_HIDDEN);

    // 好感度：最底部 10 顆心（待機時也看得到），最後建立才會疊在對話框上面
    for (int i = 0; i < HEARTS; i++) {
        s_heart[i] = lv_image_create(s_scr);
        lv_obj_set_pos(s_heart[i], SCR_W / 2 - (HEARTS * avatar_heart_w + (HEARTS - 1) * 2) / 2 + i * (avatar_heart_w + 2), HEART_Y);
        lv_obj_remove_flag(s_heart[i], LV_OBJ_FLAG_CLICKABLE);
    }
    refresh_hearts();
    s_mood = 0;
    apply_mood();

    s_face_timer = lv_timer_create(face_tick, 60, NULL);

    refresh_topbar();
    status_set("");
    apply_state();
    load_screen(old);
    bsp_lvgl_unlock();
}

void chat_ui_set_state(chat_ui_state_t state, const char *status)
{
    if (!bsp_lvgl_lock(500)) return;
    s_state = state;
    if (state == CHAT_UI_RECORDING && s_mood) { s_mood = 0; apply_mood(); }   // 開始問下一題：表情回到平常
    if (s_answer && status && (state == CHAT_UI_ERROR || state == CHAT_UI_OFFLINE)) {
        // 錯誤、斷線的說明可能很長：放進對話框內文，右上角只標「錯誤」「離線」
        type_set(status, false);
        status_set(state == CHAT_UI_ERROR ? "錯誤" : "離線");
    } else if (s_answer && status) {
        status_set(status);
    } else if (s_status && status) {
        lv_label_set_text(s_status, status);   // Wi-Fi 設定頁
    }
    apply_state();
    bsp_lvgl_unlock();
}

void chat_ui_set_answer(const char *text)
{
    if (!bsp_lvgl_lock(500)) return;
    if (s_answer) {
        // 字型畫不出來的字（特殊標點、簡體字、表情符號、罕用字）先換掉或拿掉，不然會變成方框
        const char *fixed = s_fix_buf;
        {
            text_fix_missing_t miss;
            text_fix2(text ? text : "", s_fix_buf, sizeof(s_fix_buf), &miss);
            if (miss.count) {
                char codes[8 * 8 + 1] = "";
                for (int i = 0; i < miss.n; i++) {
                    size_t l = strlen(codes);
                    snprintf(codes + l, sizeof(codes) - l, " U+%04X", (unsigned)miss.codes[i]);
                }
                ESP_LOGW(TAG, "font missing %d char(s):%s", miss.count, codes);
            }
        }
        type_set(fixed, false);
        s_idle_ticks = 0;
    }
    bsp_lvgl_unlock();
}

void chat_ui_set_dev(const char *text)
{
    const char *t = text ? text : "";
    if (strcmp(t, s_dev_txt) == 0) return;
    if (!bsp_lvgl_lock(200)) return;
    snprintf(s_dev_txt, sizeof(s_dev_txt), "%s", t);
    if (s_dev) {
        lv_label_set_text_static(s_dev, s_dev_txt);
        if (s_dev_txt[0]) lv_obj_remove_flag(s_dev, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_dev, LV_OBJ_FLAG_HIDDEN);
    }
    bsp_lvgl_unlock();
}

void chat_ui_set_clock(const char *text)
{
    const char *t = text && text[0] ? text : "--:--";
    if (strcmp(t, s_clock_txt) == 0) return;
    if (!bsp_lvgl_lock(200)) return;
    snprintf(s_clock_txt, sizeof(s_clock_txt), "%s", t);
    if (s_clock) bold_set(s_clk_lbl, s_clock_txt, COL_INK);
    bsp_lvgl_unlock();
}

void chat_ui_set_seconds(int seconds)
{
    if (!bsp_lvgl_lock(200)) return;
    if (s_status) lv_label_set_text_fmt(s_status, "錄音中 %d 秒", seconds);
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
#define MENU_ROW_H  22
#define MENU_TOP    31
#define MENU_VIS    10      // 一次看得到幾列；更多就跟著選到的那一列捲動

static chat_row_t s_rows[CHAT_MENU_MAX];
static int s_row_n, s_row_sel;
static const char *s_menu_title = "";
static char s_msg[160];

typedef struct { uint8_t n; const char *r[9]; } icon_t;
static const icon_t ICONS[] = {
    [CHAT_ICON_STORY]   = { 8, { ".##...##.", "####.####", "#########", "#########", ".#######.", "..#####..", "...###...", "....#...." } },
    [CHAT_ICON_SPEAK]   = { 8, { "...#.....", "..##..#..", "####...#.", "####.#.#.", "####.#.#.", "####...#.", "..##..#..", "...#....." } },
    [CHAT_ICON_BRIGHT]  = { 9, { "....#....", ".#.....#.", "...###...", "..#####..", "#.#####.#", "..#####..", "...###...", ".#.....#.", "....#...." } },
    [CHAT_ICON_SCREEN]  = { 8, { "...###...", "..##.....", ".##......", ".##......", ".##......", ".###...#.", "..#####..", "...###..." } },
    [CHAT_ICON_SLEEP]   = { 8, { "#####....", "...#.....", "..#......", ".#...####", "#####..#.", "......#..", ".....####", "........." } },
    [CHAT_ICON_SPEED]   = { 8, { "#...#....", "##..##...", "###.###..", "########.", "########.", "###.###..", "##..##...", "#...#...." } },
    [CHAT_ICON_DEV]     = { 7, { "..#...#..", ".#..#..#.", "#...#...#", "#..#....#", "#..#....#", ".#.#...#.", "..#...#.." } },
    [CHAT_ICON_WIFI]    = { 7, { "..#####..", ".#.....#.", "#..###..#", "..#...#..", "....#....", "...###...", "....#...." } },
    [CHAT_ICON_AFF]     = { 8, { ".##...##.", "###.#.###", "####.####", "###.#####", ".###.###.", "..#.###..", "...###...", "....#...." } },
    [CHAT_ICON_BATTERY] = { 7, { ".........", "########.", "#......#.", "#.####.##", "#.####.##", "#......#.", "########." } },
    [CHAT_ICON_EXIT]    = { 7, { "#####....", "#...#..#.", "#......##", "#..######", "#......##", "#...#..#.", "#####...." } },
};

static void menu_page(ud_t *u)
{
    int n = s_row_n, sel = s_row_sel, first = 0;
    char pos[28];
    snprintf(pos, sizeof(pos), "%02d / %02d", sel + 1, n);
    ud_header(u, s_menu_title, pos);
    if (n > MENU_VIS) {
        first = LV_CLAMP(0, sel - MENU_VIS / 2, n - MENU_VIS);
        int track = MENU_VIS * MENU_ROW_H - 4, th = track * MENU_VIS / n;
        ud_rect(u, 234, MENU_TOP, 1, track, u->line);
        ud_rect(u, 233, MENU_TOP + (track - th) * first / (n - MENU_VIS), 3, th, u->frame);
    }
    for (int j = first; j < n && j < first + MENU_VIS; j++) {
        const chat_row_t *r = &s_rows[j];
        int y = MENU_TOP + (j - first) * MENU_ROW_H, ty = y + 3;
        bool on = j == sel, warn = r->kind == CHAT_ROW_DANGER;
        uint32_t bar = warn ? u->rec : u->frame, ink = on ? u->sel_ink : warn ? u->rec : u->ink, vc = on ? u->sel_ink : warn ? u->rec : u->frame;
        uint32_t off = on ? lv_color_to_u32(lv_color_mix(lv_color_hex(0x05060A), lv_color_hex(bar), 72)) & 0xFFFFFF : u->line;
        if (on) ud_chip(u, 8, y, 220, MENU_ROW_H - 2, 5, bar);
        else ud_rect(u, 16, y + MENU_ROW_H - 2, 204, 1, 0x121A24);
        ud_pix(u, 16, y + 6, ICONS[r->icon].r, ICONS[r->icon].n, vc);
        if (on) ud_bold(u, 33, ty, r->name, ink); else ud_text(u, 33, ty, r->name, ink);
        if (r->kind == CHAT_ROW_ACTION || warn) {
            static const char *const ARROW[] = { "#...", "##..", "###.", "####", "###.", "##..", "#..." };
            ud_pix(u, 214, y + 6, ARROW, 7, on || warn ? vc : u->dim);
        }
        if (!r->value || !r->value[0]) continue;
        int lx = 220 - ud_w(u, r->value);
        ud_text(u, lx, ty, r->value, vc);
        if (r->kind == CHAT_ROW_TOGGLE) {   // 開關：idx = 1 是開
            ud_rect(u, 164, y + 6, 20, 9, r->idx ? vc : off);
            ud_rect(u, r->idx ? 175 : 165, y + 7, 8, 7, r->idx ? (on ? bar : u->bg) : (on ? u->sel_ink : u->dim));
        } else if (r->kind == CHAT_ROW_STEP) {
            int step = r->count > 4 ? 4 : 7, x0 = LV_MIN(170, lx - 6) - r->count * step;
            for (int i = 0; i < r->count; i++) ud_rect(u, x0 + i * step, y + 7, step - 2, 7, i <= r->idx ? vc : off);
        }
    }
    const chat_row_t *r = &s_rows[sel];
    ud_rect(u, 8, 256, 224, 39, u->card);
    ud_rect(u, 8, 256, 2, 39, r->kind == CHAT_ROW_DANGER ? u->rec : u->frame);
    ud_wrap(u, 17, 260, 208, r->tip ? r->tip : "", u->ink);
    const char *kv[] = { "▲▼", "選擇", "確認", r->kind == CHAT_ROW_EXIT ? "離開" : r->kind == CHAT_ROW_ACTION || r->kind == CHAT_ROW_DANGER ? "打開" : "切換" };
    ud_footer(u, kv, r->kind == CHAT_ROW_INFO ? 1 : 2);
}

void chat_ui_show_menu(const char *title, int n, const chat_row_t *rows, int sel)
{
    if (!bsp_lvgl_lock(1000)) return;
    s_row_n = n > CHAT_MENU_MAX ? CHAT_MENU_MAX : n;
    memcpy(s_rows, rows, sizeof(rows[0]) * s_row_n);
    s_row_sel = LV_CLAMP(0, sel, s_row_n - 1);
    s_menu_title = title;
    show_page(menu_page);
    bsp_lvgl_unlock();
}

void chat_ui_show_chart(void)
{
    if (!bsp_lvgl_lock(1000)) return;
    show_page(chart_ui_draw);
    bsp_lvgl_unlock();
}

void chat_ui_fix_text(const char *in, char *out, size_t cap)
{
    text_fix_missing_t miss;
    text_fix2(in, out, cap, &miss);
}

void chat_ui_redraw_rows(int y1, int y2)
{
    if (!bsp_lvgl_lock(20)) return;   // 畫面正忙就跳過這一次，不要卡住聲音
    if (s_page && s_scr) {
        lv_area_t a = { 0, y1, SCR_W - 1, y2 };
        lv_obj_invalidate_area(s_scr, &a);
    }
    bsp_lvgl_unlock();
}

// 訊息頁：第一行粗體；空一行以後是按鍵說明（第一個按鈕紅色）
static void message_page(ud_t *u)
{
    const char *keys = strstr(s_msg, "\n\n");
    const char *end = keys ? keys : s_msg + strlen(s_msg);
    int lines = 1;
    for (const char *p = s_msg; p < end; p++) lines += *p == '\n';
    uint32_t c = keys ? u->rec : u->frame;
    int h = 40 + lines * 18 + (keys ? 24 : 0), y0 = (320 - h) / 2, y = y0 + 23, i = 0;
    ud_chip(u, 14, y0, 212, h, 8, u->card);
    ud_chip_line(u, 14, y0, 212, h, 8, c);
    if (keys) for (int x = 24; x < 214; x += 10) for (int k = 0; k < 6; k++) ud_rect(u, x + k, y0 + 9 - k, 1, 1, c);
    char ln[80];
    for (const char *p = s_msg; p < end; i++) {
        const char *e = memchr(p, '\n', end - p);
        if (!e) e = end;
        snprintf(ln, sizeof(ln), "%.*s", (int)(e - p), p);
        int x = 120 - ud_w(u, ln) / 2;
        if (i == 0) ud_bold(u, x, y, ln, u->ink); else ud_text(u, x, y, ln, u->dim);
        y += 18;
        p = e + 1;
    }
    if (!keys) return;
    y += 8;
    i = 0;
    for (const char *p = keys + 2; *p && i < 2; i++) {
        const char *e = strchr(p, '\n');
        snprintf(ln, sizeof(ln), "%.*s", e ? (int)(e - p) : (int)strlen(p), p);
        int x = 24 + i * 98;
        if (i == 0) ud_chip(u, x, y, 94, 20, 5, u->rec); else ud_chip_line(u, x, y, 94, 20, 5, u->dim);
        ud_center(u, x + 47, y + 3, ln, i == 0 ? u->bg : u->ink);
        if (!e) break;
        p = e + 1;
    }
}

void chat_ui_show_message(const char *text)
{
    if (!bsp_lvgl_lock(1000)) return;
    snprintf(s_msg, sizeof(s_msg), "%s", text);
    show_page(message_page);
    bsp_lvgl_unlock();
}

// ---- v33 冒險畫面（adv_ui.c 拿著鎖呼叫）----
const lv_font_t *chat_ui_font(void)
{
    fonts_init();
    return &s_font;
}

lv_obj_t *chat_ui_adv_begin(void (*lost)(void))
{
    if (s_adv || !s_scr || !s_face) return NULL;   // 只有對話主畫面能進冒險
    s_adv = true;
    s_adv_lost = lost;
    s_adv_prev = s_th;
    if (s_face_timer) lv_timer_pause(s_face_timer);   // 人物動畫、對話框計時都停
    lv_obj_add_flag(s_face, LV_OBJ_FLAG_HIDDEN);
    if (s_dlg) lv_obj_add_flag(s_dlg, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < GLITCH_BARS; i++) if (s_glitch[i]) lv_obj_add_flag(s_glitch[i], LV_OBJ_FLAG_HIDDEN);
    if (s_egg_fx) lv_obj_add_flag(s_egg_fx, LV_OBJ_FLAG_HIDDEN);
    if (s_low) lv_obj_add_flag(s_low, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < HEARTS; i++) if (s_heart[i]) lv_obj_add_flag(s_heart[i], LV_OBJ_FLAG_HIDDEN);
    if (s_th->cyber && s_th != &THEMES[1]) {   // 冒險 = 黃色（狀態列、外框跟著換）
        recolor_tree(s_scr, s_th, &THEMES[1]);
        s_th = &THEMES[1];
    }
    lv_obj_t *c = lv_obj_create(s_scr);
    lv_obj_remove_style_all(c);
    lv_obj_set_size(c, SCR_W, LV_PCT(100));
    lv_obj_set_pos(c, 0, 0);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_move_to_index(c, lv_obj_get_index(s_face) + 1);   // 人物上面、狀態列和外框下面
    s_adv_cont = c;
    return c;
}

void chat_ui_adv_end(void)
{
    if (!s_adv) return;
    s_adv = false;
    s_adv_lost = NULL;
    if (s_adv_cont) lv_obj_delete(s_adv_cont);
    s_adv_cont = NULL;
    const theme_t *to = s_adv_prev ? s_adv_prev : s_th;
    if (to != s_th && s_scr) recolor_tree(s_scr, s_th, to);
    s_th = to;
    if (s_face) lv_obj_remove_flag(s_face, LV_OBJ_FLAG_HIDDEN);
    if (s_egg_fx && s_egg_i >= 0) lv_obj_remove_flag(s_egg_fx, LV_OBJ_FLAG_HIDDEN);
    if (s_low) lv_obj_remove_flag(s_low, LV_OBJ_FLAG_HIDDEN);
    s_idle_ticks = DLG_IDLE_TICKS;   // 回來時對話框先藏著（按確認鍵叫出來）
    refresh_hearts();
    if (s_face_timer) lv_timer_resume(s_face_timer);
}
