// main/chat_app.c —— Gemini 對講工牌主程式。
//
// 按鍵：
//   OK   按住說話，放開送出（最長 12 秒）
//   上 / 下  短按調整音量
//   上   長按  新增 / 管理 Wi-Fi（工牌開熱點，用手機設定）
//
// 按鍵回呼跑在 esp_timer task，只設旗標、丟事件；錄音、連網都在 app task。
#include "bsp_audio.h"
#include "bsp_battery.h"
#include "bsp_button.h"
#include "bsp_display.h"
#include "bsp_i2c.h"
#include "chat_net.h"
#include "chat_relay.h"
#include "chat_ui.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs.h"
#include <stdio.h>
#include <string.h>

static const char *TAG = "chat_app";

typedef enum { EV_TALK, EV_VOL_UP, EV_VOL_DOWN, EV_SETUP } app_event_t;

static QueueHandle_t s_queue;
static QueueHandle_t s_vol_queue;   // 音量鍵另外處理，對講中也能調
static volatile bool s_holding;
static volatile bool s_busy;
static char s_id[16];
static int s_volume = 70;

static volatile bool s_in_setup_ui;
#define OFFLINE_SETUP_MS 30000

// 按鍵：
// - OK 按住說話，放開送出
// - 上／下 一按下就調音量（不等放開，反應快、不會漏）
// Wi-Fi 設定不用按鍵：連不上任何已儲存的網路時自動打開設定熱點。
static void on_key(bsp_btn_t btn, bsp_btn_ev_t ev, void *user)
{
    (void)user;
    app_event_t e;
    if (btn == BSP_BTN_OK) {
        if (ev == BSP_BTN_PRESS) {
            s_holding = true;
            if (s_busy) return;
            e = EV_TALK;
            if (s_queue) xQueueSend(s_queue, &e, 0);
        } else if (ev == BSP_BTN_RELEASE) {
            s_holding = false;
        }
        return;
    }
    if (ev == BSP_BTN_PRESS && !s_in_setup_ui) {
        e = btn == BSP_BTN_UP ? EV_VOL_UP : EV_VOL_DOWN;
        if (s_vol_queue) xQueueSend(s_vol_queue, &e, 0);
    }
}

// ---- 音量存 NVS ----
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

static void volume_task(void *arg)
{
    (void)arg;
    app_event_t e;
    for (;;) {
        if (xQueueReceive(s_vol_queue, &e, portMAX_DELAY) != pdTRUE) continue;
        s_volume += e == EV_VOL_UP ? 10 : -10;
        if (s_volume > 100) s_volume = 100;
        if (s_volume < 10) s_volume = 10;
        bsp_audio_set_volume((uint8_t)s_volume);
        chat_ui_set_volume(s_volume);
        volume_save();
    }
}

// ---- 對講回呼 ----
static void cb_seconds(int sec) { chat_ui_set_seconds(sec); }
static void cb_thinking(void) { chat_ui_set_state(CHAT_UI_THINKING, "思考中…"); }
static void cb_text(const char *t) { chat_ui_set_answer(t); }
static void cb_speaking(void) { chat_ui_set_state(CHAT_UI_SPEAKING, "回答中"); }
static void cb_level(int lv) { chat_ui_set_level(lv); }

static void show_idle(void)
{
    if (chat_net_connected()) chat_ui_set_state(CHAT_UI_IDLE, "按住 OK 說話");
    else chat_ui_set_state(CHAT_UI_OFFLINE, "Wi-Fi 斷線，重新連線中…");
}

// 背景自動連線的進度（「連線到 XXX…」），只在沒連線時顯示
static void on_net_status(const char *st)
{
    if (!s_busy && !chat_net_connected()) chat_ui_set_state(CHAT_UI_OFFLINE, st);
}

static void do_talk(void)
{
    if (!chat_net_connected()) {
        chat_ui_set_state(CHAT_UI_OFFLINE, "還沒連上 Wi-Fi，重新連線中…");
        return;
    }
    s_busy = true;
    chat_ui_set_state(CHAT_UI_RECORDING, "錄音中 1 秒，放開送出");
    char err[96] = "";
    chat_relay_io_t io = {
        .device_id = s_id,
        .holding = &s_holding,
        .on_seconds = cb_seconds,
        .on_thinking = cb_thinking,
        .on_text = cb_text,
        .on_speaking = cb_speaking,
        .on_level = cb_level,
        .error = err,
        .error_cap = sizeof(err),
    };
    esp_err_t r = chat_relay_talk(&io);
    if (r != ESP_OK) {
        chat_ui_set_state(CHAT_UI_ERROR, err[0] ? err : "發生錯誤，請再試一次");
    } else {
        show_idle();
    }
    // 對講中又按了 OK 的事件丟掉
    xQueueReset(s_queue);
    s_busy = false;
}

static void ui_setup_ready(const char *ap) { chat_ui_show_setup(ap, "等待手機連線…"); }
static void ui_setup_status(const char *st) { chat_ui_set_state(CHAT_UI_OFFLINE, st); }

static void do_setup(void)
{
    s_busy = true;
    s_in_setup_ui = true;
    char ap[24];
    chat_net_run_setup(ap, sizeof(ap), ui_setup_ready, ui_setup_status);
    s_in_setup_ui = false;
    chat_ui_show_main();
    chat_ui_set_wifi(chat_net_connected());
    chat_ui_set_volume(s_volume);
    show_idle();
    xQueueReset(s_queue);
    s_busy = false;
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
    int low_mv = 0, high_mv = 0, base_soc = -1, last_soc = -1;
    for (;;) {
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
        if (soc >= 0) last_soc = soc;
        chat_ui_set_battery(last_soc, charging);
        vTaskDelay(pdMS_TO_TICKS(BATT_POLL_MS));
    }
}

// ---- 連線保溫：待機時每 20 秒送個小請求，讓下次按 OK 不用重新做 2～4 秒的加密握手。
// 5 分鐘沒對話就停止，讓 Wi-Fi 省電。
#define WARM_EVERY_MS   20000
#define WARM_IDLE_S     300

static void warm_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(5000));
    for (;;) {
        if (chat_net_connected() && !s_busy) chat_relay_keep_warm(WARM_IDLE_S);
        vTaskDelay(pdMS_TO_TICKS(WARM_EVERY_MS));
    }
}

static void app_task(void *arg)
{
    (void)arg;
    chat_net_set_status_cb(on_net_status);
    if (!chat_net_has_credentials()) {
        do_setup();
    } else {
        chat_ui_set_state(CHAT_UI_OFFLINE, "搜尋已儲存的 Wi-Fi…");
        bool ok = chat_net_connect(12000) == ESP_OK;
        chat_ui_set_wifi(ok);
        show_idle();
        if (!ok) do_setup();   // 附近沒有認識的網路：直接開設定熱點
    }

    bool last_net = chat_net_connected();
    int offline_ms = 0;
    for (;;) {
        app_event_t e;
        if (xQueueReceive(s_queue, &e, pdMS_TO_TICKS(1000)) == pdTRUE) {
            switch (e) {
            case EV_TALK: do_talk(); break;
            case EV_VOL_UP:
            case EV_VOL_DOWN:
                break;   // 由 volume_task 處理
            case EV_SETUP: do_setup(); break;
            }
        }
        bool net = chat_net_connected();
        // 斷線超過 OFFLINE_SETUP_MS 還接不回已儲存的網路（換了環境）→ 自動開設定熱點
        offline_ms = net ? 0 : offline_ms + 1000;
        if (offline_ms >= OFFLINE_SETUP_MS && !s_busy) {
            offline_ms = 0;
            do_setup();
            net = chat_net_connected();
        }
        if (net != last_net) {
            last_net = net;
            chat_ui_set_wifi(net);
            show_idle();
        }
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "AI Passport Gemini chat");
    bsp_i2c_init();
    if (bsp_display_init() != ESP_OK || !bsp_lvgl_init()) {
        ESP_LOGE(TAG, "display init failed");
        return;
    }
    bsp_display_backlight(80);

    if (chat_net_init() != ESP_OK) ESP_LOGE(TAG, "network init failed");
    chat_net_device_id(s_id, sizeof(s_id));
    volume_load();

    chat_ui_init(s_id);
    chat_ui_show_main();
    chat_ui_set_volume(s_volume);

    if (bsp_audio_init() == ESP_OK) bsp_audio_set_volume((uint8_t)s_volume);
    else chat_ui_set_state(CHAT_UI_ERROR, "音訊晶片初始化失敗");

    s_queue = xQueueCreate(6, sizeof(app_event_t));
    s_vol_queue = xQueueCreate(8, sizeof(app_event_t));
    xTaskCreate(volume_task, "chat_vol", 3072, NULL, 5, NULL);
    if (bsp_button_init(on_key, NULL) != ESP_OK) ESP_LOGE(TAG, "button init failed");
    // 錄音迴圈 + HTTPS 需要較大的堆疊
    xTaskCreate(app_task, "chat_app", 8192, NULL, 4, NULL);
    xTaskCreate(battery_task, "chat_batt", 3072, NULL, 2, NULL);
    xTaskCreate(warm_task, "chat_warm", 8192, NULL, 3, NULL);
}
