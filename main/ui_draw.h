// main/ui_draw.h —— v0.0.57：直接在 LVGL 圖層上畫東西的小工具（設定選單、訊息、命盤共用）。
// 整頁只用一個物件，不為每個字、每條線建立物件，省很多記憶體。座標跟網頁版的 240×320 一樣。
#pragma once

#include "lvgl.h"
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    lv_layer_t *l;
    const lv_font_t *f;    // 中文像素字
    const lv_font_t *en;   // 英數字
    uint32_t bg, card, ink, dim, line, frame, rec, sel_ink;
} ud_t;

typedef void (*ud_page_t)(ud_t *u);

void ud_rect(ud_t *u, int x, int y, int w, int h, uint32_t c);
void ud_line(ud_t *u, int x0, int y0, int x1, int y1, uint32_t c);
void ud_circle(ud_t *u, int cx, int cy, int r, uint32_t c);
int ud_w(ud_t *u, const char *s);
// 回傳畫完的右邊 x。s 不用一直留著（會複製）
int ud_text(ud_t *u, int x, int y, const char *s, uint32_t c);
void ud_bold(ud_t *u, int x, int y, const char *s, uint32_t c);
void ud_right(ud_t *u, int r, int y, const char *s, uint32_t c);
void ud_center(ud_t *u, int cx, int y, const char *s, uint32_t c);
void ud_wrap(ud_t *u, int x, int y, int w, const char *s, uint32_t c);
void ud_chip(ud_t *u, int x, int y, int w, int h, int k, uint32_t c);        // 左上、右下切角的實心框
void ud_chip_line(ud_t *u, int x, int y, int w, int h, int k, uint32_t c);
void ud_brackets(ud_t *u, int x, int y, int w, int h, int n, uint32_t c);    // 四角括號
void ud_pix(ud_t *u, int x, int y, const char *const *rows, int n, uint32_t c);
void ud_header(ud_t *u, const char *title, const char *right);
void ud_footer(ud_t *u, const char *const *kv, int n);                       // {鍵, 說明, 鍵, 說明…}
