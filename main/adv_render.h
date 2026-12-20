// main/adv_render.h —— v33 工牌冒險：戰鬥畫面的模擬和繪圖（照網頁版 web/game.html 移植）。
// 畫在一張 120×112 的小畫布（RGB565，約 27 KB，只有冒險畫面打開時才配置），
// 背景用一半解析度畫在同一張畫布上，顯示時放大兩倍、加掃描線（adv_ui.c 的自訂解碼器）。
// 這個檔案不碰 LVGL，電腦上也能編譯測試（-DADV_HOST）。
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ADV_SW 120
#define ADV_SH 112

typedef struct {
    char k[16];
    char n[40];
    uint8_t rc;
} adv_mob_t;

typedef struct {
    char id[4];
    int cd;
} adv_sk_t;

// 伺服器 gameBadge 的 b / x / m / y / w 幾行解出來的東西
typedef struct {
    int g, bg, city;
    char boss_k[16];
    int elite_pm, inf_pm, rage_pm;   // 千分比
    int aps100, crit, tk100, taken_pm, vehpct;
    int hitdmg, cdmg, hpmax;          // v36 飄字傷害：一下普攻打多少、爆擊倍率%、晞亞血量上限（舊伺服器沒送 = 0）
    int nmob;
    adv_mob_t mob[8];
    int util, nsk;
    adv_sk_t sk[6];
    char wl[3][16];   // 0 主武器、1 近戰、2 無人機的外觀代號（空字串 = 沒裝）
    int wr[3];        // 稀有度 0~4
} adv_world_t;

typedef struct {
    float enemy_hp, hero_hp;
    bool boss, rage, dead;
    int mob;          // world.mob 的第幾隻（BOSS 時 -1）
    int prefix;       // 0 一般、1 感染的、2 精英
} adv_info_t;


bool adv_render_open(void);     // 配置畫布（約 29 KB）；失敗 → false
void adv_render_close(void);
bool adv_render_is_open(void);
size_t adv_render_ctx_size(void);   // 打開時配置多少 RAM
// 套用新的狀態；first = 第一次或關卡換了（會換一隻新怪）
void adv_render_world(const adv_world_t *w, bool new_mob);
// BOSS 戰演出（伺服器算好結果）
void adv_render_boss(bool win, int left_pm, int dur_ms, const char *kind);
bool adv_render_in_boss(void);
// BOSS 戰演完 1.3 秒後回傳 true 一次（UI 這時再套用新狀態）
bool adv_render_boss_finished(void);
void adv_render_step(float dt);
void adv_render_draw(void);
const uint16_t *adv_render_px(void);
int adv_render_shake(void);     // 顯示時整張往左右偏幾格（大畫面像素）
void adv_render_info(adv_info_t *out);
// v36：飄字傷害數字（畫在戰鬥小畫布上，跟網頁一樣）開／關
void adv_render_set_nums(bool on);
// v36：現在這隻敵人的小圖示（等比縮進 s×s，透明的地方 a = 0）；沒有敵人圖 → false
bool adv_render_enemy_icon(uint16_t *px, uint8_t *a, int s);
// 敵人換了沒（換了數字就會變；小圖示要重做）
uint32_t adv_render_enemy_sig(void);
// 美術包換了（下載完）：重新找圖
void adv_render_art_changed(void);
