# 彩蛋表情（快按上下上下）

[English](README.md)

待機時（對話框收起來、沒有在錄音或回答）在 2 秒內快按「上、下、上、下」，工牌會播這個資料夾裡的圖，音量最後不變。
不能用「上下一起按」：三個鍵共用一個類比腳位，按著上鍵時讀不到下鍵。
沒有 order.txt 就照檔名順序播一次，每張 0.3 秒。資料夾裡沒有圖時，用原本的替身表情（泡泡破那張）。

**播放順序（order.txt）：** 在這個資料夾新增一個 `order.txt`，裡面用數字寫第幾張圖的順序；「|」後面那段會一直重複，直到按任何一個鍵。例如 `1234|45` 就是 1→2→3→4，接著 4→5→4→5… 一直循環。想改每張停多久，另外寫一行 `ms=300`（單位毫秒）。想在播的時候疊上青色掃描線，另外寫一行 `fx=scan`（不寫就沒有）。

## 怎麼放圖（用 GitHub 網頁）

1. 打開這個資料夾：https://github.com/scoxxtt/ai-passport/tree/gemini-chat/assets/easter_egg
   （網址裡的 gemini-chat 很重要，放在別的分支不會編譯）
2. 按右上角「Add file」→「Upload files」。
3. 把圖拖進去。檔名用數字當順序：`1.png`、`2.png`、`3.png`…，最多 6 張。
   png、jpg、webp 都可以，大小不限。
4. 拉到最下面，確認選的是「Commit directly to the gemini-chat branch」，按「Commit changes」。
5. 等編譯：點上方「Actions」分頁，最上面那一列「Gemini chat firmware」出現綠色勾勾就好了（大約 5～10 分鐘）。
   紅色叉叉就是失敗，把畫面截圖給 Claude。
6. 下載刷機檔，照平常的方式刷機（刷完要重新設定 Wi-Fi）：
   https://github.com/scoxxtt/ai-passport/raw/ci-out/FoloToy-AI-Passport-full.bin

## 換圖、刪圖

- 換圖：用同樣的檔名再上傳一次，會直接蓋掉舊的。
- 刪圖：點那張圖 → 右上角「⋯」→「Delete file」→「Commit changes」。刪光就回到替身表情。
- 改順序：點 order.txt → 右上角鉛筆圖示 → 改好按「Commit changes」。
- 每次上傳、修改或刪除都會自動重新編譯，等綠色勾勾再下載刷機檔。

## 圖要怎麼做比較好看

- 跟原本人物圖一樣的構圖：正方形、黑色背景、人物在正中間、大小位置一樣。
- 程式會自動裁成工牌的畫面（240×298），轉成跟待機圖一樣的像素風和掃描線。
- 不是正方形的圖會補黑邊；人物位置跟原圖不一樣的話，播的時候會看起來在跳。
