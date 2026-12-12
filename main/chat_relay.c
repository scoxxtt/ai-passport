// main/chat_relay.c —— 對講流程（在 app task 裡執行，可以阻塞）。
//
// 上傳：按下 OK 就立刻開始錄音（錄音 task 把 PCM 放進環形緩衝），同時在這裡建立
//       HTTPS 連線；連上後先送出緩衝裡已錄好的部分，再邊錄邊傳（chunked）。
//       緩衝只需涵蓋 TLS 握手那 1～2 秒，不必整段錄音放進 RAM（工牌沒有 PSRAM）。
// 回傳格式（見 passport-relay/src/index.js）：
//   "PPT1" | text_len u32 | text | rate u32 | PCM 16-bit mono…（小端序）
#include "chat_relay.h"

#include "bsp_audio.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "chat_relay";

#define SAMPLE_RATE      16000
#define CHUNK_BYTES      640            // 20ms
#define MAX_RECORD_MS    12000
#define TEXT_CAP         1024
#define PLAY_BYTES       1024
#define PREBUF_BYTES     (SAMPLE_RATE * 2 * 3 / 2)   // 1.5 秒，涵蓋 TLS 握手
#define PREBUF_MIN       (SAMPLE_RATE * 2 * 3 / 4)   // 記憶體不夠時退而求其次

// ---- 錄音 task ----
typedef struct {
    const chat_relay_io_t *io;
    StreamBufferHandle_t sb;
    volatile bool stop;        // 主流程要求停止（例如連線失敗）
    volatile bool done;        // 錄音 task 已結束
    volatile bool overflow;    // 緩衝滿過（連線太慢，掉了一些聲音）
} recorder_t;

static void recorder_task(void *arg)
{
    recorder_t *r = (recorder_t *)arg;
    uint8_t chunk[CHUNK_BYTES];
    for (int i = 0; i < 2; i++) bsp_audio_read(chunk, CHUNK_BYTES);   // 丟掉殘留的舊資料
    int64_t t0 = esp_timer_get_time();
    int last_sec = -1;
    for (;;) {
        int ms = (int)((esp_timer_get_time() - t0) / 1000);
        if (r->stop || !*r->io->holding || ms >= MAX_RECORD_MS) break;
        if (bsp_audio_read(chunk, CHUNK_BYTES) != ESP_OK) break;
        if (xStreamBufferSend(r->sb, chunk, CHUNK_BYTES, 0) != CHUNK_BYTES) r->overflow = true;
        int sec = ms / 1000;
        if (sec != last_sec) {
            last_sec = sec;
            if (r->io->on_seconds) r->io->on_seconds(sec + 1);
        }
    }
    r->done = true;
    vTaskDelete(NULL);
}

static void set_error(const chat_relay_io_t *io, const char *msg)
{
    if (io->error && io->error_cap) snprintf(io->error, io->error_cap, "%s", msg);
}

static esp_err_t write_all(esp_http_client_handle_t c, const char *buf, int len)
{
    while (len > 0) {
        int w = esp_http_client_write(c, buf, len);
        if (w <= 0) return ESP_FAIL;
        buf += w;
        len -= w;
    }
    return ESP_OK;
}

static esp_err_t write_chunk(esp_http_client_handle_t c, const void *data, int len)
{
    char hdr[12];
    int n = snprintf(hdr, sizeof(hdr), "%x\r\n", len);
    if (write_all(c, hdr, n) != ESP_OK) return ESP_FAIL;
    if (len && write_all(c, data, len) != ESP_OK) return ESP_FAIL;
    return write_all(c, "\r\n", 2);
}

// 讀滿 len bytes；回傳實際讀到的數量（連線結束會少於 len）
static int read_full(esp_http_client_handle_t c, void *buf, int len)
{
    int got = 0;
    while (got < len) {
        int r = esp_http_client_read(c, (char *)buf + got, len - got);
        if (r <= 0) break;
        got += r;
    }
    return got;
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void log_heap(const char *where)
{
    ESP_LOGI(TAG, "[%s] free=%u largest=%u", where,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
}

esp_err_t chat_relay_talk(const chat_relay_io_t *io)
{
    esp_err_t result = ESP_FAIL;
    recorder_t rec = { 0 };
    uint8_t *buf = NULL;
    char *text = NULL;
    log_heap("start");

    esp_http_client_config_t cfg = {
        .url = CONFIG_CHAT_RELAY_URL,
        .method = HTTP_METHOD_POST,
        .timeout_ms = 30000,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .buffer_size = 2048,
        .buffer_size_tx = 1024,
        .keep_alive_enable = false,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) { set_error(io, "記憶體不足"); return ESP_ERR_NO_MEM; }
    esp_http_client_set_header(c, "content-type", "application/octet-stream");
    esp_http_client_set_header(c, "x-device-id", io->device_id);
    esp_http_client_set_header(c, "x-sample-rate", "16000");

    buf = malloc(PLAY_BYTES > CHUNK_BYTES ? PLAY_BYTES : CHUNK_BYTES);
    text = malloc(TEXT_CAP);
    if (!buf || !text) { set_error(io, "記憶體不足"); goto done; }

    if (bsp_audio_set_format(SAMPLE_RATE, 16, 1) != ESP_OK) { set_error(io, "麥克風啟動失敗"); goto done; }

    // 1. 先開始錄音（放進緩衝），使用者按下就能講話
    rec.io = io;
    rec.sb = xStreamBufferCreate(PREBUF_BYTES, 1);
    if (!rec.sb) rec.sb = xStreamBufferCreate(PREBUF_MIN, 1);
    if (!rec.sb) { set_error(io, "記憶體不足"); goto done; }
    if (xTaskCreate(recorder_task, "chat_rec", 3072, &rec, 6, NULL) != pdPASS) {
        rec.done = true;
        set_error(io, "記憶體不足");
        goto done;
    }
    if (io->on_seconds) io->on_seconds(1);
    log_heap("rec");

    // 2. 同時建立 HTTPS 連線
    if (esp_http_client_open(c, -1) != ESP_OK) {
        set_error(io, "連不上伺服器，請確認網路");
        goto done;
    }
    log_heap("tls");

    // 3. 把緩衝裡的聲音送出去，直到錄音結束而且緩衝清空
    for (;;) {
        size_t n = xStreamBufferReceive(rec.sb, buf, CHUNK_BYTES, pdMS_TO_TICKS(40));
        if (n > 0) {
            if (write_chunk(c, buf, (int)n) != ESP_OK) { set_error(io, "上傳中斷，請再試一次"); goto done; }
        } else if (rec.done && xStreamBufferIsEmpty(rec.sb)) {
            break;
        }
    }
    if (rec.overflow) ESP_LOGW(TAG, "prebuffer overflowed; some audio dropped");
    if (write_chunk(c, NULL, 0) != ESP_OK) { set_error(io, "上傳中斷，請再試一次"); goto done; }
    if (io->on_thinking) io->on_thinking();

    // 3. 等回答
    int64_t len = esp_http_client_fetch_headers(c);
    int status = esp_http_client_get_status_code(c);
    ESP_LOGI(TAG, "status=%d len=%lld", status, (long long)len);
    if (status != 200) {
        snprintf(text, TEXT_CAP, "伺服器回應錯誤（%d）", status);
        set_error(io, text);
        goto done;
    }
    uint8_t hdr[8];
    if (read_full(c, hdr, 8) != 8 || memcmp(hdr, "PPT1", 4) != 0) { set_error(io, "回應格式不對"); goto done; }
    uint32_t tlen = le32(hdr + 4);
    uint32_t keep = tlen < TEXT_CAP - 1 ? tlen : TEXT_CAP - 1;
    if (read_full(c, text, keep) != (int)keep) { set_error(io, "回應中斷"); goto done; }
    for (uint32_t skip = tlen - keep; skip > 0;) {   // 太長的部分丟掉
        int r = read_full(c, buf, skip > PLAY_BYTES ? PLAY_BYTES : skip);
        if (r <= 0) break;
        skip -= r;
    }
    // 截斷時不要切在 UTF-8 字元中間
    if (keep < tlen) {   // 被截斷：去掉最後一個（可能不完整的）字
        while (keep > 0 && ((uint8_t)text[keep - 1] & 0xC0) == 0x80) keep--;
        if (keep > 0 && (uint8_t)text[keep - 1] >= 0xC0) keep--;
    }
    text[keep] = '\0';
    if (io->on_text) io->on_text(text);

    uint8_t rate_b[4];
    if (read_full(c, rate_b, 4) != 4) { result = ESP_OK; goto done; }
    uint32_t rate = le32(rate_b);
    if (rate == 0) { result = ESP_OK; goto done; }   // 沒有語音（例如 TTS 額度用完）
    if (rate != SAMPLE_RATE && bsp_audio_set_format(rate, 16, 1) != ESP_OK) { result = ESP_OK; goto done; }

    // 4. 邊收邊播
    if (io->on_speaking) io->on_speaking();
    int carry = 0;   // 上一包剩下的奇數 byte
    for (;;) {
        int r = esp_http_client_read(c, (char *)buf + carry, PLAY_BYTES - carry);
        if (r <= 0) break;
        int total = carry + r;
        int even = total & ~1;
        if (even && bsp_audio_write(buf, even) != ESP_OK) break;
        carry = total - even;
        if (carry) buf[0] = buf[even];
    }
    // 補一段靜音，讓最後一個字播完整
    memset(buf, 0, PLAY_BYTES);
    for (int i = 0; i < 4; i++) bsp_audio_write(buf, PLAY_BYTES);
    if (rate != SAMPLE_RATE) bsp_audio_set_format(SAMPLE_RATE, 16, 1);
    result = ESP_OK;

done:
    // 確定錄音 task 已經結束，才能釋放緩衝
    rec.stop = true;
    while (rec.sb && !rec.done) vTaskDelay(pdMS_TO_TICKS(10));
    if (rec.sb) vStreamBufferDelete(rec.sb);
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    free(buf);
    free(text);
    log_heap("end");
    return result;
}
