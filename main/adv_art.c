// main/adv_art.c —— v33 冒險美術包：game 分割區的讀取、二分搜尋、下載寫入
#include "adv_art.h"

#include <string.h>

#ifndef ADV_HOST
#include "esp_log.h"
#include "esp_partition.h"
static const char *TAG = "adv_art";
static const esp_partition_t *s_part;
static esp_partition_mmap_handle_t s_mh;
#else
#define ESP_LOGI(t, ...) ((void)0)
#define ESP_LOGW(t, ...) ((void)0)
#endif

#define KEYLEN 20

static const uint8_t *s_base;   // 對映後的位址（沒對映 = NULL）
static uint32_t s_len, s_crc;
static uint16_t s_count;

static uint32_t rd32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint16_t rd16(const uint8_t *p) { return p[0] | (p[1] << 8); }

static uint32_t crc_step(uint32_t c, const uint8_t *d, size_t n)
{
    while (n--) {
        c ^= *d++;
        for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
    }
    return c;
}

static bool header_ok(const uint8_t *h, uint32_t cap)
{
    if (memcmp(h, "XAP1", 4) != 0) return false;
    uint32_t len = rd32(h + 4);
    uint16_t n = rd16(h + 12);
    if (len < 16 || len > cap || n == 0 || 16 + (uint32_t)n * (KEYLEN + 4) > len) return false;
    return true;
}

uint32_t adv_art_crc(void) { return s_crc; }
uint32_t adv_art_len(void) { return s_len; }

#ifndef ADV_HOST
uint32_t adv_art_capacity(void) { return s_part ? s_part->size : 0; }

esp_err_t adv_art_init(void)
{
    s_part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x40, "game");
    s_crc = s_len = 0;
    if (!s_part) { ESP_LOGW(TAG, "no game partition"); return ESP_ERR_NOT_FOUND; }
    uint8_t h[16];
    if (esp_partition_read(s_part, 0, h, sizeof(h)) != ESP_OK || !header_ok(h, s_part->size)) {
        ESP_LOGI(TAG, "no art pack yet");
        return ESP_ERR_INVALID_STATE;
    }
    // 檔頭對，再把整包的 CRC 算一次（一次讀 1 KB，約 0.3 秒；只有開機做一次）
    uint32_t len = rd32(h + 4), c = 0xFFFFFFFFu;
    uint8_t buf[256];
    for (uint32_t o = 12; o < len; ) {
        uint32_t k = len - o > sizeof(buf) ? sizeof(buf) : len - o;
        if (esp_partition_read(s_part, o, buf, k) != ESP_OK) return ESP_FAIL;
        c = crc_step(c, buf, k);
        o += k;
    }
    if ((c ^ 0xFFFFFFFFu) != rd32(h + 8)) { ESP_LOGW(TAG, "art pack crc mismatch"); return ESP_ERR_INVALID_CRC; }
    s_len = len;
    s_crc = rd32(h + 8);
    s_count = rd16(h + 12);
    ESP_LOGI(TAG, "art pack %u items, %u bytes, %08x", (unsigned)s_count, (unsigned)s_len, (unsigned)s_crc);
    return ESP_OK;
}

bool adv_art_map(void)
{
    if (s_base) return true;
    if (!s_part || !s_len) return false;
    const void *p;
    uint32_t sz = (s_len + 0xFFFF) & ~0xFFFFu;   // 只對映用到的部分（64 KB 一頁）
    if (sz > s_part->size) sz = s_part->size;
    if (esp_partition_mmap(s_part, 0, sz, ESP_PARTITION_MMAP_DATA, &p, &s_mh) != ESP_OK) { ESP_LOGW(TAG, "mmap failed"); return false; }
    s_base = p;
    return true;
}

void adv_art_unmap(void)
{
    if (!s_base) return;
    esp_partition_munmap(s_mh);
    s_base = NULL;
}

// ---- 下載 ----
static uint8_t s_dl_head[16];
static uint32_t s_dl_len, s_dl_off, s_dl_crc;

esp_err_t adv_art_dl_begin(uint32_t len)
{
    if (!s_part) return ESP_ERR_NOT_FOUND;
    if (len < 16 || len > s_part->size) return ESP_ERR_INVALID_SIZE;
    adv_art_unmap();
    s_crc = s_len = 0;
    uint32_t er = (len + 4095) & ~4095u;
    esp_err_t r = esp_partition_erase_range(s_part, 0, er);
    if (r != ESP_OK) return r;
    s_dl_len = len;
    s_dl_off = 0;
    s_dl_crc = 0xFFFFFFFFu;
    return ESP_OK;
}

esp_err_t adv_art_dl_write(const uint8_t *data, int n)
{
    if (s_dl_off + (uint32_t)n > s_dl_len) return ESP_ERR_INVALID_SIZE;
    // 檔頭 16 bytes 先留在 RAM，最後才寫（沒寫完 = 沒有美術包）
    while (n > 0 && s_dl_off < 16) {
        s_dl_head[s_dl_off] = *data;
        if (s_dl_off >= 12) s_dl_crc = crc_step(s_dl_crc, data, 1);
        s_dl_off++; data++; n--;
    }
    if (n <= 0) return ESP_OK;
    s_dl_crc = crc_step(s_dl_crc, data, n);
    esp_err_t r = esp_partition_write(s_part, s_dl_off, data, n);
    s_dl_off += n;
    return r;
}

esp_err_t adv_art_dl_end(void)
{
    if (s_dl_off != s_dl_len) return ESP_ERR_INVALID_SIZE;
    if (!header_ok(s_dl_head, s_part->size) || rd32(s_dl_head + 4) != s_dl_len) return ESP_ERR_INVALID_ARG;
    if ((s_dl_crc ^ 0xFFFFFFFFu) != rd32(s_dl_head + 8)) return ESP_ERR_INVALID_CRC;
    esp_err_t r = esp_partition_write(s_part, 0, s_dl_head, 16);
    if (r != ESP_OK) return r;
    s_len = s_dl_len;
    s_crc = rd32(s_dl_head + 8);
    s_count = rd16(s_dl_head + 12);
    ESP_LOGI(TAG, "art pack saved: %u items, %u bytes", (unsigned)s_count, (unsigned)s_len);
    return ESP_OK;
}
void adv_art_use_mem(const uint8_t *buf, uint32_t len) { (void)buf; (void)len; }
#else
uint32_t adv_art_capacity(void) { return 1 << 20; }
esp_err_t adv_art_init(void) { return 0; }
bool adv_art_map(void) { return s_base != NULL; }
void adv_art_unmap(void) {}
void adv_art_use_mem(const uint8_t *buf, uint32_t len)
{
    s_base = NULL;
    s_crc = s_len = 0;
    if (!buf || len < 16 || !header_ok(buf, len)) return;
    if ((crc_step(0xFFFFFFFFu, buf + 12, rd32(buf + 4) - 12) ^ 0xFFFFFFFFu) != rd32(buf + 8)) return;
    s_base = buf;
    s_len = rd32(buf + 4);
    s_crc = rd32(buf + 8);
    s_count = rd16(buf + 12);
}
#endif

bool adv_art_get(const char *key, adv_img_t *out)
{
    if (!s_base || !key) return false;
    int lo = 0, hi = s_count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        const uint8_t *e = s_base + 16 + mid * (KEYLEN + 4);
        int c = strncmp(key, (const char *)e, KEYLEN);
        if (c == 0) {
            uint32_t off = rd32(e + KEYLEN);
            if (off + 8 > s_len) return false;
            const uint8_t *p = s_base + off;
            out->w = rd16(p);
            out->h = rd16(p + 2);
            out->npal = rd16(p + 4);
            out->nmeta = p[6];
            out->pal = (const uint16_t *)(p + 8);
            out->meta = (const int16_t *)(p + 8 + out->npal * 2);
            out->pix = p + 8 + out->npal * 2 + out->nmeta * 2;
            if (off + 8 + out->npal * 2 + out->nmeta * 2 + (uint32_t)out->w * out->h > s_len) return false;
            if (!out->w || !out->h) out->pix = NULL;   // 只有參數、沒有圖
            return true;
        }
        if (c < 0) hi = mid - 1; else lo = mid + 1;
    }
    return false;
}

int adv_meta(const adv_img_t *im, int i, int d)
{
    if (!im || i < 0 || i >= im->nmeta) return d;
    int v = im->meta[i];
    return v == ADV_NONE || v == ADV_NONE + 1 ? d : v;   // v36：舊的美術包把「沒設定」存成 -32767（打包工具多夾了一次），一樣當沒設定
}
