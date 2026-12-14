// main/chat_log.c —— 見 chat_log.h
#include "chat_log.h"

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define LOG_CAP    3000
#define LOG_MAGIC  0x4C4F4731u   // "LOG1"

typedef struct {
    uint32_t magic;
    uint32_t head;    // 下一個要寫的位置
    uint32_t len;     // 目前有效長度（≤ LOG_CAP）
    char buf[LOG_CAP];
} ring_t;

static RTC_NOINIT_ATTR ring_t s_ring;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static vprintf_like_t s_orig;
static volatile unsigned s_written;   // 開機以來寫入的總量（含開機前留下來的）
static volatile unsigned s_sent;      // 已經上傳到哪裡

static void ring_put(const char *p, size_t n)
{
    taskENTER_CRITICAL(&s_mux);
    for (size_t i = 0; i < n; i++) {
        s_ring.buf[s_ring.head] = p[i];
        s_ring.head = (s_ring.head + 1) % LOG_CAP;
        if (s_ring.len < LOG_CAP) s_ring.len++;
    }
    s_written += n;
    taskEXIT_CRITICAL(&s_mux);
}

// 去掉顏色控制碼（ESC [ ... m）
static size_t strip_ansi(char *s, size_t n)
{
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == 0x1b && i + 1 < n && s[i + 1] == '[') {
            i += 2;
            while (i < n && s[i] != 'm') i++;
            continue;
        }
        s[o++] = s[i];
    }
    return o;
}

static int log_hook(const char *fmt, va_list ap)
{
    char line[192];
    va_list ap2;
    va_copy(ap2, ap);
    int n = vsnprintf(line, sizeof(line), fmt, ap2);
    va_end(ap2);
    if (n > 0) {
        size_t len = (size_t)n < sizeof(line) - 1 ? (size_t)n : sizeof(line) - 1;
        ring_put(line, strip_ansi(line, len));
    }
    return s_orig ? s_orig(fmt, ap) : vprintf(fmt, ap);
}

static const char *reset_name(esp_reset_reason_t r)
{
    switch (r) {
    case ESP_RST_POWERON:   return "power on";
    case ESP_RST_SW:        return "software restart";
    case ESP_RST_PANIC:     return "CRASH (panic)";
    case ESP_RST_INT_WDT:   return "CRASH (interrupt watchdog)";
    case ESP_RST_TASK_WDT:  return "CRASH (task watchdog)";
    case ESP_RST_WDT:       return "CRASH (watchdog)";
    case ESP_RST_DEEPSLEEP: return "wake from deep sleep";
    case ESP_RST_BROWNOUT:  return "BROWNOUT (low battery?)";
    default:                return "other";
    }
}

void chat_log_init(void)
{
    if (s_ring.magic != LOG_MAGIC || s_ring.head >= LOG_CAP || s_ring.len > LOG_CAP) {
        memset(&s_ring, 0, sizeof(s_ring));
        s_ring.magic = LOG_MAGIC;
    }
    s_written = s_ring.len;   // 上次開機留下來的也算「還沒上傳」
    s_sent = 0;
    char line[96];
    esp_reset_reason_t r = esp_reset_reason();
    int n = snprintf(line, sizeof(line), "\n==== boot, reset reason %d: %s ====\n", (int)r, reset_name(r));
    ring_put(line, (size_t)n);
    s_orig = esp_log_set_vprintf(log_hook);
}

static size_t copy_tail(char *out, size_t cap, size_t want)
{
    if (!cap) return 0;
    taskENTER_CRITICAL(&s_mux);
    if (want > s_ring.len) want = s_ring.len;
    if (want > cap - 1) want = cap - 1;
    uint32_t start = (s_ring.head + LOG_CAP - want) % LOG_CAP;
    for (size_t i = 0; i < want; i++) out[i] = s_ring.buf[(start + i) % LOG_CAP];
    taskEXIT_CRITICAL(&s_mux);
    out[want] = '\0';
    return want;
}

void chat_log_raw(const char *line)
{
    if (line) ring_put(line, strlen(line));
}

size_t chat_log_copy_all(char *out, size_t cap) { return copy_tail(out, cap, LOG_CAP); }

size_t chat_log_copy_new(char *out, size_t cap, unsigned *mark)
{
    unsigned w = s_written;
    if (mark) *mark = w;
    return copy_tail(out, cap, w - s_sent);
}

void chat_log_mark_sent(unsigned mark) { s_sent = mark; }

unsigned chat_log_pending(void) { return s_written - s_sent; }
