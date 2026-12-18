// main/adv_art.h —— v33 冒險美術包（XAP1）：存在快閃記憶體的 game 分割區，畫的時候直接從快閃讀（不佔 RAM）。
// 格式見 tools/passport-relay/tools/make_badge_pack.mjs（網頁版同一份 art.json 轉出來的）。
#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ADV_NONE (-32768)   // 參數「沒有設定」

typedef struct {
    int w, h;              // 整張圖的寬高（0 = 沒圖，只有參數）
    int npal;              // 調色盤色數（第 0 色透明）
    int nmeta;
    const uint16_t *pal;   // RGB565
    const int16_t *meta;
    const uint8_t *pix;    // w×h 個索引
} adv_img_t;

// 開機時呼叫一次：找分割區、檢查檔頭（不讀整包）
esp_err_t adv_art_init(void);
// 目前快閃裡那包的版本代號（檔頭的 CRC）；0 = 沒有或壞掉
uint32_t adv_art_crc(void);
uint32_t adv_art_len(void);
// 冒險畫面打開時對映到記憶體位址（關掉時 unmap，把位址空間還回去）
bool adv_art_map(void);
void adv_art_unmap(void);
// 找一項（沒有 → false）
bool adv_art_get(const char *key, adv_img_t *out);
// 參數第 i 個（超出範圍或 NONE → d）
int adv_meta(const adv_img_t *im, int i, int d);

// 下載新的一包：begin 先擦掉需要的範圍，write 照順序寫，end 檢查 CRC 後才寫檔頭（中途斷掉＝沒有美術包，不會用到壞的）
esp_err_t adv_art_dl_begin(uint32_t len);
esp_err_t adv_art_dl_write(const uint8_t *data, int len);
esp_err_t adv_art_dl_end(void);
// 分割區大小（下載前先看放不放得下）
uint32_t adv_art_capacity(void);

// 電腦上測試用：直接給一塊記憶體當美術包
void adv_art_use_mem(const uint8_t *buf, uint32_t len);
