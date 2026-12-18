冒險美術：照固定檔名把 PNG 丟進資料夾，跑一行指令，程式會自動去背、縮小、減色、找手的位置、排成動畫表。

【晞亞】放在 web\art\hero\
  每套身體 4 張（攻擊用的那隻手握著「空氣」，武器由遊戲疊上去）：
    手槍類  pistol_idle1.png  pistol_idle2.png  pistol_attack1.png  pistol_attack2.png
    長槍類  long_idle1.png    long_idle2.png    long_attack1.png    long_attack2.png
    近戰    melee_idle1.png   melee_idle2.png   melee_attack1.png   melee_attack2.png
  長槍類的前手（扶護木那隻手）另存一層，可以不做：
            long_front_idle1.png  long_front_idle2.png  long_front_attack1.png  long_front_attack2.png
            （跟身體那張同樣大小的畫布、同樣位置，只留前手，其他擦成透明）
  三套共用：
    受傷擋格  guard1.png、guard2.png、guard3.png（有幾張就輪流用）
    駭客技能  hack.png
  idle2 沒有的話用 idle1 往下沉 1 像素當呼吸；attack2 沒有的話用 attack1。
  每套至少要 idle1 和 attack1。沒放的那套用程式畫的暫代圖。

【武器】放在 web\art\weapon\，檔名用外觀代號：pistol smart smg disruptor rifle shotgun sniper rail launcher cannon
  knife katana baton wire fist saw glaive（例如 rifle.png）。側面、槍口朝右，彩色也可以，程式會轉成灰階再依稀有度上色。

【標記點】在圖上用「純色」點一個小方塊（直徑 5 像素以上），程式會記下位置，再把點塗掉：
    洋紅 #FF00FF  握武器那隻手的握把位置（每張身體圖都要；武器圖上是握把）
    綠色 #00FF00  長槍類前手扶護木的位置（長槍身體圖；長槍武器圖上是護木）
    藍色 #0000FF  hack.png 的手掌位置
    紅色 #FF0000  武器圖的槍口（子彈、斬擊波從這裡出去）

【圖的規則】
  - 存成 PNG（不能是 webp 或 jpg 改副檔名）。原圖多大都可以，同一批圖的畫布大小和人物大小要一樣。
  - 背景透明最好；白底也可以，程式會把跟圖邊相連的白底去掉（地上的影子請自己擦掉）。
  - 不要畫掩體。

【換上去】開 PowerShell，在專案資料夾跑：
    cd C:\Users\xay69\ai-passport\tools\passport-relay
    node tools\make_game_art.mjs
  成功會列出處理了哪些圖；失敗會出現 FAILED 和原因，圖不會更新。之後部署就生效。
  hero、weapon、build 這三個資料夾不會上傳 GitHub（.gitignore）。圖會打包進 src\gameart.js，
  不想讓它被推上 GitHub，在同一個資料夾跑一次：git update-index --skip-worktree src/gameart.js

【進階：手寫 art.json】放在 web\art\art.json，寫了的項目會蓋過上面自動產生的。可以放掩體、敵人：
{
  "cover": { "1": { "file": "cover_1.png" }, "all": { "file": "cover_any.png" } },
  "hero": { "hack": { "cast": [70, 12] } }
}
格式說明在 web\game.html 的「美術檔」註解。
