// Host test for main/text_fix.h: characters the badge fonts can't draw are
// converted (simplified -> traditional, punctuation) or removed.
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "text_fix.h"

static void expect(const char *in, const char *want, int want_missing)
{
    char out[256];
    text_fix_missing_t m;
    text_fix2(in, out, sizeof(out), &m);
    if (strcmp(out, want) != 0 || m.count != want_missing) {
        printf("FAIL: [%s] -> [%s] (missing %d), want [%s] (missing %d)\n", in, out, m.count, want, want_missing);
        assert(0);
    }
}

int main(void)
{
    expect("这个问题我们说过", "這個問題我們說過", 0);
    expect("你好\xF0\x9F\x98\x8A！好\xE2\x98\x80\xEF\xB8\x8F", "你好！好", 0);              // emoji + variation selector
    expect("欸\xE2\x8B\xAF", "ㄟ…", 0);
    expect("Caf\xC3\xA9 \xC3\x97" "2", "Cafe ×2", 0);
    expect("\xE3\x81\xB2" "和", "和", 1);                                             // hiragana dropped and counted
    expect("CX\xE2\x80\x91" "00\xE2\x80\x8B", "CX-00", 0);
    expect("\xFF" "ok", "ok", 0);                                                     // broken byte skipped
    expect("\xE2\x91\xA0", "(1)", 0);
    for (int i = 1; i < TEXT_COVER_N; i++) assert(text_cover[i - 1] < text_cover[i]);
    for (int i = 1; i < TEXT_S2T_N; i++) assert(text_s2t[i - 1][0] < text_s2t[i][0]);
    for (int i = 0; i < TEXT_S2T_N; i++) assert(text_fix_drawable(text_s2t[i][1]));
    puts("text_fix: PASS");
    return 0;
}
