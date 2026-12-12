#!/usr/bin/env bash
# CI 用：編譯韌體並把完整輸出存到 build.log（給 gemini-chat-build.yml 使用）。
# 失敗時再用 ninja -k 0 編一次，把所有檔案的錯誤一次列出來。
set -o pipefail
if ./tools/validate.sh --firmware 2>&1 | tee build.log; then
    exit 0
fi
echo "===== keep-going build (all errors) =====" | tee -a build.log
SDKCONFIG_DEFAULTS="$PWD/sdkconfig.defaults" idf.py -B /tmp/kb -D "SDKCONFIG=/tmp/kb/sdkconfig" reconfigure >/dev/null 2>&1
ninja -C /tmp/kb -k 0 2>&1 | grep -E "error|warning" | grep -v "^ccache" | tee -a build.log
exit 1
