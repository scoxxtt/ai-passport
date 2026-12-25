// main/chat_app.c —— AI 對講工牌主程式。
//
// 按鍵：
//   確認鍵  按住說話模式：按住說話，放開送出
//           按一下開始模式：按一下開始聊天（會自己判斷說完、回答完再繼續聽），再按一下結束
//   上 / 下 調整音量
//   上（按住 2 秒）  關螢幕待命（按任意鍵叫醒）
//   下（按住 2 秒）  打開設定選單（選單裡：上下移動、確認鍵切換）
//   上下上下（2 秒內快按）  待機時播隱藏表情（音量一加一減，最後不變）
//     三個鍵共用一個類比腳位，上鍵是 0Ω，同時按上下只讀得到上鍵，所以不能用「一起按」。
// 電源鍵是硬體開關（按住約 2 秒關機），程式讀不到。
//
// 省電：沒動作一段時間先把螢幕調暗、再關掉；再久一點就進入深度睡眠（按任意鍵喚醒＝重新開機）。
// 螢幕關掉時按的第一下只會把螢幕叫醒，不會觸發功能。
//
// 按鍵回呼跑在 esp_timer task，只設旗標、丟事件；錄音、連網、休眠都在 app task。
#include "bsp_audio.h"
#include "bsp_battery.h"
#include "bsp_button.h"
#include "bsp_display.h"
#include "bsp_i2c.h"
#include "bsp_pins.h"
#include "chat_log.h"
#include "chat_net.h"
#include "chat_relay.h"
#include "chat_settings.h"
#include "chat_ui.h"
#include "chart_ui.h"
#include "page_ui.h"
#include "adv_art.h"
#include "adv_ui.h"
#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "esp_heap_caps.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "hal/usb_serial_jtag_ll.h"
#include "driver/usb_serial_jtag.h"

static const char *TAG = "chat_app";

#define FW_VERSION        "0.0.59"
#define TEXT_FIX_CAP      1100
#define MENU_HOLD_MS      2000    // 下鍵按住多久打開選單
#define MENU_TIMEOUT_US   (30LL * 1000 * 1000)
#define DIM_PCT           5       // 變暗時的亮度：跟選單最暗的 5% 一樣（scott：變暗時都是最低亮度）
#define DIM_AFTER_S       30      // 這麼久沒動作就先變暗
#define DIM_BEFORE_OFF_S  10      // 螢幕關閉設成 30 秒時：關之前 10 秒先變暗
#define AUDIO_IDLE_US     (15LL * 1000 * 1000)   // 這麼久沒用就讓音訊晶片休息
#define OFFLINE_SETUP_MS  30000

typedef enum {
    EV_TALK,
    EV_MENU_OPEN,
    EV_MENU_UP,
    EV_MENU_DOWN,
    EV_MENU_OK,
    EV_SCREEN_OFF,
    EV_WARM,          // 螢幕剛被叫醒：馬上預熱連線（app task 收到就會跑 bg_check）
    EV_EGG,           // 上下上下快按：隱藏表情
    EV_TEST,          // USB 下指令：自動測試（用預錄的問題連問幾輪）
    EV_ADV,           // 按住上鍵 2 秒：進冒險畫面
    EV_ADV_NET,       // 冒險畫面有動作要送：叫醒 app task
    EV_ADV_BRIGHT,    // v36 冒險設定換了亮度：套用並存檔
    EV_ADV_SAVE,      // v36 冒險設定換了：存檔
    EV_CHART_UP,      // v0.0.57 命盤頁：上／下／聽她說／離開
    EV_CHART_DOWN,
    EV_CHART_OK,
    EV_CHART_CLOSE,
} app_event_t;

typedef enum { VOL_UP, VOL_DOWN, VOL_CHART } vol_event_t;   // VOL_CHART：命盤頁按了下鍵，看是按一下還是按住

static QueueHandle_t s_queue;
static QueueHandle_t s_vol_queue;   // 音量鍵另外處理，對講中也能調
static volatile bool s_holding;     // 按住模式：OK 按著；自動模式：對話進行中
static unsigned s_drops_sent;   // 已經叫紀錄快送的掉線次數
static volatile bool s_log_urgent = true;   // 有新錯誤：紀錄盡快上傳
static int64_t s_last_log_us;
static volatile bool s_talk_pending;        // 對話收尾時又按了確認鍵
static volatile bool s_answering;           // 錄完了、正在等回答或播回答
static volatile bool s_interrupt;           // 回答中按了確認鍵：停掉這次回答
static volatile int64_t s_intr_us;          // 打斷的時間（量「打斷後多久開始錄音、多久聽到下一句」）
static volatile bool s_intr_rec_logged;
static void interrupt_now(void)
{
    s_intr_us = esp_timer_get_time();
    s_intr_rec_logged = false;
    s_interrupt = true;
}
static volatile bool s_warm_force;          // 剛開機／螢幕剛被叫醒：不等 20 秒，馬上預熱連線
static volatile bool s_busy;
static volatile bool s_wake_guard;   // 剛從休眠醒來，叫醒的按鍵還沒放開        // 正在對話 / 設定 Wi-Fi
static volatile bool s_down_held;
static volatile bool s_up_held;
static volatile bool s_combo;        // 舊的「上下一起按」旗標：硬體讀不到同時按，現在不會變 true
#define EGG_SEQ_US 2000000           // 上下上下要在 2 秒內按完
static uint8_t s_egg_k[4];           // 最近四下音量鍵（1=上 2=下）
static int64_t s_egg_t[4];
static volatile bool s_menu_open;
static volatile bool s_chart_open;   // 命盤頁開著
static int64_t s_chart_used_us;
// v0.0.58 播放 Podcast
static volatile bool s_playing;       // 正在播（播放器畫面）
static volatile bool s_play_leave;    // 按住下鍵：停掉、回對話
static volatile bool s_play_dark;     // 播著、螢幕關了
static volatile bool s_ok_held;
static int s_play_ms, s_play_draw_ms;
// v0.0.59
static volatile bool s_probe;         // 播放器裡按下確認鍵：先錄，放開才知道是短按（暫停／繼續）還是要說話
static volatile bool s_notice_cut;    // 播到一半被呼叫器打斷：說完接著播
static bool s_pc;                     // 這一輪是語音輸入到電腦
#define PLAY_DARK_US (60LL * 1000 * 1000)
#define CHART_TIMEOUT_US (90LL * 1000 * 1000)
static volatile bool s_in_setup_ui;
static volatile bool s_going_to_sleep;
static volatile int64_t s_last_input_us;   // 最後一次按鍵或對話的時間
static char s_id[16];
static int s_volume = 70;
static SemaphoreHandle_t s_audio_lock;     // 音訊晶片休眠／喚醒／音量要排隊
static bool s_audio_asleep;
static int64_t s_audio_used_us;
static volatile int s_bat_now = -1;       // 最新電量 %（送給伺服器）
static volatile bool s_charging;           // 電池電壓在上升（插著充電線）
static volatile bool s_manual_off;         // 使用者自己按掉螢幕（插著線也不自動點亮）

// ---- USB 自動測試（電腦上的 Claude Code 從 USB 下指令）----
extern const uint8_t q01_s[] asm("_binary_q01_ulaw_start");
extern const uint8_t q01_e[] asm("_binary_q01_ulaw_end");
extern const uint8_t q02_s[] asm("_binary_q02_ulaw_start");
extern const uint8_t q02_e[] asm("_binary_q02_ulaw_end");
extern const uint8_t q03_s[] asm("_binary_q03_ulaw_start");
extern const uint8_t q03_e[] asm("_binary_q03_ulaw_end");
extern const uint8_t q04_s[] asm("_binary_q04_ulaw_start");
extern const uint8_t q04_e[] asm("_binary_q04_ulaw_end");
extern const uint8_t q05_s[] asm("_binary_q05_ulaw_start");
extern const uint8_t q05_e[] asm("_binary_q05_ulaw_end");
extern const uint8_t q06_s[] asm("_binary_q06_ulaw_start");
extern const uint8_t q06_e[] asm("_binary_q06_ulaw_end");
extern const uint8_t q07_s[] asm("_binary_q07_ulaw_start");
extern const uint8_t q07_e[] asm("_binary_q07_ulaw_end");
extern const uint8_t q08_s[] asm("_binary_q08_ulaw_start");
extern const uint8_t q08_e[] asm("_binary_q08_ulaw_end");
extern const uint8_t q09_s[] asm("_binary_q09_ulaw_start");
extern const uint8_t q09_e[] asm("_binary_q09_ulaw_end");
extern const uint8_t q10_s[] asm("_binary_q10_ulaw_start");
extern const uint8_t q10_e[] asm("_binary_q10_ulaw_end");
// 10 題預錄問題（assets/test/q01..q10.ulaw），每輪輪流問
static const uint8_t *const s_test_q[10][2] = {
    {q01_s, q01_e},
    {q02_s, q02_e},
    {q03_s, q03_e},
    {q04_s, q04_e},
    {q05_s, q05_e},
    {q06_s, q06_e},
    {q07_s, q07_e},
    {q08_s, q08_e},
    {q09_s, q09_e},
    {q10_s, q10_e},
};
#define TEST_Q_COUNT 10
static volatile int s_test_rounds;      // 要跑幾輪
static volatile bool s_test_stop;       // 收到 ppt stop
static volatile bool s_test_loud;       // ppt test <n> loud：測試時照常出聲（預設靜音）
static volatile bool s_test_reconn;     // ppt test <n> reconnect：每題先關掉連線再重連
static int s_test_clip = -1;            // 這一輪用第幾題預錄聲音代替麥克風（-1 = 用麥克風）
static char s_last_err[96];             // 上一輪失敗原因（測試紀錄用）

// ---- 螢幕亮度（esp_timer task 和 app task 都會呼叫，只動背光，不碰 LVGL）----
typedef enum { SCR_ON, SCR_DIM, SCR_OFF } screen_t;
static volatile screen_t s_screen = SCR_ON;

static bool on_cable_now(void);

static void screen_set(screen_t st)
{
    s_screen = st;
    bsp_display_backlight(st == SCR_ON ? settings_brightness_pct() : st == SCR_DIM ? DIM_PCT : 0);
    // 用電池、螢幕變暗或關掉：Wi-Fi 改深度省電（插著線不省，讓電腦測試照常跑）
    chat_net_power_save_deep(st != SCR_ON && !on_cable_now());
    if (st == SCR_OFF) chat_relay_idle_close(false);   // 螢幕關了：常開連線先關掉省電，按鍵叫醒再連
    adv_ui_screen(st != SCR_OFF);                 // 冒險畫面：螢幕關著就不畫
}

static void touch_activity(void)
{
    s_last_input_us = esp_timer_get_time();
    s_manual_off = false;
    if (s_screen != SCR_ON) screen_set(SCR_ON);
}

// ---- 按鍵 ----
static void send_ev(app_event_t e)
{
    if (s_queue) xQueueSend(s_queue, &e, 0);
}

static void adv_wake(void)
{
    send_ev(EV_ADV_NET);
}
// v36：冒險設定（長按下鍵）要這邊做的事。在 LVGL 計時器裡被叫，只丟事件
static void adv_cmd(int c)
{
    send_ev(c == 1 ? EV_SCREEN_OFF : c == 2 ? EV_ADV_BRIGHT : EV_ADV_SAVE);
}

static void on_key(bsp_btn_t btn, bsp_btn_ev_t ev, void *user)
{
    (void)user;
    if (s_going_to_sleep) return;
    if (s_wake_guard) {   // 叫醒用的那一下不算：等放開之後才開始處理按鍵
        if (ev == BSP_BTN_RELEASE || esp_timer_get_time() > 3000000) s_wake_guard = false;
        return;
    }
    if (ev == BSP_BTN_PRESS) chat_ui_any_key();   // 任何鍵都會停掉一直循環的隱藏表情
    if (btn == BSP_BTN_DOWN) {
        if (ev == BSP_BTN_PRESS) s_down_held = true;
        else if (ev == BSP_BTN_RELEASE) s_down_held = false;
    }
    if (btn == BSP_BTN_UP) {
        if (ev == BSP_BTN_PRESS) s_up_held = true;
        else if (ev == BSP_BTN_RELEASE) s_up_held = false;
    }
    if (btn == BSP_BTN_OK) {
        if (ev == BSP_BTN_PRESS) s_ok_held = true;
        else if (ev == BSP_BTN_RELEASE) s_ok_held = false;
    }
    if (!s_up_held && !s_down_held) s_combo = false;
    if (s_play_dark && ev == BSP_BTN_PRESS) {   // 播著、螢幕關了：這一下只把螢幕打開，聲音不停
        s_play_dark = false;
        touch_activity();
        screen_set(SCR_ON);
        return;
    }
    if (ev == BSP_BTN_PRESS) {
        bool was_off = s_screen == SCR_OFF;
        touch_activity();
        if (was_off) {         // 螢幕關著：這一下只負責叫醒，順便先把連線建好
            s_warm_force = true;
            send_ev(EV_WARM);
            return;
        }
    }

    // 冒險畫面：三個鍵都給冒險（不調音量、不說話；按住上鍵 2 秒回對話由冒險畫面自己處理）
    if (adv_ui_active()) {
        if (ev == BSP_BTN_PRESS || ev == BSP_BTN_RELEASE)
            adv_ui_key(btn == BSP_BTN_UP ? 0 : btn == BSP_BTN_OK ? 1 : 2, ev == BSP_BTN_PRESS);
        return;
    }

    // 設定選單打開時，三個鍵都給選單用
    if (s_menu_open) {
        if (ev != BSP_BTN_PRESS) return;
        send_ev(btn == BSP_BTN_UP ? EV_MENU_UP : btn == BSP_BTN_DOWN ? EV_MENU_DOWN : EV_MENU_OK);
        return;
    }

    if (s_probe && btn == BSP_BTN_OK && !s_answering) {
        if (ev == BSP_BTN_PRESS || ev == BSP_BTN_RELEASE) s_holding = ev == BSP_BTN_PRESS;
        return;
    }
    // 語音輸入：按住確認說話、短按送出、按住下鍵離開
    if (page_ui_typing()) {
        if (btn == BSP_BTN_OK && ev == BSP_BTN_PRESS) {
            s_holding = true;
            if (!s_busy) send_ev(EV_TALK);
            else { s_talk_pending = true; if (s_answering) interrupt_now(); }
        } else if (btn == BSP_BTN_OK && ev == BSP_BTN_RELEASE) {
            s_holding = false;
            if (s_busy) s_talk_pending = false;
        } else if (btn == BSP_BTN_DOWN && ev == BSP_BTN_PRESS && !s_busy) {
            vol_event_t v = VOL_CHART;
            if (s_vol_queue) xQueueSend(s_vol_queue, &v, 0);
        }
        return;
    }

    // 命盤頁：上下換頁／換宮位，確認＝叫晞亞講，按住下鍵 2 秒離開
    if (s_chart_open) {
        if (ev != BSP_BTN_PRESS) return;
        if (page_ui_player() && btn != BSP_BTN_OK) {   // 播放器（暫停中）：上下鍵是音量
            vol_event_t v = btn == BSP_BTN_UP ? VOL_UP : VOL_DOWN;
            if (s_vol_queue) xQueueSend(s_vol_queue, &v, 0);
            return;
        }
        if (btn == BSP_BTN_DOWN) {
            vol_event_t v = VOL_CHART;
            if (s_vol_queue) xQueueSend(s_vol_queue, &v, 0);
        } else {
            send_ev(btn == BSP_BTN_UP ? EV_CHART_UP : EV_CHART_OK);
        }
        return;
    }

    if (btn == BSP_BTN_OK) {
        if (s_playing) {   // 播著：按一下暫停（按住就接著說話，見 do_talk 最後）
            if (ev == BSP_BTN_PRESS) interrupt_now();
            return;
        }
        if (ev == BSP_BTN_PRESS) chat_ui_poke();   // 按確認鍵：叫出對話框
        if (s_in_setup_ui) {   // Wi-Fi 設定頁：按確認鍵返回（有已儲存的網路才有效）
            if (ev == BSP_BTN_PRESS) chat_net_cancel_setup();
            return;
        }
        if (settings_tap_mode()) {
            if (ev != BSP_BTN_PRESS) return;
            if (s_busy && s_answering) {
                interrupt_now();       // 回答中按一下＝打斷，馬上接著聽下一句
            } else if (s_busy) {
                s_holding = false;     // 聆聽中再按一下＝結束
            } else {
                s_holding = true;
                send_ev(EV_TALK);
            }
        } else {
            if (ev == BSP_BTN_PRESS) {
                s_holding = true;
                if (!s_busy) send_ev(EV_TALK);
                else {
                    s_talk_pending = true;    // 上一輪還沒結束：結束後馬上接著錄
                    if (s_answering) interrupt_now();   // 正在等或播回答：打斷它
                }
            } else if (ev == BSP_BTN_RELEASE) {
                s_holding = false;
                s_talk_pending = false;
            }
        }
        return;
    }
    if (ev == BSP_BTN_PRESS && !s_in_setup_ui) {
        // 記住最近四下：上下上下、2 秒內按完 → 隱藏表情
        memmove(s_egg_k, s_egg_k + 1, 3);
        memmove(s_egg_t, s_egg_t + 1, 3 * sizeof(s_egg_t[0]));
        s_egg_k[3] = btn == BSP_BTN_UP ? 1 : 2;
        s_egg_t[3] = esp_timer_get_time();
        bool egg = !s_playing && s_egg_k[0] == 1 && s_egg_k[1] == 2 && s_egg_k[2] == 1 && s_egg_k[3] == 2 &&
                   s_egg_t[3] - s_egg_t[0] < EGG_SEQ_US;
        if (egg) {   // 這一下照樣減音量：上下上下一加一減，最後音量不變
            memset(s_egg_k, 0, sizeof(s_egg_k));
            send_ev(EV_EGG);
        }
        vol_event_t v = btn == BSP_BTN_UP ? VOL_UP : VOL_DOWN;
        if (s_vol_queue) xQueueSend(s_vol_queue, &v, 0);
    }
}

// ---- 音量 ----
static void volume_load(void)
{
    nvs_handle_t h;
    if (nvs_open("chat", NVS_READONLY, &h) == ESP_OK) {
        uint8_t v;
        if (nvs_get_u8(h, "vol", &v) == ESP_OK && v <= 100) s_volume = v;
        nvs_close(h);
    }
}

static void volume_save(void)
{
    nvs_handle_t h;
    if (nvs_open("chat", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, "vol", (uint8_t)s_volume);
        nvs_commit(h);
        nvs_close(h);
    }
}

// ---- 好感度（分數在伺服器上，用晶片 ID 記；這裡只是記住最後看到的，開機就能先畫出愛心）----
static int s_aff_score = -1, s_aff_floor;
static bool s_aff_rst;   // 設定裡按了重設，還沒告訴伺服器
static bool s_story_pending;   // 設定裡切了劇情模式，還沒告訴伺服器（伺服器記的模式先不採用）

static void aff_load(void)
{
    nvs_handle_t h;
    if (nvs_open("chat", NVS_READONLY, &h) == ESP_OK) {
        int8_t v;
        uint8_t u;
        if (nvs_get_i8(h, "aff_s", &v) == ESP_OK && v >= 0 && v <= 100) s_aff_score = v;
        if (nvs_get_i8(h, "aff_f", &v) == ESP_OK && v >= 0 && v <= 100) s_aff_floor = v;
        if (nvs_get_u8(h, "aff_rst", &u) == ESP_OK) s_aff_rst = u != 0;
        if (nvs_get_u8(h, "sm_p", &u) == ESP_OK) s_story_pending = u != 0;
        nvs_close(h);
    }
}

static void aff_save(void)
{
    nvs_handle_t h;
    if (nvs_open("chat", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i8(h, "aff_s", (int8_t)s_aff_score);
        nvs_set_i8(h, "aff_f", (int8_t)s_aff_floor);
        nvs_set_u8(h, "aff_rst", s_aff_rst ? 1 : 0);
        nvs_set_u8(h, "sm_p", s_story_pending ? 1 : 0);
        nvs_commit(h);
        nvs_close(h);
    }
}

// 劇情模式（伺服器、語音、網頁都可能切換）：記進設定、畫面換顏色
static void story_apply(int on)
{
    on = on ? 1 : 0;
    if (settings_get(SET_STORY) != on) {
        settings_set(SET_STORY, on);
        settings_save();
        ESP_LOGI(TAG, "story mode %s (from server)", on ? "on" : "off");
    }
    chat_ui_set_story(on);
}

// 伺服器送來 "<表情>,<分數>,<保底>,<劇情模式>"，例如 "happy,37,30,0"
static void cb_mood(const char *m)
{
    static const char *const names[] = { "normal", "happy", "surprised", "think", "wink" };
    int mood = 0;
    for (int i = 0; i < 5; i++) {
        size_t L = strlen(names[i]);
        if (strncmp(m, names[i], L) == 0 && (m[L] == ',' || m[L] == '\0')) { mood = i; break; }
    }
    chat_ui_set_mood(mood);
    const char *c = strchr(m, ',');
    if (!c) return;
    int score = -1, floor = 0, story = -1;
    if (sscanf(c + 1, "%d,%d,%d", &score, &floor, &story) < 1 || score < 0 || score > 100) return;
    if (floor < 0 || floor > score) floor = score / 10 * 10;
    if (story == 0 || story == 1) {   // 這一輪已經把設定送過去了：照伺服器說的（可能被語音切換了）
        s_story_pending = false;
        story_apply(story);
    }
    bool was_rst = s_aff_rst;
    s_aff_rst = false;   // 伺服器回了分數：重設已經送到了
    chat_ui_set_affection(score, floor);
    if (score != s_aff_score || floor != s_aff_floor || was_rst) {
        s_aff_score = score;
        s_aff_floor = floor;
        aff_save();
    }
}

// 連上伺服器時送來的好感度 "<分數>,<保底>"（只讀）。設定裡剛按了重設、還沒送出去的話不採用
static void cb_aff_sync(const char *m)
{
    int score = -1, floor = 0, story = -1;
    if (sscanf(m, "%d,%d,%d", &score, &floor, &story) < 2 || score < 0 || score > 100) return;
    if ((story == 0 || story == 1) && !s_story_pending) story_apply(story);   // 網頁上可能切過
    if (s_aff_rst) return;
    if (floor < 0 || floor > score) floor = score / 10 * 10;
    chat_ui_set_affection(score, floor);
    if (score != s_aff_score || floor != s_aff_floor) {
        s_aff_score = score;
        s_aff_floor = floor;
        aff_save();
    }
}

static void volume_apply(int delta)
{
    s_volume += delta;
    if (s_volume > 100) s_volume = 100;
    if (s_volume < 10) s_volume = 10;
    xSemaphoreTake(s_audio_lock, portMAX_DELAY);
    bsp_audio_set_volume((uint8_t)s_volume);
    xSemaphoreGive(s_audio_lock);
    chat_ui_set_volume(s_volume);
    if (s_playing || (s_chart_open && page_ui_player())) { page_ui_volume(s_volume); chat_ui_redraw_rows(4, 26); }
}

static void volume_task(void *arg)
{
    (void)arg;
    vol_event_t e;
    for (;;) {
        if (xQueueReceive(s_vol_queue, &e, portMAX_DELAY) != pdTRUE) continue;
        if (e == VOL_CHART) {
            int held = 0;
            while (s_down_held && held < MENU_HOLD_MS) { vTaskDelay(pdMS_TO_TICKS(50)); held += 50; }
            send_ev(held >= MENU_HOLD_MS ? EV_CHART_CLOSE : EV_CHART_DOWN);
            continue;
        }
        int before = s_volume;   // 播放器右上角也有音量
        volume_apply(e == VOL_UP ? 10 : -10);
        int delta = s_volume - before;

        // 下鍵按住 2 秒 → 設定選單；上鍵按住 2 秒 → 冒險畫面（剛剛調的音量還原）
        if (s_playing || (s_chart_open && page_ui_player())) {   // 播放器：按住下鍵 2 秒離開
            int ms = 0;
            while (e == VOL_DOWN && s_down_held && ms < MENU_HOLD_MS) { vTaskDelay(pdMS_TO_TICKS(50)); ms += 50; }
            if (e == VOL_DOWN && ms >= MENU_HOLD_MS) {
                if (delta) volume_apply(-delta);
                if (s_playing) { s_play_leave = true; interrupt_now(); } else send_ev(EV_CHART_CLOSE);
            }
        } else if (!s_busy) {
            volatile bool *held = e == VOL_DOWN ? &s_down_held : &s_up_held;
            int ms = 0;
            while (*held && !s_combo && ms < MENU_HOLD_MS) { vTaskDelay(pdMS_TO_TICKS(50)); ms += 50; }
            if (s_combo) {
                if (delta) volume_apply(-delta);
            } else if (ms >= MENU_HOLD_MS && *held && !s_busy) {
                if (delta) volume_apply(-delta);
                send_ev(e == VOL_DOWN ? EV_MENU_OPEN : EV_ADV);
            }
        }
        volume_save();
    }
}

// ---- 音訊晶片休息／喚醒（只在 app task 呼叫）----
static void audio_wake(void)
{
    xSemaphoreTake(s_audio_lock, portMAX_DELAY);
    if (s_audio_asleep) {
        bsp_audio_wake();
        bsp_audio_set_volume((uint8_t)s_volume);
        s_audio_asleep = false;
    }
    s_audio_used_us = esp_timer_get_time();
    xSemaphoreGive(s_audio_lock);
}

static void audio_idle_check(void)
{
    if (s_audio_asleep || s_busy) return;
    if (esp_timer_get_time() - s_audio_used_us < AUDIO_IDLE_US) return;
    xSemaphoreTake(s_audio_lock, portMAX_DELAY);
    if (bsp_audio_sleep() == ESP_OK) s_audio_asleep = true;
    xSemaphoreGive(s_audio_lock);
}

// ---- 對講 ----
static void typing_show(const char *status, const char *text)
{
    if (!bsp_lvgl_lock(1000)) return;
    page_ui_typing_text(status, text);
    bsp_lvgl_unlock();
    chat_ui_redraw_rows(30, 296);
}
// 語音輸入時，狀態寫在那一頁上，不動後面的對話畫面
static void talk_state(chat_ui_state_t st, const char *t)
{
    if (page_ui_typing()) typing_show(t, NULL);
    else chat_ui_set_state(st, t);
}
static void cb_seconds(int sec)
{
    if (s_intr_us && !s_intr_rec_logged) {
        s_intr_rec_logged = true;
        ESP_LOGI(TAG, "dev: interrupt -> recording %d ms", (int)((esp_timer_get_time() - s_intr_us) / 1000));
    }
    char buf[64];
    if (settings_tap_mode() && !page_ui_typing()) snprintf(buf, sizeof(buf), "聆聽中 %d 秒", sec);
    else snprintf(buf, sizeof(buf), "錄音中 %d 秒", sec);
    talk_state(CHAT_UI_RECORDING, buf);
}
static void cb_connecting(void) { talk_state(CHAT_UI_THINKING, "連線中，等一下再說"); }
static void cb_recorded(void) { talk_state(CHAT_UI_THINKING, "傳送中…"); }
static void cb_thinking(void)
{
    if (s_probe) { s_probe = false; chart_ui_free(); }   // 確定是說話：播放器的資料可以丟了
    s_answering = true;
    talk_state(CHAT_UI_THINKING, s_pc ? "聽寫中…" : "思考中…");
}
static void cb_held(void)   // 播放器：按住超過 0.35 秒，換成對話畫面（聲音從按下就開始錄了）
{
    if (!s_probe) return;
    s_chart_open = false;
    chat_ui_show_main();
    chat_ui_set_wifi(chat_net_connected());
    chat_ui_set_volume(s_volume);
    chat_ui_set_state(CHAT_UI_RECORDING, "錄音中 1 秒");
}
static char *s_test_ans;                // 自動測試時記下最後的回答文字（測試期間才配置）
static bool s_text_spoke;               // 語音關掉時：回答文字一出來就當作「開始回答」（打字照正常速度跑）
static void cb_speaking(void);
static void cb_text(const char *t)
{
    if (page_ui_typing()) {   // 第一行是狀態，後面是打進去的字
        const char *nl = strchr(t, '\n');
        char st[64];
        if (!t[0]) return;
        snprintf(st, sizeof(st), "%.*s", nl ? (int)(nl - t) : (int)strlen(t), t);
        static char fx[TEXT_FIX_CAP];
        if (nl && nl[1]) chat_ui_fix_text(nl + 1, fx, sizeof(fx));
        typing_show(st, nl && nl[1] ? fx : NULL);
        return;
    }
    if (!settings_speak() && !s_text_spoke) {
        const char *nl = strchr(t, '\n');
        if (strncmp(t, "你問：", strlen("你問：")) != 0 || (nl && nl[1])) {
            s_text_spoke = true;
            cb_speaking();
        }
    }
    chat_ui_set_answer(t);
    if (s_test_ans) snprintf(s_test_ans, 1024, "%s", t);
}
static volatile bool s_test_intr;       // ppt test <n> interrupt：每題回答開始 1.2 秒後自動打斷，馬上問下一題
static esp_timer_handle_t s_test_intr_timer;
static void test_intr_fire(void *arg) { (void)arg; if (s_answering) interrupt_now(); }
static void cb_speaking(void)
{
    if (chart_ui_ready() && page_ui_player()) {   // v0.0.58：這一輪是 Podcast，換成播放器
        s_answering = true;
        s_intr_us = 0;
        s_play_ms = s_play_draw_ms = 0;
        s_play_leave = false;
        s_last_input_us = esp_timer_get_time();
        page_ui_volume(s_volume);
        page_ui_play_state(1);
        s_playing = true;
        chat_ui_show_chart();
        return;
    }
    s_answering = true;
    if (s_intr_us) {   // 上一句被打斷：從按下確認鍵到聽到這一句（中間包含你講話的時間）
        ESP_LOGI(TAG, "dev: interrupt -> first audio %d ms (includes speaking)",
                 (int)((esp_timer_get_time() - s_intr_us) / 1000));
        s_intr_us = 0;
    }
    if (s_test_intr && s_test_clip >= 0) {
        if (!s_test_intr_timer) {
            const esp_timer_create_args_t a = { .callback = test_intr_fire, .name = "testintr" };
            esp_timer_create(&a, &s_test_intr_timer);
        }
        if (s_test_intr_timer) esp_timer_start_once(s_test_intr_timer, 1200 * 1000);
    }
    chat_ui_set_state(CHAT_UI_SPEAKING, "回答中");
}
static void cb_level(int lv)
{
    if (s_playing) {
        static int k, mx;
        if (lv > mx) mx = lv;
        if (++k >= 5) { page_ui_level(mx); k = 0; mx = 0; }   // 約 0.13 秒一根
        return;
    }
    chat_ui_set_level(lv);
}

// 播放器：每一小段聲音播出去就來一次（約 26 毫秒）
static void cb_played(int ms)
{
    if (!s_playing) return;
    s_play_ms = ms;
    if (chat_relay_notice() && !s_notice_cut) { s_notice_cut = true; interrupt_now(); return; }   // 呼叫器：先停下來，說完接著播
    if (s_play_dark) return;
    if (ms - s_play_draw_ms < 260) return;
    int old = s_play_draw_ms / 1000;
    s_play_draw_ms = ms;
    page_ui_play_ms(ms);
    chat_ui_redraw_rows(44, 136);
    if (ms / 1000 != old) chat_ui_redraw_rows(214, 246);
    if (esp_timer_get_time() - s_last_input_us > PLAY_DARK_US) {   // 一分鐘沒按鍵：關背光，繼續播（不走一般的關螢幕：那會關掉連線）
        s_play_dark = true;
        bsp_display_backlight(0);
    }
}

static void show_idle(void)
{
    if (!chat_net_connected()) chat_ui_set_state(CHAT_UI_OFFLINE, "Wi-Fi 斷線，重新連線中…");
    else if (settings_tap_mode()) chat_ui_set_state(CHAT_UI_IDLE, "按一下確認鍵開始聊天");
    else chat_ui_set_state(CHAT_UI_IDLE, "按住確認鍵說話");
}

// 背景自動連線的進度（「連線到 XXX…」），只在沒連線時顯示
static void on_net_status(const char *st)
{
    if (!s_busy && !chat_net_connected()) chat_ui_set_state(CHAT_UI_OFFLINE, st);
}

static void back_to_main(void);
static const char *s_ask;   // 不錄音，直接問這句（命盤頁的「聽她說」）
static esp_err_t talk_once(bool tap)
{
    char err[96] = "";
    chat_relay_io_t io = {
        .device_id = s_id,
        .holding = &s_holding,
        .stop = &s_interrupt,
        .vad = tap,
        .voice = settings_voice_id(),
        .pitch = settings_pitch(),
        .rate = settings_rate(),
        .dev = settings_dev_mode(),
        .force_edge = settings_force_edge(),
        .force_reconnect = s_test_reconn && s_test_clip >= 0,
        .on_connecting = cb_connecting,
        .on_seconds = cb_seconds,
        .on_recorded = cb_recorded,
        .on_thinking = cb_thinking,
        .on_text = cb_text,
        .on_speaking = cb_speaking,
        .on_level = cb_level,
        .on_mood = cb_mood,
        .on_chart = chart_ui_feed,
        .on_played = cb_played,
        .ask = s_ask,
        .aff_reset = s_aff_rst,
        .speak_off = !settings_speak(),
        .story = s_story_pending ? settings_get(SET_STORY) : -1,
        .battery = s_bat_now,
        .charging = s_charging,
        .error = err,
        .error_cap = sizeof(err),
        .pc = s_pc,
        .tap = s_probe || (s_pc && !s_ask),
        .on_held = cb_held,
        .test_clip = s_test_clip >= 0 ? s_test_q[s_test_clip][0] : NULL,
        .test_clip_len = s_test_clip >= 0 ? (size_t)(s_test_q[s_test_clip][1] - s_test_q[s_test_clip][0]) : 0,
    };
    s_answering = false;
    s_interrupt = false;
    s_text_spoke = false;
    if (!s_probe) chart_ui_free();   // 上一次的命盤資料
    esp_err_t r = chat_relay_talk(&io);
    if (r == ESP_ERR_INVALID_SIZE) { s_answering = false; return r; }   // 短按：什麼都沒送
    if (s_playing) {   // 停在哪記著；斷線也當成暫停，按確認鍵就接著播
        s_playing = false;
        page_ui_play_ms(s_play_ms);
        page_ui_play_state(s_interrupt || r != ESP_OK ? 0 : 2);
        if (s_play_dark) { s_play_dark = false; screen_set(SCR_ON); }
        s_answering = false;
        if (s_play_leave) { back_to_main(); chart_ui_free(); }
        return ESP_OK;
    }
    if ((r != ESP_OK || s_interrupt) && !(chart_ui_ready() && page_ui_typing())) chart_ui_free();   // 她還在講「你說」就按下去：照樣進輸入模式
    snprintf(s_last_err, sizeof(s_last_err), "%s", err);
    s_answering = false;
    if (s_interrupt) ESP_LOGI(TAG, "answer interrupted by OK key");
    if (r != ESP_OK && r != ESP_ERR_NOT_FOUND) {
        talk_state(CHAT_UI_ERROR, err[0] ? err : "發生錯誤，請再試一次");
        s_log_urgent = true;   // 出錯了：紀錄盡快送上去
    }
    return r;
}

static void chart_show(void);
// 播放器裡按著確認鍵：按下就開始錄。回傳 false＝只是短按（播放器的資料還在）
static bool player_talk(bool *failed)
{
    if (!s_ok_held) return false;
    s_answering = false;
    s_holding = true;
    s_probe = true;
    if (!s_ok_held) s_holding = false;
    esp_err_t r = talk_once(false);
    s_probe = false;
    if (r == ESP_ERR_INVALID_SIZE) return false;
    *failed = r != ESP_OK;
    if (*failed) { back_to_main(); chart_ui_free(); }
    return true;
}

// 語音輸入到電腦：按住說一段，或短按送出
static void do_type(void)
{
    if (!chat_net_connected()) { typing_show("Wi-Fi 斷線，等一下再說", NULL); s_holding = false; return; }
    s_busy = true;
    s_talk_pending = false;
    audio_wake();
    s_pc = true;
    if (talk_once(false) == ESP_ERR_INVALID_SIZE) {
        typing_show("送出…", NULL);
        s_ask = "#enter";
        s_answering = true;
        talk_once(false);
        s_ask = NULL;
    }
    s_pc = false;
    s_audio_used_us = s_last_input_us = s_chart_used_us = esp_timer_get_time();
    bool again = s_talk_pending && s_holding;
    xQueueReset(s_queue);
    s_talk_pending = false;
    s_busy = false;
    if (again) send_ev(EV_TALK);
}

static void do_talk(void)
{
    if (!chat_net_connected()) {
        chat_ui_set_state(CHAT_UI_OFFLINE, "還沒連上 Wi-Fi，重新連線中…");
        s_holding = false;
        return;
    }
    s_busy = true;
    s_talk_pending = false;
    audio_wake();
    bool tap = settings_tap_mode();
    bool failed = false;
    if (s_ask) {
        s_answering = true;
        chat_ui_poke();
        chat_ui_set_answer("");
        chat_ui_set_state(CHAT_UI_THINKING, "思考中…");
        failed = talk_once(false) != ESP_OK;
        s_ask = NULL;
        s_holding = s_talk_pending && s_holding;
    } else if (!tap) {
        chat_ui_set_state(CHAT_UI_RECORDING, "錄音中 1 秒");
        failed = talk_once(false) != ESP_OK;
    } else {
        // 自動模式：一句說完、回答完，接著繼續聽；沒人講話或再按一下 OK 就結束
        while (s_holding) {
            chat_ui_set_state(CHAT_UI_RECORDING, "聆聽中，請說話");
            s_last_input_us = esp_timer_get_time();
            esp_err_t r = talk_once(true);
            if (r != ESP_OK) { failed = r != ESP_ERR_NOT_FOUND; break; }
            if (chart_ui_ready()) break;   // 她叫出了命盤頁：先看，不接著聽
        }
        s_holding = false;
    }
    while (!failed && page_ui_player() && !s_notice_cut && player_talk(&failed)) { }   // 播到一半按住確認鍵：直接跟她說話
    if (!failed && !page_ui_typing()) show_idle();
    s_audio_used_us = esp_timer_get_time();
    s_last_input_us = esp_timer_get_time();
    xQueueReset(s_queue);   // 對講中多按的事件丟掉
    bool again = s_talk_pending && s_holding && !tap;
    s_talk_pending = false;
    s_busy = false;
    if (page_ui_typing()) { if (!s_chart_open) chart_show(); if (again) send_ev(EV_TALK); }
    else if (again) { if (page_ui_player()) back_to_main(); chart_ui_free(); send_ev(EV_TALK); }   // 回答剛結束時就按住了：直接開始下一次錄音
    else if (!failed && s_test_clip < 0 && chart_ui_ready()) chart_show();   // 她說完了：把命盤頁叫出來
}

// ---- Wi-Fi 設定 ----
static void ui_setup_ready(const char *ap) { chat_ui_show_setup(ap, "等待手機連線…"); }
static void ui_setup_status(const char *st) { chat_ui_set_state(CHAT_UI_OFFLINE, st); }

static void back_to_main(void)
{
    chat_ui_show_main();
    chat_ui_set_wifi(chat_net_connected());
    chat_ui_set_volume(s_volume);
    show_idle();
}

// ---- 命盤頁（v0.0.57）----
static void chart_show(void)
{
    s_chart_used_us = esp_timer_get_time();
    s_chart_open = true;
    chat_ui_show_chart();
}

static void chart_close(void)
{
    if (!s_chart_open) return;
    s_chart_open = false;
    page_ui_typing_end();
    back_to_main();      // 先換掉畫面，再把資料還給系統
    chart_ui_free();
}

static void chart_event(app_event_t e)
{
    s_chart_used_us = esp_timer_get_time();
    if (e == EV_CHART_CLOSE) { chart_close(); return; }
    if (e == EV_CHART_OK) {
        static char q[64];
        if (page_ui_typing()) return;
        if (page_ui_player() && s_ok_held && chat_net_connected()) {   // 暫停中按住確認鍵：跟她說話；短按＝接著播
            bool failed = false;
            s_busy = true;
            s_talk_pending = false;
            audio_wake();
            bool talked = player_talk(&failed);
            s_busy = false;
            if (talked) {
                s_chart_open = false;
                s_audio_used_us = s_last_input_us = esp_timer_get_time();
                xQueueReset(s_queue);
                if (!failed && chart_ui_ready()) chart_show();
                else if (!failed) show_idle();
                return;
            }
        }
        chart_ui_question(q, sizeof(q));
        chart_close();
        s_ask = q;
        do_talk();
        s_ask = NULL;
        return;
    }
    bsp_lvgl_lock(1000);   // 畫面正在讀這份資料：換頁時擋一下
    chart_ui_move(e == EV_CHART_UP ? -1 : 1);
    bsp_lvgl_unlock();
    chat_ui_show_chart();
}

static void do_setup(void)
{
    chart_close();
    ESP_LOGW(TAG, "opening Wi-Fi setup hotspot");
    s_busy = true;
    chat_relay_release();   // 設定 Wi-Fi 時記憶體很吃緊，先把連線用的記憶體全部還回去
    s_in_setup_ui = true;
    char ap[24];
    chat_net_run_setup(ap, sizeof(ap), ui_setup_ready, ui_setup_status);
    s_in_setup_ui = false;
    back_to_main();
    xQueueReset(s_queue);
    s_last_input_us = esp_timer_get_time();
    s_busy = false;
}

// ---- 設定選單 ----
// 前 MENU_NSET 列是設定值（照 MENU_SET 的順序），後面是動作
// 對話模式、聲音、音調不再顯示，NVS 裡的值照舊保留
static const chat_setting_t MENU_SET[] = { SET_STORY, SET_SPEAK, SET_BRIGHT, SET_SCREEN, SET_SLEEP, SET_SPEED, SET_DEV };
#define MENU_NSET ((int)(sizeof(MENU_SET) / sizeof(MENU_SET[0])))
enum { MENU_SCROFF = MENU_NSET, MENU_WIFI, MENU_AFF, MENU_INFO, MENU_EXIT, MENU_ROWS };
static int s_aff_confirm;            // 重設好感度：0 = 沒在問，1 = 第一次確認，2 = 第二次確認
static int64_t s_aff_confirm_us;
static int s_menu_sel;
static int64_t s_menu_used_us;
static int s_battery_soc = -1;
// 休眠前記下電量：醒來時電量計要重新計算，前幾秒～幾分鐘會讀到 0%，這段期間先顯示睡前的值
static RTC_DATA_ATTR int s_soc_before_sleep = -1;

static void menu_draw(void)
{
    static const struct { uint8_t icon; const char *tip; } SET_INFO[SET_COUNT] = {
        [SET_STORY]  = { CHAT_ICON_STORY, "開啟後，跟晞亞解謎、推進劇情。畫面會換成粉紅色。" },
        [SET_SPEAK]  = { CHAT_ICON_SPEAK, "關閉後只出字，不念出來。" },
        [SET_BRIGHT] = { CHAT_ICON_BRIGHT, "調整螢幕亮度。越暗越省電。" },
        [SET_SCREEN] = { CHAT_ICON_SCREEN, "多久沒操作就關螢幕。按任意鍵會再打開。" },
        [SET_SLEEP]  = { CHAT_ICON_SLEEP, "多久沒操作就休眠，最省電。" },
        [SET_SPEED]  = { CHAT_ICON_SPEED, "晞亞說話的快慢。" },
        [SET_DEV]    = { CHAT_ICON_DEV, "除錯用。平常關著就好。" },
    };
    static chat_row_t rows[MENU_ROWS];
    static char info[24], about[72];
    for (int i = 0; i < MENU_NSET; i++) {
        chat_setting_t st = MENU_SET[i];
        bool toggle = st == SET_STORY || st == SET_SPEAK;
        rows[i] = (chat_row_t){ .name = settings_name(st), .value = settings_value(st), .tip = SET_INFO[st].tip, .icon = SET_INFO[st].icon,
                                .kind = toggle ? CHAT_ROW_TOGGLE : CHAT_ROW_STEP, .count = (uint8_t)settings_count(st),
                                .idx = (uint8_t)(st == SET_SPEAK ? settings_speak() : settings_get(st)) };
    }
    if (s_battery_soc >= 0) snprintf(info, sizeof(info), "%d%%", s_battery_soc);
    else snprintf(info, sizeof(info), "--");
    snprintf(about, sizeof(about), "回到跟晞亞聊天的畫面。\nID %s  v%s", s_id, FW_VERSION);
    rows[MENU_SCROFF] = (chat_row_t){ .name = "關螢幕", .tip = "馬上關掉螢幕。按任意鍵再打開。", .icon = CHAT_ICON_SCREEN, .kind = CHAT_ROW_ACTION };
    rows[MENU_WIFI] = (chat_row_t){ .name = "新增 Wi-Fi", .tip = "用手機幫工牌連上新的網路。", .icon = CHAT_ICON_WIFI, .kind = CHAT_ROW_ACTION };
    rows[MENU_AFF] = (chat_row_t){ .name = "重設好感度", .tip = "回到陌生 20 分，不能復原。", .icon = CHAT_ICON_AFF, .kind = CHAT_ROW_DANGER };
    rows[MENU_INFO] = (chat_row_t){ .name = "電量", .value = info, .tip = "工牌現在的電量。", .icon = CHAT_ICON_BATTERY, .kind = CHAT_ROW_INFO };
    rows[MENU_EXIT] = (chat_row_t){ .name = "離開", .tip = about, .icon = CHAT_ICON_EXIT, .kind = CHAT_ROW_EXIT };
    chat_ui_show_menu("設定", MENU_ROWS, rows, s_menu_sel);
}

static void menu_open(void)
{
    s_busy = true;
    s_menu_open = true;
    s_menu_sel = 0;
    s_aff_confirm = 0;
    s_menu_used_us = esp_timer_get_time();
    menu_draw();
}

static void menu_close(void)
{
    s_menu_open = false;
    settings_save();
    back_to_main();
    s_busy = false;
}

static void aff_ask(void)
{
    s_aff_confirm_us = esp_timer_get_time();
    if (s_aff_confirm == 1) chat_ui_show_message("確定要重設好感度嗎？\n\n確認鍵 繼續\n其他鍵 取消");
    else chat_ui_show_message("真的要重設嗎？\n會回到陌生 20 分，無法復原\n\n確認鍵 重設\n其他鍵 取消");
}

static void menu_event(app_event_t e)
{
    s_menu_used_us = esp_timer_get_time();
    if (s_aff_confirm) {   // 重設好感度的兩次確認：確認鍵往下一步，其他鍵取消
        if (e == EV_MENU_OK && s_aff_confirm == 1) {
            s_aff_confirm = 2;
            aff_ask();
            return;
        }
        if (e == EV_MENU_OK && s_aff_confirm == 2) {
            s_aff_rst = true;
            s_aff_score = 20;
            s_aff_floor = 20;
            aff_save();
            chat_ui_set_affection(s_aff_score, s_aff_floor);
            ESP_LOGI(TAG, "affection reset (sent on next chat)");
            chat_ui_show_message("好感度已重設");
            vTaskDelay(pdMS_TO_TICKS(1500));
            s_menu_used_us = esp_timer_get_time();
        }
        s_aff_confirm = 0;
        menu_draw();
        return;
    }
    if (e == EV_MENU_UP) {
        s_menu_sel = (s_menu_sel + MENU_ROWS - 1) % MENU_ROWS;
    } else if (e == EV_MENU_DOWN) {
        s_menu_sel = (s_menu_sel + 1) % MENU_ROWS;
    } else if (e == EV_MENU_OK) {
        if (s_menu_sel < MENU_NSET) {
            chat_setting_t st = MENU_SET[s_menu_sel];
            settings_next(st);
            if (st == SET_BRIGHT) screen_set(SCR_ON);   // 亮度馬上看得到
            if (st == SET_STORY) {   // 劇情模式：馬上換顏色，下一句話告訴伺服器
                s_story_pending = true;
                aff_save();
                chat_ui_set_story(settings_story());
            }
        } else if (s_menu_sel == MENU_SCROFF) {   // 關螢幕：收起選單後關掉，按任意鍵叫醒
            menu_close();
            screen_set(SCR_OFF);
            s_manual_off = true;
            return;
        } else if (s_menu_sel == MENU_WIFI) {
            s_menu_open = false;
            settings_save();
            s_busy = false;
            do_setup();
            return;
        } else if (s_menu_sel == MENU_AFF) {
            s_aff_confirm = 1;
            aff_ask();
            return;
        } else if (s_menu_sel == MENU_EXIT) {
            menu_close();
            return;
        }
    }
    menu_draw();
}

// ---- 深度睡眠 ----
static void enter_deep_sleep(void)
{
    ESP_LOGI(TAG, "idle, going to deep sleep");
    s_going_to_sleep = true;
    chat_ui_show_message("休眠中\n按任意鍵喚醒");
    screen_set(SCR_ON);
    vTaskDelay(pdMS_TO_TICKS(1500));
    // 等手離開按鍵，免得一睡下去就被叫醒
    for (int i = 0; i < 40 && s_down_held; i++) vTaskDelay(pdMS_TO_TICKS(50));

    s_soc_before_sleep = s_battery_soc;
    chat_relay_idle_close(true);
    esp_wifi_stop();
    int level = 0;
    if (bsp_button_prepare_deep_sleep(&level) != ESP_OK) esp_restart();
    esp_deep_sleep_enable_gpio_wakeup(1ULL << BSP_BTN_GPIO, ESP_GPIO_WAKEUP_GPIO_LOW);
    xSemaphoreTake(s_audio_lock, portMAX_DELAY);
    bsp_battery_sleep();
    bsp_audio_sleep();
    bsp_audio_prepare_deep_sleep();
    bsp_i2c_prepare_deep_sleep();
    bsp_display_backlight(0);
    if (!bsp_lvgl_lock(1000)) esp_restart();
    bsp_display_prepare_deep_sleep();
    esp_deep_sleep_start();
    esp_restart();   // 不會到這裡
}

static bool on_cable_now(void) { return s_charging || usb_serial_jtag_is_connected(); }

// 給斷線紀錄：螢幕狀態（0 亮、1 暗、2 關）| 插著線 << 2
static int net_ctx(void) { return (int)s_screen | (on_cable_now() ? 4 : 0); }

// 每秒檢查一次：螢幕變暗／關閉、音訊晶片休息、深度睡眠、選單逾時
static void power_check(void)
{
    int64_t now = esp_timer_get_time();
    if (s_busy && !s_menu_open && !s_in_setup_ui) s_last_input_us = now;   // 對話中不算閒置
    int64_t idle_s = (now - s_last_input_us) / 1000000;

    if (s_menu_open && s_aff_confirm && now - s_aff_confirm_us > 10LL * 1000 * 1000) {   // 確認畫面放著 10 秒：取消
        s_aff_confirm = 0;
        s_menu_used_us = now;
        menu_draw();
    }
    if (s_chart_open && !s_busy && now - s_chart_used_us > (page_ui_player() || page_ui_typing() ? 10 * 60 * 1000000LL : CHART_TIMEOUT_US)) chart_close();   // 一分半沒按鍵：回對話
    if (s_menu_open && now - s_menu_used_us > MENU_TIMEOUT_US) { s_aff_confirm = 0; menu_close(); }

    // 插著線（充電中，或接著電腦 USB）：只變到最暗，不關螢幕、不休眠
    bool on_cable = on_cable_now();
    if (on_cable) chat_net_power_save_deep(false);   // 變暗後才插上線：回到輕度省電
    int off_s = settings_screen_off_s();
    int dim_s = DIM_AFTER_S;
    if (off_s > 0 && off_s - DIM_BEFORE_OFF_S < dim_s) dim_s = off_s - DIM_BEFORE_OFF_S;
    if (!s_in_setup_ui) {
        if (on_cable) {
            if (idle_s >= dim_s && s_screen != SCR_DIM && !s_manual_off) screen_set(SCR_DIM);   // 自動關掉的螢幕也點回最暗
        } else if (off_s > 0 && idle_s >= off_s) {
            if (s_screen != SCR_OFF) screen_set(SCR_OFF);
        } else if (idle_s >= dim_s && s_screen == SCR_ON) {
            screen_set(SCR_DIM);
        }
    }

    audio_idle_check();

    int sleep_s = settings_sleep_s();
    if (!on_cable && sleep_s > 0 && idle_s >= sleep_s && !s_busy && !s_menu_open && !s_in_setup_ui) enter_deep_sleep();
}

// ---- 電量 ----
// 電量計（CW2017）只給電量 % 和電壓，硬體沒有「正在充電」的訊號，所以用電壓變化來猜：
// 插上充電線時電池電壓會往上跳，拔掉時會往下掉；電量 % 一直往上升也代表在充電。
// 講話／播放時喇叭耗電會讓電壓下降，這段期間不判斷。
#define BATT_POLL_MS   4000
#define BATT_JUMP_MV   60

static void battery_task(void *arg)
{
    (void)arg;
    bool ok = bsp_battery_init() == ESP_OK;
    bool charging = false;
    int low_mv = 0, high_mv = 0, base_soc = -1;
    for (;;) {
        if (s_going_to_sleep) { vTaskDelay(portMAX_DELAY); continue; }
        int soc = ok ? bsp_battery_soc() : -1;
        int mv = ok ? bsp_battery_mv() : -1;
        if (soc >= 0 && mv > 0 && !s_busy) {
            if (!low_mv) { low_mv = high_mv = mv; base_soc = soc; }
            if (!charging) {
                if (mv < low_mv) low_mv = mv;
                if (soc < base_soc) base_soc = soc;
                if (mv >= low_mv + BATT_JUMP_MV || soc >= base_soc + 2) {
                    charging = true;
                    high_mv = mv;
                }
            } else {
                if (mv > high_mv) high_mv = mv;
                if (mv <= high_mv - BATT_JUMP_MV) {
                    charging = false;
                    low_mv = mv;
                    base_soc = soc;
                }
            }
        }
        // 電量計剛啟動（休眠醒來）時會先報 0%，但電壓明明還很高：這種讀數不採用
        bool soc_bogus = soc == 0 && mv >= 3500;
        if (soc_bogus) {
            if (s_battery_soc < 0 && s_soc_before_sleep >= 0) s_battery_soc = s_soc_before_sleep;
        } else if (soc >= 0) {
            s_battery_soc = soc;
        }
        s_charging = charging;
        s_bat_now = s_battery_soc;
        chat_ui_set_battery(s_battery_soc, charging);
        vTaskDelay(pdMS_TO_TICKS(BATT_POLL_MS));
    }
}

// ---- 連線保溫：螢幕亮著時每 20 秒送個小請求，下次按確認鍵不用重新做 2～4 秒的加密握手。
// 螢幕關掉或 5 分鐘沒對話就停止，省電。
#define WARM_EVERY_MS   20000
#define WARM_IDLE_S     300

// 不另外開 task（省 8KB 記憶體，設定 Wi-Fi 時記憶體很吃緊），在 app task 的空檔做
static int64_t s_last_warm_us;

static bool warm_due(void)
{
    int64_t now = esp_timer_get_time();
    if (!chat_net_connected() || s_busy || s_going_to_sleep || (s_screen == SCR_OFF && !chat_relay_pager())) return false;
    if (!s_warm_force && now - s_last_warm_us < (int64_t)WARM_EVERY_MS * 1000 && !chat_relay_has_data()) return false;
    s_last_warm_us = now;
    return true;
}

// ---- 遠端除錯：把系統紀錄送上伺服器（開機後第一次、出錯後馬上送，平常 10 分鐘最多一次）----
#define LOG_UPLOAD_EVERY_US  (10LL * 60 * 1000 * 1000)
#define LOG_RETRY_US         (60LL * 1000 * 1000)
static int64_t s_log_retry_us;

static bool log_due(void)
{
    if (!chat_net_connected() || s_busy || s_going_to_sleep) return false;
    if (chat_log_pending() == 0 && !chat_log_has_prev()) return false;
    int64_t now = esp_timer_get_time();
    if (now < s_log_retry_us) return false;   // 上次送失敗：等一下再試，不要每秒重新握手
    return s_log_urgent || now - s_last_log_us >= LOG_UPLOAD_EVERY_US;
}

static void log_upload(void)
{
    int64_t now = esp_timer_get_time();
    char *prev = chat_log_take_prev();   // 先送「重開前」那段：當機、沒電重開的原因都在這裡
    if (prev) {
        char head[128];
        snprintf(head, sizeof(head), "\n==== v" FW_VERSION " 重開前的最後紀錄（這次開機原因：%s）====\n",
                 chat_log_reset_name());
        size_t hl = strlen(head), pl = strlen(prev);
        char *b = malloc(hl + pl + 1);
        bool ok = false;
        if (b) {
            memcpy(b, head, hl);
            memcpy(b + hl, prev, pl + 1);
            ok = chat_relay_upload_log(s_id, b, (int)(hl + pl)) == ESP_OK;
            free(b);
        }
        if (ok) free(prev);
        else { chat_log_give_back_prev(prev); s_last_log_us = now; s_log_retry_us = now + LOG_RETRY_US; return; }
    }
    char *buf = malloc(3100);
    if (!buf) return;
    unsigned mark;
    size_t n = chat_log_copy_new(buf, 3100, &mark);
    if (n && chat_relay_upload_log(s_id, buf, (int)n) == ESP_OK) {
        chat_log_mark_sent(mark);
        s_log_urgent = false;
    } else if (n) {
        s_log_retry_us = now + LOG_RETRY_US;
    }
    s_last_log_us = now;
    free(buf);
}

// 背景連線工作（保溫、上傳紀錄）另開一個暫時的 task 做，做完就結束、記憶體還回去。
// 以前放在 app task 裡做：剛好碰上時按確認鍵要等它做完才開始錄音，看起來像「冷卻時間」。
static volatile bool s_bg_running;
static volatile bool s_bg_warm, s_bg_log, s_bg_force;

static void bg_task(void *arg)
{
    if (s_bg_warm) chat_relay_keep_warm(WARM_IDLE_S, s_bg_force);
    if (s_bg_log && !s_busy) log_upload();
    s_bg_running = false;
    vTaskDelete(NULL);
}

static void bg_check(void)
{
    if (s_bg_running) return;
    bool w = warm_due(), l = log_due();
    if (!w && !l) return;
    s_bg_warm = w;
    s_bg_force = w && s_warm_force;
    if (w) s_warm_force = false;
    s_bg_log = l;
    s_bg_running = true;
    if (xTaskCreate(bg_task, "chat_bg", 7168, NULL, 3, NULL) != pdPASS) s_bg_running = false;
}

// 一行記憶體狀況（自動測試用）
static void test_heap(const char *what)
{
    ESP_LOGI("ppt", "%s free=%u largest=%u min=%u", what, (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT));
}

// 自動測試：用預錄的問題連問 n 輪，每輪記結果、花多久、記憶體，輪和輪之間停 5 秒（照樣跑背景預熱/上傳紀錄）
static void test_mute(bool mute)
{
    // 只把喇叭音量調到 0：MP3 解碼、播放的記憶體和流程都跟平常一模一樣，只是聽不到
    xSemaphoreTake(s_audio_lock, portMAX_DELAY);
    bsp_audio_set_volume(mute ? 0 : (uint8_t)s_volume);
    xSemaphoreGive(s_audio_lock);
}

static void do_test(int n)
{
    int ok = 0, fail = 0;
    s_test_stop = false;
    bool quiet = !s_test_loud;
    ESP_LOGI("ppt", "TEST begin rounds=%d v%s dev=%d %s%s%s", n, FW_VERSION, settings_get(SET_DEV),
             quiet ? "muted" : "loud", s_test_intr ? " interrupt" : "", s_test_reconn ? " reconnect" : "");
    test_heap("TEST idle");
    // v35：燒機一律用一般模式問（劇情模式會被海龜湯、劇情規則影響）；結束後切回原本的模式
    bool was_story = settings_story();
    if (was_story) {
        settings_set(SET_STORY, 0);
        settings_save();
        s_story_pending = true;   // 下一句話告訴伺服器
        aff_save();
        chat_ui_set_story(false);
        ESP_LOGI("ppt", "TEST story mode off for the test");
    }
    s_test_ans = malloc(1024);
    for (int i = 1; i <= n && !s_test_stop; i++) {
        touch_activity();
        for (int w = 0; w < 30 && !chat_net_connected() && !s_test_stop; w++) vTaskDelay(pdMS_TO_TICKS(1000));
        if (!chat_net_connected()) {
            fail++;
            ESP_LOGW("ppt", "TEST %d/%d FAIL no wifi", i, n);
            continue;
        }
        char st[48];
        snprintf(st, sizeof(st), "自動測試 %d/%d", i, n);
        s_busy = true;
        audio_wake();
        if (quiet) test_mute(true);
        chat_ui_set_state(CHAT_UI_RECORDING, st);
        int q = (i - 1) % TEST_Q_COUNT;
        s_test_clip = q;
        if (s_test_ans) s_test_ans[0] = '\0';
        s_holding = true;
        int64_t t0 = esp_timer_get_time();
        esp_err_t r = talk_once(false);
        int ms = (int)((esp_timer_get_time() - t0) / 1000);
        bool intr = s_interrupt;
        if (s_test_intr_timer) esp_timer_stop(s_test_intr_timer);
        s_test_clip = -1;
        s_holding = false;
        if (r == ESP_OK) { ok++; show_idle(); } else fail++;
        if (s_test_ans) {
            // 伺服器的回答開頭是「你問：<聽到的題目>」換行，再接回答：分成兩行記，方便分辨是聽錯還是答錯
            char *ans = s_test_ans;
            static const char HEARD[] = "你問：";
            if (strncmp(ans, HEARD, sizeof(HEARD) - 1) == 0) {
                char *nl = strchr(ans, '\n');
                if (nl) *nl = '\0';
                ESP_LOGI("ppt", "HEARD q=%d %s", q + 1, ans + sizeof(HEARD) - 1);
                ans = nl ? nl + 1 : ans + strlen(ans);
            }
            for (char *p = ans; *p; p++) if (*p == '\n' || *p == '\r') *p = ' ';
            ESP_LOGI("ppt", "ANS q=%d %s", q + 1, ans);
        }
        ESP_LOGI("ppt", "TEST %d/%d q=%d %s %d ms free=%u largest=%u min=%u%s%s%s", i, n, q + 1, r == ESP_OK ? "ok" : "FAIL", ms,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),
                 (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT), intr ? " intr" : "",
                 r == ESP_OK ? "" : " err=", r == ESP_OK ? "" : s_last_err);
        s_audio_used_us = s_last_input_us = esp_timer_get_time();
        xQueueReset(s_queue);
        s_busy = false;
        // 打斷模式：像真人一樣打斷後馬上問下一題（不停）；平常停 5 秒，背景工作照常
        for (int w = 0; w < (intr ? 0 : 5) && !s_test_stop; w++) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            bg_check();
        }
    }
    free(s_test_ans);
    s_test_ans = NULL;
    if (was_story) {   // 切回劇情模式（下一句話告訴伺服器）
        settings_set(SET_STORY, 1);
        settings_save();
        s_story_pending = true;
        aff_save();
        chat_ui_set_story(true);
        ESP_LOGI("ppt", "TEST story mode back on");
    }
    if (quiet) test_mute(false);
    s_test_loud = false;
    s_test_intr = false;
    s_test_reconn = false;
    ESP_LOGI("ppt", "TEST end ok=%d fail=%d%s", ok, fail, s_test_stop ? " (stopped)" : "");
    test_heap("TEST after");
}

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// 十六進位字串 → 文字（Wi-Fi 名稱和密碼用十六進位傳，空白、中文都不會出問題）
static bool hex_decode(const char *in, char *out, size_t cap)
{
    size_t n = 0;
    while (in[0] && in[1]) {
        int hi = hex_val(in[0]), lo = hex_val(in[1]);
        if (hi < 0 || lo < 0 || n + 1 >= cap) return false;
        out[n++] = (char)(hi << 4 | lo);
        in += 2;
    }
    out[n] = 0;
    return in[0] == 0;
}

// USB 指令（一行一個，開頭 "ppt "）：
//   ppt info                       版本、ID、Wi-Fi、記憶體
//   ppt wifi <名稱hex> <密碼hex>    記住這組 Wi-Fi，然後重開機去連（沒密碼就只給名稱）
//   ppt wifi-add <名稱hex> <密碼hex> 記住這組 Wi-Fi，不重開機（最多 5 組，滿了擠掉最舊的）
//   ppt wifi-list                  列出記住的 Wi-Fi 名稱（hex，不含密碼）
//   ppt wifi-forget <名稱hex>       忘記這組 Wi-Fi
//   ppt dev <0|1|2>                開發者模式：關閉／開啟／開+Edge
//   ppt test <輪數> [loud] [interrupt] [reconnect]  自動測試（預設靜音；加 loud 照常出聲；加 interrupt 每題回答 1.2 秒後自動打斷、馬上問下一題；
//                                  加 reconnect 每題先關掉連線再重連，重現閒置後第一句）
//   ppt stop                       停止自動測試（這一輪跑完就停）
static void serial_cmd(char *line)
{
    if (strncmp(line, "ppt ", 4) != 0) return;
    char *cmd = line + 4;
    if (strcmp(cmd, "info") == 0) {
        ESP_LOGI("ppt", "INFO v%s id=%s wifi=%s rssi=%d dev=%d busy=%d", FW_VERSION, s_id,
                 chat_net_connected() ? "up" : "down", chat_net_rssi(), settings_get(SET_DEV), (int)s_busy);
        test_heap("INFO");
    } else if (strncmp(cmd, "wifi ", 5) == 0) {
        char ssid[33], pass[65] = "";
        char *a = cmd + 5, *b = strchr(a, ' ');
        if (b) *b++ = 0;
        if (!hex_decode(a, ssid, sizeof(ssid)) || !ssid[0] || (b && !hex_decode(b, pass, sizeof(pass)))) {
            ESP_LOGW("ppt", "ERR wifi: bad hex");
            return;
        }
        chat_net_save_network(ssid, pass);
        memset(pass, 0, sizeof(pass));
        ESP_LOGI("ppt", "OK wifi saved, restarting");
        vTaskDelay(pdMS_TO_TICKS(300));
        esp_restart();
    } else if (strncmp(cmd, "wifi-add ", 9) == 0) {
        char ssid[33], pass[65] = "";
        char *a = cmd + 9, *b = strchr(a, ' ');
        if (b) *b++ = 0;
        if (!hex_decode(a, ssid, sizeof(ssid)) || !ssid[0] || (b && !hex_decode(b, pass, sizeof(pass)))) {
            ESP_LOGW("ppt", "ERR wifi: bad hex");
            return;
        }
        chat_net_save_network(ssid, pass);
        memset(pass, 0, sizeof(pass));
        ESP_LOGI("ppt", "OK wifi added");
    } else if (strcmp(cmd, "wifi-list") == 0) {
        static char names[8][33];
        int n = chat_net_saved_names(names, 8);
        static char out[8 * 67 + 40];
        int len = snprintf(out, sizeof(out), "WIFI max=%d n=%d", chat_net_saved_max(), n);
        for (int i = 0; i < n && len < (int)sizeof(out) - 70; i++) {
            len += snprintf(out + len, sizeof(out) - len, " ");
            for (const char *c = names[i]; *c; c++) len += snprintf(out + len, sizeof(out) - len, "%02x", (unsigned char)*c);
        }
        ESP_LOGI("ppt", "%s", out);
    } else if (strncmp(cmd, "wifi-forget ", 12) == 0) {
        char ssid[33];
        if (!hex_decode(cmd + 12, ssid, sizeof(ssid)) || !ssid[0]) { ESP_LOGW("ppt", "ERR wifi: bad hex"); return; }
        chat_net_forget_network(ssid);
        ESP_LOGI("ppt", "OK wifi forgot");
    } else if (strncmp(cmd, "dev ", 4) == 0) {
        int v = atoi(cmd + 4);
        if (v < 0 || v > 2) { ESP_LOGW("ppt", "ERR dev: 0, 1 or 2"); return; }
        settings_set(SET_DEV, v);
        settings_save();
        ESP_LOGI("ppt", "OK dev=%d", settings_get(SET_DEV));
    } else if (strncmp(cmd, "test ", 5) == 0) {
        int n = atoi(cmd + 5);
        if (n < 1 || n > 50) { ESP_LOGW("ppt", "ERR test: 1..50 rounds"); return; }
        s_test_loud = strstr(cmd + 5, "loud") != NULL;
        s_test_intr = strstr(cmd + 5, "interrupt") != NULL;
        s_test_reconn = strstr(cmd + 5, "reconnect") != NULL;
        if (s_busy || s_menu_open || s_test_rounds) { ESP_LOGW("ppt", "BUSY"); return; }
        s_test_rounds = n;
        send_ev(EV_TEST);
        ESP_LOGI("ppt", "OK test %d queued", n);
    } else if (strcmp(cmd, "stop") == 0) {
        s_test_stop = true;
        ESP_LOGI("ppt", "OK stop");
    } else {
        ESP_LOGW("ppt", "ERR unknown command");
    }
}

// 讀 USB 序列埠送來的指令（直接讀 USB 硬體的接收區，不另外裝驅動、不佔記憶體）
static void serial_task(void *arg)
{
    (void)arg;
    static char line[240];   // 最長：ppt wifi-add + 32 字名稱 + 64 字密碼（hex）= 206
    int n = 0;
    for (;;) {
        uint8_t b[32];
        int got = usb_serial_jtag_ll_read_rxfifo(b, sizeof(b));
        for (int i = 0; i < got; i++) {
            char c = (char)b[i];
            if (c == '\n' || c == '\r') {
                if (n > 0) { line[n] = 0; serial_cmd(line); n = 0; }
            } else if (n < (int)sizeof(line) - 1) {
                line[n++] = c;
            }
        }
        if (got == 0) vTaskDelay(pdMS_TO_TICKS(50));
    }
}

// 狀態列時間：連上網路後用 SNTP 對時（台灣時間，24 小時制）。只用一個很小的 UDP 封包，
// 每小時對一次，不走加密連線，不影響記憶體和回答速度。還沒對到時間就顯示 --:--。
static void clock_tick(bool net)
{
    static bool started;
    if (net && !started) {
        esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
        cfg.wait_for_sync = false;   // 不用等，背景對好就會更新
        if (esp_netif_sntp_init(&cfg) == ESP_OK) started = true;
    }
    time_t now = time(NULL);
    char t[8] = "";
    if (now > 1700000000) {   // 對過時間了（休眠醒來也會留著）
        struct tm tm;
        localtime_r(&now, &tm);
        strftime(t, sizeof(t), "%H:%M", &tm);
    }
    chat_ui_set_clock(t);
}

// 呼叫器：Claude Code 在等你、或做完了。亮螢幕，讓她說一句；播到一半的 Podcast 說完接著播
static void notice_check(void)
{
    if (!chat_relay_notice() || s_busy || s_menu_open || s_in_setup_ui || s_going_to_sleep || adv_ui_active() || !chat_net_connected()) return;
    static char q[64];
    bool resume = s_notice_cut && s_chart_open && page_ui_player();
    s_notice_cut = false;
    chat_relay_notice_clear();
    if (resume) chart_ui_question(q, sizeof(q));
    if (!page_ui_typing()) chart_close();
    touch_activity();
    s_ask = "#notice";
    do_talk();
    if (resume && !s_talk_pending && !s_holding) { s_ask = q; do_talk(); }
    s_ask = NULL;
}

static void app_task(void *arg)
{
    (void)arg;
    setenv("TZ", "CST-8", 1);   // 台灣時間 UTC+8
    tzset();
    chat_net_set_status_cb(on_net_status);
    if (!chat_net_has_credentials()) {
        do_setup();
    } else {
        chat_ui_set_state(CHAT_UI_OFFLINE, "搜尋已儲存的 Wi-Fi…");
        int64_t t0 = esp_timer_get_time();
        bool ok = chat_net_connect(12000) == ESP_OK;
        ESP_LOGI(TAG, "wifi %s at %d ms since boot (%d ms)", ok ? "up" : "not found",
                 (int)(esp_timer_get_time() / 1000), (int)((esp_timer_get_time() - t0) / 1000));
        chat_ui_set_wifi(ok);
        show_idle();
        if (!ok) do_setup();   // 附近沒有認識的網路：直接開設定熱點
    }
    // 一連上就先把加密連線建好（背景做），使用者按確認鍵時就不用再等握手
    s_warm_force = true;
    bg_check();

    bool last_net = chat_net_connected();
    int offline_ms = 0;
    int rssi_tick = 0;
    int dev_tick = 4;
    for (;;) {
        app_event_t e;
        if (xQueueReceive(s_queue, &e, pdMS_TO_TICKS(1000)) == pdTRUE) {
            switch (e) {
            case EV_TALK:
                if (page_ui_typing()) do_type();
                else if (!s_menu_open) { chart_close(); do_talk(); }
                break;
            case EV_SCREEN_OFF:
                if (!s_busy) { screen_set(SCR_OFF); s_manual_off = true; }   // 按任意鍵會叫醒
                break;
            case EV_MENU_OPEN:
                if (!s_menu_open && !s_busy && !s_chart_open) menu_open();
                break;
            case EV_MENU_UP:
            case EV_MENU_DOWN:
            case EV_MENU_OK:
                if (s_menu_open) menu_event(e);
                break;
            case EV_CHART_UP:
            case EV_CHART_DOWN:
            case EV_CHART_OK:
            case EV_CHART_CLOSE:
                if (s_chart_open) chart_event(e);
                break;
            case EV_WARM:
                break;   // 下面的 bg_check 會處理
            case EV_EGG:
                if (!s_menu_open && !s_busy) chat_ui_easter_egg();
                break;
            case EV_ADV:
                if (!s_menu_open && !s_chart_open && !s_busy && !s_in_setup_ui && !adv_ui_active() && !adv_ui_open())
                    ESP_LOGW(TAG, "adventure: not enough memory");
                break;
            case EV_ADV_NET:
                break;   // 下面的 adv_ui_service 會處理
            case EV_ADV_BRIGHT:
                screen_set(SCR_ON);   // 照新的亮度重新點亮
                settings_save();
                break;
            case EV_ADV_SAVE:
                settings_save();
                break;
            case EV_TEST:
                chart_close();
                if (adv_ui_active()) adv_ui_close();   // 自動測試要用對話畫面
                if (!s_menu_open && !s_busy && s_test_rounds > 0) do_test(s_test_rounds);
                else ESP_LOGW("ppt", "BUSY");
                s_test_rounds = 0;
                break;
            }
        }
        power_check();
        bg_check();
        notice_check();
        if (adv_ui_active()) adv_ui_service();   // 冒險畫面：拿狀態、送動作、下載美術包
        bool net = chat_net_connected();
        clock_tick(net);
        // 斷線超過 OFFLINE_SETUP_MS 還接不回已儲存的網路（換了環境）→ 自動開設定熱點
        offline_ms = net ? 0 : offline_ms + 1000;
        if (offline_ms >= OFFLINE_SETUP_MS && !s_busy) {
            offline_ms = 0;
            do_setup();
            net = chat_net_connected();
        }
        if (++dev_tick >= 5) {   // 開發者模式：狀態列顯示剩多少記憶體（KB／最大一塊 KB）
            dev_tick = 0;
            if (settings_dev_mode()) {
                char t[24];
                snprintf(t, sizeof(t), "%u/%uK", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_8BIT) / 1024),
                         (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) / 1024));
                chat_ui_set_dev(t);
            } else {
                chat_ui_set_dev(NULL);
            }
        }
        if (net && ++rssi_tick >= 5) {   // 每 5 秒更新一次訊號格數
            rssi_tick = 0;
            chat_ui_set_rssi(chat_net_rssi());
        }
        if (net != last_net) {
            last_net = net;
            if (net) chat_ui_set_rssi(chat_net_rssi());
            // 掉線後又接回來：紀錄馬上送上去（不等 10 分鐘，免得斷線那幾行被新紀錄洗掉）
            if (net && chat_net_drop_count() != s_drops_sent) { s_drops_sent = chat_net_drop_count(); s_log_urgent = true; }
            chat_ui_set_wifi(net);
            if (!s_menu_open && !s_busy && !s_chart_open) show_idle();
        }
    }
}

// ---- 記憶體除錯 ----
// 任何配置失敗都記下大小和是誰要的（一直開著，沒出錯就不花時間）。
// 開發者模式：每 5 秒記一次記憶體，狀態列顯示剩多少。
static void heap_log_tick(void *arg)
{
    (void)arg;
    static int idle_tick;
    if (!settings_dev_mode()) return;
    // 待機（螢幕暗或關、沒在對話）改成每分鐘記一次：省電，也不會把斷線紀錄很快洗掉
    if (!s_busy && s_screen != SCR_ON && ++idle_tick < 12) return;
    idle_tick = 0;
    ESP_LOGI(TAG, "dev: heap%s free=%u largest=%u min=%u rssi=%d scr=%d drops=%u", s_busy ? " (talk)" : "",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT), chat_net_rssi_last(), (int)s_screen,
             chat_net_drop_count());
}

static void heap_failed(size_t size, uint32_t caps, const char *function_name)
{
    // 也存進紀錄緩衝：ESP_EARLY_LOG 只走 USB，不會被遠端紀錄收到
    char line[128];
    snprintf(line, sizeof(line), "E alloc failed: %u bytes in %s (free=%u largest=%u)\n", (unsigned)size,
             function_name ? function_name : "?", (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
    chat_log_raw(line);
    ESP_EARLY_LOGE(TAG, "alloc failed: %u bytes caps 0x%x in %s (free=%u largest=%u)", (unsigned)size,
                   (unsigned)caps, function_name ? function_name : "?",
                   (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
                   (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
}

static void heap_debug_start(void)
{
    heap_caps_register_failed_alloc_callback(heap_failed);
    const esp_timer_create_args_t a = { .callback = heap_log_tick, .name = "heaplog" };
    esp_timer_handle_t t;
    if (esp_timer_create(&a, &t) == ESP_OK) esp_timer_start_periodic(t, 5 * 1000 * 1000);
}

void app_main(void)
{
    chat_log_init();   // 最先做：之後的紀錄都會多存一份
    heap_debug_start();
    esp_log_level_set("wifi", ESP_LOG_WARN);   // Wi-Fi 驅動的一般訊息太多，會把重要的紀錄擠掉
    ESP_LOGI(TAG, "AI Passport chat v" FW_VERSION " (reset: %s)", chat_log_reset_name());
    bsp_i2c_init();
    if (bsp_display_init() != ESP_OK || !bsp_lvgl_init()) {
        ESP_LOGE(TAG, "display init failed");
        return;
    }
    if (chat_net_init() != ESP_OK) ESP_LOGE(TAG, "network init failed");   // 也負責初始化 NVS
    chat_net_set_ctx_cb(net_ctx);
    s_wake_guard = esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_GPIO;
    settings_load();
    screen_set(SCR_ON);
    chat_net_device_id(s_id, sizeof(s_id));
    volume_load();
    aff_load();

    chat_ui_init(s_id);
    adv_art_init();                                    // 冒險美術包（快閃 game 分割區）
    adv_ui_init(adv_wake);
    adv_ui_set_cmd(adv_cmd);
    chat_ui_set_affection(s_aff_score, s_aff_floor);   // 先記好，主畫面一建立就畫出愛心
    chat_ui_set_story(settings_story());               // 劇情模式：粉紅線
    chat_relay_set_aff_cb(cb_aff_sync);                // 連上伺服器時拿最新的分數
    chat_ui_show_main();
    chat_ui_set_volume(s_volume);

    s_audio_lock = xSemaphoreCreateMutex();
    if (bsp_audio_init() == ESP_OK) bsp_audio_set_volume((uint8_t)s_volume);
    else chat_ui_set_state(CHAT_UI_ERROR, "音訊晶片初始化失敗");
    s_audio_used_us = s_last_input_us = esp_timer_get_time();

    s_queue = xQueueCreate(8, sizeof(app_event_t));
    s_vol_queue = xQueueCreate(8, sizeof(vol_event_t));
    xTaskCreate(volume_task, "chat_vol", 3072, NULL, 5, NULL);
    if (bsp_button_init(on_key, NULL) != ESP_OK) ESP_LOGE(TAG, "button init failed");
    // 錄音迴圈 + HTTPS 需要較大的堆疊
    xTaskCreate(app_task, "chat_app", 8192, NULL, 4, NULL);
    xTaskCreate(battery_task, "chat_batt", 3072, NULL, 2, NULL);
    xTaskCreate(serial_task, "ppt_cmd", 3072, NULL, 2, NULL);   // USB 指令（自動測試）
}
