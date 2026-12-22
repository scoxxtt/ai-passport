// game.js —— 晞亞放置冒險「霓港夜行」（網頁版不刪檔公測）
//
// 玩法（v28）：一共 20 關。晞亞自動打怪，關卡進度從 0% 慢慢累積到 100%，滿了就能挑戰這關的 BOSS（玩家按確認）。
//   打輸了就繼續在 100% 的這關刷怪變強，想再挑戰隨時可以。打贏進下一關。
//   第 6、12、20 關的區域 BOSS 被海龜湯主線擋著：要先跟晞亞把那一章解開才能打。
//   裝備、強化、駭客程式、每日任務獎勵都自動處理；載具讓進度累積變快。
//   打怪會掉裝備（比較強就自動換上）、信用點、零件、原始碼、霓晶，還有海龜湯的「線索碎片」。
//   碎片集滿 3 片合成一個「關鍵字」，在劇情模式跟她提到這個詞，就算問中那條線索。
//
// 存放：跟好感度、劇情進度同一個 Durable Object（名稱就是工牌 ID），key 是 "game"。
// 時間由伺服器算：每次打開都從上次的時間補算到現在（有離線上限），重新整理也刷不出別的結果（亂數種子存在存檔裡）。
//
// 不刪檔：存檔有版本號 v，改版時在 MIGRATIONS 加一個函式把舊存檔升級；遷移前會備份一份到 "game_bak"。
// 內容表（裝備、BOSS、技能）只能往後加、不能刪或換順序：存檔裡記的是編號。
import { Buffer } from "node:buffer";
import { loreData } from "./story.js";
import { GAME_KEYS } from "./gamekeys.js";

export const GAME_VER = 3;            // 存檔格式版本
const MIN = 60e3, HOUR = 3600e3;

// ---------------- 數值（平衡都在這裡調）----------------
export const BAL = {
  stageKills: 10,         // （v27 以前用：一關幾隻）
  // v28：每一關進度從 0% 到 100% 要掛機幾小時（步行、戰力夠的時候；載具會變快）。第 0 格不用
  stageH: [0, 0.5, 1, 2, 3, 4, 5, 6, 7, 8, 26, 28, 30, 30, 32, 32, 34, 60, 65, 70, 75],
  geStep: 5,              // 第 g 關的怪物等級 = 5g - 4（裝備、信用點都跟著這個等級）
  autoSpend: 0.25,        // 自動強化：花費不超過手上信用點的這個比例才強化（留錢買載具）
  bossLimit: 30,          // BOSS 戰限時（秒）
  pushKill: 8,            // 一隻怪要在幾秒內打倒，才會自動往下一關推（不然就在這關掛機）
  walk: 3,              // 走到下一隻怪要幾秒（載具會縮短）
  mobHp: 32, mobHpG: 1.17, mobHpL: 0,           // 怪物血量 = 32 × 1.17^(g-1)
  mobAtk: 7, mobAtkG: 1.14, mobAtkL: 0,           // 怪物攻擊 = 7 × 1.14^(g-1)
  bossHp: 16, bossAtk: 1.6, rbossHp: 20, rbossAtk: 2,   // BOSS 倍率（rboss = 區域 BOSS）：剛滿 100% 時大約要打 10~25 秒（限時 30 秒），偶爾會輸
  eliteHp: 10, eliteAtk: 1.4,                      // 頭目（沒有專屬圖的 BOSS，用小怪的圖放大）
  gearG: 1.11, gearL: 0,                          // 裝備數值 × 1.11^(裝備等級-1)（v32 拿掉強化後從 1.08 調高，只靠換裝跟上怪物）
  rare: [1, 1.4, 2, 3, 4.5],                      // N R SR SSR UR
  up: 1.05, upCost: 4000, upG: 1.12,              // 部位強化：每級 ×1.05（複利），花費 4000 × 1.12^等級（強化跟著部位，換裝不會浪費）
  enhance: false,         // v32：部位強化先關掉（只靠換裝變強）；改回 true 就恢復，存檔裡的強化等級都還在
  gearQ: 15,              // v32：同等級同稀有度的裝備數值隨機 ±15%
  lvMul: 0.01,                                    // 每一級角色等級 +1% 全能力（乘在最後）
  crKill: 5, crG: 1.08,                           // ₳ = 5 × 1.08^(怪物等級-1)（v34 從 1.10 調低：抽獎分級後後期錢太多）
  xpKill: 2,                                      // 經驗 = 2 + g/2
  drop: 0.02,             // 每隻掉裝機率
  fragDrop: 0.001,        // 每隻掉線索碎片機率（還有鑰匙謎題的碎片可掉時）（v32：5 片合一個，機率跟著調高）
  fragLocked: 3,          // 進度 100% 但 BOSS 被鎖住時，碎片掉落倍率
  fragNeed: 5,            // v32：5 片合成一個關鍵字（戰鬥畫面角落的星星一片亮一角）
  infect: 0.04,           // 感染變異體：每隻小怪被感染的機率（網頁上會套該區感染特效＋換色）
  infHp: 2,               // 感染體血量倍率（打比較久）
  infCr: 3, infDrop: 4, infFrag: 5,   // 感染體的信用點、掉裝機率、線索碎片機率倍率（碎片只給關鍵字提示，不給答案）
  rarityInf: [40, 38, 17, 4.5, 0.5],  // 感染體掉的裝備稀有度
  eliteMob: 0.03, eliteMobHp: 3, eliteMobCr: 4, eliteMobDrop: 5,   // 精英小怪：刷怪時偶爾出現（用精英圖），血 3 倍，錢和掉裝比較多
  rageAt: 0.3, rageAtk: 1.3,          // BOSS 暴走：血剩三成以下時攻擊變快（傷害 × 1.3）
  codeDrop: 0.006,        // 原始碼
  shardDrop: 0.002,
  rarityMob: [70, 22, 6.5, 1.4, 0.1],
  rarityBoss: [0, 0, 70, 27, 3],
  rarityShop: [0, 55, 35, 9.5, 0.5],
  rarityGacha: [0, 0, 55, 37, 8],     // 黑市扭蛋：最低 SR
  gachaCost: 20, gacha10: 200, gachaPity: 20, gachaLv: 3, gachaLvMax: 8, gachaWeak: 0.5, gachaMax: 200,   // 一抽 20 霓晶（合併貨幣時換成信用點）；扭蛋裝備 = 那個部位身上裝備（或最高關卡怪物）的等級 +3，最多比怪物高 8 級；一半機率補最弱的部位；20 抽內保底 SSR；一鍵最多抽 200 次
  // v32：只用一種錢（信用點）。霓晶、零件、原始碼的價格和獎勵都還是用原本的單位寫，花和拿的時候照這個比例換成信用點。
  // 比例的單位是「最高關卡一隻怪的信用點」，所以會跟著關卡一起漲。要拆回去：oneCur 改 false 就好（舊欄位都還在）。
  oneCur: true,
  cur: { sh: 60, scrap: 1, code: 30 },
  vehKeep: 20000,         // （v33 以前用：一鍵抽獎先留錢買載具；v34 載具改成掉落，不用留了）
  // v34：抽獎分級，每 5 關開一級（之後加關卡就往後加一行）。c = 一抽幾 ₳、at = 打到第幾關開放、w = N R SR SSR UR 的機率（%）
  // 前期量多、後期質好。一次把那一級能抽的全部抽完（最多 gachaMax 次），比身上好的自動換上，其他直接賣掉
  gTiers: [
    { c: 1e3, at: 1, w: [35, 40, 20, 5, 0] },
    { c: 1e4, at: 5, w: [0, 45, 40, 13, 2] },
    { c: 1e5, at: 10, w: [0, 20, 50, 26, 4] },
    { c: 1e6, at: 15, w: [0, 0, 55, 38, 7] },
    { c: 1e7, at: 20, w: [0, 0, 40, 50, 10] },
  ],
  gTierShow: 3,           // 選單只列最新開放的幾級
  gBadgeTiers: 1,         // v35：工牌黑市只留最新開放的一級（使用者選的）。改 3 就恢復三級可選
  tickUnits: 24,          // v35：工牌跑馬燈一段多寬（中文字算 2；收尾標點可以多 1、2 格）
  sellFixed: 3,           // v34：自動賣出固定 SR 以下（身上穿的不賣）。改 0 就恢復可以切換
  shop: false,            // v34：商店買裝、換貨關掉（錢只拿來抽獎）。改 true 就恢復
  boosts: false,          // v34：加速道具先拿掉（錢只拿來抽獎）。改 true 就恢復
  skillEvery: 1,          // v34：駭客程式不用花錢升級，學會之後角色每升 1 級，程式也升 1 級
  // v34：載具改成打怪掉落（不能買）。第 k 台要先打過第 vehEvery×k 關；之後 BOSS、精英、感染體有機率掉下一台（一次只掉下一台）
  vehEvery: 2, vehBoss: 0.3, vehElite: 0.004, vehInf: 0.002,
  shopEvery: 4 * HOUR, shopReroll: 3,
  sellCr: [0.6, 1.5, 4, 12, 40],   // 賣掉的信用點 = 這個 × 一隻怪的信用點
  sellScrap: [1, 3, 8, 20, 50],
  chatBuff: 4 * HOUR,     // 跟她聊過天之後幾小時內有加成
  bossRetry: 15 * MIN,    // BOSS 打輸之後多久自動再挑戰
  maxGenItems: 60,        // 一次補算最多產生幾件裝備（其餘直接賣掉，免得補算太久）
  bagSoft: 400,           // 背包沒有格數限制；超過這個數字時自動整理：賣掉最舊最弱、沒上鎖的（UR 不動），免得存檔太大
};

const twDay = (t) => new Date(t + 8 * HOUR).toISOString().slice(0, 10);
const scaleG = (g, base, k, l) => base * Math.pow(k, g - 1) * (1 + l * (g - 1));
const cap = (x, lo, hi) => Math.max(lo, Math.min(hi, x));
// ---- 錢（v32）：合併成一種時，其他貨幣照比例換成信用點 ----
const CUR = ["cr", "sh", "scrap", "code"], CUR_N = { cr: "₳", sh: "霓晶", scrap: "零件", code: "原始碼" };
export const killCr = (s) => scaleG(geOf(s.best), BAL.crKill, BAL.crG, 0);
const asCr = (s, k, n) => (k === "cr" ? n : Math.round(n * (BAL.cur[k] || 0) * killCr(s)));
function earn(s, k, n) { if (!n) return; if (BAL.oneCur && k !== "cr") s.cr += asCr(s, k, n); else s[k] += n; }
function price(s, c) {   // 換算成實際要付的
  if (!BAL.oneCur) return c;
  let cr = 0; for (const k of CUR) if (c[k]) cr += asCr(s, k, c[k]);
  return { cr };
}
const canPay = (s, c) => { c = price(s, c); return CUR.every((k) => (s[k] || 0) >= (c[k] || 0)); };
const pay = (s, c) => { c = price(s, c); for (const k of CUR) if (c[k]) s[k] -= c[k]; };
const priceTxt = (s, c) => { c = price(s, c); return CUR.filter((k) => c[k]).map((k) => (k === "cr" ? `${c[k]}₳` : `${c[k]} ${CUR_N[k]}`)).join("、") || "免費"; };
function oneCurFix(s) {   // 舊存檔：把霓晶、零件、原始碼換成信用點（欄位保留，值歸零）
  if (!BAL.oneCur) return;
  for (const k of ["sh", "scrap", "code"]) if (s[k] > 0) { s.cr += asCr(s, k, s[k]); s[k] = 0; }
}

// ---------------- 內容表（只能往後加）----------------
export const RARITY = ["N", "R", "SR", "SSR", "UR"];
export const MAX_STAGE = 20;   // 這一版開放到第 20 關
export const REGIONS = [   // 城市：每 10 關一座城（v28）
  { id: 1, name: "第七區・霓虹下城", from: 1, to: 10,
    intro: "第七區，霓虹比月亮亮的地方。這裡只認 Acronym幣，₳，一串數字就是一個人的身價。跟緊一點，葬，這裡的人看到義體就會想拆。" },
  { id: 2, name: "灰燼港・沉沒碼頭", from: 11, to: 20,
    intro: "碼頭的廣播還在響……別問，我只是覺得這首歌很吵而已。往前走。" },
  { id: 3, name: "白鷺塔・上城", from: 21, to: 30,
    intro: "上城。乾淨到讓人不舒服。白鷺的保全會掃描一切，你最好別亂碰東西。" },
  { id: 4, name: "深網・無盡層", from: 31, to: 1e9,
    intro: "這裡沒有盡頭。……反正我也沒打算停下來，你要跟就跟。" },
];
export const regionOf = (g) => REGIONS.find((r) => g >= r.from && g <= r.to) || REGIONS[REGIONS.length - 1];
export const geOf = (g) => Math.max(1, g * BAL.geStep - (BAL.geStep - 1));   // 第 g 關的怪物等級

// 每一關一個場景：10 套場景＋小怪輪流用，第二座城用同一套場景、小怪換名字（網頁上也換色）。
//   bg = 畫面背景編號（網頁照編號畫）；mobs = 這個場景會出的小怪：[圖的代號, 第一座城的名字, 第二座城起的名字, 只在哪一輪出]
//   第 4 格不寫 = 兩輪都出；1 = 第 11 關起才出（異形、幾何異體）；0 = 只在第 1 到 10 關出。同一種小怪可以在很多區出現
export const SCENES = [
  { bg: 0, n: ["霓虹巷口", "鏽巷"], mobs: [["punk", "街頭混混", "鏽巷混混"], ["dog", "改造野狗", "鏽牙鬣狗"], ["skater", "懸浮滑板飛車黨", "鏽巷飛車黨"], ["crawler", "", "巷底爬行異形", 1]] },
  { bg: 1, n: ["地下市集", "黑市船屋"], mobs: [["punk", "扒手", "走私打手"], ["drone", "偵察無人機", "海鷗偵察機"], ["vendor", "黑市攤販機", "船屋攤販機"], ["eel", "", "船底機械鰻", 1]] },
  { bg: 2, n: ["廢棄地鐵", "沉沒地鐵"], mobs: [["dog", "隧道野狗", "沉沒隧道野狗"], ["bot", "維修機器人", "鏽蝕維修機"], ["rat", "軌道機械鼠群", "淹水鼠群"], ["hound", "", "無眼異形獵犬", 1]] },
  { bg: 3, n: ["義體診所街", "漂流診所"], mobs: [["punk", "義體販子", "漂流販子"], ["bot", "保全機器人", "診所看守機"], ["psycho", "義體狂人", "漂流狂人"], ["spore", "", "漂流孢子囊", 1]] },
  { bg: 4, n: ["屋頂天台", "吊臂頂端"], mobs: [["drone", "監視無人機", "吊臂巡邏機"], ["punk", "天台狙擊手", "吊臂狙擊手"], ["crow", "天台機械鴉", "吊臂機械鴉"], ["ninja", "光學迷彩刺客", "吊臂刺客"], ["crystal", "", "高空水晶體", 1]] },
  { bg: 5, n: ["黑診所", "鹽水實驗室"], mobs: [["bot", "手術機械臂", "實驗看守機"], ["dog", "實驗獵犬", "鹽水獵犬"], ["mutant", "實驗失敗體", "鹽水失敗體"], ["jelly", "", "鹽水異形水母", 1]] },
  { bg: 6, n: ["貨櫃碼頭", "沉沒碼頭"], mobs: [["punk", "碼頭打手", "沉船拾荒者"], ["bot", "碼頭裝卸機", "水下裝卸機"], ["diver", "重裝潛水兵", "沉船潛水兵"], ["jelly", "", "港灣漂浮水母", 1]] },
  { bg: 7, n: ["排水渠", "潮汐排水口"], mobs: [["dog", "下水道鬣狗", "潮汐鬣狗"], ["drone", "管線無人機", "潮汐無人機"], ["eel", "排水渠機械鰻", "潮汐機械鰻"], ["crawler", "", "排水口爬行異形", 1]] },
  { bg: 8, n: ["變電所", "港區變電站"], mobs: [["drone", "電弧無人機", "港區電弧機"], ["bot", "變電所守衛機", "港區守衛機"], ["spark", "電弧幽靈", "港區電弧幽靈"], ["halo", "", "石板光環", 1], ["cube", "", "方塊格子體", 1]] },
  { bg: 9, n: ["企業大樓", "灰燼塔"], mobs: [["punk", "企業保全", "灰燼保全"], ["bot", "鎮暴機兵", "灰燼機兵"], ["agent", "企業特務", "灰燼特務"], ["sentry", "自動哨戒砲", "灰燼哨戒砲"], ["monolith", "", "灰燼黑碑", 1]] },
];
// 這一關會出的小怪（依第幾輪篩掉只在另一輪出的），每隻是 [代號, 第一座城名, 第二座城名, 輪, 兩輪都有＝1]
const mobsOf = (sc, c) => sc.mobs.filter((m) => m[3] == null || m[3] === Math.min(1, c)).map((m) => [m[0], m[1], m[2], m[3], m[3] == null ? 1 : 0]);
export const sceneOf = (g) => { const c = Math.max(0, Math.floor((g - 1) / 10)), S = SCENES[(g - 1) % 10]; return { i: (g - 1) % 10, city: c, ...S, mobs: mobsOf(S, c), name: S.n[Math.min(1, c)] }; };
// 每關 BOSS 的鑰匙＝要先在劇情模式解開的海龜湯。第 1 關是教學（晞亞直接給關鍵字），第 2 關起每關一題；
//   目前只有 8 題，第 10 關以後先不鎖（之後補謎題時在這裡往後加）。
export const GATES = { 2: "s1", 3: "s2", 4: "m1", 5: "s3", 6: "s4", 7: "m2", 8: "s5", 9: "m3" };
// 每一關最後的 BOSS。elite = 頭目（用小怪的圖放大），gate = 要先解開的海龜湯章節，clue = 第一次打倒會給這章倒數第幾條線索的關鍵字
export const BOSSES = {
  1: { n: "混混頭目・刀疤", k: "punk", elite: 1, line: "這條巷子收過路費，妳那身義體剛好抵。" },
  2: { n: "失控清潔機 M-4", k: "cleaner", line: "偵測到垃圾。開始清除。" },
  3: { n: "改造野狗王", k: "dog", elite: 1, line: "（低吼聲裡混著齒輪轉動的聲音）" },
  4: { n: "義體幫老大・鐵牙", k: "brute", line: "就你們兩個？我的手臂比你們整條命還貴。" },
  5: { n: "天台監視無人機・改", k: "drone", elite: 1, line: "（紅色鏡頭一顆一顆亮起來）" },
  6: { n: "黑診所主刀・縫合者", k: "surgeon", line: "811……我記得這個編號。" },
  7: { n: "走私打手頭目", k: "brute", elite: 1, line: "貨還沒卸完，誰准你們靠近碼頭的？" },
  8: { n: "潮汐蟹型機兵", k: "crab", line: "（金屬摩擦的聲音越來越近）" },
  9: { n: "變電所的雷鬼", k: "volt", line: "這首歌……給我停下來！" },
  10: { n: "白鷺保全隊長・霜", k: "guard", line: "未登錄的個體。依規定，回收。", region: 1 },
  11: { n: "鏽牙鬣狗王", k: "dog", elite: 1, line: "（鏽掉的牙咬合了一下）" },
  12: { n: "走私船長・鹽眼", k: "captain", line: "這片海的東西，全都是我的貨。" },
  13: { n: "碼頭裝卸機・改", k: "bot", elite: 1, line: "貨物分類：可回收。" },
  14: { n: "鏡面複製體", k: "mirror", line: "妳以為，妳才是真的那一個？" },
  15: { n: "監控蜂后", k: "drone", elite: 1, line: "（成千上萬的鏡頭同時轉向妳們）" },
  16: { n: "白鷺保全小隊長", k: "punk", elite: 1, line: "身分查核失敗。請不要移動。" },
  17: { n: "鎮暴機兵・改", k: "bot", elite: 1, line: "鎮壓程序啟動。" },
  18: { n: "實驗獵犬・原型", k: "dog", elite: 1, line: "（項圈上印著和妳一樣的編號格式）" },
  19: { n: "監控蜂群・母巢", k: "drone", elite: 1, line: "（嗡嗡聲大到聽不見自己的心跳）" },
  20: { n: "同步失控機甲「白夜」", k: "mech", line: "（駕駛艙裡沒有人，同步率卻是百分之百）", region: 1 },
};
export function bossAt(g) {
  const b = BOSSES[g];
  const gate = GATES[g] || null;
  if (b) return { g, ...b, region: !!b.region, elite: !!b.elite, gate, tut: g === 1 };
  return { g, n: `深網守門程式 #${g - MAX_STAGE}`, k: "mech", line: "存取遭拒。", region: false, elite: false, gate, tut: false };
}

// 裝備種類（s = 部位）。這張表就是全部的裝備設定：要加新武器只要在最後面加一行，不用改程式。
//   w = 武器外觀（畫面上拿的圖，同一種外觀共用一張圖、稀有度用顏色區分），role = 給玩家看的定位
//   數值：atk 攻擊、hp 血量、def 防禦、ddps 無人機每秒傷害（這四個跟著關卡成長）
//         aps 攻速、crit 爆擊率、cdmg 爆擊傷害、aoe 範圍（清雜魚更快）、brk 破甲（打 BOSS 更痛）、
//         hack 駭客增幅（駭客程式傷害）、stun 暈眩、ram/regen 記憶體、drop 掉寶、cr 信用點、xp 經驗、shield 護盾（這些只吃稀有度）
// 存檔記的是這張表的編號：只能往後加，不能刪或換順序（不要的就留著，不會再掉落可以加 off: 1）。
export const SLOTS = ["gun", "blade", "arm", "neural", "frame", "chip", "drone"];
export const SLOT_NAME = { gun: "主武器", blade: "近戰武器", arm: "手臂義體", neural: "神經義體", frame: "骨架義體", chip: "戰術晶片", drone: "無人機" };
export const KINDS = [
  // 主武器（遠程）
  { s: "gun", w: "pistol", role: "均衡", n: "手槍「蜂鳥」", atk: 6, aps: 0.1, crit: 0.03 },
  { s: "gun", w: "smart", role: "駭客連動", n: "智慧手槍「追獵」", atk: 5.4, crit: 0.04, hack: 0.15 },
  { s: "gun", w: "smg", role: "速度", n: "衝鋒槍「驟雨」", atk: 4.6, aps: 0.45 },
  { s: "gun", w: "rifle", role: "穩定", n: "突擊步槍「長巷」", atk: 7.4, aps: 0.05 },
  { s: "gun", w: "shotgun", role: "清怪", n: "霰彈槍「碎浪」", atk: 9.2, aps: -0.2, aoe: 0.25 },
  { s: "gun", w: "sniper", role: "爆擊", n: "狙擊槍「孤燈」", atk: 10, aps: -0.35, cdmg: 0.5 },
  { s: "gun", w: "rail", role: "破甲", n: "軌道槍「雷鳴」", atk: 8.4, brk: 0.2 },
  { s: "gun", w: "disruptor", role: "控場", n: "神經干擾槍「靜默」", atk: 5, stun: 0.05, hack: 0.1 },
  { s: "gun", w: "launcher", role: "範圍", n: "榴彈發射器「煙火」", atk: 10, aps: -0.3, aoe: 0.4 },
  { s: "gun", w: "cannon", role: "重砲破甲", n: "肩扛電磁砲「重錘」", atk: 13, aps: -0.45, brk: 0.25 },
  // 近戰武器
  { s: "blade", w: "knife", role: "速度", n: "熱能短刀", atk: 3, aps: 0.15 },
  { s: "blade", w: "katana", role: "爆擊", n: "單分子太刀", atk: 3.8, crit: 0.02, cdmg: 0.2 },
  { s: "blade", w: "saw", role: "破甲", n: "電漿鏈鋸", atk: 4.6, brk: 0.15 },
  { s: "blade", w: "glaive", role: "橫掃", n: "高週波長柄刀", atk: 4.2, aoe: 0.2 },
  { s: "blade", w: "wire", role: "駭客連動", n: "單分子線「蛛絲」", atk: 3.2, aoe: 0.15, hack: 0.1 },
  { s: "blade", w: "fist", role: "重擊", n: "外骨骼動力拳套", atk: 4.8, aps: -0.1, brk: 0.1, stun: 0.04 },
  { s: "blade", w: "baton", role: "控場", n: "電擊警棍", atk: 3.4, stun: 0.06 },
  // 手臂義體
  { s: "arm", w: "hydraulic", role: "耐打", n: "液壓強化臂", atk: 2.4, hp: 6 },
  { s: "arm", w: "mantis", role: "爆擊", n: "螳螂刀臂", atk: 3, cdmg: 0.1 },
  { s: "arm", w: "quickdraw", role: "速度", n: "快拔手臂", atk: 1.6, aps: 0.12 },
  { s: "arm", w: "armpod", role: "範圍", n: "手臂飛彈艙", atk: 2.6, aoe: 0.12 },
  // 神經義體
  { s: "neural", role: "速度", n: "反應加速器", atk: 1, aps: 0.1 },
  { s: "neural", role: "爆擊", n: "戰術目鏡", atk: 1, crit: 0.04 },
  { s: "neural", role: "駭客", n: "駭客神經介面", atk: 0.8, ram: 15, regen: 1.5, hack: 0.08 },
  // 骨架義體
  { s: "frame", role: "防禦", n: "皮下裝甲", hp: 26, def: 2 },
  { s: "frame", role: "血量", n: "碳纖骨架", hp: 36, def: 1.2 },
  { s: "frame", role: "閃避", n: "光學迷彩外殼", hp: 18, def: 3 },
  // 戰術晶片
  { s: "chip", role: "掉寶", n: "掉寶雷達晶片", hp: 8, drop: 0.12 },
  { s: "chip", role: "賺錢", n: "洗錢晶片", hp: 8, cr: 0.15 },
  { s: "chip", role: "經驗", n: "學習晶片", hp: 8, xp: 0.15 },
  // 無人機
  { s: "drone", w: "bee", role: "輸出", n: "蜂型無人機", ddps: 2.6 },
  { s: "drone", w: "shield", role: "護盾", n: "盾型無人機", ddps: 1.2, shield: 0.06 },
  { s: "drone", w: "turret", role: "輸出", n: "炮台無人機", ddps: 3.4, aps: -0.05 },
];
// 武器外觀 → 大分類（畫面、說明用）。新外觀沒寫在這裡也沒關係，畫面會用通用的圖
export const WEAPON_LOOK = {
  pistol: "手槍", smart: "智慧槍", smg: "衝鋒槍", rifle: "步槍", shotgun: "霰彈槍", sniper: "狙擊槍", rail: "軌道槍", disruptor: "干擾槍", launcher: "發射器", cannon: "重砲",
  knife: "短刀", katana: "太刀", saw: "鏈鋸", glaive: "長柄刀", wire: "單分子線", fist: "動力拳套", baton: "警棍",
  hydraulic: "強化臂", mantis: "刀臂", quickdraw: "快拔臂", armpod: "飛彈艙", bee: "蜂型", shield: "盾型", turret: "炮台",
};

// 駭客程式（技能）：自動施放，共用 RAM。lv = 解鎖等級
export const SKILLS = [
  { id: "ovl", n: "過載脈衝", lv: 1, ram: 15, cd: 5, dmg: 2.5, d: "對目標灌入過載電流" },
  { id: "frz", n: "系統凍結", lv: 8, ram: 25, cd: 12, stun: 2, d: "讓敵人當機 2 秒，這段時間不會受傷" },
  { id: "brn", n: "神經燒灼", lv: 15, ram: 20, cd: 9, dmg: 3, d: "持續燒毀敵人的線路" },
  { id: "fw", n: "防火牆", lv: 22, ram: 25, cd: 14, shield: 0.25, d: "張開護盾，吸收最大生命 25% 的傷害" },
  { id: "chn", n: "連鎖駭入", lv: 30, ram: 20, cd: 7, dmg: 1.5, exec: 0.2, d: "雜魚剩 20% 血直接斷線" },
  { id: "ice", n: "黑冰", lv: 45, ram: 50, cd: 25, dmg: 9, d: "致命的反入侵程式" },
];
export const SKILL_SLOTS = 3;

// 載具：縮短走路時間、拉長離線上限
// v34：10 台，打怪掉落（cost 只留著相容，不能買）。m = 型號（工牌選單顯示「名稱」用）
export const VEHICLES = [
  { n: "步行", m: "步行", speed: 1, off: 8, cost: 0, scrap: 0 },
  { n: "「蜂鳥」QK-3 電動滑板", m: "蜂鳥 QK-3", speed: 1.15, off: 10, cost: 0, scrap: 0 },
  { n: "「老鼠」NB-50 二手機車", m: "老鼠 NB-50", speed: 1.3, off: 12, cost: 0, scrap: 0 },
  { n: "「赤狐」HX-400 改裝重機", m: "赤狐 HX-400", speed: 1.45, off: 14, cost: 0, scrap: 0, cr: 0.03 },
  { n: "「黑貓」TR-8 街跑轎車", m: "黑貓 TR-8", speed: 1.6, off: 16, cost: 0, scrap: 0, cr: 0.05 },
  { n: "「夜鷺」AV-2 懸浮機車", m: "夜鷺 AV-2", speed: 1.8, off: 18, cost: 0, scrap: 0, cr: 0.08 },
  { n: "「犀牛」LX-90 裝甲越野車", m: "犀牛 LX-90", speed: 2, off: 20, cost: 0, scrap: 0, cr: 0.1 },
  { n: "「雨燕」VT-3 垂直起降機", m: "雨燕 VT-3", speed: 2.25, off: 22, cost: 0, scrap: 0, cr: 0.12, drop: 0.03 },
  { n: "「鯨鯊」KM-12 裝甲運輸艇", m: "鯨鯊 KM-12", speed: 2.6, off: 24, cost: 0, scrap: 0, cr: 0.15, drop: 0.06 },
  { n: "「霓港號」SK-01 武裝浮空艇", m: "霓港號 SK-01", speed: 3, off: 24, cost: 0, scrap: 0, cr: 0.2, drop: 0.1 },
];
// 下一台載具能不能掉了：要先打過第 vehEvery×k 關
const vehNext = (s) => (VEHICLES[s.veh + 1] && s.bclr.includes(BAL.vehEvery * (s.veh + 1)) ? VEHICLES[s.veh + 1] : null);
function gainVeh(s, t, why) {
  const nx = vehNext(s);
  if (!nx) return false;
  s.veh++;
  note(s, t, `${why}拿到新載具「${nx.n}」，進度 +${Math.round((nx.speed - 1) * 100)}%`, "veh");
  return true;
}

// 商店的消耗品（用信用點買，價格跟著最高關卡漲）
export const BOOSTS = [
  { k: "atk", n: "超頻藥劑", d: "攻擊 +30%，2 小時", mul: 0.3, dur: 2 * HOUR, price: 120 },
  { k: "drop", n: "掉寶雷達", d: "掉寶率 +60%，2 小時", mul: 0.6, dur: 2 * HOUR, price: 150 },
  { k: "xp", n: "學習加速", d: "經驗 +60%，2 小時", mul: 0.6, dur: 2 * HOUR, price: 100 },
];

// ---------------- 關鍵字（海龜湯線索）----------------
let KEYS = null;
export function gameKeys() {
  if (KEYS) return KEYS;
  const key = Buffer.from("xia-811-night-run");
  const b = Buffer.from(GAME_KEYS, "base64");
  for (let i = 0; i < b.length; i++) b[i] = b[i] ^ key[i % key.length] ^ ((i * 13) & 255);
  KEYS = JSON.parse(b.toString("utf8"));
  return KEYS;
}
// 主線章節要好感度多少才能開始（跟劇情模式同一份設定）
const affGate = (q) => { const m = loreData().main.find((x) => x.id === q); return m ? m.gate | 0 : 0; };
const QUEST_NAME = { m1: "主線第一章", m2: "主線第二章", m3: "主線第三章", s1: "支線 1", s2: "支線 2", s3: "支線 3", s4: "支線 4", s5: "支線 5" };
// 線索碎片掉哪一題的：這關的鑰匙謎題；這關沒鎖（或已解開）就掉下一個還沒解開的鑰匙謎題
function gateQuest(g, st) {
  const solved = (st && st.solved) || [];
  for (let k = g; k <= MAX_STAGE; k++) if (GATES[k] && !solved.includes(GATES[k])) return GATES[k];
  return null;
}
function fragPool(g, st) {
  const q = gateQuest(g, st);
  if (!q) return [];
  return gameKeys()[q].map((_, i) => q + ":" + i);
}
function haveKey(s, st, id) {
  const [q, i] = id.split(":");
  return !!((st && st.clues && (st.clues[q] || []).includes(+i)) || (st && st.solved && st.solved.includes(q)) || s.keys[id]);
}
// 送一個關鍵字（教學、BOSS 第一次打倒）：送這題還沒有的第一個
function giftKey(s, st, q, now) {
  if (!q) return null;
  const id = gameKeys()[q].map((_, i) => q + ":" + i).find((x) => !haveKey(s, st, x));
  if (id) { delete s.frag[id]; giveKey(s, id, now); }
  return id || null;
}

// ---------------- 亂數（種子存在存檔裡）----------------
function rnd(s) {
  let t = (s.seed = (s.seed + 0x6d2b79f5) >>> 0);
  t = Math.imul(t ^ (t >>> 15), t | 1);
  t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
  return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
}
const rint = (s, a, b) => a + Math.floor(rnd(s) * (b - a + 1));
function pickW(s, w) {
  let tot = 0;
  for (const x of w) tot += x;
  let r = rnd(s) * tot;
  for (let i = 0; i < w.length; i++) { r -= w[i]; if (r < 0) return i; }
  return w.length - 1;
}
// n 次、每次機率 p：抽出成功幾次（n 小就逐次抽，大就用常態近似）
function binom(s, n, p) {
  if (n <= 0 || p <= 0) return 0;
  if (n <= 40) { let k = 0; for (let i = 0; i < n; i++) if (rnd(s) < p) k++; return k; }
  const m = n * p, sd = Math.sqrt(n * p * (1 - p));
  const z = Math.sqrt(-2 * Math.log(rnd(s) || 1e-9)) * Math.cos(2 * Math.PI * rnd(s));
  return cap(Math.round(m + z * sd), 0, n);
}

// ---------------- 存檔 ----------------
export function gameNew(now) {
  return {
    v: GAME_VER, created: now, last: now, seed: (now ^ 0x5f3759df) >>> 0,
    g: 1, k: 0, best: 1, push: true, hold: false, blocked: "", bossAt: 0,   // hold = 玩家要求停在這關掛機（v28 起不用）
    p: 0, rdy: false, bl: 0,        // v28：這關進度 0~1、已經通知過 BOSS 出現、這關 BOSS 輸了幾次
    tut: 0,                         // v28：鑰匙教學（第 1 關 BOSS 出現時晞亞直接給關鍵字）的時間
    lv: 1, xp: 0,
    cr: 0, sh: 30, scrap: 0, code: 0,   // 合併貨幣時，第一次讀取就把霓晶換成信用點
    eq: {}, slv: {}, bag: [], nid: 1,   // 身上的裝備、各部位強化等級、背包（沒有上限）
    auto: true, sell: 3,           // 自動換裝；自動賣掉比身上弱的：0 關、1 N、2 N+R、3 SR 以下
    sk: ["ovl"], skl: {},           // 裝上的駭客程式、程式等級
    veh: 0,
    frag: {}, keys: {},             // 線索碎片數、關鍵字（1 有、2 已用）
    bclr: [],                       // 第一次打倒過的 BOSS（關卡）
    shop: { slot: -1, items: [], rr: 0 },
    gacha: { pity: 0, n: 0 },
    boost: {},
    day: "", dk: 0, db: 0, dclaim: [],
    seen: [],                       // 看過的區域開場
    news: [],                       // 最近發生的事（給網頁和她聊天用）
    st: { kills: 0, bosses: 0, play: 0, pulls: 0, ssr: 0 },
    pre: { n: 0, pts: 0 },          // 預留：記憶重構（轉生），之後的版本才開
  };
}

// 舊版存檔 → 新版。新增版本時在這裡加：MIGRATIONS[1] 把 v1 升到 v2，依此類推。
// 規則：只補欄位、換算數值，不刪玩家的東西。
export const MIGRATIONS = {
  // v1 → v2（v28 改成 20 關、每關進度 0~100%）：舊的關卡換算成新關卡（每 5 關算 1 關），裝備、資源全部留著
  1: (s) => {
    const ng = Math.max(1, Math.min(MAX_STAGE, Math.floor(((s.best | 0) - 1) / 5) + 1));
    s.g = ng; s.best = ng; s.k = 0; s.p = 0; s.rdy = false; s.bl = 0;
    s.bclr = []; for (let i = 1; i < ng; i++) s.bclr.push(i);
    s.blocked = ""; s.bossAt = 0; s.hold = false; s.tut = ng > 1 ? 1 : 0;
  },
  // v2 → v3（v34 載具從 6 台變 10 台、改成掉落）：舊的載具換到新清單裡同一台
  2: (s) => { s.veh = [0, 1, 2, 3, 5, 9][s.veh | 0] ?? 0; },
};

export function gameFix(raw, now = Date.now()) {
  if (!raw || typeof raw !== "object" || typeof raw.v !== "number") return { s: gameNew(now), migrated: false, fresh: true };
  let s = raw, migrated = false;
  if (s.v > GAME_VER) return { s, migrated: false, future: true };   // 比程式新的存檔：不要動它
  while (s.v < GAME_VER) {
    const f = MIGRATIONS[s.v];
    if (f) f(s);
    s.v++;
    migrated = true;
  }
  const d = gameNew(now);
  for (const k of Object.keys(d)) if (s[k] === undefined || s[k] === null || typeof s[k] !== typeof d[k]) s[k] = d[k];
  for (const k of Object.keys(d.st)) if (typeof s.st[k] !== "number") s.st[k] = 0;
  s.g = cap(s.g | 0, 1, MAX_STAGE); s.best = cap(Math.max(s.g, s.best | 0), 1, MAX_STAGE); s.lv = Math.max(1, s.lv | 0);
  s.p = cap(+s.p || 0, 0, 1);
  s.veh = cap(s.veh | 0, 0, VEHICLES.length - 1);
  s.bag = (Array.isArray(s.bag) ? s.bag : []).filter((x) => x && KINDS[x.k] && x.id);
  for (const sl of SLOTS) if (s.eq[sl] && !KINDS[s.eq[sl].k]) delete s.eq[sl];
  s.sk = s.sk.filter((id) => SKILLS.some((x) => x.id === id)).slice(0, SKILL_SLOTS);
  if (!Array.isArray(s.news)) s.news = [];
  oneCurFix(s);
  if (BAL.sellFixed) s.sell = BAL.sellFixed;
  if (!BAL.enhance && !s.upRef) {   // 強化關掉時：把花在強化的信用點退回來（等級留著，之後打開還在）
    let r = 0; for (const sl of SLOTS) for (let i = 0; i < (s.slv[sl] | 0); i++) r += enhanceCost(i).cr;
    s.cr += r; s.upRef = 1;
  }
  return { s, migrated, fresh: false };
}

// ---------------- 數值計算 ----------------
const gearMul = (it) => scaleG(it.ilv, 1, BAL.gearG, BAL.gearL) * BAL.rare[it.r] * ((it.q || 100) / 100);
const rareMul = (it) => BAL.rare[it.r];   // 百分比類的數值只吃稀有度，不跟著關卡暴漲
export function itemStats(it) {
  const K = KINDS[it.k], m = gearMul(it), rm = rareMul(it), o = {};
  if (K.atk) o.atk = K.atk * m;
  if (K.hp) o.hp = K.hp * m;
  if (K.def) o.def = K.def * m;
  if (K.ddps) o.ddps = K.ddps * m;
  if (K.aps) o.aps = K.aps * (K.aps > 0 ? rm * 0.6 + 0.4 : 1);
  if (K.crit) o.crit = K.crit * rm;
  if (K.cdmg) o.cdmg = K.cdmg * rm;
  if (K.ram) o.ram = K.ram * rm;
  if (K.regen) o.regen = K.regen * rm;
  if (K.drop) o.drop = K.drop * rm;
  if (K.cr) o.cr = K.cr * rm;
  if (K.xp) o.xp = K.xp * rm;
  if (K.shield) o.shield = K.shield * rm;
  for (const k of ["aoe", "brk", "hack", "stun"]) if (K[k]) o[k] = K[k] * rm;
  return o;
}
export const xpNeed = (lv) => Math.round(60 * Math.pow(1.12, lv - 1) * lv);
const skillMul = (s, id) => Math.pow(1.06, s.skl[id] | 0);   // 程式每升一級 ×1.06
export const skillCost = (lv) => ({ code: 2 + lv * 2, cr: Math.round(100 * Math.pow(1.25, lv)) });

// buffs: { chat: 0~0.25, atk, drop, xp }（目前有效的加成）
export function stats(s, buffs = {}) {
  const P = { atk: 10 + 3 * (s.lv - 1), hp: 120 + 24 * (s.lv - 1), def: 2 + 0.8 * (s.lv - 1), aps: 1, crit: 0.05, cdmg: 0.5,
    ram: 100, regen: 8, ddps: 0, drop: 0, cr: 0, xp: 0, shield: 0, aoe: 0, brk: 0, hack: 0, stun: 0 };
  for (const sl of SLOTS) {
    const it = s.eq[sl];
    if (!it) continue;
    const o = itemStats(it), um = BAL.enhance ? Math.pow(BAL.up, s.slv[sl] | 0) : 1;
    for (const k of Object.keys(o)) P[k] += ["atk", "hp", "def", "ddps"].includes(k) ? o[k] * um : o[k];
  }
  const V = VEHICLES[s.veh];
  P.cr += V.cr || 0; P.drop += V.drop || 0;
  const lm = 1 + BAL.lvMul * (s.lv - 1);
  P.hp *= lm; P.def *= lm;
  const atkMul = (1 + (buffs.chat || 0) + (buffs.atk || 0)) * lm;
  P.atk *= atkMul; P.ddps *= atkMul;
  P.drop += (buffs.chat || 0) + (buffs.drop || 0);
  P.xp += buffs.xp || 0;
  P.aps = cap(P.aps, 0.4, 4);
  P.crit = cap(P.crit, 0, 0.75);
  const hitMul = 1 + P.crit * P.cdmg;
  // 駭客程式：每秒 RAM 需求超過回復量就按比例變慢
  const sk = s.sk.map((id) => SKILLS.find((x) => x.id === id)).filter((x) => x && s.lv >= x.lv);
  const need = sk.reduce((t, x) => t + x.ram / x.cd, 0);
  const util = need > 0 ? Math.min(1, P.regen / need) : 1;
  let skDps = 0, stun = 0, shieldPs = 0, exec = 0;
  for (const x of sk) {
    const rate = util / x.cd, m = skillMul(s, x.id);
    if (x.dmg) skDps += x.dmg * m * P.atk * hitMul * rate * (1 + Math.min(2, P.hack));
    if (x.stun) stun += x.stun * m * rate;
    if (x.shield) shieldPs += x.shield * m * P.hp * rate;
    if (x.exec) exec = x.exec;
  }
  P.hitDps = P.atk * P.aps * hitMul;
  P.skDps = skDps;
  P.dps = P.hitDps + P.ddps + skDps;
  P.stun = Math.min(0.6, stun + P.stun);
  P.aoe = Math.min(1.5, P.aoe); P.brk = Math.min(1, P.brk);
  P.shieldPs = shieldPs + P.shield * P.hp / 10;
  P.exec = exec;
  P.util = util;
  // 戰力：給玩家看的一個數字，也用來決定自動換裝
  P.cp = Math.round(P.dps * (4 + P.aoe + P.brk) + P.hp * 0.25 + P.def * 6);
  return P;
}

// g = 關卡（v28 起 1~20）；怪物強度看等級 geOf(g)。lv 直接給等級時用（打不贏時退回去刷比較弱的）
export function mobAt(g, boss = null, lv = 0) {
  const e = lv || geOf(g);
  const hp = scaleG(e, BAL.mobHp, BAL.mobHpG, BAL.mobHpL), atk = scaleG(e, BAL.mobAtk, BAL.mobAtkG, BAL.mobAtkL);
  if (!boss) return { hp, atk, ref: atk };
  const hm = boss.region ? BAL.rbossHp : boss.elite ? BAL.eliteHp : BAL.bossHp;
  const am = boss.region ? BAL.rbossAtk : boss.elite ? BAL.eliteAtk : BAL.bossAtk;
  return { hp: hp * hm, atk: atk * am, ref: atk };
}
// 一場戰鬥：多久打倒、會不會先倒下
export function fight(P, m, isBoss) {
  const hp = isBoss ? m.hp : m.hp * (1 - (P.exec || 0));
  const tk = hp / Math.max(0.01, P.dps * (isBoss ? 1 + P.brk : 1 + P.aoe));   // 範圍：雜魚清得快；破甲：BOSS 打得痛
  const red = P.def / (P.def + 40 * m.ref / BAL.mobAtk);   // 防禦減傷：跟怪物等級比
  const inc = Math.max(0, m.atk * (1 - red) * (1 - P.stun) - P.shieldPs);
  const taken = inc * tk * (isBoss ? 1 - BAL.rageAt + BAL.rageAt * BAL.rageAtk : 1);   // BOSS 最後三成血暴走，打得比較痛
  const win = taken < P.hp && (!isBoss || tk <= BAL.bossLimit);
  return { tk, taken, win, inc };
}

// ---------------- 掉寶 ----------------
// 扭蛋用：目前最弱的部位（沒裝東西的最優先；其次看裝備等級 + 稀有度）
const weakSlot = (s) => { let w = null, ws = Infinity; for (const x of SLOTS) { const e = s.eq[x], v = e ? e.ilv + e.r * 6 : -1; if (v < ws) { ws = v; w = x; } } return w; };
function makeItem(s, ilv, rarityW, slot = null) {
  const pool = slot ? KINDS.map((k, i) => (k.s === slot ? i : -1)).filter((i) => i >= 0) : KINDS.map((_, i) => i);
  const k = pool[Math.floor(rnd(s) * pool.length)];
  return { id: s.nid++, k, r: pickW(s, rarityW), ilv: Math.max(1, ilv), q: 100 - BAL.gearQ + Math.floor(rnd(s) * (BAL.gearQ * 2 + 1)) };
}
export function sellValue(it) {
  const crk = scaleG(it.ilv, BAL.crKill, BAL.crG, 0);
  return { cr: Math.round(BAL.sellCr[it.r] * crk), scrap: BAL.sellScrap[it.r] };
}
function itemCp(s, it, sl) {   // 換上這件之後的戰力（其他不變）
  const old = s.eq[sl];
  s.eq[sl] = it;
  const cp = stats(s).cp;
  if (old) s.eq[sl] = old; else delete s.eq[sl];
  return cp;
}
function note(s, now, m, kind = "") {
  s.news.push({ t: now, m, k: kind });
  if (s.news.length > 40) s.news.splice(0, s.news.length - 40);
}
const sellable = (s, it) => s.sell > 0 && it.r < s.sell && !it.lock;
// 新拿到一件裝備：比較強就換上（舊的放回去或賣掉），比較弱就看要不要自動賣
function gainItem(s, it, now, why, sellRest = false) {   // sellRest：一鍵抽獎用，沒換上的（和被換下來的）直接賣掉
  const sl = KINDS[it.k].s, cur = s.eq[sl];
  const put = (x) => { if (sellRest && !x.lock) { const v = sellValue(x); s.cr += v.cr; earn(s, "scrap", v.scrap); return "sold"; } stash(s, x, now); return "bag"; };
  const better = !cur || itemCp(s, it, sl) > stats(s).cp;
  // v35：換上更好的才通知（跑馬燈）；沒換上的只有 UR 才通知。黑市一次抽很多件，最後只通知一則
  if (!sellRest && !(s.auto && better) && it.r >= 4) note(s, now, `${why}獲得 ${RARITY[it.r]}「${KINDS[it.k].n}」`, "loot");
  if (s.auto && better) {
    if (!sellRest) note(s, now, `${why}換上 ${RARITY[it.r]}「${KINDS[it.k].n}」`, "gear");
    s.eq[sl] = it;
    if (cur) put(cur);
    return "equip";
  }
  return put(it);
}
function stash(s, it, now) {
  if (sellable(s, it)) { const v = sellValue(it); s.cr += v.cr; earn(s, "scrap", v.scrap); return; }
  s.bag.push(it);
  if (s.bag.length > BAL.bagSoft) {   // 自動整理：關卡等級最低的先賣（低 30 關的裝備大約只剩 1/10 強），上鎖和 UR 不動
    const pw = (x) => x.ilv + x.r * 5;
    const cand = s.bag.filter((x) => !x.lock && x.r < 4).sort((a, b) => pw(a) - pw(b));
    const drop = new Set(cand.slice(0, s.bag.length - BAL.bagSoft + 50).map((x) => x.id));
    s.bag = s.bag.filter((x) => { if (!drop.has(x.id)) return true; const v = sellValue(x); s.cr += v.cr; earn(s, "scrap", v.scrap); return false; });
  }
}
// 碎片：這一區還沒拿到的線索（聊天已經問出來的、已經合成的都跳過）
function fragGain(s, st, g, now) {
  const pool = fragPool(g, st).filter((id) => !haveKey(s, st, id));
  if (!pool.length) return false;
  const id = pool[Math.floor(rnd(s) * pool.length)];
  s.frag[id] = (s.frag[id] | 0) + 1;
  if (s.frag[id] >= BAL.fragNeed) { delete s.frag[id]; giveKey(s, id, now); }
  return true;
}
function giveKey(s, id, now) {
  if (s.keys[id]) return;
  const [q, i] = id.split(":");
  s.keys[id] = 1;
  note(s, now, `合成了關鍵字「${gameKeys()[q][+i]}」（${QUEST_NAME[q]}）`, "key");
}

// ---------------- 補算：從 s.last 一路打到 now ----------------
// ctx = { aff, st }：好感度（判斷聊天加成）、劇情進度（BOSS 門、線索）
export function chatBuffAt(aff, t) {
  if (!aff || !aff.last || t > aff.last + BAL.chatBuff || t < aff.last) return 0;
  const sc = aff.score | 0;
  return sc >= 90 ? 0.25 : sc >= 75 ? 0.2 : sc >= 50 ? 0.15 : 0.1;
}
function buffsAt(s, ctx, t) {
  const b = { chat: chatBuffAt(ctx.aff, t) };
  if (BAL.boosts) for (const x of BOOSTS) if ((s.boost[x.k] | 0) > t) b[x.k] = x.mul;
  return b;
}
function gateOpen(ctx, boss) {
  return !boss || !boss.gate || !!ctx.skip || !!(ctx.st && ctx.st.solved && ctx.st.solved.includes(boss.gate));
}
export const offlineCap = (s) => VEHICLES[s.veh].off * HOUR;

export function simulate(s, ctx, now) {
  const rep = { from: s.last, ms: 0, kills: 0, cr: 0, xp: 0, lv: 0, items: 0, equips: 0, frags: 0, bosses: [], capped: false, g0: s.g, p0: s.p };
  if (now <= s.last) return rep;
  let span = now - s.last;
  if (span > offlineCap(s)) { span = offlineCap(s); rep.capped = true; }
  let t = now - span;   // 模擬時鐘（毫秒）
  const end = now;
  const cr0 = s.cr;
  let genItems = 0, guard = 0;
  daily(s, t);
  upkeep(s, ctx, t);
  while (t < end - 1 && guard++ < 5000) {
    const buffs = buffsAt(s, ctx, t);
    const P = stats(s, buffs);
    const V = VEHICLES[s.veh];
    const cleared = s.g >= MAX_STAGE && s.bclr.includes(MAX_STAGE);
    // 這關的小怪打不打得贏：打不贏就退回去刷弱一點的（進度不動），等變強
    let lvl = geOf(s.g), m = mobAt(s.g, null, lvl), f = fight(P, m, false);
    while (!f.win && lvl > 1) { lvl = Math.max(1, lvl - BAL.geStep); m = mobAt(s.g, null, lvl); f = fight(P, m, false); }
    const weak = lvl < geOf(s.g);
    const per = (f.tk * (1 + BAL.infect * (BAL.infHp - 1) + BAL.eliteMob * (BAL.eliteMobHp - 1)) + BAL.walk) / V.speed * 1000;   // 偶爾出現的感染體、精英血比較多                 // 打一隻（含走路）多久；載具讓整體變快
    const pf = weak || !f.win ? 0 : Math.min(1, BAL.pushKill / Math.max(0.01, f.tk));   // 打得太慢進度也會變慢
    const rate = cleared ? 0 : pf * V.speed / (BAL.stageH[Math.min(s.g, BAL.stageH.length - 1)] * HOUR);   // 每毫秒多少進度
    let dt = Math.min(end - t, 20 * MIN);
    if (s.p < 1 && rate > 0) dt = Math.min(dt, Math.max(1000, (1 - s.p) / rate));
    // 這段時間打了幾隻（小數用亂數決定進位）
    const n = f.win ? Math.floor(dt / per + rnd(s)) : 0;
    t += dt;
    if (s.p < 1 && rate > 0) s.p = Math.min(1, s.p + rate * dt);
    s.blocked = weak || !f.win ? "weak" : pf < 1 && s.p < 1 ? "slow" : s.blocked === "boss" && s.p >= 1 ? "boss" : "";
    if (s.p >= 1 && !cleared && !gateOpen(ctx, bossAt(s.g))) s.blocked = "gate";
    if (s.p >= 1 && !s.rdy && !cleared) {
      s.rdy = true;
      const b = bossAt(s.g);
      note(s, t, `第 ${s.g} 關進度 100%，BOSS「${b.n}」出現了`, "ready");
      if (b.tut && !s.tut) {   // 鑰匙教學：晞亞直接給下一道鎖的第一個關鍵字
        s.tut = t;
        const id = giftKey(s, ctx.st, gateQuest(2, ctx.st), t);
        note(s, t, id ? `晞亞：之後的 BOSS 會上鎖，要解開我的海龜湯才打得過去。這個關鍵字先給你，拿去劇情模式問我。` : `晞亞：之後的 BOSS 會上鎖，要解開我的海龜湯才打得過去。`, "tut");
      }
    }
    if (n > 0) {
      const crk = scaleG(lvl, BAL.crKill, BAL.crG, 0) * (1 + P.cr);
      s.cr += Math.round(n * crk);
      gainXp(s, Math.round(n * (BAL.xpKill + lvl / 2) * (1 + P.xp)), t, rep);
      s.st.kills += n; s.dk += n; rep.kills += n;
      const nd = binom(s, n, BAL.drop * (1 + P.drop));
      for (let i = 0; i < nd; i++) {
        const it = makeItem(s, lvl, BAL.rarityMob);
        if (genItems++ >= BAL.maxGenItems) { const v = sellValue(it); s.cr += v.cr; earn(s, "scrap", v.scrap); continue; }
        if (gainItem(s, it, t, "") === "equip") rep.equips++;
        rep.items++;
      }
      const locked = s.p >= 1 && !gateOpen(ctx, bossAt(s.g));   // 卡在鎖住的 BOSS 前面：碎片掉得比較多
      const nf = binom(s, n, BAL.fragDrop * (locked ? BAL.fragLocked : 1) * (1 + P.drop * 0.5));
      for (let i = 0; i < nf; i++) if (fragGain(s, ctx.st, s.g, t)) rep.frags++;
      // 感染變異體：多給信用點、掉裝機率和稀有度比較好、偶爾掉線索碎片
      const ni = binom(s, n, BAL.infect);
      if (ni > 0) {
        s.cr += Math.round(ni * crk * (BAL.infCr - 1));
        s.st.inf = (s.st.inf | 0) + ni; rep.inf = (rep.inf | 0) + ni;
        for (let i = 0, k = binom(s, ni, BAL.drop * (BAL.infDrop - 1) * (1 + P.drop)); i < k; i++) {
          const it = makeItem(s, lvl, BAL.rarityInf);
          if (genItems++ >= BAL.maxGenItems) { const v = sellValue(it); s.cr += v.cr; earn(s, "scrap", v.scrap); continue; }
          if (gainItem(s, it, t, "感染體掉落：") === "equip") rep.equips++;
          rep.items++;
        }
        for (let i = 0, k = binom(s, ni, BAL.fragDrop * (BAL.infFrag - 1) * (locked ? BAL.fragLocked : 1)); i < k; i++) if (fragGain(s, ctx.st, s.g, t)) rep.frags++;
      }
      // 精英小怪：多給信用點，掉裝機率和稀有度比較好
      const ne = binom(s, n, BAL.eliteMob);
      if (ne > 0) {
        s.cr += Math.round(ne * crk * (BAL.eliteMobCr - 1));
        s.st.elite = (s.st.elite | 0) + ne; rep.elite = (rep.elite | 0) + ne;
        for (let i = 0, k = binom(s, ne, BAL.drop * (BAL.eliteMobDrop - 1) * (1 + P.drop)); i < k; i++) {
          const it = makeItem(s, lvl, BAL.rarityInf);
          if (genItems++ >= BAL.maxGenItems) { const v = sellValue(it); s.cr += v.cr; earn(s, "scrap", v.scrap); continue; }
          if (gainItem(s, it, t, "精英掉落：") === "equip") rep.equips++;
          rep.items++;
        }
      }
      // v34 載具掉落：精英、感染體有機率掉下一台
      if ((ni > 0 || ne > 0) && vehNext(s) && rnd(s) < 1 - Math.pow(1 - BAL.vehElite, ne) * Math.pow(1 - BAL.vehInf, ni)) gainVeh(s, t, ne > 0 ? "精英掉落：" : "感染體掉落：");
      earn(s, "code", binom(s, n, BAL.codeDrop));
      earn(s, "sh", binom(s, n, BAL.shardDrop));
    }
    if (twDay(t) !== s.day) daily(s, t);
    upkeep(s, ctx, t);
  }
  rep.ms = span;
  rep.cr = s.cr - cr0;
  s.st.play += span;
  s.last = now;
  return rep;
}
// 背景自動處理（v28）：領每日任務、換上最新學會的駭客程式、升級程式、強化部位（只花手上信用點的一部分，留錢買載具）
function upkeep(s, ctx, t) {
  const nx = BAL.vehEvery ? null : VEHICLES[s.veh + 1];   // 載具：錢和零件夠就自動換（v28；v34 改成掉落，不買）
  if (nx && canPay(s, vehCost(nx))) { pay(s, vehCost(nx)); s.veh++; note(s, t, `換了新載具「${nx.n}」，進度 +${Math.round((nx.speed - 1) * 100)}%`, "veh"); }
  for (const m of MISSIONS) if (!s.dclaim.includes(m.k) && m.prog(s, ctx) >= m.need(s)) { s.dclaim.push(m.k); earn(s, "sh", m.sh); }
  const learned = SKILLS.filter((x) => s.lv >= x.lv).map((x) => x.id);
  s.sk = learned.slice(-SKILL_SLOTS);
  if (BAL.skillEvery) { for (const x of SKILLS) if (s.lv >= x.lv) s.skl[x.id] = Math.max(s.skl[x.id] | 0, Math.floor((s.lv - x.lv) / BAL.skillEvery)); }
  else for (let i = 0; i < 50; i++) {
    let best = null, bc = null;
    for (const id of s.sk) { const c = skillCost(s.skl[id] | 0), pc = price(s, c).cr || 0; if (!bc || pc < bc.p) { bc = { c, p: pc }; best = id; } }
    if (!best || !canPay(s, bc.c) || (price(s, bc.c).cr || 0) > s.cr * BAL.autoSpend) break;
    pay(s, bc.c); s.skl[best] = (s.skl[best] | 0) + 1;
  }
  if (BAL.enhance) for (let i = 0; i < 200; i++) {
    let sl = null, c = null;
    for (const x of SLOTS) if (s.eq[x]) { const cc = enhanceCost(s.slv[x] | 0); if (!c || cc.cr < c.cr) { c = cc; sl = x; } }
    if (!sl || c.cr > s.cr * BAL.autoSpend) break;
    s.cr -= c.cr; s.slv[sl] = (s.slv[sl] | 0) + 1;
  }
}
// 挑戰這關的 BOSS（玩家按的）。進度要 100%、區域 BOSS 要先解開謎題
export function bossFight(s, ctx, now) {
  const boss = bossAt(s.g);
  if (s.g >= MAX_STAGE && s.bclr.includes(MAX_STAGE)) return { ok: false, msg: `目前開放的 ${MAX_STAGE} 關都打完了` };
  if (s.p < 1) return { ok: false, msg: `進度還沒滿（${Math.floor(s.p * 100)}%）` };
  if (!gateOpen(ctx, boss)) { s.blocked = "gate"; return { ok: false, msg: `BOSS 被鎖住了：要先在劇情模式跟晞亞解開${QUEST_NAME[boss.gate]}的海龜湯`, gate: boss.gate }; }
  const P = stats(s, buffsAt(s, ctx, now));
  const m = mobAt(s.g, boss), f = fight(P, m, true);
  s.db++;
  const out = { ok: true, boss: { n: boss.n, k: boss.k, elite: boss.elite, region: boss.region }, win: f.win, tk: +Math.min(f.tk, BAL.bossLimit).toFixed(1),
    left: f.win ? 0 : Math.max(0.05, Math.min(0.95, 1 - (Math.min(f.tk, BAL.bossLimit) > 0 ? BAL.bossLimit / f.tk : 0))) };
  if (f.win) {
    s.st.bosses++;
    const first = !s.bclr.includes(s.g), e = geOf(s.g);
    const crk = scaleG(e, BAL.crKill, BAL.crG, 0) * (1 + P.cr);
    s.cr += Math.round(crk * (boss.region ? 400 : 150));
    earn(s, "code", boss.region ? 6 : 3);
    earn(s, "sh", first ? (boss.region ? 50 : 20) : 2);
    earn(s, "scrap", boss.region ? 40 : 15);
    if (first) {
      s.bclr.push(s.g);
      if (s.g < MAX_STAGE) giftKey(s, ctx.st, gateQuest(s.g + 1, ctx.st), now);   // 先送一個下一道鎖的關鍵字
    }
    if (BAL.vehEvery && rnd(s) < BAL.vehBoss) gainVeh(s, now, "BOSS 掉落：");   // v34：BOSS 有機率掉下一台載具
    note(s, now, `打倒了第 ${s.g} 關的 BOSS「${boss.n}」！`, "boss");
    gainItem(s, makeItem(s, e, BAL.rarityBoss), now, "BOSS 掉落：");
    if (s.g < MAX_STAGE) { s.g++; s.p = 0; s.rdy = false; enterRegion(s, now); }
    s.bl = 0; s.blocked = "";
    if (s.g > s.best) {
      s.best = s.g;
      for (const x of BAL.gTiers) if (x.at === s.best) { note(s, now, `黑市開放 ${tierName(x.c)}₳ 級`, "shop"); s.gacha.fresh = 1; }   // fresh：黑市那列閃到抽過一次   // v35：開新一級也通知
    }
    out.msg = `打倒了「${boss.n}」！`;
  } else {
    s.bl = (s.bl | 0) + 1; s.blocked = "boss";
    note(s, now, `挑戰「${boss.n}」失敗，先在這關練一下`, "lose");
    out.msg = `打輸了「${boss.n}」，先在這關練功，隨時可以再挑戰`;
  }
  upkeep(s, ctx, now);
  return out;
}
function gainXp(s, xp, t, rep) {
  s.xp += xp;
  rep.xp += xp;
  const lv0 = s.lv;
  while (s.xp >= xpNeed(s.lv)) {
    s.xp -= xpNeed(s.lv); s.lv++; rep.lv++;
    const sk = SKILLS.find((x) => x.lv === s.lv);
    if (sk) {
      note(s, t, `學會了駭客程式「${sk.n}」`, "skill");
      if (s.sk.length < SKILL_SLOTS) s.sk.push(sk.id);
    }
  }
  if (s.lv > lv0) note(s, t, `晞亞升到 Lv.${s.lv}`, "lv");   // v35：升級也進跑馬燈
}
function enterRegion(s, t) {
  const r = regionOf(s.g);
  if (s.g === r.from && !s.news.some((x) => x.k === "region" && x.m === `進入 ${r.name}`)) note(s, t, `進入 ${r.name}`, "region");
}
function daily(s, t) {
  const d = twDay(t);
  if (s.day === d) return;
  s.day = d; s.dk = 0; s.db = 0; s.dclaim = [];
}

// ---------------- 每日任務 ----------------
export const MISSIONS = [
  { k: "login", n: "今天來看她", need: () => 1, prog: () => 1, sh: 10 },
  { k: "kill", n: "擊敗 300 個敵人", need: () => 300, prog: (s) => s.dk, sh: 5 },
  { k: "boss", n: "挑戰 1 次 BOSS", need: () => 1, prog: (s) => s.db, sh: 5 },
  { k: "chat", n: "跟晞亞聊天", need: () => 1, prog: (s, ctx) => (ctx.aff && ctx.aff.day === s.day && (ctx.aff.chats | 0) > 0 ? 1 : 0), sh: 10 },
];

// ---------------- 玩家操作 ----------------
const priceOf = (s, base) => Math.round(base * scaleG(geOf(s.best), 1, BAL.crG, 0) * 10);
function shopRoll(s, now, force = false) {
  const slot = Math.floor(now / BAL.shopEvery);
  if (!force && s.shop.slot === slot && s.shop.items.length) return;
  s.shop.slot = slot;
  if (!force) s.shop.rr = 0;
  s.shop.items = [];
  for (let i = 0; i < 4; i++) {
    const it = makeItem(s, geOf(s.best), BAL.rarityShop);
    const v = sellValue(it);
    s.shop.items.push({ it, price: v.cr * 6 + priceOf(s, 20), sold: false });
  }
}

export function gameAct(s, ctx, a, now) {
  const P = stats(s, buffsAt(s, ctx, now));
  const find = (id) => s.bag.findIndex((x) => x.id === id);
  const fail = (m) => ({ ok: false, msg: m });
  switch (a.a) {
    case "equip": {
      const i = find(a.id | 0);
      if (i < 0) return fail("找不到這件裝備");
      const it = s.bag.splice(i, 1)[0], sl = KINDS[it.k].s;
      if (s.eq[sl]) s.bag.push(s.eq[sl]);
      s.eq[sl] = it;
      return { ok: true, msg: `換上「${KINDS[it.k].n}」` };
    }
    case "sell": {
      const ids = new Set((Array.isArray(a.ids) ? a.ids : [a.id]).map((x) => x | 0));
      let cr = 0, sc = 0, n = 0;
      s.bag = s.bag.filter((it) => {
        if (!ids.has(it.id) || it.lock) return true;
        const v = sellValue(it); cr += v.cr; sc += v.scrap; n++;
        return false;
      });
      const c0 = s.cr; s.cr += cr; earn(s, "scrap", sc);
      return { ok: n > 0, msg: n ? `賣掉 ${n} 件，得到 ${BAL.oneCur ? `${s.cr - c0}₳` : `${cr}₳、${sc} 零件`}` : "沒有可以賣的" };
    }
    case "sellWeak": {   // 一鍵賣掉背包裡所有比身上弱、沒上鎖的
      const cur = P.cp;
      const ids = s.bag.filter((it) => !it.lock && itemCp(s, it, KINDS[it.k].s) <= cur).map((x) => x.id);
      return gameAct(s, ctx, { a: "sell", ids }, now);
    }
    case "lock": {
      const i = find(a.id | 0);
      if (i < 0) return fail("找不到這件裝備");
      s.bag[i].lock = !s.bag[i].lock;
      return { ok: true, msg: s.bag[i].lock ? "已上鎖" : "已解鎖" };
    }
    case "auto": s.auto = !!a.on; return { ok: true, msg: s.auto ? "自動換裝：開" : "自動換裝：關" };
    case "sellMode": if (BAL.sellFixed) return { ok: true, msg: "自動賣出固定是 SR 以下（身上的不賣）" }; s.sell = cap(a.m | 0, 0, 3); return { ok: true, msg: "自動賣出：" + ["關", "N", "N、R", "SR 以下"][s.sell] };
    case "autoEquipNow": {   // 把背包裡比較強的全部換上
      let n = 0;
      for (const sl of SLOTS) {
        let best = null, bcp = itemCp(s, s.eq[sl] || null, sl);
        if (!s.eq[sl]) bcp = stats(s).cp;
        for (const it of s.bag) if (KINDS[it.k].s === sl) { const c = itemCp(s, it, sl); if (c > bcp) { bcp = c; best = it; } }
        if (best) { s.bag.splice(s.bag.indexOf(best), 1); if (s.eq[sl]) s.bag.push(s.eq[sl]); s.eq[sl] = best; n++; }
      }
      return { ok: true, msg: n ? `換上了 ${n} 件比較強的` : "身上已經是最強的了" };
    }
    case "enhance": {   // 部位強化：強化的是部位，換裝備也留著
      if (!BAL.enhance) return fail("部位強化目前關閉，換到更強的裝備就會變強");
      const sl = SLOTS.includes(a.slot) ? a.slot : null;
      if (!sl) return fail("沒有這個部位");
      let n = 0;
      for (let i = 0; i < (a.n === 10 ? 10 : 1); i++) {
        const c = enhanceCost(s.slv[sl] | 0);
        if (!canPay(s, c)) { if (!n) return fail(`需要 ${priceTxt(s, c)}`); break; }
        pay(s, c); s.slv[sl] = (s.slv[sl] | 0) + 1; n++;
      }
      return { ok: true, msg: `${SLOT_NAME[sl]} 強化到 +${s.slv[sl]}` };
    }
    case "skill": {   // 裝上／卸下駭客程式
      const sk = SKILLS.find((x) => x.id === a.id);
      if (!sk || s.lv < sk.lv) return fail("還沒學會");
      const i = s.sk.indexOf(sk.id);
      if (i >= 0) { s.sk.splice(i, 1); return { ok: true, msg: `卸下「${sk.n}」` }; }
      if (s.sk.length >= SKILL_SLOTS) return fail(`最多裝 ${SKILL_SLOTS} 個，先卸下一個`);
      s.sk.push(sk.id);
      return { ok: true, msg: `裝上「${sk.n}」` };
    }
    case "skillUp": {
      const sk = SKILLS.find((x) => x.id === a.id);
      if (!sk || s.lv < sk.lv) return fail("還沒學會");
      if (BAL.skillEvery) return fail("程式會跟著等級自動升級");
      const lv = s.skl[sk.id] | 0, c = skillCost(lv);
      if (!canPay(s, c)) return fail(`需要 ${priceTxt(s, c)}`);
      pay(s, c); s.skl[sk.id] = lv + 1;
      return { ok: true, msg: `「${sk.n}」升到 Lv.${lv + 2}` };
    }
    case "vehicle": {
      const nx = VEHICLES[s.veh + 1];
      if (!nx) return fail("已經是最好的載具了");
      if (BAL.vehEvery) return fail(`載具要打怪掉落：先打過第 ${BAL.vehEvery * (s.veh + 1)} 關，BOSS、精英、感染體會掉`);
      if (!canPay(s, vehCost(nx))) return fail(`需要 ${priceTxt(s, vehCost(nx))}`);
      pay(s, vehCost(nx)); s.veh++;
      note(s, now, `換了新載具「${nx.n}」`, "veh");
      return { ok: true, msg: `換成「${nx.n}」` };
    }
    case "shopBuy": {
      if (!BAL.shop) return fail("錢只拿來逛黑市");
      shopRoll(s, now);
      const e = s.shop.items[a.i | 0];
      if (!e || e.sold) return fail("賣完了");
      if (s.cr < e.price) return fail("₳ 不夠");
      s.cr -= e.price; e.sold = true;
      const it = { ...e.it, id: s.nid++ };
      gainItem(s, it, now, "商店：");
      return { ok: true, msg: `買了「${KINDS[it.k].n}」` };
    }
    case "shopReroll": {
      if (!BAL.shop) return fail("錢只拿來逛黑市");
      if (!canPay(s, { sh: BAL.shopReroll })) return fail(`需要 ${priceTxt(s, { sh: BAL.shopReroll })}`);
      pay(s, { sh: BAL.shopReroll }); s.shop.rr++;
      shopRoll(s, now, true);
      return { ok: true, msg: "商店換了一批貨" };
    }
    case "boost": {
      const b = BOOSTS.find((x) => x.k === a.k);
      if (!b || !BAL.boosts) return fail("沒有這個");
      const price = priceOf(s, b.price);
      if (s.cr < price) return fail("₳ 不夠");
      s.cr -= price;
      s.boost[b.k] = Math.max(now, s.boost[b.k] | 0) + b.dur;
      return { ok: true, msg: `用了「${b.n}」` };
    }
    case "gacha": {   // v34：分級抽獎。t = 第幾級；那一級能抽的一次全部抽完（最多 gachaMax 次）；好的自動換上，其他直接賣掉（賣的錢夠就繼續抽）
      const T = gachaTiers(s), tr = T[a.t | 0];
      if (!tr || !tr.open) return fail("這一級還沒開放");
      if (s.cr < tr.c) return fail(`一抽要 ${bfmt(tr.c)}₳`);
      s.gacha.fresh = 0;   // v35：抽過了，黑市那列不閃
      const got = [];
      let spent = 0, back = 0, up = 0;
      for (let i = 0; i < BAL.gachaMax; i++) {
        if (s.cr < tr.c) break;
        s.cr -= tr.c; spent += tr.c;
        s.gacha.pity++; s.gacha.n++; s.st.pulls++;
        const sl = rnd(s) < BAL.gachaWeak ? weakSlot(s) : SLOTS[Math.floor(rnd(s) * SLOTS.length)], e0 = geOf(s.best), q = s.eq[sl];
        const it = makeItem(s, Math.min(Math.max(e0, q ? q.ilv : 0) + BAL.gachaLv, e0 + BAL.gachaLvMax), tr.w, sl);
        if (s.gacha.pity >= BAL.gachaPity && it.r < 3) it.r = 3;
        if (it.r >= 3) { s.gacha.pity = 0; s.st.ssr++; }
        const c0 = s.cr;
        const where = gainItem(s, it, now, "黑市扭蛋：", true);
        if (where === "equip") up++;
        back += Math.max(0, s.cr - c0);
        got.push({ ...view(it), where });
      }
      if (up) note(s, now, `黑市換上 ${up} 件裝備`, "gear");
      return { ok: true, msg: `抽了 ${got.length} 次，花 ${bfmt(spent)}₳、賣回 ${bfmt(back)}₳${up ? `，換上 ${up} 件` : ""}`, got, spent, back, up };
    }
    case "boss": return bossFight(s, ctx, now);
    case "push": s.push = true; s.hold = false; s.bossAt = 0; if (s.blocked === "boss") s.blocked = ""; return { ok: true, msg: "往前推進" };
    case "farm": s.hold = true; return { ok: true, msg: "停在這關掛機" };
    case "claim": {
      const m = MISSIONS.find((x) => x.k === a.k);
      if (!m || s.dclaim.includes(m.k)) return fail("已經領過了");
      if (m.prog(s, ctx) < m.need(s)) return fail("還沒完成");
      s.dclaim.push(m.k); earn(s, "sh", m.sh);
      return { ok: true, msg: `領到 ${priceTxt(s, { sh: m.sh })}` };
    }
    case "noop": return { ok: true };
    case "seen": if (!s.seen.includes(a.r | 0)) s.seen.push(a.r | 0); return { ok: true };
  }
  return fail("不認得的操作");
}
const vehCost = (v) => ({ cr: v.cost, scrap: v.scrap });
// v34 抽獎分級：每一級的價錢、開放了沒、現在可以抽幾次（i = 第幾級）
export function gachaTiers(s) {
  return BAL.gTiers.map((x, i) => ({ i, c: x.c, at: x.at, w: x.w, open: s.best >= x.at, n: Math.max(0, Math.min(BAL.gachaMax, Math.floor(s.cr / x.c))) }));
}
// （舊的）一鍵抽獎能抽幾次：拿最新開放的那一級
export function gachaPlan(s) {
  const T = gachaTiers(s).filter((x) => x.open), t = T[T.length - 1];
  return { cost: t ? t.c : 0, keep: 0, keepFor: "", n: t ? t.n : 0, t: t ? t.i : 0 };
}
export function enhanceCost(lv) {
  return { cr: Math.round(BAL.upCost * Math.pow(BAL.upG, lv)), scrap: 0 };
}

// ---------------- 給網頁的畫面資料 ----------------
function view(it) {
  if (!it) return null;
  const K = KINDS[it.k];
  return { id: it.id, k: it.k, n: K.n, s: K.s, w: K.w || null, role: K.role || "", r: it.r, ilv: it.ilv, lock: !!it.lock, st: itemStats(it), sell: sellValue(it) };
}
// v34：全部拿得到的關鍵字，照關卡順序。拿到的給字，沒拿到的 w = null（只給編號，不洩漏字）
function keyAll(s) {
  const K = gameKeys(), out = [], seen = new Set();
  for (const g of Object.keys(GATES).map(Number).sort((a, b) => a - b)) {
    const q = GATES[g];
    if (g > MAX_STAGE || seen.has(q) || !K[q]) continue;
    seen.add(q);
    K[q].forEach((w, i) => out.push({ id: q + ":" + i, q, g, qn: g <= s.g ? QUEST_NAME[q] : null, w: s.keys[q + ":" + i] ? w : null }));   // v36：g、qn 給網頁的「全部 KEY」（還沒到的關不給題名）
  }
  return out;
}
export function gameView(s, ctx, now, rep = null) {
  shopRoll(s, now);
  const buffs = buffsAt(s, ctx, now);
  const P = stats(s, buffs), boss = bossAt(s.g), reg = regionOf(s.g);
  const m = mobAt(s.g), f = fight(P, m, false);
  const bf = fight(P, mobAt(s.g, boss), true);
  const cleared = s.g >= MAX_STAGE && s.bclr.includes(MAX_STAGE);
  const V = VEHICLES[s.veh];
  const rate = s.blocked === "weak" ? 0 : Math.min(1, BAL.pushKill / Math.max(0.01, f.tk)) * V.speed / (BAL.stageH[Math.min(s.g, BAL.stageH.length - 1)] * HOUR);
  const K = gameKeys();
  const keys = Object.keys(s.keys).map((id) => {
    const [q, i] = id.split(":");
    const found = ctx.st && ((ctx.st.clues && (ctx.st.clues[q] || []).includes(+i)) || (ctx.st.solved || []).includes(q));
    return { id, q, qn: QUEST_NAME[q], w: K[q][+i], used: s.keys[id] === 2 || found };
  });
  const frags = Object.entries(s.frag).map(([id, n]) => { const [q] = id.split(":"); return { id, q, qn: QUEST_NAME[q], n, need: BAL.fragNeed }; });
  const sc = sceneOf(s.g), mobi = s.st.kills % sc.mobs.length, mb = sc.mobs[mobi];
  return {
    v: s.v, now, g: s.g, best: s.best, max: MAX_STAGE, blocked: s.blocked, infect: BAL.infect, infHp: BAL.infHp, eliteMob: BAL.eliteMob, eliteMobHp: BAL.eliteMobHp, rageAt: BAL.rageAt,
    p: s.p, ready: s.p >= 1 && !cleared, cleared, losses: s.bl | 0, eta: s.p < 1 && rate > 0 ? Math.round((1 - s.p) / rate) : 0,
    stage: { n: boss.n, k: boss.k, line: boss.line, elite: boss.elite, region: boss.region, gate: boss.gate || null, gateName: boss.gate ? QUEST_NAME[boss.gate] : null,
      open: gateOpen(ctx, boss), needAff: boss.gate ? affGate(boss.gate) : 0, aff: ctx.aff ? ctx.aff.score | 0 : 0, tut: boss.tut, tutDone: !!s.tut,
      scene: { i: sc.i, city: sc.city, name: sc.name, bg: sc.bg, mobs: sc.mobs.map((x) => [x[0], x[1 + Math.min(1, sc.city)], sc.city >= 1 && x[4] ? 1 : 0]) },
      win: bf.win, tk: +bf.tk.toFixed(1), hp: Math.round(mobAt(s.g, boss).hp) },
    gates: Object.keys(GATES).map(Number).filter((g) => g <= MAX_STAGE).length, skip: !!ctx.skip,
    region: { id: reg.id, name: reg.name, intro: reg.intro, seen: s.seen.includes(reg.id), from: reg.from, to: reg.to },
    mob: { n: mb[1 + Math.min(1, sc.city)], k: mb[0], pal: sc.city, hp: Math.round(m.hp), atk: Math.round(m.atk) },
    fight: { tk: +f.tk.toFixed(2), win: f.win, taken: Math.round(f.taken) },
    lv: s.lv, xp: s.xp, xpNeed: xpNeed(s.lv), cr: s.cr, sh: s.sh, scrap: s.scrap, code: s.code,
    stats: { atk: Math.round(P.atk), hp: Math.round(P.hp), def: Math.round(P.def), aps: +P.aps.toFixed(2), crit: Math.round(P.crit * 100), cdmg: Math.round(150 + P.cdmg * 100 - 50),
      dps: Math.round(P.dps), hit: Math.round(P.hitDps), sk: Math.round(P.skDps), dr: Math.round(P.ddps), ram: Math.round(P.ram), regen: +P.regen.toFixed(1), util: Math.round(P.util * 100),
      drop: Math.round(P.drop * 100), crb: Math.round(P.cr * 100), xpb: Math.round(P.xp * 100), cp: P.cp },
    buffs: { chat: Math.round((buffs.chat || 0) * 100), chatUntil: ctx.aff && ctx.aff.last ? ctx.aff.last + BAL.chatBuff : 0, boost: s.boost },
    eq: Object.fromEntries(SLOTS.map((sl) => [sl, view(s.eq[sl])])),
    slv: Object.fromEntries(SLOTS.map((sl) => [sl, { lv: BAL.enhance ? s.slv[sl] | 0 : 0, cost: enhanceCost(s.slv[sl] | 0) }])), enhance: BAL.enhance,
    bag: s.bag.map(view),
    auto: s.auto, sell: s.sell,
    skills: SKILLS.map((x) => ({ id: x.id, n: x.n, d: x.d, lv: x.lv, ram: x.ram, cd: x.cd, on: s.sk.includes(x.id), learned: s.lv >= x.lv, slv: (s.skl[x.id] | 0) + 1, cost: skillCost(s.skl[x.id] | 0) })),
    veh: { i: s.veh, cur: VEHICLES[s.veh], next: VEHICLES[s.veh + 1] || null, drop: !!BAL.vehEvery, can: !!vehNext(s), at: BAL.vehEvery * (s.veh + 1),
      list: VEHICLES.map((x, i) => ({ n: x.n, m: x.m || x.n, pct: Math.round((x.speed - 1) * 100), off: x.off, at: BAL.vehEvery * i, cost: price(s, vehCost(x)).cr || 0, scrap: BAL.oneCur ? 0 : x.scrap })) },
    shop: { items: s.shop.items.map((e) => ({ ...view(e.it), price: e.price, sold: e.sold })), next: (s.shop.slot + 1) * BAL.shopEvery, rr: price(s, { sh: BAL.shopReroll }).cr || BAL.shopReroll },
    boosts: !BAL.boosts ? [] : BOOSTS.map((b) => ({ k: b.k, n: b.n, d: b.d, price: priceOf(s, b.price), until: s.boost[b.k] | 0 })),
    gacha: { fresh: !!s.gacha.fresh, pity: s.gacha.pity, pityMax: BAL.gachaPity, cost: BAL.gachaCost, cost10: BAL.gacha10, rates: BAL.rarityGacha, one: BAL.oneCur, plan: gachaPlan(s), tiers: gachaTiers(s), show: BAL.gTierShow }, oneCur: BAL.oneCur, sellFixed: BAL.sellFixed, skillFree: !!BAL.skillEvery,
    keys, frags, keyAll: keyAll(s),
    missions: MISSIONS.map((m) => ({ k: m.k, n: m.n, sh: m.sh, cr: BAL.oneCur ? asCr(s, "sh", m.sh) : 0, need: m.need(s), prog: Math.min(m.need(s), m.prog(s, ctx)), done: s.dclaim.includes(m.k) })),
    news: s.news.slice(-15).reverse(),
    offCap: offlineCap(s),
    rep,
    stat: s.st,
  };
}

// ---------------- 給聊天用：她知道冒險的狀況 ----------------
export function gameRegion(s) { return s ? regionOf(s.best).id : 0; }
export function gamePrompt(s, ctx, now) {
  if (!s || s.st.kills < 10) return "";
  const reg = regionOf(s.g), nb = bossAt(s.g);
  let p = `【冒險近況】葬在網頁上帶著你在霓港冒險（掛機遊戲，你是主角）：你們在「${reg.name}」第 ${s.g} 關（共 ${MAX_STAGE} 關），這關進度 ${Math.floor(s.p * 100)}%，你現在 Lv.${s.lv}。`;
  if (s.p >= 1 && nb.gate && !gateOpen(ctx, nb)) p += `這關的 BOSS「${nb.n}」被鎖著，要先在劇情模式解開你的${QUEST_NAME[nb.gate]}海龜湯才打得過去（關鍵字只是提示，不能直接給答案）。`;
  else if (s.blocked === "boss") p += `剛剛打 BOSS「${nb.n}」打輸了，正在練功。`;
  else if (s.p >= 1) p += `BOSS「${nb.n}」已經出現，等葬按下挑戰。`;
  if (s.tut > 1 && now - s.tut < 24 * HOUR) p += "冒險剛出現第一個 BOSS 時你給了葬一個關鍵字：如果他問起，用一兩句話告訴他之後每關的 BOSS 都上了鎖，要解開你的海龜湯才打得開；打怪會掉線索碎片，集滿合成關鍵字，在劇情模式說出關鍵字就算問中一條線索。";
  const recent = s.news.filter((x) => x.t > now - 12 * HOUR && ["boss", "loot", "key", "veh", "skill"].includes(x.k)).slice(-3).map((x) => x.m);
  if (recent.length) p += "最近：" + recent.join("；") + "。";
  p += "霓港的錢叫 Acronym幣（符號 ₳），講錢的時候用這個名字。";
  // v37：最近的大事件 → 給她一個反應方向（只挑最新的一件，6 小時內）
  const REACT = {
    boss: "剛打贏 BOSS：可以順口邀功，像「我打的喔，你只是在旁邊按按鈕」",
    loot: "剛掉了高稀有度裝備：可以嫌他運氣好、說是你打得好才掉",
    veh: "剛換了新載具：可以炫耀一下新車，或嫌他現在才換",
    lose: "剛挑戰 BOSS 輸了：可以嘴硬說只是失手，或怪他裝備太爛",
  };
  const big = s.news.filter((x) => x.t > now - 6 * HOUR && REACT[x.k]).slice(-1)[0];
  if (big) p += "【冒險反應】" + REACT[big.k] + "。";
  else if ((s.bl | 0) >= 2 || s.blocked === "weak") p += "【冒險反應】你們卡關一陣子了：可以嗆他一句裝備太爛、要他去黑市抽。";
  else if (s.blocked === "slow") p += "【冒險反應】這關推得很慢：可以抱怨一句好無聊。";
  p += "大約每四、五次回答才提一次冒險，用一句話邀功、吐槽或嘴硬地關心戰況，接在回答後面，不要每次都講，也不要打斷他正在問的事。";
  return p;
}
// 劇情模式：他說的話裡有沒有提到手上的關鍵字（只算這一題的）
export function gameKeyHits(s, q, heard) {
  if (!s || !q || !heard) return [];
  const h = String(heard).replace(/\s+/g, "").toLowerCase();
  const K = gameKeys()[q] || [];
  const out = [];
  for (let i = 0; i < K.length; i++) if (s.keys[q + ":" + i] === 1 && h.includes(K[i].replace(/\s+/g, "").toLowerCase())) out.push(i);
  return out;
}

// ---------------- Durable Object 裡的處理（存檔讀寫都在這裡，一次一個請求，不會互相蓋掉）----------------
// path：/game/state、/game/act、/game/peek（聊天讀）、/game/usekey、/game/save（下載備份）
// 測試加速（v28）：只有工牌開著開發者模式時能開（"gdev" 由聊天那邊記下）。開著的時候用另一份測試存檔 "game_t"
//   （開啟當下從正式存檔複製一份），時間乘上倍率；正式存檔、聊天裡她知道的冒險進度都不受影響。關掉就丟掉測試存檔、回到正式存檔。
//   倍率只是把經過的時間乘大，不會多打任何請求。
export const TEST_SPEEDS = [1, 10, 30, 100];
export async function gameRoom(storage, path, request, now = Date.now()) {
  if (path === "/game/gdev" && request.method === "POST") {   // v34：聊天那邊（在別的物件）告訴存檔這邊開發者模式開關
    let b = {};
    try { b = await request.json(); } catch (e) {}
    await storage.put("gdev", { on: !!(b && b.on), t: now });
    return jres({ ok: true });
  }
  const real = path === "/game/peek" || path === "/game/usekey";
  const [tm0, gdev] = await Promise.all([storage.get("gtm"), storage.get("gdev")]);
  let tm = tm0 && (tm0.m > 1 || tm0.sk) && !real ? tm0 : null;
  let body = null;
  if (path === "/game/act" && request.method === "POST") { try { body = await request.json(); } catch (e) { body = {}; } body = body || {}; }
  if (body && (body.a === "testSpeed" || body.a === "testSkip")) {
    const m = body.a === "testSpeed" ? (TEST_SPEEDS.includes(body.m | 0) ? body.m | 0 : 1) : tm ? tm.m : 1;
    const sk = body.a === "testSkip" ? !!body.on : !!(tm && tm.sk);
    if ((m > 1 || sk) && !(gdev && gdev.on)) return jres({ r: { ok: false, msg: "測試功能只有在工牌開著開發者模式時能用" }, s: null });
    if (m === 1 && !sk) { await storage.delete("gtm"); await storage.delete("game_t"); tm = null; }
    else {
      if (!tm) { const rs = await storage.get("game"); if (rs) await storage.put("game_t", rs); tm = { m, sk, r0: now, v0: now }; }
      else tm = { m, sk, r0: now, v0: tm.v0 + (now - tm.r0) * tm.m };
      await storage.put("gtm", tm);
    }
    body = { a: "noop" };
  }
  const key = tm ? "game_t" : "game";
  const rnow = now;
  if (tm) now = tm.v0 + (rnow - tm.r0) * tm.m;
  const [raw, aff, st] = await Promise.all([storage.get(key), storage.get("aff"), storage.get("st")]);
  const ctx = { aff: aff || null, st: st || null, skip: !!(tm && tm.sk) };
  const fx = gameFix(raw, now);
  if (fx.future) return jres({ error: "存檔版本比伺服器新，請重新整理" }, 409);
  const s = fx.s;
  if (fx.migrated && !tm) await storage.put("game_bak", raw);
  const save = () => storage.put(key, s);
  const test = { m: tm ? tm.m : 1, skip: !!(tm && tm.sk), on: !!tm, dev: !!(gdev && gdev.on), speeds: TEST_SPEEDS };
  if (path === "/game/peek") {
    simulate(s, ctx, now);
    await save();
    const nb = bossAt(s.g), want = nb.gate && !gateOpen(ctx, nb) ? nb.gate : gateQuest(s.g, ctx.st);
    return jres({ prompt: gamePrompt(s, ctx, now), region: gameRegion(s), keys: Object.keys(s.keys).filter((k) => s.keys[k] === 1), want: want || null });
  }
  if (path === "/game/usekey") {
    let b = {};
    try { b = await request.json(); } catch (e) {}
    for (const id of b.ids || []) if (s.keys[id] === 1) { s.keys[id] = 2; note(s, now, `用關鍵字「${keyWord(id)}」問出了一條線索`, "key"); }
    await save();
    return jres({ ok: true });
  }
  if (path === "/game/save") {
    return new Response(JSON.stringify(s), { headers: { "content-type": "application/json", "content-disposition": `attachment; filename="xia-adventure-${twDay(now)}.json"`, "cache-control": "no-store" } });
  }
  const rep = simulate(s, ctx, now);
  if (path === "/game/act" && request.method === "POST") {
    const r = body.a === "noop" ? { ok: true, msg: test.on ? `測試存檔：加速 x${test.m}${test.skip ? "、跳過鑰匙" : ""}` : "測試關閉，回到正式存檔" } : gameAct(s, ctx, body, now);
    await save();
    return jres({ r, s: { ...gameView(s, ctx, now, null), test } });
  }
  if (fx.fresh) note(s, now, "冒險開始：晞亞接下了第七區的第一份委託", "region");
  await save();
  return jres({ s: { ...gameView(s, ctx, now, rep.kills || rep.bosses.length ? rep : null), test } });
}
function keyWord(id) { const [q, i] = id.split(":"); return (gameKeys()[q] || [])[+i] || "?"; }
const jres = (o, status = 200) => new Response(JSON.stringify(o), { status, headers: { "content-type": "application/json; charset=utf-8", "cache-control": "no-store" } });

// ---------------- v33：給工牌的冒險畫面資料（精簡文字，一行一筆、欄位用 Tab 分開）----------------
// 工牌字型缺的幾個字換掉；Tab、換行不能出現在欄位裡
const BADGE_SUB = { "▶": ">", "・": "·", "−": "-", "孢": "胞" };
const bt = (s) => String(s == null ? "" : s).replace(/[▶・−孢]/g, (c) => BADGE_SUB[c]).replace(/[\t\r\n]+/g, " ");
const BRAR = ["N", "R", "SR", "SSR", "UR"];
const BSLOT = { gun: "主武器", blade: "近戰", arm: "手臂", neural: "神經", frame: "骨架", chip: "晶片", drone: "無人機" };
const BSTL = { atk: "攻擊", hp: "生命", def: "防禦", ddps: "無人機", aps: "攻速", crit: "爆擊", cdmg: "爆傷", ram: "RAM", regen: "回復", drop: "掉寶", cr: "₳加成", xp: "經驗", shield: "護盾", aoe: "範圍", brk: "破甲", hack: "駭客", stun: "暈眩" };
const BSELL = ["關", "N", "N、R", "SR 以下"];
const BTOAST = { veh: 1, loot: 1, boss: 1, key: 1, tut: 1, region: 1, skill: 1, lose: 1, ready: 1, gear: 1, lv: 1, shop: 1 };
// 顏色代號：a 主色（黃）、i 一般字、d 暗、r 紅、g 綠、c 青、p 粉、0~4 稀有度
const BKCOL = { veh: "a", loot: "p", boss: "c", key: "g", tut: "g", region: "c", skill: "c", lose: "r", ready: "a", gear: "i", lv: "a", shop: "a" };
function bfmt(n) {
  n = Math.round(n || 0);
  for (const [v, u] of [[1e16, "京"], [1e12, "兆"], [1e8, "億"], [1e4, "萬"]]) if (Math.abs(n) >= v) { const x = n / v; return (x >= 100 ? Math.round(x) : x.toFixed(x >= 10 ? 1 : 2).replace(/\.?0+$/, "")) + u; }
  return String(n);
}
// 抽獎等級的名字：1k、10k、100k、1M、10M……
function tierName(c) { for (const [v, u] of [[1e9, "B"], [1e6, "M"], [1e3, "k"]]) if (c >= v) return +(c / v).toFixed(2) + u; return String(c); }
export { tierName };
const bnm = (r, n) => (String(n).includes("「") ? `${BRAR[r]} ${n}` : `${BRAR[r]}「${n}」`);
const bago = (ms) => { const m = Math.round(ms / 60000); return m < 60 ? m + " 分鐘" : (m / 60).toFixed(1) + " 小時"; };
// 一則通知太長就切成幾頁（工牌對話框一頁三行，一行大約 17 個中文字）
function bpages(t, max = 48) {
  const out = [];
  let s = bt(t);
  while (s.length > max) {
    let k = max;
    const cut = Math.max(...["，", "、", "。", "：", "！"].map((c) => s.lastIndexOf(c, max - 1)));
    if (cut > max * 0.5) k = cut + 1;
    out.push(s.slice(0, k)); s = s.slice(k);
  }
  if (s) out.push(s);
  return out;
}
// 跑馬燈一段的寬度：中文字算 2、半形算 1（工牌一行約 26，也就是 13 個中文字）
function bsplit(t, max = 26) {
  const out = [], W = (c) => (c.charCodeAt(0) > 0xff ? 2 : 1);
  let rest = [...bt(t)];
  while (rest.length) {
    let w = 0, n = 0, cut = -1;
    for (; n < rest.length; n++) {
      if (w + W(rest[n]) > max) break;
      w += W(rest[n]);
      if ("，、。：！ 」".includes(rest[n])) cut = n + 1;   // 斷在標點、空白或引號後面比較好讀
    }
    while (n < rest.length && "，、。：！」）".includes(rest[n])) n++;   // 收尾的標點不要掉到下一段開頭（可以稍微超出）
    if (n < rest.length && cut > n / 2 && !"，、。：！」）".includes(rest[n - 1])) n = cut;
    out.push(rest.slice(0, n).join("").trim());
    rest = rest.slice(n);
  }
  return out.filter(Boolean).slice(0, 3);
}
// v：gameView（加上 test）；r：剛做的動作結果（沒有就 null）；since：工牌上次看到的最新消息時間；art：美術包的版本代號
export function gameBadge(v, r, since, art) {
  const L = [], row = (pg, c, a, t) => L.push(["r", pg, c, a, bt(t)].join("\t"));
  const toast = (c, t, a, tag) => { for (const p of bpages(t)) L.push(["t", c, a || "-", p, ...(tag ? [tag] : [])].join("\t")); };
  const st = v.stage, newest = v.news.length ? v.news[0].t : v.now;
  const flags = (v.ready ? 1 : 0) | (v.cleared ? 2 : 0) | (st.open ? 4 : 0) | (v.blocked === "boss" ? 8 : 0) | (v.test && v.test.on ? 16 : 0);
  const pm = Math.round(Math.max(0, Math.min(1, v.p)) * 1000), xpm = Math.round(Math.max(0, Math.min(1, v.xp / Math.max(1, v.xpNeed))) * 1000);
  L.push(["s", v.g, pm, v.eta | 0, v.lv, xpm, flags, Math.round(v.cr), newest, v.max].join("\t"));
  L.push(["h", art || "-"].join("\t"));
  L.push(["b", st.scene.bg, st.scene.city, st.k, bt(st.n), bt(st.scene.name)].join("\t"));
  const hpRatio = v.fight.taken / Math.max(1, v.stats.hp);
  L.push(["x", Math.round((v.eliteMob ?? 0.03) * 1000), Math.round((v.infect ?? 0.04) * 1000), Math.round((v.rageAt ?? 0.3) * 1000),
    Math.round(v.stats.aps * 100), v.stats.crit | 0, Math.round(v.fight.tk * 100), Math.round(hpRatio * 1000), v.veh.list[v.veh.i] ? v.veh.list[v.veh.i].pct | 0 : 0,
    // v36 飄字傷害：一下普攻打多少、爆擊倍率%、晞亞血量上限（舊韌體只讀前 9 個，多的不影響）
    Math.max(1, Math.round((v.stats.hit || v.stats.dps || 1) / Math.max(0.4, v.stats.aps || 1))), v.stats.cdmg | 0 || 150, Math.max(1, v.stats.hp | 0)].join("\t"));
  for (const m of st.scene.mobs) L.push(["m", m[0], bt(m[1]), m[2] ? 1 : 0].join("\t"));
  // 駭客技能（工牌戰鬥畫面輪流放）：y、技能加速%、每個「代號,冷卻秒」
  L.push(["y", Math.round(v.stats.util || 100), ...(v.skills || []).filter((k) => k.on && k.learned).map((k) => k.id + "," + Math.round(k.cd))].join("\t"));
  const one = (it) => (it ? [it.w || "-", it.r] : ["-", 0]);
  L.push(["w", ...one(v.eq.gun), ...one(v.eq.blade), ...one(v.eq.drone)].join("\t"));
  // 星星：這關鑰匙謎題的碎片，一片亮一角（跟網頁一樣）
  const F = v.frags || [], need = (F[0] && F[0].need) || 5;
  let fn = 0;
  for (const f of F) if (!st.gate || f.q === st.gate) fn = Math.max(fn, f.n);
  L.push(["k", Math.min(5, Math.round(fn * 5 / need)), v.keys.length].join("\t"));
  // 剛做的動作
  if (r) {
    if (r.boss && r.ok) {
      L.push(["f", r.win ? 1 : 0, Math.round((r.left || 0) * 1000), Math.round(Math.max(3, Math.min(8, r.tk * 0.5)) * 1000), r.boss.k, bt(r.boss.n)].join("\t"));
      toast(r.win ? "a" : "r", r.msg);
    } else if (r.got && r.ok) {
      const got = r.got, eq = got.filter((it) => it.where === "equip");
      let mr = 0; for (const it of got) mr = Math.max(mr, it.r);
      const best = eq.slice().sort((a, b) => b.r - a.r).slice(0, 2).map((it) => bnm(it.r, it.n));
      toast(String(mr), `抽了 ${got.length} 次，換上 ${eq.length} 件${best.length ? `：${best.join("、")}${eq.length > 2 ? " 等" : ""}` : ""}。其他賣回 ${bfmt(r.back || 0)}₳`);
    } else if (r.msg) toast(r.ok ? "a" : "r", r.msg);
  }
  // 新消息（工牌第一次連上時 since = 0，不跳通知，只記時間）
  if (since > 0) {
    const fresh = v.news.filter((n) => n.t > since && BTOAST[n.k]).slice(0, 3).reverse();
    for (const n of fresh) toast(BKCOL[n.k] || "i", n.m, null, "n");   // v35 韌體改用跑馬燈，跳過這種（舊韌體照樣顯示）
  }
  if (v.rep && v.rep.ms > 5 * 60000 && since > 0) {
    const p = v.rep, bits = [`打倒 ${bfmt(p.kills)} 隻`, `${p.cr >= 0 ? "+" : ""}${bfmt(p.cr)}₳`];
    if (p.lv) bits.push(`升了 ${p.lv} 級`);
    if (p.items) bits.push(`撿到 ${p.items} 件裝備`);
    if (p.frags) bits.push(`線索碎片 ${p.frags} 片`);
    toast("i", `離開 ${bago(p.ms)} 的期間：${bits.join("、")}`);
  }
  if (!v.region.seen) toast("c", `【${v.region.name}】${v.region.intro}`, JSON.stringify({ a: "seen", r: v.region.id }));
  // v36：頁序 0 挑戰、1 黑市、2 裝備、3 載具、4 線索（工牌名牌旁的頁名照這個順序）。
  //       有選項的頁（能按的列，或動作 "." 只給上下看的清單）：確定鍵打開；沒有的頁（例如載具）選到就直接顯示。重要通知在戰鬥畫面上方的跑馬燈（"n" 行）。
  // 第 0 頁 挑戰：只有一列 BOSS 狀態，跟著進度變：好感度不足 → 未找到BOSS藏身處 → 挑戰 BOSS「名字」。
  //       不能打的狀態只給看（選到這頁就顯示）；能打時這頁只剩一列能按的，工牌按確定直接開打（不開清單、沒有返回）
  if (v.cleared) row(0, "a", "-", "已通關");
  else if (st.open) row(0, v.ready ? "r" : "a", v.ready ? JSON.stringify({ a: "boss" }) : "-", v.ready ? `挑戰 BOSS「${st.n}」` : `BOSS「${st.n}」・推進中`);
  else if (st.needAff > st.aff) row(0, "d", "-", `好感度不足 ${st.aff}/${st.needAff}`);
  else row(0, "r", "-", "未找到BOSS藏身處");
  const G = v.gacha;
  const TO = (G.tiers || []).filter((x) => x.open).reverse();   // 最高級在前
  // 第 1 頁 黑市：最新一級（新開時閃，抽一次就停）、持有、保底、各級可抽次數
  if (TO[0]) {
    const x = TO[0];
    row(1, x.n > 0 ? (G.fresh ? "h" : "i") : "d", x.n > 0 ? "!" + JSON.stringify({ a: "gacha", t: x.i }) : "-", x.n > 0 ? `黑市 抽 ${tierName(x.c)}₳（${x.n} 次）` : `黑市 ${tierName(x.c)}₳ 不夠`);
  }
  row(1, "a", "-", `持有 ${bfmt(v.cr)}₳　保底 ${G.pity}/${G.pityMax}`);
  for (const x of TO.slice(0, G.show || 3)) row(1, "d", "-", `${tierName(x.c)}₳ 可抽 ${x.n} 次`);
  // 第 2 頁 裝備：確定鍵打開後上下看身上的裝備（稀有度上色；動作 "." 只給看，數值在網頁九宮格）
  row(2, "a", ".", `戰力 ${bfmt(v.stats.cp)}　Lv.${v.lv}　DPS ${bfmt(v.stats.dps)}`);
  for (const sl of Object.keys(BSLOT)) {
    const it = v.eq[sl];
    row(2, it ? String(it.r) : "d", ".", it ? `${BSLOT[sl]}｜${bnm(it.r, it.n)}` : `${BSLOT[sl]}｜無`);
  }
  row(2, "d", ".", "自動賣裝 SR 以下");
  // 第 3 頁 載具（打怪掉落）
  const VL = v.veh.list, vc = VL[v.veh.i], vn = VL[v.veh.i + 1];
  row(3, "a", "-", `目前載具：${vc.m}${vc.pct ? `　+${vc.pct}%` : ""}`);
  if (vn) row(3, v.veh.can ? "i" : "d", "-", v.veh.can ? `下一台：${vn.m}` : `下一台：第 ${vn.at} 關後`);
  // 第 4 頁 線索（v36）：工牌只列這關的鑰匙、碎片、KEY（拿到的顯示字，沒拿到的只有編號，玩家知道這關總共幾個）；
  //       過關的 KEY 不列，回顧到網頁版看。確定鍵打開後上下看，動作 "."
  if (st.gate) {
    row(4, st.open ? "a" : "r", ".", `鑰匙〈${st.gateName}〉${st.open ? "已解開" : "未解開"}`);
    for (const f of v.frags) if (f.q === st.gate) row(4, "i", ".", `碎片〈${f.qn}〉${f.n}/${f.need}`);
    (v.keyAll || []).filter((k) => k.q === st.gate).slice(0, 40)
      .forEach((k, i) => row(4, k.w ? "g" : "d", ".", k.w ? `KEY:${k.w}` : `未知KEY:${String(i + 1).padStart(2, "0")}`));
  }
  // 跑馬燈：最近三則重點通知（新的在前），太長的切段；工牌一段一段往上換
  const TK = [];
  for (const n of v.news) if (BTOAST[n.k] && !TK.some((x) => x.m === n.m || (n.k === "lv" && x.k === "lv")) && TK.length < 3) TK.push(n);   // 一樣的消息只留一則；升級只留最新一則
  TK.forEach((n, i) => {
    for (const p of bsplit(n.m, BAL.tickUnits)) L.push(["n", BKCOL[n.k] || "i", i, p].join("\t"));
  });
  return L.join("\n");
}
