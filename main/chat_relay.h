// main/chat_relay.h —— 跟 Cloudflare Worker（passport-relay）對話：邊錄邊傳，收回文字與語音。
#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>

typedef struct {
    const char *device_id;
    volatile bool *holding;          // OK 鍵還按著 = 繼續錄
    void (*on_seconds)(int sec);     // 錄音秒數更新
    void (*on_thinking)(void);       // 錄完、等回答
    void (*on_text)(const char *t);  // 收到回答文字
    void (*on_speaking)(void);       // 開始播放語音
    void (*on_level)(int level);     // 播放中的音量 0～100（給嘴巴動畫），可為 NULL
    char *error;                     // 失敗原因（給畫面顯示）
    size_t error_cap;
} chat_relay_io_t;

esp_err_t chat_relay_talk(const chat_relay_io_t *io);
