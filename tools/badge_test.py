#!/usr/bin/env python3
"""工牌 USB 自動測試（v0.0.33 以後的韌體；逐題對錯要 v0.0.36 以後）。

在接著工牌的電腦上跑。只需要 Python 3 + pyserial（刷機另外需要 esptool）。

做的事（每一步都可以單獨開關）：
  1. --flash 檔案：用 esptool 刷韌體，預設保留工牌裡的 Wi-Fi 和設定
     加 --erase-all：整顆清空重刷，刷完自動從這台電腦的 Wi-Fi 清單（badge_wifi.py）把網路補回去
  2. --wifi-ssid：把 Wi-Fi 名稱和密碼從 USB 寫進工牌（密碼從環境變數 PPT_WIFI_PASS 讀，不出現在指令上）
  3. --dev：設定開發者模式（0 關閉、1 開啟、2 開+Edge）
  4. --rounds：讓工牌用 10 題預錄問題輪流自己問（預設靜音，--loud 才出聲），
     摘要會逐題列出答對沒、花多久、剩多少記憶體
     加 --interrupt：每題回答開始 1.2 秒後自動打斷、馬上問下一題（要 v0.0.42 以後），
     摘要會列出打斷後多久開始錄音、多久聽到下一句
  5. --minutes：燒機測試，照時間跑（例如 --minutes 10 = 連續問 10 分鐘，時間到就問完那一題停下）
  6. --story：劇情模式燒機（伺服器 v15 以後，不用重刷）。先請伺服器開啟測試，之後工牌每一題都換成
     伺服器裡編碼過的劇情測試題，用測試用的進度回答（真的好感度、劇情進度不會動）。
     畫面和摘要只有「第 N 題 對/錯、模式切換對/錯、延遲、記憶體」和總分，不會出現題目和她的回答。
全程把工牌的紀錄存到 --log 檔案，最後印出摘要。

例：
  set PPT_WIFI_PASS=你的密碼
  python badge_test.py --flash FoloToy-AI-Passport-v0.0.36-full.bin --wifi-ssid MyWifi --dev 1 --rounds 10
"""
import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

try:
    import serial
    from serial.tools import list_ports
except ImportError:
    print("需要 pyserial：python -m pip install pyserial")
    sys.exit(2)

BAUD = 115200
VID = 0x303A  # Espressif USB-Serial-JTAG


def find_port():
    ports = [p for p in list_ports.comports() if p.vid == VID]
    if not ports:
        print("找不到工牌（USB VID 303A）。請確認 USB 線有接好、是能傳資料的線。")
        sys.exit(3)
    if len(ports) > 1:
        print("找到不只一個 ESP 裝置：" + ", ".join(p.device for p in ports) + "，請用 --port 指定")
        sys.exit(3)
    return ports[0].device


class Badge:
    def __init__(self, port, log_path):
        self.port = port
        self.log = open(log_path, "a", encoding="utf-8", errors="replace")
        self.ser = None
        self.buf = b""
        self.lines = []

    def open(self):
        for _ in range(20):  # 剛刷完或剛重開，埠可能要等一下才出現
            try:
                # 打開埠時不要動 DTR/RTS：在 USB 序列埠上這兩條線會讓工牌重開，
                # 搭配不對還可能卡在「下載模式」（畫面不亮、要拔插 USB 才恢復）
                ser = serial.Serial()
                ser.port = self.port
                ser.baudrate = BAUD
                ser.timeout = 0.2
                ser.write_timeout = 2
                ser.dtr = False
                ser.rts = False
                ser.open()
                self.ser = ser
                return
            except serial.SerialException:
                time.sleep(0.5)
        print(f"打不開 {self.port}（是不是被別的程式佔用了？）")
        sys.exit(4)

    def reset(self):
        """用 RTS 讓工牌正常重開一次（DTR 保持放開，所以不會進下載模式）。"""
        self._record(">>> (reset)")
        self.ser.dtr = False
        self.ser.rts = True
        time.sleep(0.1)
        self.ser.rts = False

    def wait_boot(self):
        """等工牌開機並回應 ppt 指令；開不了機就先自動重開一次，再不行請人拔插 USB。"""
        if self.read_until(r"AI Passport chat v", 8):
            return True
        for _ in range(3):
            # 重開機時 USB 會消失再出現，Windows 上舊的連線可能再也收不到：關掉重開再問
            self.close()
            time.sleep(1.5)
            self.open()
            self.send("ppt info")
            if self.read_until(r"ppt: INFO|AI Passport chat v", 5):
                return True
        print("工牌沒有開機，自動重開一次…")
        self.reset()
        if self.read_until(r"AI Passport chat v", 8):
            return True
        self.close()
        time.sleep(1.5)
        self.open()
        self.send("ppt info")
        if self.read_until(r"ppt: INFO|AI Passport chat v", 10):
            return True
        print("工牌沒有回應：請把工牌的 USB 線拔掉再插回去（2 分鐘內），我會自己接著跑。")
        self.close()
        end = time.time() + 120
        while time.time() < end:
            time.sleep(2)
            try:  # 拔掉的那段時間埠會消失，打不開就再等
                self.open()
                self.send("ppt info")
                if self.read_until(r"AI Passport chat v|ppt: INFO", 15):
                    print("工牌開機了，繼續。")
                    return True
            except SystemExit:
                pass
            self.close()
        return False

    def close(self):
        if self.ser:
            self.ser.close()
            self.ser = None

    def _reconnect(self):
        """工牌重開機時 USB 會消失再出現；Windows 上舊的連線可能再也收不到，關掉重開。"""
        self.close()
        time.sleep(1.5)
        self.open()

    def send(self, line):
        for attempt in range(2):
            try:
                self.ser.write((line + "\n").encode())
                self.ser.flush()
                break
            except serial.SerialException:
                if attempt:
                    raise
                self._record("(USB 斷了，重新連線)")
                self._reconnect()
        shown = line if not line.startswith("ppt wifi") else "ppt wifi <hidden>"
        self._record(f">>> {shown}")

    def _record(self, text):
        stamp = time.strftime("%H:%M:%S")
        self.log.write(f"{stamp} {text}\n")
        self.log.flush()
        self.lines.append(text)

    def read_until(self, pattern, timeout, echo=None):
        """讀紀錄直到某一行符合 pattern（regex），回傳那一行；逾時回傳 None。
        看到工牌重開機（rst:0x）會自動重新連線 USB。"""
        rx = re.compile(pattern)
        end = time.time() + timeout
        while True:
            while b"\n" in self.buf:   # 先處理已經收到的整行
                raw, self.buf = self.buf.split(b"\n", 1)
                text = re.sub(r"\x1b\[[0-9;]*m", "", raw.decode("utf-8", "replace")).rstrip("\r")
                self._record(text)
                if echo and re.search(echo, text):
                    print("  " + text)
                if "rst:0x" in text:
                    self.buf = b""
                    self._reconnect()
                if rx.search(text):
                    return text
            if time.time() >= end:
                return None
            try:
                data = self.ser.read(512)
            except serial.SerialException:
                # 工牌重開機時 USB 可能短暫消失：等它回來
                self.close()
                time.sleep(1)
                self.open()
                continue
            if data:
                self.buf += data


NVS_START = 0x9000    # 0x9000～0x10000：Wi-Fi 清單、設定（nvs）和射頻校正（phy）
APP_START = 0x10000


def flash(port, path, erase_all=False):
    """預設保留工牌裡的 Wi-Fi 和設定：只寫開機程式＋分割表（0x0～0x9000）和主程式（0x10000 以後）。
    erase_all=True：整個檔案從 0x0 寫進去，Wi-Fi 和設定會清空。"""
    base = [sys.executable, "-m", "esptool", "--chip", "esp32c3", "--port", port, "--baud", "460800", "write_flash"]
    if erase_all:
        print(f"刷機（整顆清空）：{path} → {port}")
        r = subprocess.run(base + ["0x0", path])
    else:
        data = open(path, "rb").read()
        if len(data) <= APP_START:
            print("這個檔案不像完整韌體（太小）")
            sys.exit(5)
        tmp = tempfile.mkdtemp(prefix="ppt-flash-")
        boot, app = os.path.join(tmp, "boot.bin"), os.path.join(tmp, "app.bin")
        with open(boot, "wb") as f:
            f.write(data[:NVS_START])
        with open(app, "wb") as f:
            f.write(data[APP_START:])
        print(f"刷機（保留 Wi-Fi 和設定）：{path} → {port}")
        r = subprocess.run(base + ["0x0", boot, hex(APP_START), app])
        shutil.rmtree(tmp, ignore_errors=True)
    if r.returncode != 0:
        print("刷機失敗")
        sys.exit(5)


# 10 題的題目和核對方式（回答可能是簡體或繁體，兩種都收）
def _has(t, *alts):
    return any(a in t for a in alts)


QUESTIONS = [
    ("1 加 1 等於多少？", lambda t: _has(t, "2", "二", "兩", "两")),
    ("台灣最高的山是哪一座？", lambda t: "玉山" in t),
    ("12 乘以 8，等於多少？", lambda t: _has(t, "96", "九十六")),
    ("水的化學式是什麼？", lambda t: _has(t.upper().replace("₂", "2"), "H2O")),
    ("彩虹有哪七種顏色？", lambda t: all(_has(t, *c) for c in
                                  [("紅", "红"), ("橙",), ("黃", "黄"), ("綠", "绿"), ("藍", "蓝"), ("靛",), ("紫",)])),
    ("一個星期有哪幾天？", lambda t: "一" in t and _has(t, "日", "天")
                                 and (all(c in t for c in "二三四五六") or _has(t, "到", "至"))),
    ("請用英文說早安、午安、晚安。", lambda t: all(w in t.lower() for w in ["morning", "afternoon"])
                                        and _has(t.lower(), "night", "evening")),
    ("用三句話介紹台北 101。", lambda t: _has(t, "101", "一零一")
                                     and _has(t, "大樓", "大楼", "樓", "楼", "摩天", "層", "层", "公尺", "米")),
    ("從 1 數到 30。", lambda t: _has(t, "30", "三十")),
    ("講一個大約一分鐘、烏龜和兔子賽跑的故事。", lambda t: _has(t, "龜", "龟") and _has(t, "贏", "赢", "勝", "胜", "先")),
]


# 聽到的題目裡應該有的字（沒有就算「聽錯」：問題出在錄音或語音辨識，不是 AI 回答）
HEARD_KEYS = [("加",), ("山",), ("乘",), ("化學", "化学"), ("彩虹",), ("星期", "禮拜", "礼拜"), ("英文", "英語", "英语"),
              ("101", "一零一"), ("數到", "数到", "30", "三十"), ("龜", "龟", "兔")]


def question_table(lines):
    """把 ppt: ANS / ppt: TEST i/n q=K 兩種紀錄配起來，逐題列出結果。"""
    ans = {}
    heard = {}
    rows = []
    for l in lines:
        m = re.search(r"ppt: HEARD q=(\d+) ?(.*)$", l)
        if m:
            heard[int(m.group(1))] = m.group(2).strip()
            continue
        m = re.search(r"ppt: ANS q=(\d+) ?(.*)$", l)
        if m:
            ans[int(m.group(1))] = m.group(2).strip()
            continue
        m = re.search(r"ppt: TEST (\d+)/\d+ q=(\d+) (ok|FAIL) (\d+) ms.*?min=(\d+)( intr)?(?: err=(.*))?", l)
        if m:
            q = int(m.group(2))
            text = ans.pop(q, "")
            rows.append((int(m.group(1)), q, m.group(3), int(m.group(4)), int(m.group(5)), m.group(7) or "", text,
                         heard.pop(q, None), bool(m.group(6))))
    if not rows:
        return
    print("\n----- 逐題結果 -----")
    print("  輪  題   結果   秒數   最低記憶體  聽到的題目 → 回答開頭")
    right = misheard = intr_n = 0
    for rnd, q, st, ms, mn, err, text, h, intr in rows:
        heard_ok = h is None or _has(h, *HEARD_KEYS[q - 1])
        if st != "ok":
            verdict = "失敗"
        elif intr:
            verdict = "打斷"      # 回答被故意打斷：只看有沒有出錯，不判斷對錯
            intr_n += 1
        elif not text:
            verdict = "沒回答"
        elif QUESTIONS[q - 1][1](text):
            verdict = "答對"
            right += 1
        elif not heard_ok:
            verdict = "聽錯"
            misheard += 1
        else:
            verdict = "答錯"
        tail = err if st != "ok" else (f"{h[:20]} → " if h is not None else "") + text[:30]
        print(f"  {rnd:>2}  Q{q:<2}  {verdict:<4} {ms / 1000:>6.1f}  {mn:>9}  {tail}")
    print(f"  答對 {right}/{len(rows) - intr_n}，聽錯 {misheard}（題目被語音辨識聽錯，不算 AI 答錯）"
          + (f"，打斷 {intr_n} 題（不判斷對錯）" if intr_n else ""))
    print("  題目：" + "；".join(f"Q{i + 1} {q[0]}" for i, q in enumerate(QUESTIONS)))


def story_table(lines):
    """劇情模式燒機：只列對錯、模式、延遲、記憶體（d= 後面是給 Claude 看的編碼細節，這裡不印）。"""
    rows, cur = [], None
    for l in lines:
        m = re.search(r"dev: relay story r=(\d+) n=(\d+)/(\d+) ok=(\d) mode=(\d) ms=(\d+)", l)
        if m:
            cur = [int(m.group(1)), int(m.group(2)), {"1": True, "2": None}.get(m.group(4), False), m.group(5) == "1", int(m.group(6)), None, None]
            rows.append(cur)
            continue
        m = re.search(r"ppt: TEST \d+/\d+ q=\d+ \S+ \d+ ms free=(\d+) largest=\d+ min=(\d+)", l)
        if m and cur is not None and cur[5] is None:
            cur[5], cur[6] = int(m.group(1)), int(m.group(2))
            cur = None
    if not rows:
        return
    print("\n----- 劇情模式逐題結果 -----")
    print("  輪  題    回答   模式   開始講(秒)  剩下記憶體  最低記憶體")
    for r, n, ok, mok, ms, free, mn in rows:
        print(f"  {r:>2}  {n:>2}    {'忙' if ok is None else '對' if ok else '錯'}     {'-' if ok is None else '對' if mok else '錯'}    {ms / 1000:>7.1f}   {free if free is not None else '-':>9}  {mn if mn is not None else '-':>9}")
    busy = sum(1 for x in rows if x[2] is None)
    scored = [x for x in rows if x[2] is not None]
    ok = sum(1 for x in scored if x[2])
    mok = sum(1 for x in scored if x[3])
    fs = [x[4] for x in scored if x[4]]
    print(f"  總分：回答對 {ok}/{len(scored)}，模式切換對 {mok}/{len(scored)}"
          + (f"，服務忙不算分 {busy} 題" if busy else "")
          + (f"，平均 {sum(fs) / len(fs) / 1000:.1f} 秒開始講（最慢 {max(fs) / 1000:.1f} 秒）" if fs else ""))
    print("  （題目和她的回答不顯示；要細看就把這個紀錄檔傳給 Claude）")


story_on_left = True   # 結束前還沒關掉劇情測試（atexit 用）


def story_switch(relay, dev_id, on):
    """請伺服器開／關劇情模式測試。回傳伺服器的回應（dict），失敗回傳 None。"""
    import urllib.request
    url = f"{relay.rstrip('/')}/storytest?id={dev_id}&on={1 if on else 0}"
    try:
        req = urllib.request.Request(url, data=b"", method="POST", headers={"user-agent": "badge-test"})
        with urllib.request.urlopen(req, timeout=20) as r:
            return json.loads(r.read().decode("utf-8", "replace"))
    except Exception as e:
        print(f"伺服器劇情測試{'開啟' if on else '關閉'}失敗：{e}")
        return None


def summary(lines):
    print("\n===== 摘要 =====")
    story = [l for l in lines if "dev: relay story " in l]
    tests = [l for l in lines if "TEST " in l and "ppt:" in l and "ANS q=" not in l]
    for l in tests:
        print("  " + l.split("ppt: ", 1)[-1])
    def count(word):
        return sum(1 for l in lines if word in l)
    for word in ["rst:", "alloc failed", "out of memory", "open failed", "talk error", "-0x",
                 "Guru", "Backtrace", "abort", "assert failed", "overflow", "HEAP CORRUPT", "opening Wi-Fi setup hotspot"]:
        n = count(word)
        if n:
            print(f"  {word}: {n} 次")
    conns = [int(m.group(1)) for l in lines for m in [re.search(r"ws connected (\d+) ms", l)] if m]
    if conns:
        print(f"  連上伺服器：{len(conns)} 次，平均 {sum(conns) // len(conns)} ms，最慢 {max(conns)} ms")
    # 工牌回報的 min= 是「開機以來最低」，只會越來越小，所以每次開機取最後一筆才準；
    # 取全部的最小值會被 USB 偶爾掉一個字的行騙到（例如 85344 變成 8534）
    boots, cur = [], None
    for l in lines:
        if "rst:" in l and cur is not None:
            boots.append(cur)
            cur = None
        m = re.search(r"min=(\d+)", l)
        if m:
            cur = int(m.group(1))
    if cur is not None:
        boots.append(cur)
    if boots:
        print(f"  開機以來最少剩下的記憶體：{min(boots)} bytes")
    def ms_list(pat):
        return [int(m.group(1)) for l in lines for m in [re.search(pat, l)] if m]
    rec = ms_list(r"interrupt -> recording (\d+) ms")
    aud = ms_list(r"interrupt -> first audio (\d+) ms")
    up = ms_list(r"first audio (\d+) ms after upload")
    if rec:
        print(f"  打斷後開始錄音：平均 {sum(rec) / len(rec):.0f} ms（最慢 {max(rec)} ms，{len(rec)} 次）")
    if aud:
        print(f"  打斷後聽到下一句（含講話時間）：平均 {sum(aud) / len(aud) / 1000:.1f} 秒（最慢 {max(aud) / 1000:.1f} 秒）")
    if up:
        print(f"  講完到聽到回答：平均 {sum(up) / len(up) / 1000:.1f} 秒（最慢 {max(up) / 1000:.1f} 秒）")
    # 常開連線版（v0.0.43 以後）每輪一行：turn N: conn open|new|stale|waited X ms, rec Y ms (end q, ...), dropped Z B
    turns = [m for l in lines for m in [re.search(r"turn \d+: conn (\S+) (\d+) ms, rec (\d+) ms \(end (.)[^)]*\), sent \d+ B, dropped (\d+) B(?:, buf (\d+) B, slowest send (\d+) ms)?", l)] if m]
    if turns:
        kinds = {}
        for m in turns:
            kinds[m.group(1)] = kinds.get(m.group(1), 0) + 1
        conn = [int(m.group(2)) for m in turns]
        drop = sum(int(m.group(5)) for m in turns)
        ends = {}
        for m in turns:
            ends[m.group(4)] = ends.get(m.group(4), 0) + 1
        print(f"  每輪連線：{'、'.join(f'{k} {v} 次' for k, v in kinds.items())}；等連線平均 {sum(conn) / len(conn):.0f} ms（最慢 {max(conn)} ms）")
        slow = [int(m.group(7)) for m in turns if m.group(7)]
        if slow:
            print(f"  送聲音最慢一次卡住：{max(slow)} ms（卡超過緩衝的秒數才會掉音）")
        print(f"  錄音被丟掉的聲音：共 {drop} bytes（0 = 沒有被切）；錄音結束方式："
              + "、".join(f"{k} {v} 次" for k, v in ends.items()) + "（r 放開、q 安靜、m 到上限、t 測試、s 被停）")
    # 伺服器 v10 以後（開發者模式）：每題用了哪個服務、多久開始講
    rel = [m for l in lines for m in [re.search(r"dev: relay v\d+ stt=(\S+).*? chat=(\S+).*?first_sentence=(\d+)ms", l)] if m]
    if rel:
        def kind(x):
            return "Groq" if x.startswith("groq") else "Gemini" if x.startswith("gemini") else x
        stt, chat = {}, {}
        for m in rel:
            stt[kind(m.group(1))] = stt.get(kind(m.group(1)), 0) + 1
            chat[kind(m.group(2))] = chat.get(kind(m.group(2)), 0) + 1
        fs = [int(m.group(3)) for m in rel]
        print(f"  伺服器開始講第一句：平均 {sum(fs) / len(fs) / 1000:.1f} 秒（最慢 {max(fs) / 1000:.1f} 秒，{len(fs)} 題）")
        print("  聽：" + "、".join(f"{k} {v} 次" for k, v in stt.items()) + "；答：" + "、".join(f"{k} {v} 次" for k, v in chat.items()))
        errs = sum(1 for l in lines if "dev: relay v" in l and ("groq_err=" in l or " err=" in l))
        if errs:
            print(f"  有服務出錯或額度用完：{errs} 題（自動換下一個）")
    ws_fail = count("ws connect failed")
    if ws_fail:
        print(f"  常開連線連不上：{ws_fail} 次")
    if story:
        story_table(lines)
    else:
        question_table(lines)
    for i, l in enumerate(lines):
        if "rst:" in l and i > 5:
            print(f"\n--- 重開機前 40 行（第 {i} 行的 {l.strip()}）---")
            for x in lines[max(0, i - 40):i + 8]:
                print("  " + x)


def main():
    ap = argparse.ArgumentParser(description="工牌 USB 自動測試")
    ap.add_argument("--port")
    ap.add_argument("--flash", help="要刷的 full.bin（預設保留 Wi-Fi 和設定）")
    ap.add_argument("--erase-all", action="store_true", help="整顆清空重刷（Wi-Fi、設定都清掉），刷完自動補回清單裡的 Wi-Fi")
    ap.add_argument("--wifi-ssid", help="Wi-Fi 名稱（密碼放在環境變數 PPT_WIFI_PASS）")
    ap.add_argument("--dev", type=int, choices=[0, 1, 2], help="開發者模式 0/1/2")
    ap.add_argument("--rounds", type=int, default=10, help="自動測試幾輪（0 = 不測）")
    ap.add_argument("--loud", action="store_true", help="測試時照常出聲（預設靜音：照常解碼播放，只是音量 0）")
    ap.add_argument("--interrupt", action="store_true", help="每題回答 1.2 秒後自動打斷、馬上問下一題（v0.0.42 以後）")
    ap.add_argument("--reconnect", action="store_true", help="每題先關掉連線再重連（重現閒置後第一句的連線，v0.0.46 以後）")
    ap.add_argument("--minutes", type=float, default=0, help="燒機測試：連續問幾分鐘（有設就不看 --rounds）")
    ap.add_argument("--story", action="store_true", help="劇情模式燒機（伺服器 v15 以後）：不顯示題目和回答，只顯示對錯")
    ap.add_argument("--relay", default="https://passport-relay.scoxxtt.workers.dev", help="伺服器網址（--story 用）")
    ap.add_argument("--watch", type=float, default=0, help="v0.0.53 冒險測試：不問問題，只看幾分鐘紀錄（記憶體、當機），你自己按工牌")
    ap.add_argument("--log", default="badge-test.txt")
    ap.add_argument("--summarize", metavar="LOG", help="不接工牌，只把舊的紀錄檔重新整理成摘要")
    a = ap.parse_args()
    if a.summarize:
        with open(a.summarize, encoding="utf-8", errors="replace") as f:
            summary([re.sub(r"^\d\d:\d\d:\d\d ", "", l.rstrip("\n")) for l in f])
        return

    port = a.port or find_port()
    print(f"工牌在 {port}，紀錄存到 {os.path.abspath(a.log)}")
    if a.flash:
        flash(port, a.flash, a.erase_all)
        time.sleep(2)

    b = Badge(port, a.log)
    b.open()
    if a.flash:
        # 刷完機 esptool 會讓工牌重開，偶爾會卡住不開機：等開機，必要時自動重開或請人拔插
        if not b.wait_boot():
            print("等不到工牌開機")
            summary(b.lines)
            sys.exit(9)
        if a.erase_all and not a.wifi_ssid:
            import badge_wifi
            nets = badge_wifi.load()
            if nets:
                print(f"整顆清空過，從這台電腦的清單補回 Wi-Fi（{len(nets)} 組）…")
                badge_wifi.restore_to_badge(b, nets)
            else:
                print("這台電腦沒有 Wi-Fi 清單（python badge_wifi.py add 可以加），工牌會開設定熱點。")
    else:
        b.read_until(r"AI Passport chat v", 3)
    b.send("ppt info")
    info = b.read_until(r"ppt: INFO", 10, echo=r"ppt:")
    if not info:
        print("工牌沒有回應，自動重開一次…")
        if b.wait_boot():
            b.send("ppt info")
            info = b.read_until(r"ppt: INFO", 10, echo=r"ppt:")
    if not info:
        print("工牌沒有回應 ppt 指令：請拔插 USB 再試（韌體要 v0.0.33 以後）")
        summary(b.lines)
        sys.exit(6)

    if a.wifi_ssid:
        pw = os.environ.get("PPT_WIFI_PASS", "")
        b.send(f"ppt wifi {a.wifi_ssid.encode().hex()} {pw.encode().hex()}".rstrip())
        if not b.read_until(r"ppt: OK wifi saved", 10, echo=r"ppt:"):
            print("Wi-Fi 沒有寫進去")
            summary(b.lines)
            sys.exit(7)
        b.read_until(r"AI Passport chat v", 20)
        info = None

    if not b.read_until(r"wifi up|ppt: INFO.*wifi=up", 1) and "wifi=up" not in (info or ""):
        print("等工牌連上 Wi-Fi…")
        if not b.read_until(r"wifi up at", 45, echo=r"wifi|ppt:"):
            b.send("ppt info")
            if not b.read_until(r"ppt: INFO.*wifi=up", 10, echo=r"ppt:"):
                print("工牌連不上 Wi-Fi（公司網路如果要登入帳號，工牌連不上，可以改用手機熱點）")
                summary(b.lines)
                sys.exit(8)

    story_on = False
    if a.story:
        if a.dev is None or a.dev == 0:
            a.dev = 1   # 劇情測試只在開發者模式下生效（平常按工牌問的不會被換掉）
        if a.minutes <= 0:
            a.minutes = 10
        m = re.search(r"id=([0-9a-fA-F]+)", info or "")
        if not m:
            b.send("ppt info")
            got = b.read_until(r"ppt: INFO", 10, echo=r"ppt:") or ""
            m = re.search(r"id=([0-9a-fA-F]+)", got)
        if not m:
            print("讀不到工牌 ID，沒辦法開劇情測試")
            summary(b.lines)
            sys.exit(10)
        r = story_switch(a.relay, m.group(1).lower(), True)
        if not r or not r.get("on"):
            print("伺服器沒有開啟劇情測試（伺服器要先更新到 v15）")
            summary(b.lines)
            sys.exit(11)
        story_on = m.group(1).lower()
        print("伺服器劇情測試已開啟（用測試用的進度，不動真的好感度和劇情）")
        import atexit
        atexit.register(lambda: story_on_left and story_switch(a.relay, story_on, False))   # 中途按 Ctrl+C 也會關掉

    if a.dev is not None:
        b.send(f"ppt dev {a.dev}")
        b.read_until(r"ppt: OK dev", 5, echo=r"ppt:")

    if a.watch > 0:
        print(f"開始看紀錄 {a.watch:g} 分鐘：現在按住工牌上鍵 2 秒進冒險，照清單操作。提早結束按 Ctrl+C。")
        try:
            b.read_until(r"$^", a.watch * 60, echo=r"adv|alloc failed|Guru|Backtrace|abort|CORRUPT|rst:0x|AI Passport chat v|assert failed")
        except KeyboardInterrupt:
            print("\n提早結束")
        fr = [tuple(int(x) for x in m.groups()) for m in (re.search(r"adv: heap free (\d+) min (\d+) largest (\d+) draw (\d+)%", l) for l in b.lines) if m]
        op = [m.groups() for m in (re.search(r"opened: ui (\d+) \+ render (\d+) bytes, free (\d+) -> (\d+)", l) for l in b.lines) if m]
        print("\n===== 冒險摘要 =====")
        for u, r, x, y in op:
            print(f"  打開冒險：介面 {u} + 戰鬥 {r} bytes，可用記憶體 {x} -> {y}（用掉 {int(x) - int(y)}）")
        if fr:
            print(f"  冒險中可用記憶體：最少 {min(f[0] for f in fr)}，歷來最低 {min(f[1] for f in fr)}，最大一塊最少 {min(f[2] for f in fr)}（{len(fr)} 筆）")
            print(f"  畫面合成佔 CPU：平均 {sum(f[3] for f in fr) // len(fr)}%，最高 {max(f[3] for f in fr)}%")
        else:
            print("  沒看到冒險的記憶體紀錄（有進冒險嗎？）")
        bad = [l for l in b.lines if re.search(r"alloc failed|Guru|Backtrace|abort|CORRUPT|rst:0x|assert failed", l)]
        print(f"  重開機或錯誤：{len(bad)} 行" + ("" if not bad else "（最後一行：" + bad[-1][:120] + "）"))
        b.close()
        return
    if a.minutes > 0:
        time.sleep(3)  # 讓開機的連線預熱先做完
        end = time.time() + a.minutes * 60
        reboots = 0
        print(f"開始燒機測試 {a.minutes:g} 分鐘（{'會出聲' if a.loud else '靜音'}{'，每題打斷' if a.interrupt else ''}）…")
        echo = r"ppt: TEST|ppt: HEARD|ppt: ANS|rst:|alloc failed|talk error|Guru|Backtrace|abort|CORRUPT|interrupt ->|turn \d+: conn|ws connect|ws stale|no /ws|dev: relay|AI Passport chat v|HEAP CORRUPT|assert failed"
        while time.time() < end:
            b.send("ppt test 50" + (" loud" if a.loud else "") + (" interrupt" if a.interrupt else "")
                   + (" reconnect" if a.reconnect else ""))
            if not b.read_until(r"ppt: OK test", 10, echo=r"ppt:"):
                print("工牌沒有開始測試（可能正在忙），10 秒後再試")
                time.sleep(10)
                continue
            left = end - time.time()
            got = b.read_until(r"ppt: TEST end|rst:0x", max(1, left), echo=echo)
            if got and "rst:0x" in got:
                reboots += 1
                print("\n工牌重開機了！等它開機連上網再繼續…")
                b.read_until(r"AI Passport chat v", 10, echo=r"AI Passport chat v")
                b.read_until(r"wifi up at", 45, echo=r"wifi up")
                time.sleep(3)
                continue
            if got:
                continue  # 50 題問完還沒到時間：再來一批
            print("\n時間到，等這一題問完就停…")
            b.send("ppt stop")
            if not b.read_until(r"ppt: TEST end|rst:0x", 180, echo=echo):
                print("等太久沒結束（可能卡住了）")
            break
        if reboots:
            print(f"\n燒機中工牌重開機 {reboots} 次")
        b.read_until(r"$^", 5)  # 多收 5 秒紀錄
    elif a.rounds > 0:
        time.sleep(3)  # 讓開機的連線預熱先做完
        b.send(f"ppt test {a.rounds}" + (" loud" if a.loud else "") + (" interrupt" if a.interrupt else "")
               + (" reconnect" if a.reconnect else ""))
        if not b.read_until(r"ppt: OK test", 10, echo=r"ppt:"):
            print("工牌沒有開始測試")
        else:
            print(f"開始自動測試 {a.rounds} 輪（{'會出聲' if a.loud else '靜音'}{'，每題打斷' if a.interrupt else ''}）…")
            done = b.read_until(r"ppt: TEST end", a.rounds * 120 + 60,
                                echo=r"ppt: TEST|ppt: HEARD|ppt: ANS|rst:|alloc failed|talk error|Guru|abort|CORRUPT|interrupt ->|turn \d+: conn|ws connect|ws stale|no /ws")
            if not done:
                print("等太久沒結束（可能卡住了）")
            b.read_until(r"$^", 5)  # 多收 5 秒紀錄
    b.close()
    global story_on_left
    if story_on:
        story_on_left = False
        r = story_switch(a.relay, story_on, False)
        if r:
            print(f"伺服器劇情測試已關閉（伺服器算的：回答對 {r.get('ok', 0)}/{r.get('done', 0)}，模式對 {r.get('mode', 0)}/{r.get('done', 0)}）")
        else:
            print("伺服器劇情測試沒關成功，30 分鐘後會自己關。這段時間開發者模式下按工牌問問題會被換成測試題。")
    summary(b.lines)


if __name__ == "__main__":
    main()
