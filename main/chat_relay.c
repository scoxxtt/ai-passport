// main/chat_relay.c —— 對講流程（在 app task 裡執行，可以阻塞）。
//
// 上傳：按下 OK 就立刻開始錄音（錄音 task 把 PCM 放進環形緩衝），同時在這裡建立
//       HTTPS 連線；連上後先送出緩衝裡已錄好的部分，再邊錄邊傳（chunked）。
//       緩衝只需涵蓋 TLS 握手那 1～2 秒，不必整段錄音放進 RAM（工牌沒有 PSRAM）。
// 回傳格式（見 passport-relay/src/index.js）：
//   "PPT1" | text_len u32 | text | rate u32 | 語音…（小端序）
//   rate = 0：沒有語音；rate = RATE_MP3：後面是 MP3（在這裡解碼）；其他：16-bit 單聲道 PCM 的取樣率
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
#include "mp3dec.h"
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
// 緩衝裡存的是 μ-law（每個樣本 1 byte），同樣記憶體能多存一倍時間。
// HTTPS 握手在 C3 上要 2～4 秒，緩衝要能撐過去，不然中間的話會被丟掉。
#define PREBUF_BYTES     (SAMPLE_RATE * 4)          // 4 秒
#define PREBUF_MID       (SAMPLE_RATE * 3)          // 3 秒
#define RATE_MP3         0x0033504Du   // "MP3\0"
#define MP3_IN_CAP       4096
#define MP3_OUT_SAMPLES  2304           // 一個 MP3 frame 最多 1152 樣本 × 2 聲道
#define PREBUF_MIN       (SAMPLE_RATE * 3 / 2)      // 記憶體不夠時退而求其次

// ---- 錄音 task ----
typedef struct {
    const chat_relay_io_t *io;
    StreamBufferHandle_t sb;
    volatile bool stop;        // 主流程要求停止（例如連線失敗）
    volatile bool done;        // 錄音 task 已結束
    volatile bool overflow;    // 緩衝滿過（連線太慢，掉了一些聲音）
} recorder_t;

// G.711 μ-law 編碼：16-bit → 8-bit，語音辨識幾乎聽不出差別，資料量減半
static uint8_t ulaw_encode(int16_t pcm)
{
    const int BIAS = 0x84, CLIP = 32635;
    int sign = (pcm >> 8) & 0x80;
    int v = sign ? -(int)pcm : pcm;
    if (v > CLIP) v = CLIP;
    v += BIAS;
    int exp = 7;
    for (int mask = 0x4000; (v & mask) == 0 && exp > 0; mask >>= 1) exp--;
    int man = (v >> (exp + 3)) & 0x0F;
    return (uint8_t)~(sign | (exp << 4) | man);
}

static void recorder_task(void *arg)
{
    recorder_t *r = (recorder_t *)arg;
    int16_t chunk[CHUNK_BYTES / 2];
    uint8_t law[CHUNK_BYTES / 2];
    for (int i = 0; i < 2; i++) bsp_audio_read(chunk, CHUNK_BYTES);   // 丟掉殘留的舊資料
    int64_t t0 = esp_timer_get_time();
    int last_sec = -1;
    for (;;) {
        int ms = (int)((esp_timer_get_time() - t0) / 1000);
        if (r->stop || !*r->io->holding || ms >= MAX_RECORD_MS) break;
        if (bsp_audio_read(chunk, CHUNK_BYTES) != ESP_OK) break;
        for (int i = 0; i < CHUNK_BYTES / 2; i++) law[i] = ulaw_encode(chunk[i]);
        if (xStreamBufferSend(r->sb, law, sizeof(law), 0) != sizeof(law)) r->overflow = true;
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

// ---- 播放：把任意取樣率的單聲道 PCM 轉成 16kHz 送出（線性內插）----
typedef struct {
    uint32_t pos;      // 下一個輸出樣本在輸入中的位置（Q16，可以是 -1 表示上一段的最後一個）
    int16_t prev;      // 上一段的最後一個樣本
    int16_t out[640];
    int n_out;
} resampler_t;

static esp_err_t rs_flush(resampler_t *rs)
{
    esp_err_t e = ESP_OK;
    if (rs->n_out) e = bsp_audio_write(rs->out, rs->n_out * 2);
    rs->n_out = 0;
    return e;
}

static esp_err_t rs_push(resampler_t *rs, const int16_t *in, int n, int rate)
{
    if (n <= 0) return ESP_OK;
    if (rate == SAMPLE_RATE) {   // 不用轉
        for (int i = 0; i < n; i++) {
            rs->out[rs->n_out++] = in[i];
            if (rs->n_out == 640 && rs_flush(rs) != ESP_OK) return ESP_FAIL;
        }
        rs->prev = in[n - 1];
        return ESP_OK;
    }
    const int32_t step = (int32_t)(((int64_t)rate << 16) / SAMPLE_RATE);
    int32_t pos = (int32_t)rs->pos;   // 相對於這一段開頭，-65536 = 上一段最後一個
    while (((pos >> 16) + 1) < n) {
        int idx = pos >> 16;              // 可能是 -1
        int32_t frac = pos & 0xFFFF;
        int32_t a = idx < 0 ? rs->prev : in[idx];
        int32_t b = in[idx + 1];
        rs->out[rs->n_out++] = (int16_t)(a + (((b - a) * frac) >> 16));
        if (rs->n_out == 640 && rs_flush(rs) != ESP_OK) return ESP_FAIL;
        pos += step;
    }
    rs->pos = (uint32_t)(pos - (n << 16));
    rs->prev = in[n - 1];
    return ESP_OK;
}

// 一段聲音的大小（0～100），給嘴巴動畫用
static int pcm_level(const int16_t *s, int n)
{
    if (n <= 0) return 0;
    int64_t sum = 0;
    for (int i = 0; i < n; i++) sum += s[i] < 0 ? -s[i] : s[i];
    int avg = (int)(sum / n);           // 說話時大約 500～6000
    int lv = avg / 40;
    return lv > 100 ? 100 : lv;
}

// 邊收 MP3 邊解碼邊播。回傳 ESP_OK 表示播完（或連線結束）。
static esp_err_t play_mp3(esp_http_client_handle_t c, const chat_relay_io_t *io)
{
    uint8_t *in = malloc(MP3_IN_CAP);
    int16_t *pcm = malloc(MP3_OUT_SAMPLES * sizeof(int16_t));
    resampler_t *rs = calloc(1, sizeof(resampler_t));
    HMP3Decoder dec = MP3InitDecoder();
    log_heap("mp3");
    if (!in || !pcm || !rs || !dec) {
        ESP_LOGE(TAG, "mp3: out of memory");
        free(in); free(pcm); free(rs);
        if (dec) MP3FreeDecoder(dec);
        return ESP_ERR_NO_MEM;
    }
    rs->pos = (uint32_t)(-65536);
    int fill = 0;
    bool eof = false, need = false;
    int frames = 0;
    for (;;) {
        // 補資料：緩衝少於一半、或解碼器說資料不夠時就讀
        while (!eof && (fill < MP3_IN_CAP / 2 || need) && fill < MP3_IN_CAP) {
            int r = esp_http_client_read(c, (char *)in + fill, MP3_IN_CAP - fill);
            if (r <= 0) { eof = true; break; }
            fill += r;
            need = false;
        }
        if (fill <= 0) break;
        int off = MP3FindSyncWord(in, fill);
        if (off < 0) {               // 整段都找不到 frame 開頭：留最後一個 byte（可能是 0xFF）
            in[0] = in[fill - 1];
            fill = 1;
            if (eof) break;
            continue;
        }
        unsigned char *p = in + off;
        int left = fill - off;
        int err = MP3Decode(dec, &p, &left, pcm, 0);
        if (err == ERR_MP3_INDATA_UNDERFLOW) {   // 這個 frame 還沒收完整
            if (eof) break;
            memmove(in, in + off, fill - off);
            fill -= off;
            if (fill >= MP3_IN_CAP) fill = 0;      // 一個 frame 比緩衝還大：丟掉，避免卡死
            need = true;
            continue;
        }
        if (err != ERR_MP3_NONE && err != ERR_MP3_MAINDATA_UNDERFLOW) {
            // 壞掉的 frame：跳過這個同步字繼續找
            int skip = off + 1;
            memmove(in, in + skip, fill - skip);
            fill -= skip;
            continue;
        }
        if (err == ERR_MP3_NONE) {
            MP3FrameInfo fi;
            MP3GetLastFrameInfo(dec, &fi);
            int n = fi.outputSamps;
            if (fi.nChans == 2) {              // 立體聲就混成單聲道
                n /= 2;
                for (int i = 0; i < n; i++) pcm[i] = (int16_t)(((int32_t)pcm[2 * i] + pcm[2 * i + 1]) / 2);
            }
            if (frames++ == 0 && io->on_speaking) io->on_speaking();
            if (io->on_level) io->on_level(pcm_level(pcm, n));
            if (rs_push(rs, pcm, n, fi.samprate) != ESP_OK) break;
        }
        // 把用掉的部分移掉
        int used = (int)(p - in);
        memmove(in, p, fill - used);
        fill -= used;
    }
    rs_flush(rs);
    if (io->on_level) io->on_level(0);
    ESP_LOGI(TAG, "mp3 frames=%d", frames);
    MP3FreeDecoder(dec);
    free(in);
    free(pcm);
    free(rs);
    return ESP_OK;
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
    esp_http_client_set_header(c, "x-encoding", "mulaw");

    buf = malloc(PLAY_BYTES > CHUNK_BYTES ? PLAY_BYTES : CHUNK_BYTES);
    text = malloc(TEXT_CAP);
    if (!buf || !text) { set_error(io, "記憶體不足"); goto done; }

    if (bsp_audio_set_format(SAMPLE_RATE, 16, 1) != ESP_OK) { set_error(io, "麥克風啟動失敗"); goto done; }

    // 1. 先開始錄音（放進緩衝），使用者按下就能講話
    rec.io = io;
    rec.sb = xStreamBufferCreate(PREBUF_BYTES, 1);
    if (!rec.sb) rec.sb = xStreamBufferCreate(PREBUF_MID, 1);
    if (!rec.sb) rec.sb = xStreamBufferCreate(PREBUF_MIN, 1);
    if (!rec.sb) { set_error(io, "記憶體不足"); goto done; }
    if (xTaskCreate(recorder_task, "chat_rec", 4096, &rec, 6, NULL) != pdPASS) {
        rec.done = true;
        set_error(io, "記憶體不足");
        goto done;
    }
    if (io->on_seconds) io->on_seconds(1);
    log_heap("rec");

    // 2. 同時建立 HTTPS 連線
    int64_t t_open = esp_timer_get_time();
    if (esp_http_client_open(c, -1) != ESP_OK) {
        set_error(io, "連不上伺服器，請確認網路");
        goto done;
    }
    ESP_LOGI(TAG, "tls open %d ms", (int)((esp_timer_get_time() - t_open) / 1000));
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

    // 錄音早就結束了：先把錄音緩衝還給系統，MP3 解碼需要記憶體
    rec.stop = true;
    while (rec.sb && !rec.done) vTaskDelay(pdMS_TO_TICKS(10));
    if (rec.sb) { vStreamBufferDelete(rec.sb); rec.sb = NULL; }

    if (rate == RATE_MP3) {
        play_mp3(c, io);
        memset(buf, 0, PLAY_BYTES);   // 補一段靜音，讓最後一個字播完整
        for (int i = 0; i < 4; i++) bsp_audio_write(buf, PLAY_BYTES);
        result = ESP_OK;
        goto done;
    }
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
