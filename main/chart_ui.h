// main/chart_ui.h —— v0.0.57 命盤三頁：今日運勢、西洋星盤、紫微十二宮（伺服器排好文字，這裡只負責畫）。
#pragma once

#include "ui_draw.h"
#include <stdbool.h>
#include <stddef.h>

// 收伺服器送來的命盤資料（一段一段接起來）；data = NULL 清掉
void chart_ui_feed(const char *data, int len);
// 這一輪收完了：看得懂就回 true，可以打開畫面
bool chart_ui_ready(void);
void chart_ui_free(void);
// 按鍵：d = -1 上、+1 下（紫微頁先換宮位，到底才換頁）
void chart_ui_move(int d);
// 「聽她說」要問的話
void chart_ui_question(char *out, size_t cap);
void chart_ui_draw(ud_t *u);
