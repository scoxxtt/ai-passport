// main/chat_net.h —— Wi-Fi 連線與「手機開網頁設定 Wi-Fi」（SoftAP 配網）。
#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>

typedef void (*chat_net_status_cb_t)(const char *status);

// NVS、網路介面、Wi-Fi 驅動初始化（只呼叫一次）。
esp_err_t chat_net_init(void);

// 工牌 ID：Wi-Fi MAC 的 12 位小寫十六進位，例如 "a1b2c3d4e5f6"。
void chat_net_device_id(char *out, size_t cap);

// 是否已經存過家裡的 Wi-Fi。
bool chat_net_has_credentials(void);

// 用已存的帳密連線，等到拿到 IP 或逾時。之後斷線會自動重連。
esp_err_t chat_net_connect(int timeout_ms);
bool chat_net_connected(void);

// 開熱點 + 設定網頁，直到使用者存好並成功連上 Wi-Fi 才返回。
// ap_name 輸出熱點名稱（給畫面顯示），status 回報進度。
esp_err_t chat_net_run_setup(char *ap_name, size_t ap_cap,
                             void (*on_ready)(const char *ap_name),
                             chat_net_status_cb_t on_status);
