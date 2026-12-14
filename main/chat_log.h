// main/chat_log.h —— 把系統紀錄（ESP_LOG）另外存一份在記憶體環形緩衝，方便遠端除錯。
//
// - 紀錄照樣從 USB 輸出，只是多存一份最近的約 3KB。
// - 緩衝放在 RTC 記憶體：當機、看門狗重開機後還在（拔電才會清掉），
//   開機時會補一行「上次為什麼重開機」。
// - 連上網後由 chat_app 定期把「還沒上傳的部分」送到伺服器；
//   設定 Wi-Fi 時也能用手機打開 http://192.168.4.1/log 直接看。
#pragma once

#include <stdbool.h>
#include <stddef.h>

void chat_log_init(void);

// 複製整個緩衝（由舊到新）到 out，回傳長度（不含結尾 0）
size_t chat_log_copy_all(char *out, size_t cap);

// 複製「上次標記之後新增的部分」，回傳長度；*mark 設成這次的位置，上傳成功後呼叫 chat_log_mark_sent(*mark)
size_t chat_log_copy_new(char *out, size_t cap, unsigned *mark);
void chat_log_mark_sent(unsigned mark);
unsigned chat_log_pending(void);   // 還沒上傳的 byte 數

// 直接把一行字存進緩衝（不經過 ESP_LOG；給記憶體配置失敗的回呼用，那裡不能用一般的 log）
void chat_log_raw(const char *line);

// 這次為什麼開機（power on、CRASH、BROWNOUT…）
const char *chat_log_reset_name(void);
// 上一次開機最後約 3KB 的紀錄（沒有就回傳 NULL）；拿走後由呼叫的人 free，上傳失敗就還回來
char *chat_log_take_prev(void);
void chat_log_give_back_prev(char *p);
bool chat_log_has_prev(void);
