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
// v0.0.59：這台工牌自己的鑰匙（64 個十六進位字）。第一次用時隨機產生、存起來；一般刷機不會不見
void chat_net_badge_key(char out[65]);

// 自動連線時回報「連線到 XXX…」之類的進度（可為 NULL）。
void chat_net_set_status_cb(chat_net_status_cb_t cb);

// 記住一組 Wi-Fi（放到最前面，下次開機先連它）。給 USB 自動測試用。
void chat_net_save_network(const char *ssid, const char *pass);
void chat_net_forget_network(const char *ssid);
int chat_net_saved_names(char names[][33], int max);   // 已記住的網路名稱（不含密碼）
int chat_net_saved_max(void);

// 是否至少記住一組 Wi-Fi。
bool chat_net_has_credentials(void);

// 掃描附近網路，連上已儲存且訊號最強的一組（每組最多等 timeout_ms）。
// 之後斷線會自動重連；附近沒有已知網路時，背景每 15 秒重新掃描。
esp_err_t chat_net_connect(int timeout_ms);
bool chat_net_connected(void);
int chat_net_rssi(void);   // 目前連線的訊號強度（dBm）；沒連上回傳 -127
int chat_net_rssi_last(void);   // 最近一次讀到的訊號（不再問驅動；掉線後仍是掉線前的值）
unsigned chat_net_drop_count(void);   // 開機後連上又掉線的次數

// 斷線紀錄要附上的畫面狀態：回傳 螢幕(0 亮、1 暗、2 關) | 插著線 << 2。
typedef int (*chat_net_ctx_cb_t)(void);
void chat_net_set_ctx_cb(chat_net_ctx_cb_t cb);

// Wi-Fi 省電：deep = true 時改成深度省電（連線保持，喚醒不用重連）；false 回到平常的輕度省電。
void chat_net_power_save_deep(bool deep);
// 跟伺服器來回時關掉省電（on = true），做完再打開（回到上面設定的深度或輕度）。
void chat_net_radio_fast(bool on);

// 開熱點 + 設定網頁，直到使用者選好網路並成功連上才返回（成功的網路會被記住）。
// ap_name 輸出熱點名稱（給畫面顯示），status 回報進度。
esp_err_t chat_net_run_setup(char *ap_name, size_t ap_cap,
                             void (*on_ready)(const char *ap_name),
                             chat_net_status_cb_t on_status);

// 設定模式中取消（有已儲存的網路才有效），chat_net_run_setup 會回傳 ESP_ERR_TIMEOUT。
void chat_net_cancel_setup(void);
