#!/usr/bin/env python3
"""抓工牌上傳到伺服器的紀錄（開發者模式才會上傳），印出最近一次「重開前的最後紀錄」。

工牌當機或重開後，下一次連上網會把重開前的最後紀錄送到伺服器，這裡把它抓下來。
  python badge_log.py              印出最近一次重開前的紀錄，完整紀錄存到 relay-log.txt
  python badge_log.py --all        印出全部（最近 7 天、最多 24000 字）
"""
import argparse
import sys
import urllib.request

URL = "https://passport-relay.scoxxtt.workers.dev/log?id="


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--id", default="aca26aff7e08")
    ap.add_argument("--all", action="store_true")
    ap.add_argument("--out", default="relay-log.txt")
    a = ap.parse_args()
    try:
        with urllib.request.urlopen(URL + a.id, timeout=20) as r:
            text = r.read().decode("utf-8", "replace")
    except Exception as e:
        print(f"抓不到紀錄：{e}")
        return 1
    with open(a.out, "w", encoding="utf-8") as f:
        f.write(text)
    if a.all:
        print(text)
        return 0
    mark = "重開前的最後紀錄"
    i = text.rfind(mark)
    if i < 0:
        print("伺服器上沒有「重開前」的紀錄（工牌要開著開發者模式、重開後連上網才會送）。最後 40 行：")
        print("\n".join(text.splitlines()[-40:]))
        return 0
    start = text.rfind("\n", 0, i) + 1
    end = text.find("\n---- 上傳", i)
    print(text[start:end if end > 0 else len(text)])
    print(f"\n（完整紀錄存在 {a.out}）")
    return 0


if __name__ == "__main__":
    sys.exit(main())
