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
              手上拿著武器擋：手握的地方點洋紅、武器要指的方向（槍口或刀尖那邊）再點一個綠點，
              遊戲會把當下裝的武器疊上去，握把貼洋紅點、轉到朝綠點。手槍、長槍、近戰都用這同一張。
              沒點綠點：武器維持待機時的角度。洋紅也沒點：那張不畫武器（跟以前一樣）。
              想讓手蓋在武器前面：另存 guard_front1.png（同畫布、同位置，只留那隻手）。
    駭客技能  hack.png
    駭客 HUD  hack_hud.png（一張），或 hack_hud1.png～hack_hud4.png（會輪播），可以不做。
              手掌上浮出來的那塊螢幕；寬度會縮成 32 格（art.json 寫 "hudWidth": 40 可以改）。
              想讓它貼著手掌：在 HUD 圖靠手的那一邊點一個藍點。沒放的話用程式畫的 HUD。
              想要斜一點的立體感：art.json 寫 "hero": { "hud": { "skewY": -0.2 } }（-0.3～0.3 之間試）。
  idle2 沒有的話用 idle1 往下沉 1 像素當呼吸；attack2 沒有的話用 attack1。
  每套至少要 idle1。沒有 attack 圖（或攻擊圖放的是同一張待機圖）也可以：
  程式會用待機圖自己做攻擊動作——往前傾一點、開火那一下往後頓並抖一下、打完回原位（近戰是往前踏一步）。
  前傾和抬高的格數可以調：art.json 寫 "hero": { "1": { "lean": 3, "rise": 2 } }（1 手槍、2 長槍、3 近戰）。
  之後如果放了掩體圖（見最下面），會自動改成從掩體後起身。
  之後補上 attack 圖再跑一次指令，就會改用你的攻擊圖。沒放的那套用程式畫的暫代圖。

【武器】放在 web\art\weapon\，檔名用外觀代號：pistol smart smg disruptor rifle shotgun sniper rail launcher cannon
  knife katana baton wire fist saw glaive（例如 rifle.png）。側面、槍口朝右，保留原本的顏色，外面描一圈稀有度顏色。
  想要以前那種整把染成稀有度顏色：art.json 寫 "weaponTint": "full"。
  武器大小：art.json 寫 "weaponScale": 0.8（預設 1，太大改小、太小改大）；
            單把調整寫 "weaponSize": { "pistol": 30 }（那把的寬度，單位是戰鬥畫面的像素）。

  武器預設畫在晞亞身體後面（背影看得到的只有超出身體的部分）。想改回畫在前面：
  art.json 寫 "weaponBehind": false（全部），或只改一套 "hero": { "1": { "weaponBehind": false } }
  （"1" 手槍、"2" 長槍、"3" 近戰、"guard" 防禦）。長槍前手那層、防禦的 guard_front 一樣蓋在最上面。

  武器角度：預設往敵人那邊（右上）抬 20 度。改全部寫 "weaponAngle": 30；只改一套寫
  "hero": { "1": { "weaponAngle": 25 } }（正數 = 槍口往上，0 = 水平，建議 15 到 30）。
  長槍有綠點前手時，角度照前手對好，不加最外層的數字；長槍想再抬就寫在 "2" 那一套裡。
  防禦圖有綠點的照綠點指，沒有綠點的跟待機同一個角度。槍口火光、子彈跟著新角度走。

【標記點】在圖上用「純色」點一個小方塊（直徑 5 像素以上），程式會記下位置，再把點塗掉：
    洋紅 #FF00FF  握武器那隻手的握把位置（每張身體圖都要；武器圖上是握把）
    綠色 #00FF00  長槍類前手扶護木的位置（長槍身體圖；長槍武器圖上是護木）；防禦圖上是武器要指的方向
    藍色 #0000FF  hack.png 的手掌位置
    紅色 #FF0000  武器圖的槍口（子彈、斬擊波從這裡出去）

【圖的規則】
  - 存成 PNG（不能是 webp 或 jpg 改副檔名）。原圖多大都可以，同一批圖的畫布大小和人物大小要一樣。
  - 背景透明最好；白底也可以，程式會把跟圖邊相連的白底去掉（地上的影子請自己擦掉）。
  - 不要畫掩體（掩體另外做一張，見最下面）。
【顏色】晞亞縮小後程式會稍微銳化、提高飽和和亮度，避免縮圖後灰灰濁濁的。
  art.json 寫 "heroVivid": 0 = 不處理、1 = 預設、2 = 更強；"heroColors": 64 = 每張圖最多幾色（16 比較有復古感）。

【換上去】開 PowerShell，在專案資料夾跑：
    cd $HOME\ai-passport\tools\passport-relay
    node tools\make_game_art.mjs
  成功會列出處理了哪些圖；失敗會出現 FAILED 和原因，圖不會更新。之後部署就生效。
  hero、weapon、build 這三個資料夾不會上傳 GitHub（.gitignore）。圖會打包進 src\gameart.js，
  不想讓它被推上 GitHub，在同一個資料夾跑一次：git update-index --skip-worktree src/gameart.js

【進階：手寫 art.json】放在 web\art\art.json，寫了的項目會蓋過上面自動產生的。可以放掩體（預設沒有掩體）、敵人：
{
  "cover": { "1": { "file": "cover_1.png" }, "all": { "file": "cover_any.png" } },
  "hero": { "hack": { "cast": [70, 12] } }
}
格式說明在 web\game.html 的「美術檔」註解。
