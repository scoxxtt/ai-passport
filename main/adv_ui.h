// main/adv_ui.h —— v33 工牌冒險畫面（按住上鍵 2 秒進出）。
// 版面照網頁版 web/game.html：上面戰鬥畫面滿版，下面框放文字（跟對話頁同一個框），最底下 10 格關卡進度。
// 記憶體：只有冒險畫面打開時才配置（戰鬥畫布約 30 KB＋介面約 3 KB），關掉全部還回去。
// 網路：不另開 task，由 app task 每圈呼叫 adv_ui_service() 去伺服器拿狀態／送動作／下載美術包。
#pragma once

#include <stdbool.h>

// 開機呼叫一次。wake = 冒險畫面有動作要送時叫醒 app task（讓 adv_ui_service 馬上跑）
void adv_ui_init(void (*wake)(void));
// v36：冒險設定（長按下鍵）要對話那邊做的事：1 = 關螢幕、2 = 亮度換了（套用並存檔）、3 = 設定換了（存檔）。
// 在 LVGL 的計時器裡呼叫，cmd 只能丟事件給 app task，不能卡住
void adv_ui_set_cmd(void (*cmd)(int));
// 打開／關掉冒險畫面（會拿 LVGL 鎖；只能在對話主畫面打開）
bool adv_ui_open(void);
void adv_ui_close(void);
bool adv_ui_active(void);
// 按鍵（btn：0 上、1 確認、2 下；press = 按下／放開）。不拿鎖，任何 task 都能呼叫
void adv_ui_key(int btn, bool press);
// 螢幕關掉時暫停畫面（省電），叫醒時繼續
void adv_ui_screen(bool on);
// app task 每圈呼叫：該拿狀態、送動作或下載美術包時才會連網路（會卡住最多 8 秒；下載美術包更久）
void adv_ui_service(void);
