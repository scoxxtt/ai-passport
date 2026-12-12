#!/usr/bin/env bash
# CI 用：編譯韌體並把完整輸出存到 build.log（給 gemini-chat-build.yml 使用）。
set -o pipefail
./tools/validate.sh --firmware 2>&1 | tee build.log
