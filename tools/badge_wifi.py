#!/usr/bin/env python3
"""工牌 Wi-Fi 管理：新增、列出、刪除、整批補回。

每台電腦有一個只存在本機的清單 tools/wifi.local.json（已列在 .gitignore，不會上傳 GitHub）。
密碼在 Windows 上用 Windows 自己的加密（DPAPI）存，只有這台電腦、這個 Windows 帳號解得開，
檔案打開來看不到密碼。

  python badge_wifi.py add            問名稱、密碼（打字不顯示），存到清單，有接工牌就順便寫進工牌
  python badge_wifi.py add 進寶        直接給名稱
  python badge_wifi.py list           列出清單和工牌裡記住的網路（只列名稱）
  python badge_wifi.py remove 進寶     從清單和工牌刪掉
  python badge_wifi.py restore        把清單整批寫回工牌（整顆清空重刷後用；badge_test --erase-all 會自動做）

工牌最多記 5 組。清單可以存更多，但寫進工牌的只有排最前面的 5 組（最新加的排最前面）。
工牌只能連 2.4GHz 的 Wi-Fi，名稱有 5G 的通常是 5GHz，工牌連不上。
"""
import argparse
import base64
import getpass
import json
import os
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
LIST_PATH = os.path.join(HERE, "wifi.local.json")
BADGE_MAX = 5


# ---------- 密碼加密（Windows DPAPI） ----------

def _dpapi(data, protect):
    import ctypes
    from ctypes import wintypes

    class BLOB(ctypes.Structure):
        _fields_ = [("cbData", wintypes.DWORD), ("pbData", ctypes.POINTER(ctypes.c_char))]

    buf = ctypes.create_string_buffer(data, len(data))
    src = BLOB(len(data), ctypes.cast(buf, ctypes.POINTER(ctypes.c_char)))
    dst = BLOB()
    fn = ctypes.windll.crypt32.CryptProtectData if protect else ctypes.windll.crypt32.CryptUnprotectData
    if protect:
        ok = fn(ctypes.byref(src), "ai-passport wifi", None, None, None, 0x1, ctypes.byref(dst))
    else:
        ok = fn(ctypes.byref(src), None, None, None, None, 0x1, ctypes.byref(dst))
    if not ok:
        raise OSError("Windows 加解密失敗")
    out = ctypes.string_at(dst.pbData, dst.cbData)
    ctypes.windll.kernel32.LocalFree(dst.pbData)
    return out


def seal(pw):
    raw = pw.encode("utf-8")
    if os.name == "nt":
        return "dpapi:" + base64.b64encode(_dpapi(raw, True)).decode()
    return "plain:" + base64.b64encode(raw).decode()   # 非 Windows（測試用）


def unseal(s):
    kind, _, b64 = s.partition(":")
    raw = base64.b64decode(b64)
    if kind == "dpapi":
        if os.name != "nt":
            raise OSError("這組密碼是在 Windows 上存的，這裡解不開")
        try:
            raw = _dpapi(raw, False)
        except OSError:
            raise OSError("解不開密碼：清單是在別台電腦或別的 Windows 帳號存的，請重新 add 一次")
    return raw.decode("utf-8")


# ---------- 本機清單 ----------

def load():
    if not os.path.exists(LIST_PATH):
        return []
    with open(LIST_PATH, encoding="utf-8") as f:
        return json.load(f).get("networks", [])


def save(nets):
    tmp = LIST_PATH + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump({"note": "本機 Wi-Fi 清單，不上傳 GitHub。密碼已加密，用 badge_wifi.py 修改。",
                   "networks": nets}, f, ensure_ascii=False, indent=1)
    os.replace(tmp, LIST_PATH)


def put_front(nets, ssid, sealed):
    nets = [n for n in nets if n["ssid"] != ssid]
    return [{"ssid": ssid, "pass": sealed}] + nets


# ---------- 工牌 ----------

def hexs(t):
    return t.encode("utf-8").hex()


def open_badge(port=None, log="badge-wifi-log.txt"):
    """有接工牌就回傳連好的 Badge，沒接回傳 None。"""
    from badge_test import Badge, VID
    from serial.tools import list_ports
    if not port:
        ports = [p.device for p in list_ports.comports() if p.vid == VID]
        if len(ports) != 1:
            return None
        port = ports[0]
    b = Badge(port, log)
    b.open()
    b.read_until(r"AI Passport chat v", 2)
    b.send("ppt info")
    if not b.read_until(r"ppt: INFO", 8):
        print("工牌沒有回應，自動重開一次…")
        if not b.wait_boot():
            print("工牌還是沒回應：請拔掉 USB 再插回去，等 5 秒再跑一次。")
            b.close()
            sys.exit(4)
    return b


def badge_list(b):
    """工牌記住的名稱（新韌體才有），舊韌體回傳 None。"""
    b.send("ppt wifi-list")
    line = b.read_until(r"ppt: WIFI max=|ppt: ERR unknown", 5)
    if not line or "ERR" in line:
        return None
    parts = line.split("ppt: WIFI ", 1)[1].split()
    names = []
    for p in parts[2:]:
        try:
            names.append(bytes.fromhex(p).decode("utf-8", "replace"))
        except ValueError:
            pass
    return names


def badge_add(b, ssid, pw):
    """寫一組進工牌。新韌體不重開機；舊韌體用 ppt wifi（會重開機）。回傳 'added' / 'restarted' / None。"""
    cmd = f"{hexs(ssid)} {hexs(pw)}".rstrip()
    b.send(f"ppt wifi-add {cmd}")
    line = b.read_until(r"ppt: OK wifi added|ppt: ERR", 5)
    if line and "OK" in line:
        return "added"
    if line and "unknown" in line:
        b.send(f"ppt wifi {cmd}")
        if b.read_until(r"ppt: OK wifi saved", 8):
            b.read_until(r"AI Passport chat v", 25)
            b.send("ppt info")
            b.read_until(r"ppt: INFO", 8)
            return "restarted"
    return None


def restore_to_badge(b, nets):
    """把清單前 5 組寫進工牌，第一組排最前面。回傳寫進幾組。"""
    use = nets[:BADGE_MAX]
    done = 0
    restarted = False
    for n in reversed(use):   # 倒著寫：工牌每次把新的放最前面，最後寫的第一組會排第一
        try:
            pw = unseal(n["pass"])
        except OSError as e:
            print(f"  {n['ssid']}：{e}")
            continue
        r = badge_add(b, n["ssid"], pw)
        pw = None
        if r:
            done += 1
            restarted = restarted or r == "restarted"
            print(f"  已寫入：{n['ssid']}")
        else:
            print(f"  寫入失敗：{n['ssid']}")
    if done and not restarted:
        b.reset()   # 重開一次，馬上用新清單去連
        b.read_until(r"AI Passport chat v", 20)
    if len(nets) > BADGE_MAX:
        print(f"  清單有 {len(nets)} 組，工牌只記 {BADGE_MAX} 組，沒寫進去的：" +
              "、".join(n["ssid"] for n in nets[BADGE_MAX:]))
    return done


# ---------- 指令 ----------

def cmd_add(a):
    ssid = a.ssid or input("Wi-Fi 名稱：").strip()
    if not ssid:
        print("沒有輸入名稱")
        return 1
    if len(ssid.encode("utf-8")) > 32:
        print("名稱太長（Wi-Fi 名稱最多 32 個位元組，中文一字算 3）")
        return 1
    if "5g" in ssid.lower():
        print("提醒：名稱有 5G 的通常是 5GHz，工牌只能連 2.4GHz。")
    while True:
        p1 = getpass.getpass("密碼（打字不會顯示，沒密碼直接按 Enter）：")
        p2 = getpass.getpass("再輸入一次：")
        if p1 == p2:
            break
        print("兩次不一樣，請再輸入一次。")
    p2 = None
    if len(p1.encode("utf-8")) > 64:
        print("密碼太長（最多 64 個位元組）")
        return 1
    if 0 < len(p1) < 8:
        print("提醒：Wi-Fi 密碼通常至少 8 碼，請確認沒打錯。")
    nets = put_front(load(), ssid, seal(p1))
    save(nets)
    print(f"已存到這台電腦的清單（共 {len(nets)} 組）。")
    if a.no_badge:
        return 0
    b = open_badge(a.port)
    if not b:
        print("沒接工牌，只存在清單。下次接上工牌跑 python badge_wifi.py restore 就會寫進去。")
        return 0
    before = badge_list(b)
    r = badge_add(b, ssid, p1)
    p1 = None
    if not r:
        print("寫進工牌失敗")
        b.close()
        return 2
    after = badge_list(b)
    print("已寫進工牌。")
    if before is not None and after is not None:
        gone = [n for n in before if n not in after and n != ssid]
        if gone:
            print(f"工牌最多記 {BADGE_MAX} 組，已擠掉最舊的：{'、'.join(gone)}（清單裡還在）")
        print(f"工牌現在記住 {len(after)} 組：{'、'.join(after)}")
    b.close()
    return 0


def cmd_list(a):
    nets = load()
    print(f"這台電腦的清單（{LIST_PATH}）：")
    if not nets:
        print("  （空的）")
    for i, n in enumerate(nets, 1):
        mark = "" if i <= BADGE_MAX else "（超過 5 組，不會寫進工牌）"
        print(f"  {i}. {n['ssid']}{mark}")
    if a.no_badge:
        return 0
    b = open_badge(a.port)
    if not b:
        print("沒接工牌。")
        return 0
    names = badge_list(b)
    b.close()
    if names is None:
        print("工牌的韌體太舊，看不到它記住哪些（v0.0.45 以後才有）。")
    else:
        print(f"工牌記住 {len(names)}/{BADGE_MAX} 組：" + ("、".join(names) or "（沒有）"))
    return 0


def cmd_remove(a):
    nets = load()
    left = [n for n in nets if n["ssid"] != a.ssid]
    if len(left) != len(nets):
        save(left)
        print(f"已從清單刪掉：{a.ssid}")
    else:
        print(f"清單裡沒有：{a.ssid}")
    if a.no_badge:
        return 0
    b = open_badge(a.port)
    if not b:
        print("沒接工牌，工牌裡的還在。")
        return 0
    b.send(f"ppt wifi-forget {hexs(a.ssid)}")
    line = b.read_until(r"ppt: OK wifi forgot|ppt: ERR", 5)
    if line and "OK" in line:
        print("已從工牌刪掉。")
    else:
        print("工牌韌體太舊（v0.0.45 以後才能刪）。")
    b.close()
    return 0


def cmd_restore(a):
    nets = load()
    if not nets:
        print("清單是空的，先用 python badge_wifi.py add 加網路。")
        return 1
    b = open_badge(a.port)
    if not b:
        print("找不到工牌。")
        return 3
    n = restore_to_badge(b, nets)
    b.close()
    print(f"寫回 {n} 組。")
    return 0 if n else 2


def main():
    ap = argparse.ArgumentParser(description="工牌 Wi-Fi 管理")
    ap.add_argument("--port")
    ap.add_argument("--no-badge", action="store_true", help="只改這台電腦的清單，不碰工牌")
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("add")
    p.add_argument("ssid", nargs="?")
    sub.add_parser("list")
    p = sub.add_parser("remove")
    p.add_argument("ssid")
    sub.add_parser("restore")
    a = ap.parse_args()
    sys.path.insert(0, HERE)
    return {"add": cmd_add, "list": cmd_list, "remove": cmd_remove, "restore": cmd_restore}[a.cmd](a)


if __name__ == "__main__":
    sys.exit(main())
