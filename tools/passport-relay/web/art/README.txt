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

  武器位置微調（不用改圖）：那一套寫 "weaponOffset": [0, -2]，例如 "hero": { "1": { "weaponOffset": [0, -2] } }
  第一個數字往右、第二個往下，負數反過來，單位是戰鬥畫面的一格（網頁上約 2 個螢幕像素）。
  寫在最外層就是全部武器一起移。防禦圖照洋紅點，不受影響。

  單一把武器：寫在 "weapon" 裡那一把，例如 "weapon": { "pistol": { "offset": [1, -3], "angle": 25 } }
  （offset 加在上面那個之上；angle 比 weaponAngle 優先）。不用自己寫：見下面【拖移調整】。

【拖移調整】網頁冒險頁打開開發者模式，按鈕下面按「調整位置：開」：
  1. 用「看武器」換到要調的那一把（不換的話，手上那把會在槍和刀之間輪流）。
  2. 在戰鬥畫面上按住拖：武器跟著移；「拖的是」按一下換成無人機，再按一下換成敵人。
     武器時兩個鈕是「角度 −5 / +5」；敵人時是「大小 −5% / +5%」和「點眼睛」，拖曳是移位置。
  3. 每一把武器、每一種敵人各自記（精英另外記），換別的不受影響。調好的先記在這台瀏覽器（重新整理還在）。
  4. 按「複製套用指令」，開 PowerShell（新視窗）貼上：會寫進 web\art\art.json 再跑 make_game_art。
     成功會印出 OK art.json updated 和處理圖的訊息；之後部署才會到工牌和別台電腦。
  「清除調整」= 丟掉這台瀏覽器裡還沒套用的調整（已經寫進 art.json 的不受影響）。

【無人機】裝備欄的「無人機」，飄在晞亞頭的左上方。沒有圖時是程式畫的小長條（中間的顏色是稀有度）。
  有圖：放 web\art\drone\bee.png、shield.png、turret.png（蜂型、盾型、炮台，側面、朝畫面右邊），
  縮成寬 16 格，外面描一圈稀有度顏色；只放 bee.png 的話三種都用它。art.json 寫 "droneSize": 20 可改寬度。
  不想看到：art.json 寫 "drone": false；想移位置：寫 "drone": [0, -6]（往右、往下，負數反過來），或用【拖移調整】。

【敵人】放 web\art\enemy\<代號>.png，面向畫面左邊（朝晞亞），背景透明或單色都可以。
  小怪（每區換顏色輪流出現）：punk 人型（混混、打手、保全）、dog 改造獸、drone 敵方無人機、bot 機器人。
  第 3 輪新小怪（同一種可以在很多區出現，出在哪幾區寫在 src\game.js 的 SCENES）：
    街頭 skater 飛車黨、vendor 攤販機、psycho 義體狂人、agent 企業特務
    地下水邊 rat 機械鼠群、eel 機械鰻、diver 潛水兵、mutant 實驗失敗體
    高空電 crow 機械鴉、ninja 迷彩刺客、spark 電弧幽靈、sentry 哨戒砲
    異形（第 11 關起）crawler 爬行異形、jelly 水母、spore 孢子囊、hound 異形獵犬
    幾何異體（第 11 關起）crystal 水晶體、halo 石板光環、cube 方塊格子體、monolith 黑碑
  BOSS：cleaner brute surgeon crab volt guard captain mirror mech。
  大小規則：圖多大就畫多大。同一組全部乘同一個倍率，所以生圖裡誰大誰小、每隻的長寬比例都照原樣：
    小怪 = 原圖 × enemyScale（預設 0.5）
    精英 = 小怪 × eliteScale（預設 1.25，微放大）
    BOSS = 原圖 × enemyScale × bossScale（預設 1.2，再更大），站得比小怪前面一點
  某一隻放大後會碰到上面的名條，整組倍率一起降，不會只縮那一隻；跑 make_game_art 會印出是誰卡住的。
  三個倍率都寫在 art.json，例如 "bossScale": 1.1。單一隻微調：用【拖移調整】拉位置和大小，
  或 art.json 寫 "enemySize": { "mech": 70 }（那一隻改固定高度，不算進整組）。
  精英專用圖：<代號>_elite.png（例如 punk_elite.png），沒放就把小怪圖放大。
  某一區想換一張：<代號>_<區號 0~9>.png，例如 punk_3.png、punk_elite_3.png。
  沒放圖的敵人照舊用程式畫的。敵人圖不用點標記點，霓虹的洋紅、綠色會原樣留著。

【感染特效】每一區一個主題，同一區的精英和 BOSS 長一樣：精英是輕版，BOSS 是完整版，再加光暈和紅眼。
    virus 數位病毒：撕裂錯位、洋紅青藍殘影、綠色程式碼碎片往下掉
    bio   生化感染：綠紫色脈動、往下滴的黏液、BOSS 身後冒泡
    rogue 失控 AI：紅色掃描線掃過身體、偶爾閃紅
    void  虛空侵蝕：黑紫煙往上飄、BOSS 身體變暗
    volt  電流過載：身上跳電弧、BOSS 偶爾閃白光
  預設：0 霓虹巷口 virus、1 地下市集 virus、2 廢棄地鐵 void、3 義體診所街 bio、4 屋頂天台 rogue、
        5 黑診所 bio、6 貨櫃碼頭 void、7 排水渠 bio、8 變電所 volt、9 企業大樓 rogue。
  想換：art.json 寫 "fxTheme": ["virus","virus","void","bio","rogue","bio","void","bio","volt","rogue"]（第 0~9 區，照順序）。
  想關：art.json 寫 "fx": { "elite": false }（精英不要）、{ "boss": false }（BOSS 不要）、{ "eyes": false }（不要紅眼），"fx": false 全關。
  紅眼位置：自動找圖上半部的紅色亮點（沒有紅的就找青藍色的燈）。找錯的話，在【拖移調整】換到敵人、按「點眼睛」，
    在畫面上點那隻 BOSS 的眼睛（最多兩個，再點會從頭來），一樣用「複製套用指令」存起來。
  BOSS 暴走：BOSS 和精英平常只有輕版特效＋淡光暈，血剩三成時「暴走」：特效全開、紅眼、攻擊變快。
    想讓 BOSS 一直全開：art.json 寫 "fx": { "rage": false }。
  感染變異體：小怪偶爾（約 4%）被感染，名字前面加「感染的」，套該區輕版特效＋淡光暈＋換色，血兩倍，
    掉的錢、裝備、線索碎片比較多（數字在 src\game.js 的 BAL.infect 那幾行）。想關特效："fx": { "infect": false }。
  第二輪整區感染：第 11 關起每隻小怪都帶一點該區特效（比精英少）。想關："fx": { "area": false }。
【換色】程式自動換色當變種（工牌上就是換一組調色盤，不多佔空間）：
    第 11 關起，兩輪都會出的小怪換一組顏色；感染體再換一次；精英沒有專用圖時，放大的小怪也換色。
    art.json 寫 "recolor": { "loop2": 150, "infect": 90, "elite": 40 } 改角度（0~360），"recolor": false 全關。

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
  hero、weapon、enemy、drone、build 這幾個資料夾不會上傳 GitHub（.gitignore）。圖會打包進 src\gameart.js，
  不想讓它被推上 GitHub，在同一個資料夾跑一次：git update-index --skip-worktree src/gameart.js

【進階：手寫 art.json】放在 web\art\art.json，寫了的項目會蓋過上面自動產生的。可以放掩體（預設沒有掩體）、敵人：
{
  "cover": { "1": { "file": "cover_1.png" }, "all": { "file": "cover_any.png" } },
  "hero": { "hack": { "cast": [70, 12] } }
}
格式說明在 web\game.html 的「美術檔」註解。

【v32 數值設定（src\game.js 的 BAL）】改完要重新部署才生效。
  oneCur: true      全部貨幣合併成信用點（霓晶、零件、原始碼都換成信用點）。改 false 會回到分開的貨幣，舊存檔欄位都還在。
  cur: { sh, scrap, code }  合併時的換算率，單位是「目前最高關卡打一隻怪拿到的信用點」。抽獎、載具、技能的價格照這個換算。
  gachaCost / gachaLv / gachaLvMax / gachaPity  抽一次的價格（霓晶單位）、抽到的裝備比身上高幾級、最多比關卡高幾級、幾抽保底 SSR。
  vehKeep           抽獎時先留下買下一台載具的錢（上限，單位同 cur）。
  enhance: false    部位強化關閉，只靠換更好的裝備變強；改 true 會打開（已退回的強化費不會再扣）。
  gearQ: 15         同等級裝備的數值隨機差距 ±15%。
  fragDrop / fragNeed  線索碎片掉率、幾片合成一個關鍵字（5 片，戰鬥畫面右上的五角星一片亮一角）。
  eliteMob          精英小怪出現的機率；精英圖放 web\art\enemy\<怪>_elite.png。
