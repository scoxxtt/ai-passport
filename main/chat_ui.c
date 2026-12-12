// main/chat_ui.c —— Gemini 對講工牌的畫面（240×320 直式）。
//
// 版面（由上到下）：
//   頂列     Wi-Fi 狀態 ……………… 音量
//   狀態圓   依狀態變色：待機灰綠 / 錄音紅 / 思考琥珀 / 播放綠 / 錯誤暗紅
//   狀態字   「按住 OK 說話」「錄音中 3 秒」…
//   回答卡   Gemini 的回答（繁中，自動換行）
//   底列     裝置 ID（要填進 Cloudflare 的 DEVICE_IDS）
#include "chat_ui.h"

#include "bsp_display.h"
#include "lvgl.h"
#include <stdio.h>
#include <string.h>

LV_FONT_DECLARE(app_font_tc16);

#define COL_BG       0x0B0F14
#define COL_CARD     0x161D26
#define COL_INK      0xE8EEF2
#define COL_DIM      0x7D8A96
#define COL_IDLE     0x3FA97A
#define COL_REC      0xE5484D
#define COL_THINK    0xF0A63A
#define COL_SPEAK    0x46C2F0
#define COL_ERROR    0x9C3A3A
#define COL_OFFLINE  0x55606B

#define ORB_SIZE 64

static lv_font_t s_font;          // 繁中字型 + Montserrat 備援（符號、英數）
static bool s_font_ready;
static char s_device_id[24];

static lv_obj_t *s_scr;
static lv_obj_t *s_wifi;
static lv_obj_t *s_volume;
static lv_obj_t *s_orb;
static lv_obj_t *s_orb_icon;
static lv_obj_t *s_status;
static lv_obj_t *s_answer;
static lv_anim_t s_pulse;
static chat_ui_state_t s_state = CHAT_UI_OFFLINE;
static bool s_wifi_ok;
static int s_volume_pct = 70;

static void fonts_init(void)
{
    if (s_font_ready) return;
    s_font = app_font_tc16;
    s_font.fallback = &lv_font_montserrat_14;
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
    if (s_orb) lv_anim_delete(s_orb, NULL);
    lv_obj_t *old = s_scr;
    s_scr = NULL;
    s_wifi = s_volume = s_orb = s_orb_icon = s_status = s_answer = NULL;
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

static void pulse_cb(void *obj, int32_t v)
{
    lv_obj_set_style_shadow_width(obj, v, 0);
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
    if (!s_orb) return;
    uint32_t c = state_color(s_state);
    lv_obj_set_style_bg_color(s_orb, lv_color_hex(c), 0);
    lv_obj_set_style_shadow_color(s_orb, lv_color_hex(c), 0);
    lv_label_set_text(s_orb_icon, state_icon(s_state));

    lv_anim_delete(s_orb, pulse_cb);
    lv_obj_set_style_shadow_width(s_orb, 0, 0);
    if (s_state == CHAT_UI_RECORDING || s_state == CHAT_UI_THINKING || s_state == CHAT_UI_SPEAKING) {
        lv_anim_init(&s_pulse);
        lv_anim_set_var(&s_pulse, s_orb);
        lv_anim_set_exec_cb(&s_pulse, pulse_cb);
        lv_anim_set_values(&s_pulse, 4, 24);
        lv_anim_set_duration(&s_pulse, s_state == CHAT_UI_THINKING ? 450 : 700);
        lv_anim_set_playback_duration(&s_pulse, s_state == CHAT_UI_THINKING ? 450 : 700);
        lv_anim_set_repeat_count(&s_pulse, LV_ANIM_REPEAT_INFINITE);
        lv_anim_start(&s_pulse);
    }
}

static void refresh_topbar(void)
{
    if (!s_wifi) return;
    lv_label_set_text(s_wifi, s_wifi_ok ? LV_SYMBOL_WIFI " 已連線" : LV_SYMBOL_WIFI " 未連線");
    lv_obj_set_style_text_color(s_wifi, lv_color_hex(s_wifi_ok ? COL_IDLE : COL_DIM), 0);
    lv_label_set_text_fmt(s_volume, LV_SYMBOL_VOLUME_MID " %d%%", s_volume_pct);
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

    // 頂列
    s_wifi = label(s_scr, &s_font, COL_DIM);
    lv_obj_set_pos(s_wifi, 30, 12);
    s_volume = label(s_scr, &lv_font_montserrat_14, COL_DIM);
    lv_obj_align(s_volume, LV_ALIGN_TOP_RIGHT, -30, 14);

    // 狀態圓
    s_orb = lv_obj_create(s_scr);
    lv_obj_set_size(s_orb, ORB_SIZE, ORB_SIZE);
    lv_obj_align(s_orb, LV_ALIGN_TOP_MID, 0, 42);
    lv_obj_set_style_radius(s_orb, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(s_orb, 0, 0);
    lv_obj_set_style_shadow_spread(s_orb, 2, 0);
    lv_obj_set_style_shadow_opa(s_orb, LV_OPA_60, 0);
    lv_obj_remove_flag(s_orb, LV_OBJ_FLAG_SCROLLABLE);
    s_orb_icon = label(s_orb, &lv_font_montserrat_20, 0x0B0F14);
    lv_obj_center(s_orb_icon);

    // 狀態字
    s_status = label(s_scr, &s_font, COL_INK);
    lv_obj_set_width(s_status, 200);
    lv_obj_set_style_text_align(s_status, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_status, LV_ALIGN_TOP_MID, 0, 116);

    // 回答卡
    lv_obj_t *card = lv_obj_create(s_scr);
    lv_obj_set_size(card, 220, 150);
    lv_obj_align(card, LV_ALIGN_TOP_MID, 0, 142);
    lv_obj_set_style_bg_color(card, lv_color_hex(COL_CARD), 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_radius(card, 14, 0);
    lv_obj_set_style_pad_all(card, 10, 0);
    lv_obj_set_scrollbar_mode(card, LV_SCROLLBAR_MODE_OFF);
    s_answer = label(card, &s_font, COL_INK);
    lv_obj_set_width(s_answer, 200);
    lv_label_set_long_mode(s_answer, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(s_answer, 2, 0);
    lv_label_set_text(s_answer, "按住 OK 問我任何問題，放開就送出。上下鍵調整音量。");

    // 底列：裝置 ID
    lv_obj_t *id = label(s_scr, &lv_font_montserrat_14, COL_DIM);
    lv_label_set_text_fmt(id, "ID %s", s_device_id);
    lv_obj_align(id, LV_ALIGN_BOTTOM_MID, 0, -4);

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
        lv_label_set_text(s_answer, text ? text : "");
        lv_obj_scroll_to_y(lv_obj_get_parent(s_answer), 0, LV_ANIM_OFF);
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

void chat_ui_show_setup(const char *ap_name, const char *status)
{
    if (!bsp_lvgl_lock(1000)) return;
    lv_obj_t *old = detach_screen();
    s_scr = new_screen();

    lv_obj_t *title = label(s_scr, &s_font, COL_SPEAK);
    lv_label_set_text(title, LV_SYMBOL_WIFI "  設定 Wi-Fi");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 18);

    lv_obj_t *card = lv_obj_create(s_scr);
    lv_obj_set_size(card, 220, 196);
    lv_obj_align(card, LV_ALIGN_TOP_MID, 0, 48);
    lv_obj_set_style_bg_color(card, lv_color_hex(COL_CARD), 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_radius(card, 14, 0);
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
        "按 OK 取消",
        ap_name);

    s_status = label(s_scr, &s_font, COL_THINK);
    lv_obj_set_width(s_status, 210);
    lv_label_set_long_mode(s_status, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(s_status, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_status, LV_ALIGN_TOP_MID, 0, 252);
    lv_label_set_text(s_status, status ? status : "");

    lv_obj_t *id = label(s_scr, &lv_font_montserrat_14, COL_DIM);
    lv_label_set_text_fmt(id, "ID %s", s_device_id);
    lv_obj_align(id, LV_ALIGN_BOTTOM_MID, 0, -4);

    load_screen(old);
    bsp_lvgl_unlock();
}
