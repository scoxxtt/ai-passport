// main/chat_ui.h —— Gemini 對講工牌的畫面。所有函式內部自己拿 LVGL 鎖，任何 task 都能呼叫。
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    CHAT_UI_IDLE = 0,    // 等待按住 OK
    CHAT_UI_RECORDING,   // 錄音中
    CHAT_UI_THINKING,    // 等 Gemini 回答
    CHAT_UI_SPEAKING,    // 播放回答
    CHAT_UI_ERROR,       // 出錯（網路、額度……）
    CHAT_UI_OFFLINE,     // 還沒連上 Wi-Fi
} chat_ui_state_t;

void chat_ui_init(const char *device_id);

// 主畫面
void chat_ui_show_main(void);
void chat_ui_set_state(chat_ui_state_t state, const char *status);
void chat_ui_set_answer(const char *text);
void chat_ui_set_seconds(int seconds);
void chat_ui_set_volume(int percent);
void chat_ui_set_wifi(bool connected);
// 按了任何鍵（按下那一下）：停掉一直循環的隱藏表情
void chat_ui_any_key(void);
void chat_ui_set_clock(const char *text);  // 狀態列的時間 "HH:MM"；NULL 或 "" = 還沒對時（顯示 --:--）
void chat_ui_set_dev(const char *text);   // 開發者模式：狀態列的小字（記憶體）；NULL 或 "" = 不顯示
void chat_ui_easter_egg(void);                 // 上下鍵一起按：隱藏表情幾秒（不拿鎖）
void chat_ui_poke(void);                       // 按確認鍵：叫出藏起來的對話框（不拿鎖）
void chat_ui_set_rssi(int rssi);                   // Wi-Fi 訊號強度（dBm），決定亮幾格
void chat_ui_set_level(int level);                 // 播放音量 0～100，給嘴巴動畫（不拿鎖，可在任何 task 呼叫）
void chat_ui_set_battery(int soc, bool charging);  // soc < 0 表示讀不到
void chat_ui_set_mood(int mood);                   // 回答時的表情：0 平常、1 開心、2 驚訝、3 思考／冷淡、4 眨眼（對話框收起來就回到平常）
void chat_ui_set_affection(int score, int floor);
void chat_ui_set_story(bool on);                   // 劇情模式：畫面上青藍色的線全部換成黃色（關掉換回來）  // 好感度 0～100、保底（10 的倍數）；score < 0 = 不顯示愛心

// 設定選單的一列（字串要一直有效：常數或 static）
typedef enum { CHAT_ROW_STEP = 0, CHAT_ROW_TOGGLE, CHAT_ROW_ACTION, CHAT_ROW_DANGER, CHAT_ROW_INFO, CHAT_ROW_EXIT } chat_row_kind_t;
typedef struct {
    const char *name, *value, *tip;   // tip：選到時下面的說明
    uint8_t kind, idx, count, icon;   // idx/count：目前第幾個選項、共幾個；icon：CHAT_ICON_*
} chat_row_t;
enum { CHAT_ICON_STORY, CHAT_ICON_SPEAK, CHAT_ICON_BRIGHT, CHAT_ICON_SCREEN, CHAT_ICON_SLEEP, CHAT_ICON_SPEED, CHAT_ICON_DEV,
       CHAT_ICON_WIFI, CHAT_ICON_AFF, CHAT_ICON_BATTERY, CHAT_ICON_EXIT };
#define CHAT_MENU_MAX 16
void chat_ui_show_menu(const char *title, int n, const chat_row_t *rows, int sel);
// 命盤頁（chart_ui.c 的資料要先準備好；換頁、換宮位後再叫一次就會重畫）
void chat_ui_show_chart(void);
// v0.0.58：只重畫這一頁 y1～y2 這一條（播放器的波形、時間）
void chat_ui_redraw_rows(int y1, int y2);
// v0.0.59：把字型畫不出來的字換掉（顯示伺服器來的字之前用）
void chat_ui_fix_text(const char *in, char *out, size_t cap);
// 整個畫面只顯示一句話；有空一行的話，後半段是按鍵說明（畫成確認視窗）
void chat_ui_show_message(const char *text);

// Wi-Fi 設定畫面
void chat_ui_show_setup(const char *ap_name, const char *status);

// 畫面主題：0 = 賽博（黑底、黃／青／粉霓虹），1 = 經典（深藍）。下次重畫畫面時生效。
void chat_ui_set_theme(int theme);

// v33 冒險畫面（adv_ui.c 用；呼叫端要拿著 LVGL 鎖）
// begin：只能在對話主畫面呼叫。藏起人物、對話框、愛心，換成冒險的黃色主題，回傳一個疊在人物上面、狀態列和外框下面的容器。
// lost：主畫面被換掉（設定選單、休眠畫面…）時呼叫，容器已經跟著刪掉了（回呼裡不要再拿鎖或呼叫 end）。
struct _lv_obj_t;
struct _lv_font_t;
struct _lv_obj_t *chat_ui_adv_begin(void (*lost)(void));
void chat_ui_adv_end(void);
const struct _lv_font_t *chat_ui_font(void);   // 對話框用的中文字型
