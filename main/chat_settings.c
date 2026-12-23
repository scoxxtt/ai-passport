// main/chat_settings.c —— 工牌設定：每一項都是固定幾個選項，存索引到 NVS。
#include "chat_settings.h"

#include "nvs.h"

typedef struct {
    const char *name;
    const char *key;            // NVS key
    uint8_t def;                // 預設選項
    uint8_t count;
    const char *labels[8];
} setting_def_t;

static const setting_def_t DEFS[SET_COUNT] = {
    // v0.0.48 最前面加了 5%：改用新 key "bri2"，舊版存的 "bri" 讀進來時往後挪一格（亮度不會變）
    [SET_BRIGHT] = { "亮度", "bri2", 4, 6, { "5%", "20%", "40%", "60%", "80%", "100%" } },
    // v0.0.37 換了選項：改用新的 NVS key，舊版存的索引不再讀（一律從新預設開始）
    [SET_SCREEN] = { "螢幕關閉", "scr2", 2, 8, { "1 分鐘", "3 分鐘", "5 分鐘", "10 分鐘", "30 分鐘", "1 小時", "2 小時", "永不" } },
    [SET_SLEEP]  = { "自動休眠", "slp2", 4, 8, { "1 分鐘", "3 分鐘", "5 分鐘", "10 分鐘", "30 分鐘", "1 小時", "2 小時", "永不" } },
    [SET_MODE]   = { "對話模式", "mode", 0, 2, { "按住說話", "按一下開始" } },
    [SET_STORY]  = { "劇情模式", "story", 0, 2, { "關閉", "開啟" } },
    [SET_SPEAK]  = { "語音", "speak", 0, 2, { "開啟", "關閉" } },
    [SET_VOICE]  = { "聲音", "voice", 0, 2, { "曉臻", "曉雨" } },
    [SET_PITCH]  = { "音調", "pitch", 2, 4, { "原聲", "稍高", "高", "更高" } },
    [SET_SPEED]  = { "語速", "speed", 2, 3, { "慢", "正常", "快" } },
    [SET_DEV]    = { "開發者模式", "dev", 0, 3, { "關閉", "開啟", "開+Edge" } },
    [SET_ADV_TICK] = { "跑馬燈", "atick", 0, 2, { "開啟", "關閉" } },
    [SET_ADV_NUM]  = { "傷害數字", "anum", 0, 2, { "開啟", "關閉" } },
};

static const int BRIGHT_PCT[] = { 5, 20, 40, 60, 80, 100 };
static const int SCREEN_S[] = { 60, 180, 300, 600, 1800, 3600, 7200, 0 };
static const int SLEEP_S[] = { 60, 180, 300, 600, 1800, 3600, 7200, 0 };
static const char *const VOICES[] = { "zh-TW-HsiaoChenNeural", "zh-TW-HsiaoYuNeural" };
static const char *const PITCHES[] = { "+0Hz", "+15Hz", "+25Hz", "+35Hz" };
static const char *const RATES[] = { "-5%", "+10%", "+25%" };

static uint8_t s_val[SET_COUNT];

void settings_load(void)
{
    for (int i = 0; i < SET_COUNT; i++) s_val[i] = DEFS[i].def;
    nvs_handle_t h;
    if (nvs_open("chat", NVS_READONLY, &h) != ESP_OK) return;
    for (int i = 0; i < SET_COUNT; i++) {
        uint8_t v;
        if (nvs_get_u8(h, DEFS[i].key, &v) == ESP_OK && v < DEFS[i].count) s_val[i] = v;
    }
    // 舊版亮度（20%~100% 五格）搬到新的六格：索引 +1，所以原本選的亮度不變
    uint8_t v;
    if (nvs_get_u8(h, "bri2", &v) != ESP_OK && nvs_get_u8(h, "bri", &v) == ESP_OK && v < 5)
        s_val[SET_BRIGHT] = (uint8_t)(v + 1);
    nvs_close(h);
}

void settings_save(void)
{
    nvs_handle_t h;
    if (nvs_open("chat", NVS_READWRITE, &h) != ESP_OK) return;
    for (int i = 0; i < SET_COUNT; i++) nvs_set_u8(h, DEFS[i].key, s_val[i]);
    nvs_commit(h);
    nvs_close(h);
}

int settings_get(chat_setting_t s) { return s_val[s]; }

void settings_next(chat_setting_t s)
{
    s_val[s] = (uint8_t)((s_val[s] + 1) % DEFS[s].count);
}

void settings_set(chat_setting_t s, int v)
{
    if (v >= 0 && v < DEFS[s].count) s_val[s] = (uint8_t)v;
}

int settings_count(chat_setting_t s) { return DEFS[s].count; }
const char *settings_name(chat_setting_t s) { return DEFS[s].name; }
const char *settings_value(chat_setting_t s) { return DEFS[s].labels[s_val[s]]; }

int settings_brightness_pct(void) { return BRIGHT_PCT[s_val[SET_BRIGHT]]; }
int settings_screen_off_s(void) { return SCREEN_S[s_val[SET_SCREEN]]; }
int settings_sleep_s(void) { return SLEEP_S[s_val[SET_SLEEP]]; }
bool settings_tap_mode(void) { return s_val[SET_MODE] == 1; }
const char *settings_voice_id(void) { return VOICES[s_val[SET_VOICE]]; }
const char *settings_pitch(void) { return PITCHES[s_val[SET_PITCH]]; }
const char *settings_rate(void) { return RATES[s_val[SET_SPEED]]; }
bool settings_dev_mode(void) { return s_val[SET_DEV] != 0; }
bool settings_force_edge(void) { return s_val[SET_DEV] == 2; }
bool settings_story(void) { return s_val[SET_STORY] == 1; }
bool settings_speak(void) { return s_val[SET_SPEAK] == 0; }
