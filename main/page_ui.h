// main/page_ui.h —— v0.0.58：日記、Podcast 清單、播放器（伺服器排好文字，這裡只負責畫和選）。
// 跟命盤共用同一條資料線：chart_ui_feed 收到的第一個字是 D、K、P 就交給這裡。
#pragma once

#include "ui_draw.h"
#include <stdbool.h>
#include <stddef.h>

// raw 要一直有效到 page_ui_free；看得懂才回 true
bool page_ui_parse(char *raw);
void page_ui_free(void);
bool page_ui_active(void);
bool page_ui_player(void);            // 現在是播放器
void page_ui_move(int d);
void page_ui_question(char *out, size_t cap);
void page_ui_draw(ud_t *u);

// v0.0.59 語音輸入：伺服器送一次「W\t電腦名稱」進入，之後畫面都由這裡管，直到 page_ui_typing_end
bool page_ui_typing(void);
void page_ui_typing_text(const char *status, const char *text);   // NULL＝不變。要先鎖住畫面
void page_ui_typing_end(void);

void page_ui_play_state(int st);      // 0 暫停、1 播放中、2 播完了
void page_ui_play_ms(int ms);         // 這一次已經播了多久（從起點算）
void page_ui_level(int lv);           // 音量 0～100，給波形
void page_ui_volume(int pct);
