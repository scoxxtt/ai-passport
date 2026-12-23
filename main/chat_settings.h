// main/chat_settings.h —— 工牌設定（存在 NVS，重開機還在）。
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    SET_BRIGHT = 0,   // 螢幕亮度
    SET_SCREEN,       // 多久沒動作關螢幕
    SET_SLEEP,        // 多久沒動作進入休眠
    SET_MODE,         // 對話模式：按住說話 / 按一下開始
    SET_STORY,        // 劇情模式：關閉 / 開啟（晞亞的謎題；也會被語音、伺服器切換）
    SET_SPEAK,        // 語音：開啟 / 關閉（關閉 = 只顯示文字，不念出來）
    SET_VOICE,        // 聲音
    SET_PITCH,        // 音調
    SET_SPEED,        // 語速
    SET_DEV,          // 開發者模式：關閉 / 開啟 / 開啟並只用 Edge 語音
    SET_ADV_TICK,     // v36 冒險設定：跑馬燈 開啟 / 關閉（設定選單裡不顯示，冒險畫面長按下鍵才看得到）
    SET_ADV_NUM,      // v36 冒險設定：傷害數字 開啟 / 關閉
    SET_COUNT,
} chat_setting_t;

void settings_load(void);
void settings_save(void);

// 目前選項的索引；切到下一個選項（到底會繞回第一個）
int settings_get(chat_setting_t s);
void settings_next(chat_setting_t s);
void settings_set(chat_setting_t s, int v);   // 超出範圍就不改

int settings_count(chat_setting_t s);             // 有幾個選項
const char *settings_name(chat_setting_t s);    // 「亮度」
const char *settings_value(chat_setting_t s);   // 「80%」

// 換算成實際數值
int settings_brightness_pct(void);
int settings_screen_off_s(void);     // 0 = 永不
int settings_sleep_s(void);          // 0 = 永不
bool settings_tap_mode(void);
const char *settings_voice_id(void); // zh-TW-HsiaoChenNeural
const char *settings_pitch(void);    // +25Hz
const char *settings_rate(void);     // +10%
bool settings_dev_mode(void);        // 開發者模式（記憶體、連線時間等除錯紀錄）
bool settings_force_edge(void);      // 開發者模式：要求伺服器只用 Edge 語音
bool settings_story(void);           // 劇情模式開著
bool settings_speak(void);           // 回答要念出來（語音開著）
