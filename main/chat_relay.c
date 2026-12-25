// main/chat_relay.c —— 對講流程（在 app task 裡執行，可以阻塞）。
//
// 上傳：按下 OK 就立刻開始錄音（錄音 task 把 PCM 放進環形緩衝），同時在這裡建立
//       HTTPS 連線；連上後先送出緩衝裡已錄好的部分，再邊錄邊傳（chunked）。
//       緩衝只需涵蓋 TLS 握手那 1～2 秒，不必整段錄音放進 RAM（工牌沒有 PSRAM）。
// 回傳格式（見 passport-relay/src/index.js）：
//   "PPT1" | text_len u32 | text | rate u32 | 語音…（小端序）
//   rate = 0：沒有語音；rate = RATE_MP3：後面是 MP3（在這裡解碼）；其他：16-bit 單聲道 PCM 的取樣率
#include "chat_net.h"
#include "chat_relay.h"

#include "bsp_audio.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_transport.h"
#include "esp_transport_ssl.h"
#include "esp_transport_ws.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "mp3dec.h"
#include "sdkconfig.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "chat_relay";

#define SAMPLE_RATE      16000
#define CHUNK_BYTES      640            // 20ms
#define MAX_RECORD_MS    12000
#define MAX_TYPE_MS      60000          // 語音輸入：一次最多一分鐘
#define TAP_MS           350            // 比這短＝短按
#define TAIL_MS          400            // 放開後多錄一點，句尾才不會不見；這段時間又按下去就當作沒放開
#define TEXT_CAP         1024
#define PLAY_BYTES       1024
// 緩衝裡存的是 μ-law（每個樣本 1 byte），同樣記憶體能多存一倍時間。
// HTTPS 握手在 C3 上要 2～4 秒，緩衝要能撐過去，不然中間的話會被丟掉。
#define RATE_MP3         0x0033504Du   // "MP3\0"
#define MP3_IN_CAP       4096
#define MP3_OUT_SAMPLES  2304           // 一個 MP3 frame 最多 1152 樣本 × 2 聲道
#define MP3_FIRST_FILL   720            // 開頭先湊這麼多就開始解碼（24kHz 48kbps 約 5 個 frame、0.12 秒）
#define PREBUF_MIN       (SAMPLE_RATE * 3 / 2)      // 1.5 秒
#define PREBUF_WS_MAX    (SAMPLE_RATE * 3)          // 常開連線版記憶體夠時用 3 秒
// 以前先試 4 秒、3 秒：剛開機時真的會拿到 64KB，接著加密握手只剩不到 1KB 可用而失敗。
// 用久之後也從來拿不到，只是多試兩次。現在固定 1.5 秒（連線熱著時幾毫秒就開始上傳）。

// ---- 錄音 task ----
typedef struct {
    const chat_relay_io_t *io;
    StreamBufferHandle_t sb;
    volatile bool stop;        // 主流程要求停止（例如連線失敗）
    volatile bool done;        // 錄音 task 已結束
    volatile bool overflow;    // 緩衝滿過（連線太慢，掉了一些聲音）
    volatile uint32_t dropped; // 因為緩衝滿而丟掉的聲音（bytes，16000 = 1 秒）
    volatile int rec_ms;       // 錄了多久
    volatile bool tap;         // 短按：不送出
    volatile bool no_speech;   // 自動模式：一直沒聽到人聲
    volatile char end;         // 錄音怎麼結束的：r 放開／q 安靜下來／m 到上限／s 被停／t 測試聲音放完
    volatile int vad_thr;      // 自動模式用的音量門檻（查「被切」用）
} recorder_t;

// ---- 自動模式的「說完了沒」判斷（很簡單的音量門檻）----
// 每 20ms 一格：音量超過門檻連續 3 格 = 開始說話；開始後安靜 0.8 秒 = 說完。
// 門檻 = 開頭 0.3 秒的背景音量 × 3（最低 VAD_MIN_LEVEL），太吵的環境會比較難判斷。
#define VAD_MIN_LEVEL     700
#define VAD_END_QUIET     90     // 90 × 20ms = 1.8 秒（以前 0.8、1.2 秒，想一下就被當成說完）
#define VAD_FLOOR_MAX     500    // 背景音量最多算到這麼大（以前 1200：一按就開口講，會把自己的聲音當背景，門檻變超高）
#define VAD_NO_SPEECH_MS  6000

static int mean_abs(const int16_t *s, int n)
{
    int64_t sum = 0;
    for (int i = 0; i < n; i++) sum += s[i] < 0 ? -s[i] : s[i];
    return (int)(sum / n);
}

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
    int noise_min = 1 << 30;
    int loud = 0, quiet = 0;
    bool started = false;
    size_t clip_pos = 0;
    int rel = -1;   // 什麼時候放開的
    for (;;) {
        int ms = (int)((esp_timer_get_time() - t0) / 1000);
        if (r->stop) { r->end = 's'; break; }
        if (*r->io->holding) {
            rel = -1;
        } else {
            if (r->io->tap && rel < 0 && ms < TAP_MS) { r->tap = true; r->end = 'p'; break; }
            if (rel < 0) rel = ms;
            if (r->io->vad || r->io->test_clip || rel < 300 || ms - rel >= TAIL_MS) { r->end = 'r'; break; }
        }
        if (ms >= (r->io->pc ? MAX_TYPE_MS : MAX_RECORD_MS)) { r->end = 'm'; break; }
        if (bsp_audio_read(chunk, CHUNK_BYTES) != ESP_OK) { r->end = 'e'; break; }   // 照樣讀麥克風：速度跟真的錄音一樣
        if (r->io->test_clip) {
            // 自動測試：把麥克風的聲音換成預錄的問題，放完就結束（像放開按鍵）
            if (clip_pos >= r->io->test_clip_len) { r->end = 't'; break; }
            size_t n = sizeof(law), left = r->io->test_clip_len - clip_pos;
            if (left < n) { memcpy(law, r->io->test_clip + clip_pos, left); memset(law + left, 0xFF, n - left); }
            else memcpy(law, r->io->test_clip + clip_pos, n);
            clip_pos += n;
        } else if (r->io->vad) {
            int lv = mean_abs(chunk, CHUNK_BYTES / 2);
            // 背景音量取開頭 0.3 秒裡「最安靜的一格」：就算一按就開口，字跟字中間也會有安靜的一瞬間
            if (ms < 300 && lv < noise_min) noise_min = lv;
            int floor = noise_min < VAD_FLOOR_MAX ? noise_min : VAD_FLOOR_MAX;
            int thr = floor * 3 > VAD_MIN_LEVEL ? floor * 3 : VAD_MIN_LEVEL;
            // 開始講之後門檻降一點：句尾比較小聲的字不要被當成安靜
            if (started) thr = thr * 2 / 3 > VAD_MIN_LEVEL * 2 / 3 ? thr * 2 / 3 : VAD_MIN_LEVEL * 2 / 3;
            r->vad_thr = thr;
            if (lv > thr) {
                quiet = 0;
                if (++loud >= 3) started = true;
            } else {
                loud = 0;
                if (started) quiet++;
            }
            if (started && quiet >= VAD_END_QUIET) { r->end = 'q'; break; }
            if (!started && ms >= VAD_NO_SPEECH_MS) { r->no_speech = true; r->end = 'n'; break; }
        }
        if (!r->io->test_clip) {
            for (int i = 0; i < CHUNK_BYTES / 2; i++) law[i] = ulaw_encode(chunk[i]);
        }
        size_t put = xStreamBufferSend(r->sb, law, sizeof(law), 0);
        if (put != sizeof(law)) { r->overflow = true; r->dropped += sizeof(law) - put; }
        r->rec_ms = ms;
        int sec = ms / 1000;
        if (sec != last_sec) {
            last_sec = sec;
            if (r->io->on_seconds) r->io->on_seconds(sec + 1);
        }
    }
    if (!r->stop && !r->no_speech && !r->tap && r->io->on_recorded) r->io->on_recorded();
    r->done = true;
    vTaskDelete(NULL);
}

static void set_error(const chat_relay_io_t *io, const char *msg)
{
    ESP_LOGE(TAG, "talk error: %s (wifi=%d rssi=%d free=%u largest=%u)", msg, chat_net_connected(),
             chat_net_rssi_last(), (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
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

// 等回答時用很短的逾時一小段一小段等：伺服器還在想（還沒資料）就繼續等，
// 但這中間按了確認鍵就馬上放棄（「思考中」也能打斷）；總共等超過 30 秒才算斷線。
#define READ_POLL_MS     200
#define READ_GIVEUP_MS   30000
static const volatile bool *s_read_stop;
static int64_t s_t_sent;   // 錄音上傳完的時間（開發者模式算等多久用）   // 等回答時指向「使用者要打斷」的旗標

static int read_some(esp_http_client_handle_t c, char *buf, int len)
{
    int waited = 0;
    for (;;) {
        int r = esp_http_client_read(c, buf, len);
        if (r != -ESP_ERR_HTTP_EAGAIN) return r;
        if (s_read_stop && *s_read_stop) return -1;
        waited += READ_POLL_MS;
        if (waited >= READ_GIVEUP_MS) return -1;
    }
}

// 讀滿 len bytes；回傳實際讀到的數量（連線結束或被打斷會少於 len）
static int read_full(esp_http_client_handle_t c, void *buf, int len)
{
    int got = 0;
    while (got < len) {
        int r = read_some(c, (char *)buf + got, len - got);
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

// 開發者模式：檢查記憶體的帳本有沒有被寫壞（壞了就記下是在哪一步之前發生的）
static bool s_heap_check;
static void heap_check(const char *where)
{
    if (!s_heap_check) return;
    // 帳本壞得太嚴重時，檢查本身會直接當機重開：先記下是哪一步在檢查，重開後才知道壞在哪之前
    ESP_LOGI(TAG, "dev: heap check %s", where);
    if (!heap_caps_check_integrity_all(true)) ESP_LOGE(TAG, "dev: HEAP CORRUPT at %s", where);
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

static bool stopped(const chat_relay_io_t *io) { return io->stop && *io->stop; }

// ---- 常開連線（WebSocket）：對話期間一條線一直開著 ----
// 打斷時送「取消」給伺服器、不斷線，下一句馬上可以講；每一輪有編號，舊的一輪晚到的資料直接丟掉。
// 伺服器送來的每則訊息：[輪號][種類 T/A/I/E][內容]（內容最多 1KB）。
static esp_transport_handle_t s_ws_tls, s_ws;
static bool s_ws_open;
static bool s_ws_unsupported;   // 伺服器還是舊版（沒有 /ws）：改用一題一個請求的舊方式
static bool s_ws_ticket_saved;  // 存過快速重連憑證（之後要確認還能用，見 ws_connect）
static int64_t s_ws_used_us;    // 連線上次有收送的時間
static int64_t s_ws_rx_us;      // 上次收到伺服器東西的時間（太久沒收到＝連線可能已經死了）
static unsigned s_ws_drops;     // 連上時 Wi-Fi 掉過幾次（之後又掉過，這條連線就不能信）
static char s_dev_id[24];       // 工牌 ID（背景連線用）
static uint8_t s_turn;          // 這一輪的編號
static int s_rx_left;           // 目前這則訊息還沒讀的 bytes
static char s_ws_host[64];

static void ws_keep_warm(int idle_limit_s, bool force);
static esp_err_t ws_upload_log(const char *text, int len);
static void ws_destroy(void);
static esp_err_t talk_http(const chat_relay_io_t *io);

static void ws_close(void)
{
    if (s_ws && s_ws_open) esp_transport_close(s_ws);
    s_ws_open = false;
    s_rx_left = 0;
}

// 讀滿 n bytes（都在目前這則訊息裡）。失敗就把連線關掉，回傳 -1
static int ws_read_exact(void *buf, int n)
{
    int got = 0;
    while (got < n) {
        int r = esp_transport_read(s_ws, (char *)buf + got, n - got, 3000);
        if (r <= 0) { ESP_LOGW(TAG, "ws read failed (%d)", r); ws_close(); return -1; }
        got += r;
    }
    s_rx_left -= n;
    return got;
}

static int ws_skip(int n)
{
    char tmp[64];
    while (n > 0) {
        int k = n > (int)sizeof(tmp) ? (int)sizeof(tmp) : n;
        if (ws_read_exact(tmp, k) < 0) return -1;
        n -= k;
    }
    return 0;
}

// 讀下一則訊息的開頭。回傳 1 = 拿到（輪號、種類、內容長度），0 = 這段時間沒有資料，-1 = 連線壞了
static int ws_msg_begin(int timeout_ms, uint8_t *turn, uint8_t *type, int *len)
{
    if (!s_ws_open) return -1;
    if (s_rx_left > 0 && ws_skip(s_rx_left) < 0) return -1;
    uint8_t h[2];
    int r = esp_transport_read(s_ws, (char *)h, 2, timeout_ms);
    if (r < 0) { ESP_LOGW(TAG, "ws closed (%d)", r); ws_close(); return -1; }
    if (r == 0) return 0;   // 沒資料（或是伺服器的 ping，已經自動回了）
    int op = esp_transport_ws_get_read_opcode(s_ws) & 0x0F;
    int plen = esp_transport_ws_get_read_payload_len(s_ws);
    if (op == WS_TRANSPORT_OPCODES_CLOSE) { ESP_LOGW(TAG, "ws closed by server"); ws_close(); return -1; }
    int got = r;
    while (got < 2 && got < plen) {
        int k = esp_transport_read(s_ws, (char *)h + got, 2 - got, 3000);
        if (k <= 0) { ws_close(); return -1; }
        got += k;
    }
    s_rx_left = plen - got;
    s_ws_used_us = s_ws_rx_us = esp_timer_get_time();
    if (op != WS_TRANSPORT_OPCODES_BINARY || got < 2) {   // 看不懂的訊息：略過
        if (s_rx_left > 0 && ws_skip(s_rx_left) < 0) return -1;
        return 0;
    }
    *turn = h[0];
    *type = h[1];
    *len = s_rx_left;
    return 1;
}

// 把連線上已經到的資料讀掉丟掉（上一輪被打斷後還在路上的語音），不等待。最多處理 max 則
static void (*s_aff_cb)(const char *);
void chat_relay_set_aff_cb(void (*cb)(const char *)) { s_aff_cb = cb; }

static volatile bool s_pager, s_notice;
bool chat_relay_pager(void) { return s_pager; }
bool chat_relay_notice(void) { return s_notice; }
void chat_relay_notice_clear(void) { s_notice = false; }

// 呼叫器：輪號 0、種類 N，內容一個字：x＝沒接電腦、0＝有接、1＝有通知
static int ws_notice(int len)
{
    char c;
    if (len < 1) return 0;
    if (ws_read_exact(&c, 1) < 0) return -1;
    s_pager = c != 'x';
    if (c == '1') s_notice = true;
    return ws_skip(len - 1);
}

static void ws_drain(int max)
{
    while (s_ws_open && max-- > 0 && esp_transport_poll_read(s_ws, 0) > 0) {
        uint8_t turn, type;
        int len;
        int r = ws_msg_begin(200, &turn, &type, &len);
        if (r <= 0) break;
        if (turn == 0 && type == 'N') {
            if (ws_notice(len) < 0) break;
            continue;
        }
        if (turn == 0 && type == 'I' && len > 2 && len < 64) {   // 連上時伺服器送的好感度 "S:<分數>,<保底>,<劇情模式>"
            char m[64];
            if (ws_read_exact(m, len) < 0) break;
            m[len] = '\0';
            if (m[0] == 'S' && m[1] == ':') {
                ESP_LOGI(TAG, "affection %s", m + 2);
                if (s_aff_cb) s_aff_cb(m + 2);
            }
            continue;
        }
        if (ws_skip(len) < 0) break;
    }
}

// 等這一輪的下一格（別輪的丟掉）。每 0.2 秒看一次有沒有被打斷；回傳 false = 被打斷、等太久或連線壞了
static bool ws_next_frame(const chat_relay_io_t *io, uint8_t *type, uint32_t *len)
{
    for (int waited = 0; waited < READ_GIVEUP_MS; ) {
        if (stopped(io)) return false;
        uint8_t turn;
        int n;
        int r = ws_msg_begin(READ_POLL_MS, &turn, type, &n);
        if (r < 0) return false;
        if (r == 0) { waited += READ_POLL_MS; continue; }
        if (turn != s_turn || *type == 'P') {   // 上一輪（被打斷）的殘留，或背景保持連線的回音
            if ((turn == 0 && *type == 'N' ? ws_notice(n) : ws_skip(n)) < 0) return false;
            continue;
        }
        *len = (uint32_t)n;
        return true;
    }
    ESP_LOGW(TAG, "ws: no answer for %d s", READ_GIVEUP_MS / 1000);
    return false;
}

// ---- 讀回應：PPT1 直接讀；PPT2 是一格一格的 frame（文字、語音穿插）----
typedef struct {
    esp_http_client_handle_t c;
    const chat_relay_io_t *io;
    bool ws;              // 常開連線（WebSocket）
    bool got_end;         // 收到這一輪的結束記號
    bool framed;          // PPT2
    uint32_t left;        // 目前這格語音還剩幾 byte
    bool ended;
    char *text;           // 累積的回答文字
    size_t text_len, text_cap;
} reader_t;

// 讀這一格的內容（HTTP 或常開連線）
static int frame_read(reader_t *rd, void *buf, int n)
{
    if (rd->ws) return ws_read_exact(buf, n);
    return read_full(rd->c, buf, n);
}

// 讀出下一段 MP3 資料；回傳 0 表示結束
static int read_audio(reader_t *rd, uint8_t *buf, int len)
{
    if (!rd->framed) return read_some(rd->c, (char *)buf, len);
    while (rd->left == 0) {
        if (rd->ended) return 0;
        uint8_t h[5];
        uint32_t n;
        if (rd->ws) {
            if (!ws_next_frame(rd->io, &h[0], &n)) { rd->ended = true; return 0; }
        } else {
            if (read_full(rd->c, h, 5) != 5) { rd->ended = true; return 0; }
            n = le32(h + 1);
        }
        if (h[0] == 'A') {
            rd->left = n;
        } else if (h[0] == 'T') {
            // 新的一句：接在原本的文字後面（放不下的部分丟掉）
            while (n > 0) {
                char tmp[64];
                int k = frame_read(rd, tmp, n > sizeof(tmp) ? sizeof(tmp) : (int)n);
                if (k <= 0) { rd->ended = true; return 0; }
                size_t room = rd->text_cap - 1 - rd->text_len;
                size_t cp = (size_t)k < room ? (size_t)k : room;
                memcpy(rd->text + rd->text_len, tmp, cp);
                rd->text_len += cp;
                n -= k;
            }
            // 不要停在 UTF-8 字元中間
            size_t L = rd->text_len;
            while (L > 0 && ((uint8_t)rd->text[L - 1] & 0xC0) == 0x80) L--;
            if (L > 0 && (uint8_t)rd->text[L - 1] >= 0xC0) {
                uint8_t lead = (uint8_t)rd->text[L - 1];
                size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : 2;
                if (rd->text_len - (L - 1) < need) rd->text_len = L - 1;
            }
            rd->text[rd->text_len] = '\0';
            if (rd->io->on_text) rd->io->on_text(rd->text);
        } else if (h[0] == 'V') {   // v0.0.57 命盤頁的資料
            while (n > 0) {
                char tmp[128];
                int k = frame_read(rd, tmp, n > sizeof(tmp) ? sizeof(tmp) : (int)n);
                if (k <= 0) { rd->ended = true; return 0; }
                if (rd->io->on_chart) rd->io->on_chart(tmp, k);
                n -= k;
            }
        } else if (h[0] == 'I') {   // 除錯資訊（開發者模式才會有）：記下來，不顯示
            char info[160];
            uint32_t k = 0;
            while (n > 0) {
                char tmp[32];
                int r = frame_read(rd, tmp, n > sizeof(tmp) ? sizeof(tmp) : (int)n);
                if (r <= 0) { rd->ended = true; return 0; }
                for (int i = 0; i < r && k < sizeof(info) - 1; i++) info[k++] = tmp[i];
                n -= r;
            }
            info[k] = '\0';
            if (info[0] == 'M' && info[1] == ':') {   // 表情與好感度（每輪回答前一個）
                ESP_LOGI(TAG, "mood %s", info + 2);
                if (rd->io->on_mood) rd->io->on_mood(info + 2);
            } else {
                ESP_LOGI(TAG, "dev: relay %s", info);
            }
        } else {   // 'E' 或看不懂的：結束
            if (h[0] == 'E') rd->got_end = true;
            if (rd->ws && n > 0) ws_skip((int)n);
            rd->ended = true;
            return 0;
        }
    }
    int want = len < (int)rd->left ? len : (int)rd->left;
    int r = rd->ws ? ws_read_exact(buf, want) : read_some(rd->c, (char *)buf, want);
    if (r <= 0) { rd->ended = true; return 0; }
    rd->left -= r;
    return r;
}

// 邊收 MP3 邊解碼邊播。回傳 ESP_OK 表示播完（或連線結束）。
// 錄音緩衝一還回去就馬上拿解碼器和緩衝（見 mp3_reserve），趁那塊大空間還沒被別人切掉。
// 以前等收到回答才拿，中間加密連線先切走一部分，解碼器那塊 8.7KB 常常就要不到了。
static HMP3Decoder s_pre_dec;
static uint8_t *s_pre_in;
static int16_t *s_pre_pcm;

static void mp3_reserve(void)
{
    if (!s_pre_dec) s_pre_dec = MP3InitDecoder();
    if (!s_pre_pcm) s_pre_pcm = malloc(MP3_OUT_SAMPLES * sizeof(int16_t));
    if (!s_pre_in) s_pre_in = malloc(MP3_IN_CAP);
}

static void mp3_unreserve(void)
{
    if (s_pre_dec) { MP3FreeDecoder(s_pre_dec); s_pre_dec = NULL; }
    free(s_pre_in); s_pre_in = NULL;
    free(s_pre_pcm); s_pre_pcm = NULL;
}

static esp_err_t play_mp3(reader_t *rd, const chat_relay_io_t *io)
{
    uint8_t *in = s_pre_in ? s_pre_in : malloc(MP3_IN_CAP);
    int16_t *pcm = s_pre_pcm ? s_pre_pcm : malloc(MP3_OUT_SAMPLES * sizeof(int16_t));
    HMP3Decoder dec = s_pre_dec ? s_pre_dec : MP3InitDecoder();
    s_pre_in = NULL; s_pre_pcm = NULL; s_pre_dec = NULL;   // 交給這裡，結束時照常釋放
    resampler_t *rs = calloc(1, sizeof(resampler_t));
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
    int64_t played_us = 0;
    for (;;) {
        if (stopped(io)) break;   // 使用者按確認鍵打斷：馬上停
        // 補資料：緩衝少於一半、或解碼器說資料不夠時就讀。
        // 還沒開始出聲時只要湊到一小段就先解碼播放（不等滿 2KB，第一個字早一點出來），
        // 開始播了之後才多存一點，避免網路一頓就斷音。
        int want_fill = frames == 0 ? MP3_FIRST_FILL : MP3_IN_CAP / 2;
        while (!eof && (fill < want_fill || need) && fill < MP3_IN_CAP && !stopped(io)) {
            int r = read_audio(rd, in + fill, MP3_IN_CAP - fill);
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
            if (frames == 0 && io->dev) {
                ESP_LOGI(TAG, "dev: first audio %d ms after upload", (int)((esp_timer_get_time() - s_t_sent) / 1000));
                log_heap("first audio");
            }
            if (frames++ == 0 && io->on_speaking) io->on_speaking();
            if (io->on_level) io->on_level(pcm_level(pcm, n));
            if (rs_push(rs, pcm, n, fi.samprate) != ESP_OK) break;
            if (fi.samprate > 0) {
                played_us += (int64_t)n * 1000000 / fi.samprate;
                if (io->on_played) io->on_played((int)(played_us / 1000));
            }
        }
        // 把用掉的部分移掉
        int used = (int)(p - in);
        memmove(in, p, fill - used);
        fill -= used;
    }
    if (!stopped(io)) rs_flush(rs);
    if (io->on_level) io->on_level(0);
    ESP_LOGI(TAG, "mp3 frames=%d", frames);
    MP3FreeDecoder(dec);
    free(in);
    free(pcm);
    free(rs);
    return ESP_OK;
}

// ---- 連線：同一條 HTTPS 連線重複使用（keep-alive），省掉每次 2～4 秒的加密握手 ----
// 待機時 chat_relay_keep_warm() 會定期送一個很小的請求，讓連線不被伺服器關掉。
// 連線斷掉要重連時，用上次存下的 TLS session ticket「續連」：不用再驗證整串憑證和
// 交換金鑰，比完整握手快很多、也比較省記憶體。所以平常只關連線、不丟掉 client
// （ticket 存在 client 裡），只有設定 Wi-Fi 前才整個釋放（那時記憶體最吃緊）。
#define BG_TIMEOUT_MS    4000
#define TALK_TIMEOUT_MS  30000
#define WARM_REUSE_US    (25LL * 1000 * 1000)   // 連線閒置超過這麼久就不信任，重新連
static esp_http_client_handle_t s_client;
static SemaphoreHandle_t s_lock;
static int64_t s_last_ok_us;    // 上次成功收完回應的時間
static int64_t s_last_talk_us;  // 上次對話時間

static esp_http_client_handle_t client_get(void)
{
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    if (s_client) return s_client;
    esp_http_client_config_t cfg = {
        .url = CONFIG_CHAT_RELAY_URL,
        .method = HTTP_METHOD_POST,
        .timeout_ms = 30000,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .buffer_size = 2048,
        .buffer_size_tx = 1024,
        .keep_alive_enable = true,
#if CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS
        .save_client_session = true,
#endif
    };
    s_client = esp_http_client_init(&cfg);
    return s_client;
}

// 只關掉連線（保留 client 和裡面的 session ticket，下次重連比較快）
static void client_drop(void)
{
    if (!s_client) return;
    esp_http_client_close(s_client);
    s_last_ok_us = 0;
}

// 整個釋放（連 ticket 一起丟掉）
static void client_destroy(void)
{
    if (!s_client) return;
    esp_http_client_close(s_client);
    esp_http_client_cleanup(s_client);
    s_client = NULL;
    s_last_ok_us = 0;
}

void chat_relay_release(void)
{
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    client_destroy();
    ws_destroy();
    xSemaphoreGive(s_lock);
}

// 跟伺服器來回的時候關掉 Wi-Fi 省電模式：省電模式下網卡會打瞌睡，每次來回都可能
// 多等 0.1～0.3 秒（加密握手要來回好幾次）。做完再打開省電。
static void radio_fast(bool on)
{
    chat_net_radio_fast(on);
}

// 同一個 client 重複使用時，上一個請求設的標頭會一直留著。上傳紀錄設的
// Content-Length 和對話設的 Transfer-Encoding: chunked 同時出現，伺服器會直接回 400。
// 所以每次送請求前先把這兩個清掉，再讓這次的請求自己設。
static void prep_request(esp_http_client_handle_t c, esp_http_client_method_t method)
{
    esp_http_client_set_method(c, method);
    esp_http_client_delete_header(c, "Content-Length");
    esp_http_client_delete_header(c, "Transfer-Encoding");
}

// 把這次回應剩下的部分讀完，連線才能給下一次用
static void drain(esp_http_client_handle_t c)
{
    char tmp[64];
    for (int i = 0; i < 64; i++) {
        if (esp_http_client_read(c, tmp, sizeof(tmp)) <= 0) break;
    }
}

void chat_relay_keep_warm(int idle_limit_s, bool force)
{
    if (!s_ws_unsupported) { ws_keep_warm(idle_limit_s, force); return; }
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    int64_t now = esp_timer_get_time();
    // 剛開機、螢幕剛被叫醒：使用者可能馬上要講話，先把連線建好
    if (force) s_last_talk_us = now;
    // 已經熱著就不用再送
    if (force && s_client && s_last_ok_us && now - s_last_ok_us < 10LL * 1000 * 1000) return;
    // 太久沒用就讓連線自然斷掉，省電
    if (s_last_talk_us && now - s_last_talk_us > (int64_t)idle_limit_s * 1000000) {
        if (xSemaphoreTake(s_lock, 0) == pdTRUE) { client_drop(); xSemaphoreGive(s_lock); }
        return;
    }
    if (xSemaphoreTake(s_lock, 0) != pdTRUE) return;   // 正在對話
    heap_check("warm");
    esp_http_client_handle_t c = client_get();
    if (c) {
        // 背景小請求：卡住就快點放棄，別讓對話等（強制預熱多給一點時間，開機那次要完整握手）
        esp_http_client_set_timeout_ms(c, force ? BG_TIMEOUT_MS + 2000 : BG_TIMEOUT_MS);
        prep_request(c, HTTP_METHOD_GET);
        esp_http_client_delete_header(c, "content-type");
        radio_fast(true);
        int64_t t0 = esp_timer_get_time();
        bool fresh = s_last_ok_us == 0;
        bool ok = esp_http_client_open(c, 0) == ESP_OK && esp_http_client_fetch_headers(c) >= 0 &&
                  esp_http_client_get_status_code(c) > 0;
        if (ok) {
            drain(c);
            s_last_ok_us = esp_timer_get_time();
        } else {
            client_destroy();   // 連 ticket 一起丟（壞掉的 ticket 會讓之後每次都連不上）
        }
        radio_fast(false);
        if (fresh || !ok) {
            ESP_LOGI(TAG, "warm %s %d ms", ok ? "ok" : "failed", (int)((esp_timer_get_time() - t0) / 1000));
        }
        if (!s_last_talk_us) s_last_talk_us = now;
    }
    heap_check("warm end");
    xSemaphoreGive(s_lock);
}

// 把紀錄送到伺服器（POST …/log），伺服器存起來讓人遠端查看
esp_err_t chat_relay_upload_log(const char *device_id, const char *text, int len)
{
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) != pdTRUE) return ESP_ERR_TIMEOUT;
    esp_err_t r = ESP_FAIL;
    snprintf(s_dev_id, sizeof(s_dev_id), "%s", device_id);
    if (!s_ws_unsupported && s_ws_open) {
        radio_fast(true);
        r = ws_upload_log(text, len);
        radio_fast(false);
        xSemaphoreGive(s_lock);
        return r;
    }
    esp_http_client_handle_t c = client_get();
    if (c) {
        esp_http_client_set_timeout_ms(c, BG_TIMEOUT_MS);
        char url[160];
        snprintf(url, sizeof(url), "%s", CONFIG_CHAT_RELAY_URL);
        char *slash = strrchr(url, '/');
        if (slash) snprintf(slash, sizeof(url) - (size_t)(slash - url), "/log");
        esp_http_client_set_url(c, url);
        prep_request(c, HTTP_METHOD_POST);
        char key[65];
        chat_net_badge_key(key);
        esp_http_client_set_header(c, "x-badge-key", key);
        esp_http_client_set_header(c, "x-device-id", device_id);
        esp_http_client_set_header(c, "content-type", "text/plain; charset=utf-8");
        radio_fast(true);
        if (esp_http_client_open(c, len) == ESP_OK && write_all(c, text, len) == ESP_OK &&
            esp_http_client_fetch_headers(c) >= 0 && esp_http_client_get_status_code(c) == 200) {
            drain(c);
            s_last_ok_us = esp_timer_get_time();
            r = ESP_OK;
        } else {
            client_destroy();
        }
        radio_fast(false);
        if (s_client) esp_http_client_set_url(s_client, CONFIG_CHAT_RELAY_URL);
        if (!s_ws_unsupported) client_destroy();   // 常開連線模式不留 HTTP 連線（省記憶體）
    }
    xSemaphoreGive(s_lock);
    return r;
}

// 對話請求的標頭（重建 client 之後要再設一次）
static void talk_headers(esp_http_client_handle_t c, const chat_relay_io_t *io)
{
    esp_http_client_set_timeout_ms(c, TALK_TIMEOUT_MS);
    prep_request(c, HTTP_METHOD_POST);
    esp_http_client_set_header(c, "content-type", "application/octet-stream");
    char key[65];
    chat_net_badge_key(key);
    esp_http_client_set_header(c, "x-badge-key", key);
    esp_http_client_set_header(c, "x-device-id", io->device_id);
    esp_http_client_set_header(c, "x-sample-rate", "16000");
    esp_http_client_set_header(c, "x-encoding", "mulaw");
    esp_http_client_set_header(c, "x-proto", "2");
    if (io->voice) esp_http_client_set_header(c, "x-voice", io->voice);
    else esp_http_client_delete_header(c, "x-voice");
    if (io->pitch) esp_http_client_set_header(c, "x-pitch", io->pitch);
    else esp_http_client_delete_header(c, "x-pitch");
    if (io->rate) esp_http_client_set_header(c, "x-rate", io->rate);
    else esp_http_client_delete_header(c, "x-rate");
    if (io->dev) esp_http_client_set_header(c, "x-dev", "1");
    else esp_http_client_delete_header(c, "x-dev");
    if (io->force_edge) esp_http_client_set_header(c, "x-tts", "edge");
    else esp_http_client_delete_header(c, "x-tts");
    if (io->aff_reset) esp_http_client_set_header(c, "x-aff-reset", "1");
    else esp_http_client_delete_header(c, "x-aff-reset");
    if (io->speak_off) esp_http_client_set_header(c, "x-speak", "0");
    else esp_http_client_delete_header(c, "x-speak");
    if (io->story == 0 || io->story == 1) esp_http_client_set_header(c, "x-story", io->story ? "1" : "0");
    else esp_http_client_delete_header(c, "x-story");
}

// 整個 client 丟掉（連存著的加密 ticket 一起），重新建一個、設好標頭、完整握手。失敗回傳 NULL。
static esp_http_client_handle_t talk_reconnect(const chat_relay_io_t *io)
{
    client_destroy();
    esp_http_client_handle_t c = client_get();
    if (!c) { log_heap("oom: http client"); return NULL; }
    talk_headers(c, io);
    if (esp_http_client_open(c, -1) != ESP_OK) {
        client_destroy();
        return NULL;
    }
    return c;
}

// ---- 常開連線：建立、送出、保持 ----
#define WS_STALE_US      (70LL * 1000 * 1000)   // 開著但這麼久沒收到伺服器任何東西：當成已經斷了
#define WS_IDLE_S        90     // 這麼久沒對話就把常開連線關掉（省電；下次按鍵再連）
#define WS_PING_US       (25LL * 1000 * 1000)   // 開著時每 25 秒送一下，免得被中間的設備當成斷線
#define WS_CONNECT_MS    10000

static void ws_destroy(void)
{
    ws_close();
    if (s_ws) esp_transport_destroy(s_ws);
    if (s_ws_tls) esp_transport_destroy(s_ws_tls);   // 連快速重連的憑證一起丟掉
    s_ws = s_ws_tls = NULL;
    s_ws_ticket_saved = false;
}

static bool ws_init(void)
{
    if (s_ws) return true;
    const char *u = CONFIG_CHAT_RELAY_URL;
    const char *h = strstr(u, "://");
    h = h ? h + 3 : u;
    size_t n = strcspn(h, "/:");
    if (n == 0 || n >= sizeof(s_ws_host)) return false;
    memcpy(s_ws_host, h, n);
    s_ws_host[n] = '\0';
    s_ws_tls = esp_transport_ssl_init();
    if (!s_ws_tls) return false;
    esp_transport_ssl_crt_bundle_attach(s_ws_tls, esp_crt_bundle_attach);
    s_ws = esp_transport_ws_init(s_ws_tls);
    if (!s_ws) { esp_transport_destroy(s_ws_tls); s_ws_tls = NULL; return false; }
    return true;
}

// v0.0.59：帶上這台工牌的鑰匙，伺服器只認有鑰匙的
static void ws_set_key(void)
{
    char k[65], h[96];
    chat_net_badge_key(k);
    if (!k[0]) return;
    snprintf(h, sizeof(h), "x-badge-key: %s\r\n", k);
    esp_transport_ws_set_headers(s_ws, h);
}

// 連上常開連線。有存快速重連的憑證就用（幾百毫秒），沒有就完整握手（2～4 秒）。
// 回傳 ESP_ERR_NOT_SUPPORTED：伺服器還是舊版，沒有常開入口。
static esp_err_t ws_connect(const char *device_id)
{
    if (s_ws_open) return ESP_OK;
    for (int attempt = 0; attempt < 2; attempt++) {
        if (!ws_init()) { log_heap("oom: ws"); return ESP_ERR_NO_MEM; }
        char path[64];
        snprintf(path, sizeof(path), "/ws?id=%s", device_id);
        esp_transport_ws_set_path(s_ws, path);
        ws_set_key();
        bool ticket = false;
#if CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS
        ticket = esp_transport_ssl_session_ticket_operation(s_ws_tls, ESP_TRANSPORT_SESSION_TICKET_USE) == ESP_OK;
        if (!ticket && s_ws_ticket_saved) {
            // 上次存的憑證已經不在（伺服器沒給新的）：舊指標不能再用，整個重建
            ws_destroy();
            if (!ws_init()) return ESP_ERR_NO_MEM;
            esp_transport_ws_set_path(s_ws, path);
            ws_set_key();
        }
#endif
        radio_fast(true);
        int64_t t0 = esp_timer_get_time();
        int r = esp_transport_connect(s_ws, s_ws_host, 443, WS_CONNECT_MS);
        int ms = (int)((esp_timer_get_time() - t0) / 1000);
        if (r >= 0) {
            s_ws_open = true;
            s_rx_left = 0;
            s_ws_used_us = s_ws_rx_us = esp_timer_get_time();
            s_ws_drops = chat_net_drop_count();
#if CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS
            if (esp_transport_ssl_session_ticket_operation(s_ws_tls, ESP_TRANSPORT_SESSION_TICKET_SAVE) == ESP_OK)
                s_ws_ticket_saved = true;
#endif
            ESP_LOGI(TAG, "ws connected %d ms (%s)", ms, ticket ? "resumed" : "full handshake");
            return ESP_OK;
        }
        int st = esp_transport_ws_get_upgrade_request_status(s_ws);
        esp_transport_close(s_ws);
        ESP_LOGW(TAG, "ws connect failed %d ms, status %d (wifi=%d rssi=%d)", ms, st, chat_net_connected(),
                 chat_net_rssi_last());
        if (st == 404 || st == 426) {
            ESP_LOGW(TAG, "server has no /ws yet, using one request per question");
            s_ws_unsupported = true;
            ws_destroy();
            return ESP_ERR_NOT_SUPPORTED;
        }
        if (!chat_net_connected()) break;
        // 可能是存著的憑證壞了（當機重開後常見）：連憑證一起丟掉，完整握手再試一次
        ws_destroy();
    }
    return ESP_FAIL;
}

static esp_err_t ws_send(ws_transport_opcodes_t op, void *data, int len)
{
    if (!s_ws_open) return ESP_FAIL;
    int r = esp_transport_ws_send_raw(s_ws, op | WS_TRANSPORT_OPCODES_FIN, (const char *)data, len, 5000);
    if (r != len) { ESP_LOGW(TAG, "ws send failed (%d)", r); ws_close(); return ESP_FAIL; }
    s_ws_used_us = esp_timer_get_time();
    return ESP_OK;
}

static esp_err_t ws_send_text(const char *fmt, ...)
{
    char m[384];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(m, sizeof(m), fmt, ap);
    va_end(ap);
    if (n <= 0 || n >= (int)sizeof(m)) return ESP_FAIL;
    return ws_send(WS_TRANSPORT_OPCODES_TEXT, m, n);
}

// 設定值只會是固定格式（聲音名稱、+20Hz、-5% 之類），保險起見把會弄壞 JSON 的字元拿掉
static const char *json_safe(const char *v, char *out, size_t cap)
{
    size_t k = 0;
    for (; v && *v && k + 1 < cap; v++)
        if (*v != '"' && *v != '\\' && (unsigned char)*v >= 0x20) out[k++] = *v;
    out[k] = '\0';
    return out;
}

static esp_err_t ws_start_turn(const chat_relay_io_t *io)
{
    char v[48], p[16], r[16], q[96];
    // vo：語音開關（0 = 只要文字）；sm：剛切的劇情模式（-1 = 沒切）
    return ws_send_text("{\"t\":\"start\",\"n\":%u,\"v\":\"%s\",\"p\":\"%s\",\"r\":\"%s\",\"dev\":%d,\"edge\":%d,\"ar\":%d,\"vo\":%d,\"sm\":%d,\"bat\":%d,\"chg\":%d,\"cp\":3,\"pc\":%d,\"q\":\"%s\"}",
                        (unsigned)s_turn, json_safe(io->voice, v, sizeof(v)), json_safe(io->pitch, p, sizeof(p)),
                        json_safe(io->rate, r, sizeof(r)), io->dev ? 1 : 0, io->force_edge ? 1 : 0, io->aff_reset ? 1 : 0,
                        io->speak_off ? 0 : 1, io->story == 0 || io->story == 1 ? io->story : -1,
                        io->battery, io->charging ? 1 : 0, io->pc ? 1 : 0, json_safe(io->ask, q, sizeof(q)));
}

// 一輪對話（常開連線）。回傳 ESP_ERR_NOT_SUPPORTED 表示伺服器沒有常開入口（呼叫端改用舊方式）
static esp_err_t talk_ws(const chat_relay_io_t *io)
{
    esp_err_t result = ESP_FAIL;
    recorder_t rec = { 0 };
    uint8_t *buf = NULL;
    char *text = NULL;
    bool locked = false, started = false, reconnected = false;
    const char *how = "open";
    int conn_ms = 0, max_send_ms = 0;
    size_t prebuf = 0;
    uint32_t sent = 0;
    s_heap_check = io->dev;
    log_heap("start");
    heap_check("start");
    if (!s_lock) s_lock = xSemaphoreCreateMutex();

    buf = malloc(PLAY_BYTES > CHUNK_BYTES ? PLAY_BYTES : CHUNK_BYTES);
    text = malloc(TEXT_CAP);
    if (!buf || !text) { log_heap("oom: play/text buf"); set_error(io, "記憶體不足"); goto done; }
    if (bsp_audio_set_format(SAMPLE_RATE, 16, 1) != ESP_OK) { set_error(io, "麥克風啟動失敗"); goto done; }
    radio_fast(true);

    // 1. 連線。常開連線還開著就直接用（打斷後也是同一條，不用等）；
    //    沒開著（閒置被關掉、剛開機、背景正在連）就先連好才開始錄，句子不會被切掉。
    int64_t t_conn = esp_timer_get_time();
    if (xSemaphoreTake(s_lock, 0) != pdTRUE) {
        if (io->on_connecting) io->on_connecting();
        xSemaphoreTake(s_lock, portMAX_DELAY);
        how = "waited";
    }
    locked = true;
    radio_fast(true);   // 背景工作做完時可能把省電模式打開了，再關一次
    s_last_talk_us = esp_timer_get_time();
    snprintf(s_dev_id, sizeof(s_dev_id), "%s", io->device_id);
    ws_drain(64);       // 上一輪被打斷後還在路上的資料先丟掉；連線其實斷了也會在這裡發現
    if (io->force_reconnect && s_ws_open) { ws_close(); how = "forced"; }
    if (s_ws_open && (chat_net_drop_count() != s_ws_drops || esp_timer_get_time() - s_ws_rx_us > WS_STALE_US)) {
        // Wi-Fi 掉過，或很久沒收到伺服器的回音：這條連線多半已經死了，送出去也沒人收。先重連再錄
        ESP_LOGI(TAG, "ws stale (wifi drops %u->%u, quiet %d s), reconnecting", s_ws_drops, chat_net_drop_count(),
                 (int)((esp_timer_get_time() - s_ws_rx_us) / 1000000));
        ws_close();
        how = "stale";
    }
    if (!s_ws_open) {
        if (io->on_connecting) io->on_connecting();
        if (strcmp(how, "stale") != 0 && strcmp(how, "forced") != 0) how = "new";
        heap_check("pre-conn");
        esp_err_t e = ws_connect(io->device_id);
        heap_check("post-conn");
        if (e == ESP_ERR_NOT_SUPPORTED) { result = e; goto done; }
        if (e != ESP_OK) { set_error(io, "連不上伺服器，請確認網路"); goto done; }
    }
    if (++s_turn == 0) s_turn = 1;   // 0 留給背景保持連線的回音
    if (ws_start_turn(io) != ESP_OK) {
        // 看起來開著其實已經斷了（例如 Wi-Fi 剛斷過）：重連一次。還沒開始錄，不會掉字
        if (io->on_connecting) io->on_connecting();
        reconnected = true;
        if (ws_connect(io->device_id) != ESP_OK || ws_start_turn(io) != ESP_OK) {
            set_error(io, "連不上伺服器，請確認網路");
            goto done;
        }
    }
    started = true;
    conn_ms = (int)((esp_timer_get_time() - t_conn) / 1000);
    log_heap("tls");
    heap_check("tls");

    if (io->ask) goto asked;   // 直接問一句話：不用錄音

    // 2. 開始錄音（連線已經好了，緩衝只是讓上傳跟錄音錯開一點）
    //    Wi-Fi 偶爾會卡 2～3 秒送不出去：記憶體夠就把緩衝加大到 3 秒，卡住時聲音先存著不丟
    rec.io = io;
    size_t big = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
    prebuf = big > PREBUF_WS_MAX + 40000 ? PREBUF_WS_MAX : PREBUF_MIN;
    rec.sb = xStreamBufferCreate(prebuf, 1);
    if (!rec.sb && prebuf != PREBUF_MIN) { prebuf = PREBUF_MIN; rec.sb = xStreamBufferCreate(prebuf, 1); }
    if (!rec.sb) { log_heap("oom: record buffer"); set_error(io, "記憶體不足"); goto done; }
    if (xTaskCreate(recorder_task, "chat_rec", 4096, &rec, 6, NULL) != pdPASS) {
        rec.done = true;
        log_heap("oom: record task");
        set_error(io, "記憶體不足");
        goto done;
    }
    if (io->on_seconds) io->on_seconds(1);
    log_heap("rec");

    // 3. 邊錄邊送；順便把上一輪的殘留讀掉，不讓它塞住連線
    bool held = false;
    for (;;) {
        if (io->tap && !held && rec.rec_ms >= TAP_MS) { held = true; if (io->on_held) io->on_held(); }
        size_t n = xStreamBufferReceive(rec.sb, buf, PLAY_BYTES, pdMS_TO_TICKS(40));
        if (n > 0) {
            int64_t ts = esp_timer_get_time();
            if (ws_send(WS_TRANSPORT_OPCODES_BINARY, buf, (int)n) != ESP_OK) {
                set_error(io, "上傳中斷，請再試一次");
                goto done;
            }
            int sm = (int)((esp_timer_get_time() - ts) / 1000);
            if (sm > max_send_ms) max_send_ms = sm;
            sent += n;
        } else if (rec.done && xStreamBufferIsEmpty(rec.sb)) {
            break;
        }
        ws_drain(4);
        if (!s_ws_open) { set_error(io, "上傳中斷，請再試一次"); goto done; }
    }
    if (rec.overflow) ESP_LOGW(TAG, "prebuffer overflowed; some audio dropped");
    if (rec.no_speech || rec.tap) {   // 自動模式一直沒人講話、或只是短按：這一輪取消
        ws_send_text("{\"t\":\"cancel\",\"n\":%u}", (unsigned)s_turn);
        result = rec.tap ? ESP_ERR_INVALID_SIZE : ESP_ERR_NOT_FOUND;
        goto done;
    }
asked:
    if (ws_send_text("{\"t\":\"end\",\"n\":%u}", (unsigned)s_turn) != ESP_OK) {
        set_error(io, "上傳中斷，請再試一次");
        goto done;
    }
    s_t_sent = esp_timer_get_time();
    if (io->on_thinking) io->on_thinking();

    // 錄音已經結束：先把錄音緩衝還給系統，MP3 解碼需要記憶體
    rec.stop = true;
    while (rec.sb && !rec.done) vTaskDelay(pdMS_TO_TICKS(10));
    if (rec.sb) { vStreamBufferDelete(rec.sb); rec.sb = NULL; }
    mp3_reserve();
    log_heap("reserve");
    heap_check("reserve");

    // 4. 收回答（文字、語音一格一格來），邊收邊播。按確認鍵＝打斷：送「取消」，連線留著
    reader_t rd = { .ws = true, .framed = true, .io = io, .text = text, .text_cap = TEXT_CAP };
    text[0] = '\0';
    play_mp3(&rd, io);
    if (rd.text_len == 0 && io->on_text) io->on_text("");
    if (stopped(io)) {
        ESP_LOGI(TAG, "interrupted, cancel turn %u (connection kept)", (unsigned)s_turn);
        ws_send_text("{\"t\":\"cancel\",\"n\":%u}", (unsigned)s_turn);
        result = ESP_OK;
    } else if (!rd.got_end && !s_ws_open) {
        set_error(io, "回應中斷，請再試一次");
    } else if (!rd.got_end) {
        // 等太久沒回答：這一輪放棄
        ws_send_text("{\"t\":\"cancel\",\"n\":%u}", (unsigned)s_turn);
        set_error(io, "伺服器沒有回應，請再試一次");
    } else {
        result = ESP_OK;
    }

done:
    rec.stop = true;
    while (rec.sb && !rec.done) vTaskDelay(pdMS_TO_TICKS(10));
    if (rec.sb) vStreamBufferDelete(rec.sb);
    if (started) {   // 每一輪一行：連線怎麼來的、花多久、錄了多久、送了多少、有沒有掉音（查「句子被切」用）
        ESP_LOGI(TAG, "turn %u: conn %s%s %d ms, rec %d ms (end %c, vad thr %d), sent %u B, dropped %u B, buf %u B, slowest send %d ms%s",
                 (unsigned)s_turn, how, reconnected ? "+reconnect" : "", conn_ms, rec.rec_ms, rec.end ? rec.end : '-',
                 rec.vad_thr, (unsigned)sent, (unsigned)rec.dropped, (unsigned)prebuf, max_send_ms,
                 stopped(io) ? ", interrupted" : "");
    }
    s_last_talk_us = esp_timer_get_time();
    if (locked) xSemaphoreGive(s_lock);
    radio_fast(false);
    free(buf);
    free(text);
    mp3_unreserve();
    log_heap("end");
    heap_check("end");
    return result;
}

bool chat_relay_has_data(void)
{
    if (!s_lock || xSemaphoreTake(s_lock, 0) != pdTRUE) return false;
    bool r = s_ws_open && esp_transport_poll_read(s_ws, 0) > 0;
    xSemaphoreGive(s_lock);
    return r;
}

// 背景：常開連線開著就保持（丟掉殘留、定時送一下），太久沒對話就關掉；
// 剛開機、剛叫醒螢幕（force）或剛對話過但連線斷了，先在背景連好。
static void ws_keep_warm(int idle_limit_s, bool force)
{
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    if (!chat_net_connected()) return;
    int64_t now = esp_timer_get_time();
    if (force) s_last_talk_us = now;
    if (idle_limit_s > WS_IDLE_S) idle_limit_s = WS_IDLE_S;
    if (xSemaphoreTake(s_lock, 0) != pdTRUE) return;   // 正在對話
    if (s_ws_open && now - s_ws_rx_us > WS_STALE_US) { ESP_LOGW(TAG, "ws stale, reconnecting"); ws_close(); }
    if (!s_pager && (!s_last_talk_us || now - s_last_talk_us > (int64_t)idle_limit_s * 1000000)) {   // 接著電腦（呼叫器）：一直連著
        if (s_ws_open) { ESP_LOGI(TAG, "ws idle, closing"); ws_close(); }
    } else if (!s_ws_open) {
        heap_check("warm");
        if (!s_dev_id[0]) chat_net_device_id(s_dev_id, sizeof(s_dev_id));
        ws_connect(s_dev_id);
        // 伺服器一連上就送好感度：稍等一下收進來（沒等到也沒關係，下次保持連線時會收到）
        if (s_ws_open && esp_transport_poll_read(s_ws, 800) > 0) ws_drain(4);
        heap_check("warm end");
    } else {
        ws_drain(64);
        if (s_ws_open && now - s_ws_used_us > WS_PING_US) ws_send_text("{\"t\":\"p\"}");
    }
    radio_fast(false);
    xSemaphoreGive(s_lock);
}

// 螢幕關掉（或要休眠）時呼叫：常開連線馬上關掉省電，下次按鍵再連
void chat_relay_idle_close(bool force)
{
    if (!s_lock || (s_pager && !force)) return;
    if (xSemaphoreTake(s_lock, 0) != pdTRUE) return;
    if (s_ws_open) { ESP_LOGI(TAG, "ws closed (screen off)"); ws_close(); }
    xSemaphoreGive(s_lock);
}

// 紀錄走常開連線送（連線開著時）。先送一行說明長度，再送內容
static esp_err_t ws_upload_log(const char *text, int len)
{
    if (!s_ws_open || len <= 0) return ESP_FAIL;
    char *copy = malloc(len);   // 送出時會在原地加密遮罩，不能直接用呼叫端的字串
    if (!copy) return ESP_ERR_NO_MEM;
    memcpy(copy, text, len);
    esp_err_t r = ws_send_text("{\"t\":\"log\",\"n\":%d}", len);
    if (r == ESP_OK) r = ws_send(WS_TRANSPORT_OPCODES_BINARY, copy, len);
    free(copy);
    return r;
}

esp_err_t chat_relay_talk(const chat_relay_io_t *io)
{
    if (!s_ws_unsupported) {
        esp_err_t r = talk_ws(io);
        if (r != ESP_ERR_NOT_SUPPORTED) return r;
    }
    if (io->ask) { set_error(io, "連不上伺服器，請確認網路"); return ESP_FAIL; }
    return talk_http(io);
}

static esp_err_t talk_http(const chat_relay_io_t *io)
{
    esp_err_t result = ESP_FAIL;
    recorder_t rec = { 0 };
    uint8_t *buf = NULL;
    char *text = NULL;
    bool keep_conn = false;
    bool aborted = false;   // 被打斷：連線上還有沒讀完的資料
    s_heap_check = io->dev;
    log_heap("start");
    heap_check("start");

    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    esp_http_client_handle_t c = NULL;
    bool locked = false, fresh = false;

    buf = malloc(PLAY_BYTES > CHUNK_BYTES ? PLAY_BYTES : CHUNK_BYTES);
    text = malloc(TEXT_CAP);
    if (!buf || !text) { log_heap("oom: play/text buf"); set_error(io, "記憶體不足"); goto done; }

    if (bsp_audio_set_format(SAMPLE_RATE, 16, 1) != ESP_OK) { set_error(io, "麥克風啟動失敗"); goto done; }
    radio_fast(true);

    // 背景正在連線（例如剛開機、剛叫醒螢幕的預熱）：它正在做加密握手、很吃記憶體。
    // 這時先錄音，等那邊的握手做完，直接沿用它建好的連線；
    // 不然兩邊搶記憶體，握手失敗要重來，第一句話會慢好幾秒。
    bool bg_busy = xSemaphoreTake(s_lock, 0) != pdTRUE;
    if (!bg_busy) locked = true;

    // 1. 先開始錄音（放進緩衝），使用者按下就能講話
    rec.io = io;
    rec.sb = xStreamBufferCreate(PREBUF_MIN, 1);
    if (!rec.sb) { log_heap("oom: record buffer"); set_error(io, "記憶體不足"); goto done; }
    if (xTaskCreate(recorder_task, "chat_rec", 4096, &rec, 6, NULL) != pdPASS) {
        rec.done = true;
        log_heap("oom: record task");
        set_error(io, "記憶體不足");
        goto done;
    }
    if (io->on_seconds) io->on_seconds(1);
    log_heap("rec");

    // 2. 錄音已經開始了，才去拿連線（背景保溫請求最多幾秒會讓出來，聲音先存在緩衝裡）
    if (!locked) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        locked = true;
    }
    radio_fast(true);   // 背景工作做完時可能把省電模式打開了，再關一次
    s_last_talk_us = esp_timer_get_time();
    fresh = s_last_ok_us == 0 || esp_timer_get_time() - s_last_ok_us > WARM_REUSE_US;
    if (fresh) client_drop();
    c = client_get();
    ESP_LOGI(TAG, "conn %s%s", fresh ? "fresh" : "warm", bg_busy ? " (waited for bg)" : "");
    if (!c) { log_heap("oom: http client"); set_error(io, "記憶體不足"); goto done; }
    talk_headers(c, io);


    // 開始請求（連線還熱著就直接用，不然重新握手）
    int64_t t_open = esp_timer_get_time();
    if (esp_http_client_open(c, -1) != ESP_OK) {
        // 舊連線可能已經被伺服器關掉，或存著的加密 ticket 已經壞掉（當機重開後常見，
        // 會一直出現 mbedtls_ssl_conf_session -0x2180，永遠連不上）。
        // 所以整個 client 丟掉、連 ticket 一起清掉，重新建一個再完整握手一次。
        ESP_LOGW(TAG, "open failed, new client (wifi=%d rssi=%d)", chat_net_connected(), chat_net_rssi_last());
        log_heap("retry");
        fresh = true;
        c = talk_reconnect(io);
        if (!c) { set_error(io, "連不上伺服器，請確認網路"); goto done; }
    }
    ESP_LOGI(TAG, "open %d ms (%s)", (int)((esp_timer_get_time() - t_open) / 1000), fresh ? "new" : "reused");
    log_heap("tls");
    heap_check("tls");

    // 3. 把緩衝裡的聲音送出去，直到錄音結束而且緩衝清空
    int sent_chunks = 0;
    for (;;) {
        size_t n = xStreamBufferReceive(rec.sb, buf, CHUNK_BYTES, pdMS_TO_TICKS(40));
        if (n > 0) {
            if (write_chunk(c, buf, (int)n) != ESP_OK) {
                // 沿用的舊連線其實已經被伺服器關掉了（打開時看不出來，一寫就失敗）：
                // 剛開始送就失敗的話，換一條新連線把這段重送，最多只少開頭不到一秒（通常是靜音）
                if (!fresh && sent_chunks < 16) {
                    ESP_LOGW(TAG, "reused connection was dead, reconnecting (wifi=%d rssi=%d)", chat_net_connected(),
                             chat_net_rssi_last());
                    log_heap("retry");
                    fresh = true;
                    c = talk_reconnect(io);
                    if (c && write_chunk(c, buf, (int)n) == ESP_OK) { sent_chunks++; continue; }
                }
                set_error(io, "上傳中斷，請再試一次");
                goto done;
            }
            sent_chunks++;
        } else if (rec.done && xStreamBufferIsEmpty(rec.sb)) {
            break;
        }
    }
    if (rec.overflow) ESP_LOGW(TAG, "prebuffer overflowed; some audio dropped");
    if (rec.no_speech) {   // 自動模式一直沒人講話：不送出，直接結束這次對話
        result = ESP_ERR_NOT_FOUND;
        goto done;
    }
    if (write_chunk(c, NULL, 0) != ESP_OK) { set_error(io, "上傳中斷，請再試一次"); goto done; }
    s_t_sent = esp_timer_get_time();
    if (io->on_thinking) io->on_thinking();

    // 錄音已經結束：先把錄音緩衝還給系統，MP3 解碼需要記憶體
    rec.stop = true;
    while (rec.sb && !rec.done) vTaskDelay(pdMS_TO_TICKS(10));
    if (rec.sb) { vStreamBufferDelete(rec.sb); rec.sb = NULL; }
    mp3_reserve();
    log_heap("reserve");
    heap_check("reserve");

    // 4. 等回答。每 0.2 秒看一次有沒有被打斷，「思考中」按確認鍵也能馬上放棄，不用等伺服器
    esp_http_client_set_timeout_ms(c, READ_POLL_MS);
    esp_log_level_set("HTTP_CLIENT", ESP_LOG_ERROR);   // 每次等不到都會印一行警告，會把紀錄洗掉
    int64_t len;
    for (int waited = 0;; waited += READ_POLL_MS) {
        len = esp_http_client_fetch_headers(c);
        if (len != -ESP_ERR_HTTP_EAGAIN || stopped(io) || waited >= TALK_TIMEOUT_MS) break;
    }
    esp_log_level_set("HTTP_CLIENT", ESP_LOG_WARN);
    int status = esp_http_client_get_status_code(c);
    ESP_LOGI(TAG, "status=%d len=%lld", status, (long long)len);
    if (io->dev) ESP_LOGI(TAG, "dev: answer headers %d ms after upload", (int)((esp_timer_get_time() - s_t_sent) / 1000));
    if (stopped(io)) {   // 等回答的時候就被打斷了：不聽了，連線丟掉（還有沒讀完的資料）
        ESP_LOGI(TAG, "interrupted before answer");
        aborted = true;
        result = ESP_OK;
        goto done;
    }
    // 開始等回答內容：改成短逾時，讓「思考中」按確認鍵也能馬上打斷（見 read_some）
    esp_http_client_set_timeout_ms(c, READ_POLL_MS);
    s_read_stop = io->stop;
    if (status != 200) {
        snprintf(text, TEXT_CAP, "伺服器回應錯誤（%d）", status);
        set_error(io, text);
        goto done;
    }
    uint8_t magic[4];
    if (read_full(c, magic, 4) != 4) { set_error(io, "回應中斷"); goto done; }
    reader_t rd = { .c = c, .io = io, .text = text, .text_cap = TEXT_CAP };
    text[0] = '\0';

    if (memcmp(magic, "PPT2", 4) == 0) {
        // 新格式：文字一句一句來，語音邊合成邊送
        rd.framed = true;
        play_mp3(&rd, io);
        if (rd.text_len == 0 && io->on_text) io->on_text("");
        keep_conn = rd.ended;
    } else if (memcmp(magic, "PPT1", 4) == 0) {
        uint8_t lb[4];
        if (read_full(c, lb, 4) != 4) { set_error(io, "回應中斷"); goto done; }
        uint32_t tlen = le32(lb);
        uint32_t keep = tlen < TEXT_CAP - 1 ? tlen : TEXT_CAP - 1;
        if (read_full(c, text, keep) != (int)keep) { set_error(io, "回應中斷"); goto done; }
        for (uint32_t skip = tlen - keep; skip > 0;) {
            int r = read_full(c, buf, skip > PLAY_BYTES ? PLAY_BYTES : skip);
            if (r <= 0) break;
            skip -= r;
        }
        if (keep < tlen) {
            while (keep > 0 && ((uint8_t)text[keep - 1] & 0xC0) == 0x80) keep--;
            if (keep > 0 && (uint8_t)text[keep - 1] >= 0xC0) keep--;
        }
        text[keep] = '\0';
        if (io->on_text) io->on_text(text);
        uint8_t rate_b[4];
        if (read_full(c, rate_b, 4) == 4 && le32(rate_b) == RATE_MP3) play_mp3(&rd, io);
        keep_conn = true;
    } else {
        set_error(io, "回應格式不對");
        goto done;
    }
    if (stopped(io)) {   // 播到一半被打斷：連線上還有沒讀完的回答，不能再用，丟掉
        ESP_LOGI(TAG, "interrupted while speaking");
        keep_conn = false;
        aborted = true;
        result = ESP_OK;
        goto done;
    }
    memset(buf, 0, PLAY_BYTES);   // 補一段靜音，讓最後一個字播完整
    for (int i = 0; i < 4; i++) bsp_audio_write(buf, PLAY_BYTES);
    result = ESP_OK;

done:
    s_read_stop = NULL;
    // 確定錄音 task 已經結束，才能釋放緩衝
    rec.stop = true;
    while (rec.sb && !rec.done) vTaskDelay(pdMS_TO_TICKS(10));
    if (rec.sb) vStreamBufferDelete(rec.sb);
    if (!locked || !c) {
        // 還沒開始用連線就出錯：不動連線
    } else if (aborted) {
        // 被打斷（讀到一半丟下）：整個連線連快速重連的憑證一起丟掉，下一句重新完整連線。
        // 沿用被打斷那條連線留下的東西，曾經把記憶體寫壞、接著當機（v0.0.39）。
        client_destroy();
    } else if (keep_conn && c) {
        drain(c);
        s_last_ok_us = esp_timer_get_time();
    } else if (result != ESP_OK && result != ESP_ERR_NOT_FOUND) {
        client_destroy();   // 出錯：連 ticket 一起丟，下次重新握手，免得一直用壞掉的
    } else {
        client_drop();
    }
    s_last_talk_us = esp_timer_get_time();
    if (locked) xSemaphoreGive(s_lock);
    radio_fast(false);
    free(buf);
    free(text);
    mp3_unreserve();   // 沒用到（出錯或舊格式）就還回去
    log_heap("end");
    heap_check(aborted ? "end (interrupted)" : "end");
    return result;
}

// ---- v33 冒險：走同一條常開連線（不另開加密連線，省 30～40 KB 記憶體）----
// 先拿到連線（正在對話就放棄）。成功時 s_lock 還握著，用完要呼叫 game_done()
static esp_err_t game_begin(void)
{
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    if (s_ws_unsupported) return ESP_ERR_NOT_SUPPORTED;
    if (!chat_net_connected()) return ESP_FAIL;
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(200)) != pdTRUE) return ESP_ERR_TIMEOUT;
    radio_fast(true);
    s_last_talk_us = esp_timer_get_time();
    ws_drain(64);
    if (s_ws_open && (chat_net_drop_count() != s_ws_drops || esp_timer_get_time() - s_ws_rx_us > WS_STALE_US)) ws_close();
    if (!s_ws_open) {
        if (!s_dev_id[0]) chat_net_device_id(s_dev_id, sizeof(s_dev_id));
        esp_err_t e = ws_connect(s_dev_id);
        if (e != ESP_OK) { radio_fast(false); xSemaphoreGive(s_lock); return e; }
    }
    return ESP_OK;
}

static void game_done(void)
{
    s_last_talk_us = esp_timer_get_time();
    radio_fast(false);
    xSemaphoreGive(s_lock);
}

// 送一則文字（送出時會原地加密遮罩，所以先複製）
static esp_err_t game_send(const char *json)
{
    int n = (int)strlen(json);
    char *copy = malloc(n + 1);
    if (!copy) return ESP_ERR_NO_MEM;
    memcpy(copy, json, n);
    esp_err_t r = ws_send(WS_TRANSPORT_OPCODES_TEXT, copy, n);
    free(copy);
    return r;
}

// 等輪號 0 的下一格。回傳 1 = 拿到、0 = 等太久、-1 = 連線壞了
static int game_frame(int64_t deadline, uint8_t *type, int *len)
{
    while (esp_timer_get_time() < deadline) {
        uint8_t turn;
        int r = ws_msg_begin(300, &turn, type, len);
        if (r < 0) return -1;
        if (r == 0) continue;
        if (turn != 0 || *type == 'P') { if (ws_skip(*len) < 0) return -1; continue; }
        if (*type == 'N') { if (ws_notice(*len) < 0) return -1; continue; }
        if (*type == 'I') {   // 剛連上時伺服器送的好感度：照樣交給畫面
            char m[64];
            if (*len > 2 && *len < 64) {
                if (ws_read_exact(m, *len) < 0) return -1;
                m[*len] = '\0';
                if (m[0] == 'S' && m[1] == ':' && s_aff_cb) s_aff_cb(m + 2);
            } else if (ws_skip(*len) < 0) return -1;
            continue;
        }
        return 1;
    }
    return 0;
}

esp_err_t chat_relay_game(const char *json, char **out, size_t *out_len)
{
    *out = NULL;
    *out_len = 0;
    esp_err_t r = game_begin();
    if (r != ESP_OK) return r;
    size_t cap = 4096, n = 0;
    char *buf = malloc(cap);
    if (!buf) { game_done(); return ESP_ERR_NO_MEM; }
    r = game_send(json);
    if (r != ESP_OK && ws_connect(s_dev_id) == ESP_OK) r = game_send(json);   // 看似開著其實斷了：重連一次
    int64_t deadline = esp_timer_get_time() + 8000000;
    while (r == ESP_OK) {
        uint8_t type;
        int len;
        int k = game_frame(deadline, &type, &len);
        if (k <= 0) { r = k == 0 ? ESP_ERR_TIMEOUT : ESP_FAIL; break; }
        if (type == 'H') { if (len > 0 && ws_skip(len) < 0) r = ESP_FAIL; break; }
        if (type != 'G') { if (ws_skip(len) < 0) r = ESP_FAIL; continue; }
        if (n + len + 1 > cap) {
            size_t nc = cap;
            while (n + len + 1 > nc) nc *= 2;
            if (nc > 32768) { r = ESP_ERR_NO_MEM; break; }
            char *nb = realloc(buf, nc);
            if (!nb) { r = ESP_ERR_NO_MEM; break; }
            buf = nb;
            cap = nc;
        }
        if (ws_read_exact(buf + n, len) < 0) { r = ESP_FAIL; break; }
        n += len;
    }
    game_done();
    if (r != ESP_OK) { free(buf); ESP_LOGW(TAG, "game request failed (%s)", esp_err_to_name(r)); return r; }
    buf[n] = '\0';
    *out = buf;
    *out_len = n;
    return ESP_OK;
}

esp_err_t chat_relay_game_art(bool (*cb)(const uint8_t *data, int len, void *arg), void *arg)
{
    esp_err_t r = game_begin();
    if (r != ESP_OK) return r;
    uint8_t *chunk = malloc(1024);
    if (!chunk) { game_done(); return ESP_ERR_NO_MEM; }
    r = game_send("{\"t\":\"gart\"}");
    int64_t deadline = esp_timer_get_time() + 150000000;   // 整包最多等 150 秒
    int64_t quiet = esp_timer_get_time() + 15000000;       // 15 秒沒新資料就放棄
    while (r == ESP_OK) {
        uint8_t type;
        int len;
        int k = game_frame(quiet < deadline ? quiet : deadline, &type, &len);
        if (k <= 0) { r = k == 0 ? ESP_ERR_TIMEOUT : ESP_FAIL; break; }
        if (type == 'H') { if (len > 0 && ws_skip(len) < 0) r = ESP_FAIL; break; }
        if (type != 'A') { if (ws_skip(len) < 0) r = ESP_FAIL; continue; }
        while (len > 0 && r == ESP_OK) {
            int k2 = len > 1024 ? 1024 : len;
            if (ws_read_exact(chunk, k2) < 0) { r = ESP_FAIL; break; }
            len -= k2;
            if (!cb(chunk, k2, arg)) { r = ESP_ERR_INVALID_STATE; break; }
        }
        quiet = esp_timer_get_time() + 15000000;
    }
    if (r == ESP_ERR_INVALID_STATE) ws_close();   // 中途不要了：連線上還有沒讀完的資料，直接關掉重連最乾淨
    free(chunk);
    game_done();
    return r;
}
