// main/chat_net.c —— Wi-Fi：記住多組網路、自動連線，以及 SoftAP 網頁配網。
//
// 行為（類似手機）：
//   * 最多記住 MAX_SAVED 組網路（NVS），最近成功連上的排最前面。
//   * 開機或斷線時掃描附近網路，連上「已儲存且訊號最強」的那一組；
//     失敗就換下一組。都不在附近時，背景每 RESCAN_MS 重掃一次。
//   * 設定網頁（工牌熱點 Passport-XXXX → http://192.168.4.1）列出附近網路，
//     已儲存的直接點就能連，新網路才要輸入密碼；也可以忘記已儲存的網路。
// HTTP 與事件回呼只做解析和通知，真正連線都在呼叫者的 task 或背景 task。
// 密碼只存在 NVS，不寫進 log。網頁上的中文用 UTF-8 跳脫字元寫，因為它們
// 只顯示在手機上，不需要工牌字型。
#include "chat_net.h"
#include "chat_log.h"

#include "esp_attr.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PS_LISTEN_INTERVAL 5   // 約 0.5 秒醒一次（一般路由器 beacon 間隔 102 ms）

static const char *TAG = "chat_net";

#define BIT_GOT_IP   BIT0
#define BIT_FAILED   BIT1
#define MAX_SCAN     15
#define MAX_SAVED    5
#define RESCAN_MS    15000

typedef struct {
    char ssid[33];
    char pass[65];
} saved_net_t;

typedef struct {
    char ssid[33];
    int8_t rssi;
    bool secure;
} scan_item_t;

static EventGroupHandle_t s_events;
static SemaphoreHandle_t s_wifi_lock;   // 掃描 / 換網路時互斥
static bool s_initialized;
static volatile bool s_auto;            // 斷線自動重試（設定模式時關閉）
static volatile bool s_in_setup;
static volatile int s_fail_count;

static saved_net_t s_saved[MAX_SAVED];
static int s_saved_count;

static scan_item_t s_scan[MAX_SCAN];
static int s_scan_count;

// 設定網頁 → setup 迴圈
static SemaphoreHandle_t s_submit;
static volatile bool s_cancel;          // 設定模式中按 OK 取消
static char s_new_ssid[33];
static char s_new_pass[65];
static bool s_new_use_saved;
static char s_page_msg[160];

static chat_net_status_cb_t s_status_cb;

// 上次連上的網路和頻道，存在 RTC 記憶體：深度睡眠醒來時還在（拔電重開就清掉）。
// 醒來時直接在這個頻道找這個網路，不用把 13 個頻道全部掃一遍，省 1～2 秒。
static RTC_DATA_ATTR char s_rtc_ssid[33];
static RTC_DATA_ATTR uint8_t s_rtc_channel;

// ---------- 已儲存網路（NVS） ----------

static void saved_load(void)
{
    s_saved_count = 0;
    nvs_handle_t h;
    if (nvs_open("wifi_list", NVS_READONLY, &h) != ESP_OK) return;
    size_t len = sizeof(s_saved);
    if (nvs_get_blob(h, "nets", s_saved, &len) == ESP_OK) {
        s_saved_count = (int)(len / sizeof(saved_net_t));
        if (s_saved_count > MAX_SAVED) s_saved_count = MAX_SAVED;
    }
    nvs_close(h);
}

static void saved_store(void)
{
    nvs_handle_t h;
    if (nvs_open("wifi_list", NVS_READWRITE, &h) != ESP_OK) return;
    if (s_saved_count > 0) nvs_set_blob(h, "nets", s_saved, s_saved_count * sizeof(saved_net_t));
    else nvs_erase_key(h, "nets");
    nvs_commit(h);
    nvs_close(h);
}

static int saved_find(const char *ssid)
{
    for (int i = 0; i < s_saved_count; i++) {
        if (strcmp(s_saved[i].ssid, ssid) == 0) return i;
    }
    return -1;
}

// 加到最前面（已存在就更新密碼並移到最前面；滿了就擠掉最舊的）
static void saved_put_front(const char *ssid, const char *pass)
{
    saved_net_t n = { 0 };
    memcpy(n.ssid, ssid, strnlen(ssid, sizeof(n.ssid) - 1));
    memcpy(n.pass, pass, strnlen(pass, sizeof(n.pass) - 1));
    int i = saved_find(ssid);
    if (i < 0) i = s_saved_count < MAX_SAVED ? s_saved_count++ : MAX_SAVED - 1;
    memmove(&s_saved[1], &s_saved[0], i * sizeof(saved_net_t));
    s_saved[0] = n;
    memset(&n, 0, sizeof(n));
    saved_store();
}

static void saved_forget(const char *ssid)
{
    int i = saved_find(ssid);
    if (i < 0) return;
    memmove(&s_saved[i], &s_saved[i + 1], (s_saved_count - i - 1) * sizeof(saved_net_t));
    s_saved_count--;
    memset(&s_saved[s_saved_count], 0, sizeof(saved_net_t));
    saved_store();
}

// 舊版韌體把唯一一組帳密存在 Wi-Fi 驅動裡，第一次啟動時搬過來
static void saved_migrate_legacy(void)
{
    if (s_saved_count > 0) return;
    wifi_config_t c = { 0 };
    if (esp_wifi_get_config(WIFI_IF_STA, &c) != ESP_OK || !c.sta.ssid[0]) return;
    char ssid[33] = { 0 }, pass[65] = { 0 };
    memcpy(ssid, c.sta.ssid, strnlen((const char *)c.sta.ssid, 32));
    memcpy(pass, c.sta.password, strnlen((const char *)c.sta.password, 64));
    saved_put_front(ssid, pass);
    memset(pass, 0, sizeof(pass));
    memset(&c, 0, sizeof(c));
}

// ---------- 事件 ----------

static volatile int s_last_reason;   // 最後一次斷線原因（設定畫面顯示用）
static volatile bool s_ps_deep;      // Wi-Fi 深度省電中（下面「Wi-Fi 省電」）

// ---- 斷線紀錄（一直開著，只多幾十 bytes 的變數）----
// 連上之後掉線：記一行 DROP（原因、掉線前訊號、記憶體、省電、螢幕、插線、連了多久），
// 重新連上時再記一行 BACK（斷了多久）並把上次 DROP 的內容重複一次，免得在紀錄緩衝裡被洗掉。
static volatile int s_rssi_last = -127;      // 最近一次讀到的訊號（掉線後就讀不到了，所以先存起來）
static chat_net_ctx_cb_t s_ctx_cb;
static int64_t s_up_us, s_drop_us;           // 這次連上的時間、掉線的時間
static struct {
    unsigned n;                              // 開機後第幾次掉線
    int reason, rssi, ctx;
    unsigned free, largest, up_s;
    bool deep;
} s_drop;

static const char *reason_name(int r)
{
    switch (r) {
    case 2: return "auth expired";
    case 3: return "AP sent deauth";
    case 4: return "idle too long";
    case 8: return "left";
    case 15: return "4-way handshake timeout";
    case 34: return "too many missed acks";
    case 200: return "beacon timeout (lost AP)";
    case 201: return "AP not found";
    case 202: return "auth fail";
    case 203: return "assoc fail";
    case 204: return "handshake timeout";
    case 205: return "connection fail";
    case 206: return "AP TSF reset";
    case 207: return "roaming";
    default: return "other";
    }
}

static const char *scr_name(int ctx)
{
    int s = ctx & 3;
    return s == 0 ? "on" : s == 1 ? "dim" : s == 2 ? "off" : "?";
}

void chat_net_set_ctx_cb(chat_net_ctx_cb_t cb) { s_ctx_cb = cb; }

static void on_wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
        wifi_event_sta_connected_t *e = (wifi_event_sta_connected_t *)data;
        size_t n = e->ssid_len < sizeof(s_rtc_ssid) - 1 ? e->ssid_len : sizeof(s_rtc_ssid) - 1;
        memcpy(s_rtc_ssid, e->ssid, n);
        s_rtc_ssid[n] = '\0';
        s_rtc_channel = e->channel;
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        s_last_reason = ((wifi_event_sta_disconnected_t *)data)->reason;
        bool was_up = xEventGroupGetBits(s_events) & BIT_GOT_IP;
        if (was_up) {
            int64_t now = esp_timer_get_time();
            s_drop_us = now;
            s_drop.n++;
            s_drop.reason = s_last_reason;
            s_drop.rssi = s_rssi_last;
            s_drop.ctx = s_ctx_cb ? s_ctx_cb() : 3;
            s_drop.free = (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT);
            s_drop.largest = (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
            s_drop.up_s = (unsigned)((now - s_up_us) / 1000000);
            s_drop.deep = s_ps_deep;
            ESP_LOGW(TAG, "DROP #%u reason %d (%s) rssi=%d free=%u largest=%u ps=%s scr=%s cable=%d up=%us",
                     s_drop.n, s_drop.reason, reason_name(s_drop.reason), s_drop.rssi, s_drop.free,
                     s_drop.largest, s_drop.deep ? "deep" : "normal", scr_name(s_drop.ctx),
                     (s_drop.ctx >> 2) & 1, s_drop.up_s);
        } else {
            ESP_LOGW(TAG, "disconnected, reason %d (%s)", s_last_reason, reason_name(s_last_reason));
        }
        xEventGroupClearBits(s_events, BIT_GOT_IP);
        s_fail_count++;
        xEventGroupSetBits(s_events, BIT_FAILED);
        // 同一個網路先自己重試幾次（例如路由器重開）；之後交給背景 task 重新掃描挑網路
        if (s_auto && s_fail_count <= 3) esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = (ip_event_got_ip_t *)data;
        ESP_LOGI(TAG, "got ip " IPSTR, IP2STR(&e->ip_info.ip));
        s_up_us = esp_timer_get_time();
        if (s_drop_us) {
            ESP_LOGW(TAG, "BACK after %u ms, %d tries (was DROP #%u reason %d (%s) rssi=%d ps=%s scr=%s cable=%d)",
                     (unsigned)((s_up_us - s_drop_us) / 1000), s_fail_count, s_drop.n, s_drop.reason,
                     reason_name(s_drop.reason), s_drop.rssi, s_drop.deep ? "deep" : "normal",
                     scr_name(s_drop.ctx), (s_drop.ctx >> 2) & 1);
            s_drop_us = 0;
        }
        s_fail_count = 0;
        xEventGroupClearBits(s_events, BIT_FAILED);
        xEventGroupSetBits(s_events, BIT_GOT_IP);
    }
}

// ---------- 掃描與連線 ----------

static void scan_networks(void)
{
    s_scan_count = 0;
    wifi_scan_config_t sc = { .show_hidden = false };
    if (esp_wifi_scan_start(&sc, true) != ESP_OK) return;
    uint16_t n = 24;
    wifi_ap_record_t *recs = calloc(n, sizeof(wifi_ap_record_t));
    if (!recs) {
        esp_wifi_clear_ap_list();
        return;
    }
    if (esp_wifi_scan_get_ap_records(&n, recs) == ESP_OK) {
        // 驅動已依訊號強弱排序；同名的只留最強的
        for (int i = 0; i < n && s_scan_count < MAX_SCAN; i++) {
            const char *ssid = (const char *)recs[i].ssid;
            if (!ssid[0]) continue;
            bool dup = false;
            for (int j = 0; j < s_scan_count; j++) dup |= strcmp(s_scan[j].ssid, ssid) == 0;
            if (dup) continue;
            scan_item_t *it = &s_scan[s_scan_count++];
            size_t len = strnlen(ssid, sizeof(it->ssid) - 1);
            memcpy(it->ssid, ssid, len);
            it->ssid[len] = '\0';
            it->rssi = recs[i].rssi;
            it->secure = recs[i].authmode != WIFI_AUTH_OPEN;
        }
    }
    free(recs);
}

static chat_net_status_cb_t s_progress_cb;   // 設定模式時：連線中每 2 秒回報一次

// channel = 0：一般連線；1～13：先在這個頻道找（醒來快速重連用）
static bool try_connect_ch(const char *ssid, const char *pass, int timeout_ms, uint8_t channel)
{
    wifi_config_t sta = { 0 };
    memcpy(sta.sta.ssid, ssid, strnlen(ssid, sizeof(sta.sta.ssid)));
    memcpy(sta.sta.password, pass, strnlen(pass, sizeof(sta.sta.password)));
    sta.sta.channel = channel;
    sta.sta.threshold.authmode = pass[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
    sta.sta.listen_interval = PS_LISTEN_INTERVAL;   // 深度省電時每幾個 beacon 醒一次（連線時就要告訴路由器）
    bool prev_auto = s_auto;
    s_auto = false;                       // 這段自己控制重試次數
    esp_wifi_disconnect();
    esp_wifi_set_config(WIFI_IF_STA, &sta);
    memset(&sta, 0, sizeof(sta));

    xEventGroupClearBits(s_events, BIT_GOT_IP | BIT_FAILED);
    s_fail_count = 0;
    esp_wifi_connect();
    bool ok = false;
    s_last_reason = 0;
    for (int waited = 0; waited < timeout_ms; waited += 500) {
        if (s_progress_cb && waited % 2000 == 0 && waited > 0) {
            char msg[96];
            snprintf(msg, sizeof(msg), "正在連線… %d 秒（記憶體 %u KB，代碼 %d）", waited / 1000,
                     (unsigned)(esp_get_free_heap_size() / 1024), s_last_reason);
            s_progress_cb(msg);
        }
        EventBits_t b = xEventGroupWaitBits(s_events, BIT_GOT_IP | BIT_FAILED, pdFALSE, pdFALSE,
                                            pdMS_TO_TICKS(500));
        if (b & BIT_GOT_IP) { ok = true; break; }
        if (b & BIT_FAILED) {
            xEventGroupClearBits(s_events, BIT_FAILED);
            if (s_fail_count >= 3) break;     // 密碼錯或連不上，換下一組
            esp_wifi_connect();
        }
    }
    if (!ok) esp_wifi_disconnect();
    s_fail_count = 0;
    s_auto = prev_auto;
    return ok;
}

static bool try_connect(const char *ssid, const char *pass, int timeout_ms)
{
    return try_connect_ch(ssid, pass, timeout_ms, 0);
}

// 深度睡眠醒來：直接在上次的頻道連上次的網路，不先掃描。失敗就回傳 false，改走一般流程。
static bool connect_last_fast(void)
{
    if (!s_rtc_ssid[0] || s_rtc_channel < 1 || s_rtc_channel > 14) return false;
    int k = saved_find(s_rtc_ssid);
    if (k < 0) return false;
    if (s_status_cb) {
        char msg[64];
        snprintf(msg, sizeof(msg), "連線到 %.32s…", s_saved[k].ssid);
        s_status_cb(msg);
    }
    int64_t t0 = esp_timer_get_time();
    bool ok = try_connect_ch(s_saved[k].ssid, s_saved[k].pass, 6000, s_rtc_channel);
    ESP_LOGI(TAG, "fast reconnect ch%u: %s (%d ms)", s_rtc_channel, ok ? "ok" : "failed",
             (int)((esp_timer_get_time() - t0) / 1000));
    if (!ok) s_rtc_channel = 0;   // 下次別再試這個頻道
    return ok;
}

// 掃描並連上最強的已儲存網路；回傳是否成功
static bool connect_best_known(int per_try_ms)
{
    if (s_saved_count == 0) return false;
    scan_networks();
    for (int i = 0; i < s_scan_count; i++) {   // 由強到弱
        int k = saved_find(s_scan[i].ssid);
        if (k < 0) continue;
        if (s_status_cb) {
            char msg[64];
            snprintf(msg, sizeof(msg), "連線到 %.32s…", s_scan[i].ssid);
            s_status_cb(msg);
        }
        if (try_connect(s_saved[k].ssid, s_saved[k].pass, per_try_ms)) {
            if (k != 0) {                      // 最近用過的排前面
                saved_net_t n = s_saved[k];
                saved_put_front(n.ssid, n.pass);
                memset(&n, 0, sizeof(n));
            }
            return true;
        }
    }
    return false;
}

// 背景：沒連線時定期重新掃描、挑網路（例如從家裡走到外面開手機熱點）
static void reconnect_task(void *arg)
{
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(RESCAN_MS));
        if (!s_auto || s_in_setup || chat_net_connected()) continue;
        if (xSemaphoreTake(s_wifi_lock, 0) != pdTRUE) continue;
        ESP_LOGI(TAG, "offline, rescanning");
        connect_best_known(12000);
        xSemaphoreGive(s_wifi_lock);
    }
}

// ---------- 公開 API ----------

esp_err_t chat_net_init(void)
{
    if (s_initialized) return ESP_OK;
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    if (err != ESP_OK) return err;
    ESP_ERROR_CHECK(esp_netif_init());
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;
    esp_netif_create_default_wifi_sta();
    esp_netif_create_default_wifi_ap();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&cfg);
    if (err != ESP_OK) return err;

    s_events = xEventGroupCreate();
    s_submit = xSemaphoreCreateBinary();
    s_wifi_lock = xSemaphoreCreateMutex();
    if (!s_events || !s_submit || !s_wifi_lock) return ESP_ERR_NO_MEM;

    saved_load();
    saved_migrate_legacy();
    // 帳密改由我們自己管理；驅動只放在 RAM，避免舊的單組設定互相覆蓋
    esp_wifi_set_storage(WIFI_STORAGE_RAM);

    esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi_event, NULL, NULL);
    esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi_event, NULL, NULL);
    xTaskCreate(reconnect_task, "wifi_rescan", 4096, NULL, 3, NULL);
    s_initialized = true;
    return ESP_OK;
}

void chat_net_set_status_cb(chat_net_status_cb_t cb) { s_status_cb = cb; }

void chat_net_device_id(char *out, size_t cap)
{
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(out, cap, "%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

void chat_net_badge_key(char out[65])
{
    static char key[65];
    if (!key[0]) {
        nvs_handle_t h;
        if (nvs_open("badge", NVS_READWRITE, &h) == ESP_OK) {
            size_t n = sizeof(key);
            if (nvs_get_str(h, "key", key, &n) != ESP_OK || strlen(key) != 64) {
                uint8_t r[32];
                esp_fill_random(r, sizeof(r));   // Wi-Fi 開著時才叫，亂數是真的
                for (int i = 0; i < 32; i++) snprintf(key + i * 2, 3, "%02x", r[i]);
                if (nvs_set_str(h, "key", key) != ESP_OK || nvs_commit(h) != ESP_OK) key[0] = 0;   // 存不起來就不用：不然重開就換一把，伺服器會不認
            }
            nvs_close(h);
        }
    }
    memcpy(out, key, sizeof(key));
}

void chat_net_save_network(const char *ssid, const char *pass)
{
    // 設定熱點開著時鎖可能一直被拿著：最多等 2 秒，拿不到也照存（存完馬上重開機）
    bool locked = s_wifi_lock && xSemaphoreTake(s_wifi_lock, pdMS_TO_TICKS(2000)) == pdTRUE;
    saved_put_front(ssid, pass);
    if (locked) xSemaphoreGive(s_wifi_lock);
}

void chat_net_forget_network(const char *ssid)
{
    bool locked = s_wifi_lock && xSemaphoreTake(s_wifi_lock, pdMS_TO_TICKS(2000)) == pdTRUE;
    saved_forget(ssid);
    if (locked) xSemaphoreGive(s_wifi_lock);
}

// 只給名稱（不給密碼），排在前面的先連
int chat_net_saved_names(char names[][33], int max)
{
    int n = s_saved_count < max ? s_saved_count : max;
    for (int i = 0; i < n; i++) {
        memcpy(names[i], s_saved[i].ssid, 33);
        names[i][32] = 0;
    }
    return n;
}

int chat_net_saved_max(void) { return MAX_SAVED; }

bool chat_net_has_credentials(void) { return s_saved_count > 0; }

bool chat_net_connected(void)
{
    return s_events && (xEventGroupGetBits(s_events) & BIT_GOT_IP);
}

int chat_net_rssi_last(void) { return s_rssi_last; }

unsigned chat_net_drop_count(void) { return s_drop.n; }

int chat_net_rssi(void)
{
    wifi_ap_record_t ap;
    if (!chat_net_connected() || esp_wifi_sta_get_ap_info(&ap) != ESP_OK) return -127;
    s_rssi_last = ap.rssi;
    return ap.rssi;
}

// ---- Wi-Fi 省電 ----
// 平常：輕度省電（MIN_MODEM，每個 DTIM 醒來收資料）。
// 用電池而且螢幕變暗／關掉時：深度省電（MAX_MODEM，每 PS_LISTEN_INTERVAL 個 beacon 才醒一次），連線保持。
// 跟伺服器來回時：完全不省電（回應比較快），做完回到上面兩種之一。
static volatile bool s_ps_fast;

static void ps_apply(void)
{
    esp_wifi_set_ps(s_ps_fast ? WIFI_PS_NONE : s_ps_deep ? WIFI_PS_MAX_MODEM : WIFI_PS_MIN_MODEM);
}

void chat_net_power_save_deep(bool deep)
{
    if (s_ps_deep == deep) return;
    s_ps_deep = deep;
    ESP_LOGI(TAG, "wifi power save %s", deep ? "deep" : "normal");
    if (!s_ps_fast) ps_apply();
}

void chat_net_radio_fast(bool on)
{
    s_ps_fast = on;
    ps_apply();
}

esp_err_t chat_net_connect(int timeout_ms)
{
    xSemaphoreTake(s_wifi_lock, portMAX_DELAY);
    esp_wifi_set_mode(WIFI_MODE_STA);
    esp_err_t err = esp_wifi_start();
    if (err != ESP_OK && err != ESP_ERR_WIFI_CONN) {
        xSemaphoreGive(s_wifi_lock);
        return err;
    }
    ps_apply();
    bool ok = connect_last_fast() || connect_best_known(timeout_ms);
    s_auto = true;
    xSemaphoreGive(s_wifi_lock);
    return ok ? ESP_OK : ESP_ERR_NOT_FOUND;
}

// ---------- 設定網頁 ----------

static void html_escape(const char *in, char *out, size_t cap)
{
    size_t o = 0;
    for (; *in && o + 7 < cap; in++) {
        const char *r = NULL;
        switch (*in) {
        case '&': r = "&amp;"; break;
        case '<': r = "&lt;"; break;
        case '>': r = "&gt;"; break;
        case '"': r = "&quot;"; break;
        case '\'': r = "&#39;"; break;
        default: break;
        }
        if (r) { size_t n = strlen(r); memcpy(out + o, r, n); o += n; }
        else out[o++] = *in;
    }
    out[o] = '\0';
}

// 「選擇要連線的網路（僅支援 2.4GHz）」
static const char PAGE_HEAD[] =
    "<!doctype html><html lang=zh-Hant><head><meta charset=utf-8>"
    "<meta name=viewport content='width=device-width,initial-scale=1'>"
    "<title>AI Passport Wi-Fi</title><style>"
    "body{font-family:-apple-system,sans-serif;background:#0b0f14;color:#e8eef2;padding:16px;max-width:440px;margin:auto}"
    "h2{margin:6px 0 4px}.sub{color:#7d8a96;font-size:14px;margin-bottom:14px}"
    ".net{display:flex;align-items:center;gap:10px;background:#161d26;border-radius:12px;padding:14px;margin:8px 0}"
    ".net input{width:20px;height:20px}.name{flex:1;font-size:17px;word-break:break-all}"
    ".tag{font-size:12px;background:#3fa97a;color:#0b0f14;border-radius:6px;padding:2px 6px;margin-left:6px}"
    ".bar{color:#7d8a96;font-size:13px}"
    "input[type=password],input[type=text]{width:100%;box-sizing:border-box;font-size:17px;padding:12px;margin:6px 0 12px;border-radius:10px;border:1px solid #334;background:#fff}"
    "button{width:100%;font-size:17px;padding:13px;border-radius:10px;border:0;background:#3fa97a;color:#0b0f14;font-weight:700;margin-top:6px}"
    ".ghost{background:#2a333d;color:#e8eef2;font-weight:400}.m{color:#f0a63a}"
    "details{margin-top:18px;color:#7d8a96}</style></head><body>"
    "<h2>AI Passport &middot; Wi-Fi</h2><div class=sub>"
    "\xE9\x81\xB8\xE6\x93\x87\xE8\xA6\x81\xE9\x80\xA3\xE7\xB7\x9A\xE7\x9A\x84\xE7\xB6\xB2\xE8\xB7\xAF\xEF\xBC\x88\xE5\x83\x85\xE6\x94\xAF\xE6\x8F\xB4 2.4GHz\xEF\xBC\x89"
    "</div>";

static const char *bars(int8_t rssi)
{
    if (rssi >= -55) return "\xE2\x96\x82\xE2\x96\x84\xE2\x96\x86\xE2\x96\x88";
    if (rssi >= -67) return "\xE2\x96\x82\xE2\x96\x84\xE2\x96\x86";
    if (rssi >= -78) return "\xE2\x96\x82\xE2\x96\x84";
    return "\xE2\x96\x82";
}

static esp_err_t page_get(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_sendstr_chunk(req, PAGE_HEAD);
    char buf[420], esc[110];
    if (s_page_msg[0]) {
        snprintf(buf, sizeof(buf), "<p class=m>%s</p>", s_page_msg);
        httpd_resp_sendstr_chunk(req, buf);
    }
    httpd_resp_sendstr_chunk(req, "<form method=post action=/save>");
    bool first = true;
    for (int i = 0; i < s_scan_count; i++) {
        html_escape(s_scan[i].ssid, esc, sizeof(esc));
        bool saved = saved_find(s_scan[i].ssid) >= 0;
        snprintf(buf, sizeof(buf),
                 "<label class=net><input type=radio name=s value=\"%s\"%s data-saved=%d>"
                 "<span class=name>%s%s</span><span class=bar>%s%s</span></label>",
                 esc, first ? " checked" : "", saved ? 1 : 0, esc,
                 saved ? "<span class=tag>\xE5\xB7\xB2\xE5\x84\xB2\xE5\xAD\x98</span>" : "",
                 s_scan[i].secure ? "\xF0\x9F\x94\x92 " : "", bars(s_scan[i].rssi));
        httpd_resp_sendstr_chunk(req, buf);
        first = false;
    }
    if (s_scan_count == 0) {
        // 「沒掃到網路，請用下方手動輸入」
        httpd_resp_sendstr_chunk(req, "<p class=m>\xE6\xB2\x92\xE6\x8E\x83\xE5\x88\xB0\xE7\xB6\xB2\xE8\xB7\xAF\xEF\xBC\x8C\xE8\xAB\x8B\xE7\x94\xA8\xE4\xB8\x8B\xE6\x96\xB9\xE6\x89\x8B\xE5\x8B\x95\xE8\xBC\xB8\xE5\x85\xA5</p>");
    }
    // 密碼 / 連線 / 手動輸入網路名稱
    httpd_resp_sendstr_chunk(req,
        "<div id=pw><input type=password name=p placeholder='\xE5\xAF\x86\xE7\xA2\xBC' autocomplete=off></div>"
        "<button>\xE9\x80\xA3\xE7\xB7\x9A</button>"
        "<details><summary>\xE6\x89\x8B\xE5\x8B\x95\xE8\xBC\xB8\xE5\x85\xA5\xE7\xB6\xB2\xE8\xB7\xAF\xE5\x90\x8D\xE7\xA8\xB1</summary>"
        "<input type=text name=m placeholder='Wi-Fi' autocomplete=off autocapitalize=none></details>"
        "</form>");
    // 已儲存的網路（可以忘記）
    if (s_saved_count > 0) {
        httpd_resp_sendstr_chunk(req, "<details><summary>\xE5\xB7\xB2\xE5\x84\xB2\xE5\xAD\x98\xE7\x9A\x84\xE7\xB6\xB2\xE8\xB7\xAF</summary>");
        for (int i = 0; i < s_saved_count; i++) {
            html_escape(s_saved[i].ssid, esc, sizeof(esc));
            snprintf(buf, sizeof(buf),
                     "<form method=post action=/forget><input type=hidden name=s value=\"%s\">"
                     "<div class=net><span class=name>%s</span>"
                     "<button class=ghost style='width:auto;margin:0'>\xE5\xBF\x98\xE8\xA8\x98</button></div></form>",
                     esc, esc);
            httpd_resp_sendstr_chunk(req, buf);
        }
        httpd_resp_sendstr_chunk(req, "</details>");
    }
    // 選到已儲存的網路時隱藏密碼欄
    httpd_resp_sendstr_chunk(req,
        "<script>function u(){var r=document.querySelector('input[name=s]:checked');"
        "document.getElementById('pw').style.display=(r&&r.dataset.saved=='1')?'none':'block'}"
        "document.querySelectorAll('input[name=s]').forEach(function(e){e.onchange=u});u();</script>"
        "</body></html>");
    return httpd_resp_sendstr_chunk(req, NULL);
}

static void url_decode(char *s)
{
    char *o = s;
    for (; *s; s++) {
        if (*s == '+') *o++ = ' ';
        else if (*s == '%' && isxdigit((unsigned char)s[1]) && isxdigit((unsigned char)s[2])) {
            char hex[3] = { s[1], s[2], 0 };
            *o++ = (char)strtol(hex, NULL, 16);
            s += 2;
        } else *o++ = *s;
    }
    *o = '\0';
}

static void form_field(const char *body, const char *key, char *out, size_t cap)
{
    out[0] = '\0';
    size_t klen = strlen(key);
    const char *p = body;
    while (p && *p) {
        if (strncmp(p, key, klen) == 0 && p[klen] == '=') {
            p += klen + 1;
            size_t n = strcspn(p, "&");
            char tmp[200];
            if (n >= sizeof(tmp)) n = sizeof(tmp) - 1;
            memcpy(tmp, p, n);
            tmp[n] = '\0';
            url_decode(tmp);
            size_t m = strnlen(tmp, cap - 1);
            memcpy(out, tmp, m);
            out[m] = '\0';
            memset(tmp, 0, sizeof(tmp));
            return;
        }
        p = strchr(p, '&');
        if (p) p++;
    }
}

static int read_body(httpd_req_t *req, char *body, size_t cap)
{
    int len = req->content_len;
    if (len <= 0 || len >= (int)cap) return -1;
    int got = 0;
    while (got < len) {
        int r = httpd_req_recv(req, body + got, len - got);
        if (r <= 0) return -1;
        got += r;
    }
    body[got] = '\0';
    return got;
}

static esp_err_t redirect_home(httpd_req_t *req)
{
    httpd_resp_set_status(req, "303 See Other");
    httpd_resp_set_hdr(req, "Location", "/");
    return httpd_resp_send(req, NULL, 0);
}

static esp_err_t save_post(httpd_req_t *req)
{
    char body[400];
    if (read_body(req, body, sizeof(body)) < 0) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad form");
        return ESP_FAIL;
    }
    char manual[33];
    form_field(body, "m", manual, sizeof(manual));
    if (manual[0]) memcpy(s_new_ssid, manual, sizeof(manual));
    else form_field(body, "s", s_new_ssid, sizeof(s_new_ssid));
    form_field(body, "p", s_new_pass, sizeof(s_new_pass));
    memset(body, 0, sizeof(body));
    if (!s_new_ssid[0]) return redirect_home(req);

    s_new_use_saved = (saved_find(s_new_ssid) >= 0 && !s_new_pass[0]);

    // 「連線中… 請看工牌螢幕。如果失敗，重新連上工牌熱點再開 192.168.4.1。」
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_sendstr(req,
        "<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width'>"
        "<body style='font-family:sans-serif;background:#0b0f14;color:#e8eef2;padding:20px'>"
        "<h3>\xE9\x80\xA3\xE7\xB7\x9A\xE4\xB8\xAD\xE2\x80\xA6</h3><p>\xE8\xAB\x8B\xE7\x9C\x8B\xE5\xB7\xA5\xE7\x89\x8C\xE8\x9E\xA2\xE5\xB9\x95\xE3\x80\x82"
        "\xE5\xA6\x82\xE6\x9E\x9C\xE5\xA4\xB1\xE6\x95\x97\xEF\xBC\x8C\xE9\x87\x8D\xE6\x96\xB0\xE9\x80\xA3\xE4\xB8\x8A\xE5\xB7\xA5\xE7\x89\x8C\xE7\x86\xB1\xE9\xBB\x9E\xE5\x86\x8D\xE9\x96\x8B 192.168.4.1\xE3\x80\x82</p></body>");
    xSemaphoreGive(s_submit);
    return ESP_OK;
}

static esp_err_t forget_post(httpd_req_t *req)
{
    char body[160], ssid[33];
    if (read_body(req, body, sizeof(body)) >= 0) {
        form_field(body, "s", ssid, sizeof(ssid));
        if (ssid[0]) saved_forget(ssid);
    }
    s_page_msg[0] = '\0';
    return redirect_home(req);
}

// http://192.168.4.1/log —— 工牌最近的系統紀錄（除錯用）
static esp_err_t log_get(httpd_req_t *req)
{
    char *buf = malloc(3200);
    if (!buf) return httpd_resp_send_500(req);
    size_t n = chat_log_copy_all(buf, 3200);
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t r = httpd_resp_send(req, buf, (ssize_t)n);
    free(buf);
    return r;
}

static esp_err_t redirect_get(httpd_req_t *req)
{
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
    return httpd_resp_send(req, NULL, 0);
}

esp_err_t chat_net_run_setup(char *ap_name, size_t ap_cap,
                             void (*on_ready)(const char *ap_name),
                             chat_net_status_cb_t on_status)
{
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    snprintf(ap_name, ap_cap, "Passport-%02X%02X", mac[4], mac[5]);

    s_in_setup = true;
    xSemaphoreTake(s_wifi_lock, portMAX_DELAY);
    s_auto = false;
    esp_wifi_disconnect();
    esp_wifi_stop();

    wifi_config_t ap = { 0 };
    size_t ap_len = strnlen(ap_name, sizeof(ap.ap.ssid));
    memcpy(ap.ap.ssid, ap_name, ap_len);
    ap.ap.ssid_len = ap_len;
    ap.ap.channel = 6;
    ap.ap.max_connection = 2;
    ap.ap.authmode = WIFI_AUTH_OPEN;
    esp_wifi_set_mode(WIFI_MODE_APSTA);
    esp_wifi_set_config(WIFI_IF_AP, &ap);
    esp_err_t err = esp_wifi_start();
    if (err != ESP_OK) {
        s_in_setup = false;
        xSemaphoreGive(s_wifi_lock);
        return err;
    }
    scan_networks();
    s_page_msg[0] = '\0';

    httpd_handle_t server = NULL;
    httpd_config_t hc = HTTPD_DEFAULT_CONFIG();
    hc.uri_match_fn = httpd_uri_match_wildcard;
    hc.stack_size = 6144;
    if ((err = httpd_start(&server, &hc)) != ESP_OK) {
        s_in_setup = false;
        xSemaphoreGive(s_wifi_lock);
        return err;
    }
    const httpd_uri_t u_root = { .uri = "/", .method = HTTP_GET, .handler = page_get };
    const httpd_uri_t u_save = { .uri = "/save", .method = HTTP_POST, .handler = save_post };
    const httpd_uri_t u_forget = { .uri = "/forget", .method = HTTP_POST, .handler = forget_post };
    const httpd_uri_t u_log = { .uri = "/log", .method = HTTP_GET, .handler = log_get };
    const httpd_uri_t u_any = { .uri = "/*", .method = HTTP_GET, .handler = redirect_get };
    httpd_register_uri_handler(server, &u_root);
    httpd_register_uri_handler(server, &u_save);
    httpd_register_uri_handler(server, &u_forget);
    httpd_register_uri_handler(server, &u_log);
    httpd_register_uri_handler(server, &u_any);

    if (on_ready) on_ready(ap_name);
    xSemaphoreTake(s_submit, 0);
    s_cancel = false;

    for (;;) {
        if (xSemaphoreTake(s_submit, pdMS_TO_TICKS(RESCAN_MS)) != pdTRUE) {
            // 沒人在操作網頁時，順便看看已儲存的網路是不是回來了（例如回到家）。
            // 有手機連著熱點就不掃，免得掃描換頻道把手機踢掉。
            wifi_sta_list_t sl;
            bool phone = esp_wifi_ap_get_sta_list(&sl) == ESP_OK && sl.num > 0;
            if (phone || s_saved_count == 0) continue;
            if (connect_best_known(10000)) {
                httpd_stop(server);
                s_auto = true;
                s_in_setup = false;
                esp_wifi_set_mode(WIFI_MODE_STA);
                xEventGroupSetBits(s_events, BIT_GOT_IP);
                xSemaphoreGive(s_wifi_lock);
                return ESP_OK;
            }
            scan_networks();   // 更新網頁上的清單
            continue;
        }
        if (s_cancel) {
            // 取消：關熱點，回到背景自動連已儲存的網路
            s_cancel = false;
            httpd_stop(server);
            esp_wifi_set_mode(WIFI_MODE_STA);
            s_fail_count = 0;
            s_auto = true;
            s_in_setup = false;
            xSemaphoreGive(s_wifi_lock);
            return ESP_ERR_TIMEOUT;
        }
        if (on_status) on_status("正在連線…");
        vTaskDelay(pdMS_TO_TICKS(500));  // 讓網頁回應先送出去

        char pass[65] = { 0 };
        if (s_new_use_saved) {
            int k = saved_find(s_new_ssid);
            if (k >= 0) memcpy(pass, s_saved[k].pass, sizeof(pass));
        } else {
            memcpy(pass, s_new_pass, sizeof(pass));
        }
        memset(s_new_pass, 0, sizeof(s_new_pass));

        s_progress_cb = on_status;
        bool ok = try_connect(s_new_ssid, pass, 20000);
        s_progress_cb = NULL;
        if (ok) {
            saved_put_front(s_new_ssid, pass);
            memset(pass, 0, sizeof(pass));
            if (on_status) on_status("連線成功！");
            vTaskDelay(pdMS_TO_TICKS(800));
            httpd_stop(server);
            s_auto = true;
            s_in_setup = false;
            esp_wifi_set_mode(WIFI_MODE_STA);  // 關掉熱點，STA 連線保持
            xEventGroupSetBits(s_events, BIT_GOT_IP);
            xSemaphoreGive(s_wifi_lock);
            return ESP_OK;
        }
        memset(pass, 0, sizeof(pass));
        scan_networks();
        // 「連不上「XXX」，請檢查密碼或確認是 2.4GHz」
        snprintf(s_page_msg, sizeof(s_page_msg),
                 "\xE9\x80\xA3\xE4\xB8\x8D\xE4\xB8\x8A\xE3\x80\x8C%.32s\xE3\x80\x8D\xEF\xBC\x8C\xE8\xAB\x8B\xE6\xAA\xA2\xE6\x9F\xA5\xE5\xAF\x86\xE7\xA2\xBC\xE6\x88\x96\xE7\xA2\xBA\xE8\xAA\x8D\xE6\x98\xAF 2.4GHz",
                 s_new_ssid);
        if (on_status) {
            int rs = s_last_reason;
            const char *why = (rs == 15 || rs == 204 || rs == 2 || rs == 202) ? "密碼可能打錯"
                            : (rs == 201) ? "找不到這個網路（可能是 5GHz）"
                            : "請檢查密碼或確認是 2.4GHz 網路";
            char msg[128];
            snprintf(msg, sizeof(msg), "連不上：%s（代碼 %d），請到網頁重試", why, rs);
            on_status(msg);
        }
    }
}

void chat_net_cancel_setup(void)
{
    if (!s_in_setup || s_saved_count == 0) return;   // 沒有任何已儲存網路時不能取消
    s_cancel = true;
    xSemaphoreGive(s_submit);
}
