// main/chat_relay.h —— 跟 Cloudflare Worker（passport-relay）對話：邊錄邊傳，收回文字與語音。
#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    const char *device_id;
    volatile bool *holding;          // 還要繼續錄（按住模式 = OK 還按著；自動模式 = 對話還沒結束）
    volatile bool *stop;             // 回答中被打斷（又按了確認鍵）：馬上停播、不等回答講完，可為 NULL
    bool vad;                        // 自動模式：自己判斷說完了沒
    const char *voice, *pitch, *rate;  // 語音設定（傳給伺服器），可為 NULL
    bool dev;                        // 開發者模式：記連線時間、請伺服器回傳除錯資訊
    bool force_edge;                 // 開發者模式：請伺服器只用 Edge 語音（比較用）
    bool force_reconnect;            // 自動測試：每題先關掉常開連線再重連（重現「閒置後第一句」的連線）
    void (*on_connecting)(void);     // 要先連線才能開始錄（閒置後第一句、連線斷過）：畫面顯示「連線中」，可為 NULL
    void (*on_seconds)(int sec);     // 錄音秒數更新
    void (*on_recorded)(void);       // 錄音結束（放開按鍵／說完），還在上傳，可為 NULL
    void (*on_thinking)(void);       // 錄完、等回答
    void (*on_text)(const char *t);  // 收到回答文字
    void (*on_speaking)(void);       // 開始播放語音
    void (*on_level)(int level);     // 播放中的音量 0～100（給嘴巴動畫），可為 NULL
    void (*on_mood)(const char *m);  // 伺服器送來的表情與好感度 "<表情>,<分數>,<保底>,<劇情模式>"，可為 NULL
    void (*on_chart)(const char *data, int len);   // v0.0.57 命盤頁的資料（一段一段來），可為 NULL
    void (*on_played)(int ms);       // v0.0.58：這一輪的聲音已經播了多久，可為 NULL
    const char *ask;                 // v0.0.57：不錄音，直接問這句話（命盤頁的「聽她說」）；平常是 NULL
    bool aff_reset;                  // 使用者在設定裡重設了好感度：這一輪請伺服器歸零
    bool speak_off;                  // 設定「語音」關掉：請伺服器只回文字、不合成語音
    bool pc;                         // v0.0.59 語音輸入：聽寫完打進電腦，不經過晞亞（一次最多一分鐘）
    bool tap;                        // 按不到 0.35 秒就放開＝短按：不送出，回傳 ESP_ERR_INVALID_SIZE
    void (*on_held)(void);           // tap 開著時：確定是按住（不是短按），可為 NULL
    int battery;                     // 電量 %（-1 = 不知道），伺服器用來讓她說「有點累」
    bool charging;                   // 插著充電線
    int story;                       // 剛在設定裡切了劇情模式：0/1 告訴伺服器；-1 = 沒切（照伺服器記的）
    const uint8_t *test_clip;        // 自動測試：用這段預錄的聲音（16kHz μ-law）代替麥克風，放完就當放開按鍵；平常是 NULL
    size_t test_clip_len;
    char *error;                     // 失敗原因（給畫面顯示）
    size_t error_cap;
} chat_relay_io_t;

// 回傳 ESP_ERR_NOT_FOUND：自動模式一直沒聽到人講話（沒有送出）。
esp_err_t chat_relay_talk(const chat_relay_io_t *io);

// 待機時定期呼叫（約每 20 秒）：送個小請求讓 HTTPS 連線保持熱著，下次對話不用重新握手。
// 超過 idle_limit_s 秒沒對話就放掉連線省電。正在對話時會直接略過。
// force = true：剛開機或螢幕剛被叫醒，不管閒置多久都先把連線建好（使用者可能馬上要講話）。
void chat_relay_keep_warm(int idle_limit_s, bool force);

// 螢幕關掉時呼叫：常開連線馬上關掉省電（下次按鍵再連）。
// 接著電腦（呼叫器）時不關，force = true（要休眠了）才關。
void chat_relay_idle_close(bool force);

// v0.0.59 呼叫器：伺服器說有接電腦（要一直保持連線）；有通知等著說；連線上有東西還沒讀
bool chat_relay_pager(void);
bool chat_relay_notice(void);
void chat_relay_notice_clear(void);
bool chat_relay_has_data(void);

// 整個釋放連線用的記憶體（設定 Wi-Fi 前呼叫，那時記憶體最吃緊）。
void chat_relay_release(void);

// 上傳系統紀錄到伺服器（遠端除錯用）；正在對話時會直接放棄（回傳 ESP_ERR_TIMEOUT）。
esp_err_t chat_relay_upload_log(const char *device_id, const char *text, int len);

// 常開連線一連上，伺服器會先送目前的好感度 "<分數>,<保底>,<劇情模式>"（只讀，不會抽當天的心情）：開機就能畫出愛心
void chat_relay_set_aff_cb(void (*cb)(const char *score_floor_mode));

// v33 冒險：走常開連線送一個請求（{"t":"g",...} 讀狀態／{"t":"ga",...} 做動作），收回伺服器排好的文字。
// 成功時 *out 是 malloc 的字串（呼叫端 free）。正在對話時回 ESP_ERR_TIMEOUT（等一下再試）。
esp_err_t chat_relay_game(const char *json, char **out, size_t *out_len);

// v33 冒險：下載美術包（{"t":"gart"}），每收到一段就呼叫 cb；cb 回 false 就中止。
esp_err_t chat_relay_game_art(bool (*cb)(const uint8_t *data, int len, void *arg), void *arg);
