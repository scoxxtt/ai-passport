// main/chat_net.c —— Wi-Fi 連線 + SoftAP 網頁配網。
//
// 配網流程：工牌開一個沒有密碼的熱點 Passport-XXXX → 手機連上後開 http://192.168.4.1
//          → 網頁選網路、輸入密碼 → 工牌試連，成功就把帳密存進 Flash（ESP-IDF 內建
//          的 Wi-Fi NVS 儲存）並關閉熱點。HTTP 回呼只負責解析和通知，不在裡面連網。
// 密碼只存在 Wi-Fi 驅動的 NVS 裡，不寫進 log。
#include "chat_net.h"

#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "nvs_flash.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "chat_net";

#define BIT_GOT_IP   BIT0
#define BIT_FAILED   BIT1
#define MAX_SCAN     12

static EventGroupHandle_t s_events;
static bool s_initialized;
static volatile bool s_auto_reconnect;
static volatile int s_fail_count;

// 設定網頁共用狀態
static SemaphoreHandle_t s_submit;
static char s_new_ssid[33];
static char s_new_pass[65];
static char s_scan[MAX_SCAN][33];
static int s_scan_count;
static char s_page_msg[96];

static void on_wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(s_events, BIT_GOT_IP);
        s_fail_count++;
        xEventGroupSetBits(s_events, BIT_FAILED);
        if (s_auto_reconnect) esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = (ip_event_got_ip_t *)data;
        ESP_LOGI(TAG, "got ip " IPSTR, IP2STR(&e->ip_info.ip));
        s_fail_count = 0;
        xEventGroupClearBits(s_events, BIT_FAILED);
        xEventGroupSetBits(s_events, BIT_GOT_IP);
    }
}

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
    esp_wifi_set_storage(WIFI_STORAGE_FLASH);

    s_events = xEventGroupCreate();
    s_submit = xSemaphoreCreateBinary();
    if (!s_events || !s_submit) return ESP_ERR_NO_MEM;
    esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi_event, NULL, NULL);
    esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi_event, NULL, NULL);
    s_initialized = true;
    return ESP_OK;
}

void chat_net_device_id(char *out, size_t cap)
{
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(out, cap, "%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

bool chat_net_has_credentials(void)
{
    wifi_config_t c = {0};
    if (esp_wifi_get_config(WIFI_IF_STA, &c) != ESP_OK) return false;
    return c.sta.ssid[0] != '\0';
}

bool chat_net_connected(void)
{
    return s_events && (xEventGroupGetBits(s_events) & BIT_GOT_IP);
}

esp_err_t chat_net_connect(int timeout_ms)
{
    s_auto_reconnect = true;
    xEventGroupClearBits(s_events, BIT_GOT_IP | BIT_FAILED);
    esp_wifi_set_mode(WIFI_MODE_STA);
    esp_err_t err = esp_wifi_start();
    if (err != ESP_OK && err != ESP_ERR_WIFI_CONN) return err;
    esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
    esp_wifi_connect();
    EventBits_t b = xEventGroupWaitBits(s_events, BIT_GOT_IP, pdFALSE, pdFALSE, pdMS_TO_TICKS(timeout_ms));
    return (b & BIT_GOT_IP) ? ESP_OK : ESP_ERR_TIMEOUT;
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
        default: break;
        }
        if (r) { size_t n = strlen(r); memcpy(out + o, r, n); o += n; }
        else out[o++] = *in;
    }
    out[o] = '\0';
}

static esp_err_t page_get(httpd_req_t *req)
{
    // 網頁文字不顯示在工牌螢幕上。
    static const char head[] =                                                    // glyph-check: ignore
        "<!doctype html><html><head><meta charset=utf-8>"
        "<meta name=viewport content='width=device-width,initial-scale=1'>"
        "<title>AI Passport Wi-Fi</title><style>"
        "body{font-family:-apple-system,sans-serif;background:#0b0f14;color:#e8eef2;padding:20px;max-width:420px;margin:auto}"
        "input,select,button{width:100%;box-sizing:border-box;font-size:17px;padding:12px;margin:6px 0 14px;border-radius:10px;border:1px solid #334}"
        "button{background:#3fa97a;color:#0b0f14;font-weight:700;border:0}"
        ".m{color:#f0a63a}</style></head><body>"
        "<h2>AI Passport &middot; Wi-Fi</h2>";
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_sendstr_chunk(req, head);

    char buf[160];
    if (s_page_msg[0]) {
        snprintf(buf, sizeof(buf), "<p class=m>%s</p>", s_page_msg);
        httpd_resp_sendstr_chunk(req, buf);
    }
    httpd_resp_sendstr_chunk(req,
        "<form method=post action=/save>"
        "<label>Wi-Fi (2.4GHz)</label><input name=s list=n required autocomplete=off>"  // glyph-check: ignore
        "<datalist id=n>");
    char esc[100];
    for (int i = 0; i < s_scan_count; i++) {
        html_escape(s_scan[i], esc, sizeof(esc));
        snprintf(buf, sizeof(buf), "<option value=\"%s\">", esc);
        httpd_resp_sendstr_chunk(req, buf);
    }
    httpd_resp_sendstr_chunk(req,
        "</datalist><label>Password</label><input name=p type=password>"
        "<button>Save &amp; Connect</button></form></body></html>");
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
            if (n >= cap) n = cap - 1;
            memcpy(out, p, n);
            out[n] = '\0';
            url_decode(out);
            return;
        }
        p = strchr(p, '&');
        if (p) p++;
    }
}

static esp_err_t save_post(httpd_req_t *req)
{
    char body[256];
    int len = req->content_len;
    if (len <= 0 || len >= (int)sizeof(body)) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad form");
        return ESP_FAIL;
    }
    int got = 0;
    while (got < len) {
        int r = httpd_req_recv(req, body + got, len - got);
        if (r <= 0) return ESP_FAIL;
        got += r;
    }
    body[got] = '\0';
    form_field(body, "s", s_new_ssid, sizeof(s_new_ssid));
    form_field(body, "p", s_new_pass, sizeof(s_new_pass));
    if (!s_new_ssid[0]) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing ssid");
        return ESP_FAIL;
    }
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_sendstr(req,
        "<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width'>"
        "<body style='font-family:sans-serif;background:#0b0f14;color:#e8eef2;padding:20px'>"
        "<h3>Connecting&hellip;</h3><p>Look at the badge screen. "
        "If it fails, reconnect to the badge hotspot and open 192.168.4.1 again.</p></body>");
    xSemaphoreGive(s_submit);
    return ESP_OK;
}

static esp_err_t redirect_get(httpd_req_t *req)
{
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
    return httpd_resp_send(req, NULL, 0);
}

static void scan_networks(void)
{
    s_scan_count = 0;
    wifi_scan_config_t sc = { .show_hidden = false };
    if (esp_wifi_scan_start(&sc, true) != ESP_OK) return;
    uint16_t n = 20;
    wifi_ap_record_t *recs = calloc(n, sizeof(wifi_ap_record_t));
    if (!recs) return;
    if (esp_wifi_scan_get_ap_records(&n, recs) == ESP_OK) {
        for (int i = 0; i < n && s_scan_count < MAX_SCAN; i++) {
            const char *ssid = (const char *)recs[i].ssid;
            if (!ssid[0]) continue;
            bool dup = false;
            for (int j = 0; j < s_scan_count; j++) dup |= strcmp(s_scan[j], ssid) == 0;
            if (!dup) {
                size_t n = strnlen(ssid, sizeof(s_scan[0]) - 1);
                memcpy(s_scan[s_scan_count], ssid, n);
                s_scan[s_scan_count++][n] = '\0';
            }
        }
    }
    free(recs);
}

esp_err_t chat_net_run_setup(char *ap_name, size_t ap_cap,
                             void (*on_ready)(const char *ap_name),
                             chat_net_status_cb_t on_status)
{
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    snprintf(ap_name, ap_cap, "Passport-%02X%02X", mac[4], mac[5]);

    s_auto_reconnect = false;
    esp_wifi_disconnect();
    esp_wifi_stop();

    wifi_config_t ap = { 0 };
    snprintf((char *)ap.ap.ssid, sizeof(ap.ap.ssid), "%s", ap_name);
    ap.ap.ssid_len = strlen(ap_name);
    ap.ap.channel = 6;
    ap.ap.max_connection = 2;
    ap.ap.authmode = WIFI_AUTH_OPEN;
    esp_wifi_set_mode(WIFI_MODE_APSTA);
    esp_wifi_set_config(WIFI_IF_AP, &ap);
    esp_err_t err = esp_wifi_start();
    if (err != ESP_OK) return err;
    scan_networks();
    s_page_msg[0] = '\0';

    httpd_handle_t server = NULL;
    httpd_config_t hc = HTTPD_DEFAULT_CONFIG();
    hc.uri_match_fn = httpd_uri_match_wildcard;
    hc.stack_size = 6144;
    if ((err = httpd_start(&server, &hc)) != ESP_OK) return err;
    const httpd_uri_t u_root = { .uri = "/", .method = HTTP_GET, .handler = page_get };
    const httpd_uri_t u_save = { .uri = "/save", .method = HTTP_POST, .handler = save_post };
    const httpd_uri_t u_any = { .uri = "/*", .method = HTTP_GET, .handler = redirect_get };
    httpd_register_uri_handler(server, &u_root);
    httpd_register_uri_handler(server, &u_save);
    httpd_register_uri_handler(server, &u_any);

    if (on_ready) on_ready(ap_name);
    xSemaphoreTake(s_submit, 0);  // 清掉舊的通知

    for (;;) {
        xSemaphoreTake(s_submit, portMAX_DELAY);
        ESP_LOGI(TAG, "trying ssid len=%u", (unsigned)strlen(s_new_ssid));
        if (on_status) on_status("正在連線…");
        vTaskDelay(pdMS_TO_TICKS(500));  // 讓網頁回應先送出去

        wifi_config_t sta = { 0 };
        // ssid 最多 32 bytes、密碼最多 64 bytes，不一定以 '\0' 結尾（ESP-IDF 規定）
        memcpy(sta.sta.ssid, s_new_ssid, strnlen(s_new_ssid, sizeof(sta.sta.ssid)));
        memcpy(sta.sta.password, s_new_pass, strnlen(s_new_pass, sizeof(sta.sta.password)));
        sta.sta.threshold.authmode = s_new_pass[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
        memset(s_new_pass, 0, sizeof(s_new_pass));
        esp_wifi_disconnect();
        esp_wifi_set_config(WIFI_IF_STA, &sta);
        memset(&sta, 0, sizeof(sta));

        xEventGroupClearBits(s_events, BIT_GOT_IP | BIT_FAILED);
        s_fail_count = 0;
        esp_wifi_connect();
        // 最多等 20 秒；密碼錯誤時驅動會一直回報斷線，失敗三次就放棄
        bool ok = false;
        for (int t = 0; t < 40; t++) {
            EventBits_t b = xEventGroupWaitBits(s_events, BIT_GOT_IP | BIT_FAILED, pdTRUE, pdFALSE,
                                                pdMS_TO_TICKS(500));
            if (b & BIT_GOT_IP) { ok = true; break; }
            if (b & BIT_FAILED) {
                if (s_fail_count >= 3) break;
                esp_wifi_connect();
            }
        }
        if (ok) {
            if (on_status) on_status("連線成功！");
            vTaskDelay(pdMS_TO_TICKS(800));
            httpd_stop(server);
            s_auto_reconnect = true;
            esp_wifi_set_mode(WIFI_MODE_STA);  // 關掉熱點，STA 連線保持
            xEventGroupSetBits(s_events, BIT_GOT_IP);
            return ESP_OK;
        }
        esp_wifi_disconnect();
        snprintf(s_page_msg, sizeof(s_page_msg), "Could not connect to that network. Check the password (2.4GHz only).");
        if (on_status) on_status("連不上，請檢查密碼或確認是 2.4GHz 網路，再到網頁重試");
    }
}
