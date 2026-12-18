// game.js —— 晞亞放置冒險「霓港夜行」（網頁版不刪檔公測）
//
// 玩法：晞亞自動往前打，每關 10 隻怪，每 10 關一隻 BOSS，每 30 關一個區域。
//   區域的最後一隻 BOSS 被海龜湯主線擋著：要先跟晞亞把那一章解開才能打。
//   打怪會掉裝備（比較強就自動換上）、信用點、零件、原始碼、霓晶，還有海龜湯的「線索碎片」。
//   碎片集滿 3 片合成一個「關鍵字」，在劇情模式跟她提到這個詞，就算問中那條線索。
//
// 存放：跟好感度、劇情進度同一個 Durable Object（名稱就是工牌 ID），key 是 "game"。
// 時間由伺服器算：每次打開都從上次的時間補算到現在（有離線上限），重新整理也刷不出別的結果（亂數種子存在存檔裡）。
//
// 不刪檔：存檔有版本號 v，改版時在 MIGRATIONS 加一個函式把舊存檔升級；遷移前會備份一份到 "game_bak"。
// 內容表（裝備、BOSS、技能）只能往後加、不能刪或換順序：存檔裡記的是編號。
import { Buffer } from "node:buffer";
import { GAME_KEYS } from "./gamekeys.js";

export const GAME_VER = 1;            // 存檔格式版本
const MIN = 60e3, HOUR = 3600e3;

// ---------------- 數值（平衡都在這裡調）----------------
export const BAL = {
  stageKills: 10,         // 一關幾隻
  bossLimit: 30,          // BOSS 戰限時（秒）
  pushKill: 8,            // 一隻怪要在幾秒內打倒，才會自動往下一關推（不然就在這關掛機）
  walk: 3,              // 走到下一隻怪要幾秒（載具會縮短）
  mobHp: 32, mobHpG: 1.17, mobHpL: 0,           // 怪物血量 = 32 × 1.17^(g-1)
  mobAtk: 7, mobAtkG: 1.14, mobAtkL: 0,           // 怪物攻擊 = 7 × 1.14^(g-1)
  bossHp: 5, bossAtk: 1.6, rbossHp: 9, rbossAtk: 2,   // BOSS 倍率（rboss = 區域 BOSS）
  gearG: 1.08, gearL: 0,                          // 裝備數值 × 1.08^(掉落關卡-1)：比怪物長得慢，差距靠強化補
  rare: [1, 1.4, 2, 3, 4.5],                      // N R SR SSR UR
  up: 1.05, upCost: 4000, upG: 1.12,              // 部位強化：每級 ×1.05（複利），花費 4000 × 1.12^等級（強化跟著部位，換裝不會浪費）
  lvMul: 0.01,                                    // 每一級角色等級 +1% 全能力（乘在最後）
  crKill: 5, crG: 1.10,                           // 信用點 = 5 × 1.10^(g-1)
  xpKill: 2,                                      // 經驗 = 2 + g/2
  drop: 0.02,             // 每隻掉裝機率
  fragDrop: 0.001,        // 每隻掉線索碎片機率（這區還有碎片可掉時）
  fragNeed: 3,
  codeDrop: 0.006,        // 原始碼
  shardDrop: 0.002,
  rarityMob: [70, 22, 6.5, 1.4, 0.1],
  rarityBoss: [0, 0, 70, 27, 3],
  rarityShop: [0, 55, 35, 9.5, 0.5],
  rarityGacha: [0, 58, 32, 8.5, 1.5],
  gachaCost: 10, gacha10: 90, gachaPity: 40,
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

// ---------------- 內容表（只能往後加）----------------
export const RARITY = ["N", "R", "SR", "SSR", "UR"];
export const REGIONS = [
  { id: 1, name: "第七區・霓虹下城", from: 1, to: 30, quest: "m1", side: ["s1", "s2"],
    intro: "第七區，霓虹比月亮亮的地方。跟緊一點，葬，這裡的人看到義體就會想拆。" },
  { id: 2, name: "灰燼港・沉沒碼頭", from: 31, to: 60, quest: "m2", side: ["s3", "s4"],
    intro: "碼頭的廣播還在響……別問，我只是覺得這首歌很吵而已。往前走。" },
  { id: 3, name: "白鷺塔・上城", from: 61, to: 90, quest: "m3", side: ["s5"],
    intro: "上城。乾淨到讓人不舒服。白鷺的保全會掃描一切，你最好別亂碰東西。" },
  { id: 4, name: "深網・無盡層", from: 91, to: 1e9, quest: null, side: [],
    intro: "這裡沒有盡頭。……反正我也沒打算停下來，你要跟就跟。" },
];
export const regionOf = (g) => REGIONS.find((r) => g >= r.from && g <= r.to) || REGIONS[REGIONS.length - 1];

export const MOBS = [   // 每區四種，用同一組圖換色
  ["街頭混混", "偵察無人機", "改造野狗", "保全機器人"],
  ["走私打手", "海鷗偵察機", "鏽牙鬣狗", "碼頭裝卸機"],
  ["白鷺保全", "監控蜂群", "實驗獵犬", "鎮暴機兵"],
  ["殘響程式", "幽靈無人機", "資料野獸", "防火牆守衛"],
];
export const MOB_KIND = ["punk", "drone", "dog", "bot"];
export const BOSSES = {
  10: { n: "義體幫老大・鐵牙", k: "brute", line: "就你們兩個？我的手臂比你們整條命還貴。" },
  20: { n: "失控清潔機 M-4", k: "cleaner", line: "偵測到垃圾。開始清除。" },
  30: { n: "黑診所主刀・縫合者", k: "surgeon", line: "811……我記得這個編號。", gate: "m1" },
  40: { n: "走私船長・鹽眼", k: "captain", line: "這片海的東西，全都是我的貨。" },
  50: { n: "潮汐蟹型機兵", k: "crab", line: "（金屬摩擦的聲音越來越近）" },
  60: { n: "變電所的雷鬼", k: "volt", line: "這首歌……給我停下來！", gate: "m2" },
  70: { n: "白鷺保全隊長・霜", k: "guard", line: "未登錄的個體。依規定，回收。" },
  80: { n: "鏡面複製體", k: "mirror", line: "妳以為，妳才是真的那一個？" },
  90: { n: "同步失控機甲「白夜」", k: "mech", line: "（駕駛艙裡沒有人，同步率卻是百分之百）", gate: "m3" },
};
export function bossAt(g) {
  if (g % 10) return null;
  if (BOSSES[g]) return { g, ...BOSSES[g], region: g % 30 === 0 && g <= 90 };
  return { g, n: `深網守門程式 #${(g - 90) / 10}`, k: ["brute", "cleaner", "surgeon", "captain", "crab", "volt", "guard", "mirror", "mech"][((g - 90) / 10 - 1) % 9], line: "存取遭拒。", region: g % 50 === 0 };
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
export const VEHICLES = [
  { n: "步行", speed: 1, off: 8, cost: 0, scrap: 0 },
  { n: "電動滑板", speed: 1.25, off: 10, cost: 2000, scrap: 30 },
  { n: "二手機車「老鼠」", speed: 1.5, off: 12, cost: 5e4, scrap: 300 },
  { n: "改裝重機「赤狐」", speed: 1.9, off: 16, cost: 2e6, scrap: 1500, cr: 0.05 },
  { n: "懸浮機車「夜鷺」", speed: 2.4, off: 20, cost: 1e8, scrap: 5000, cr: 0.1 },
  { n: "武裝浮空艇「霓港號」", speed: 3, off: 24, cost: 5e9, scrap: 15000, cr: 0.2, drop: 0.1 },
];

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
const QUEST_NAME = { m1: "主線第一章", m2: "主線第二章", m3: "主線第三章", s1: "支線 1", s2: "支線 2", s3: "支線 3", s4: "支線 4", s5: "支線 5" };
// 這條線索怎麼拿：主線最後兩條只有 BOSS 掉，其他靠碎片
function bossClue(g) {
  const r = REGIONS.find((x) => x.quest && (g === x.to - 20 || g === x.to - 10));
  if (!r) return null;
  const n = gameKeys()[r.quest].length;
  return { q: r.quest, i: g === r.to - 20 ? n - 2 : n - 1 };
}
function fragPool(r) {
  const K = gameKeys(), out = [];
  if (r.quest) for (let i = 0; i < K[r.quest].length - 2; i++) out.push(r.quest + ":" + i);
  for (const q of r.side) for (let i = 0; i < K[q].length; i++) out.push(q + ":" + i);
  return out;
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
    g: 1, k: 0, best: 1, push: true, hold: false, blocked: "", bossAt: 0,   // hold = 玩家要求停在這關掛機
    lv: 1, xp: 0,
    cr: 0, sh: 30, scrap: 0, code: 0,
    eq: {}, slv: {}, bag: [], nid: 1,   // 身上的裝備、各部位強化等級、背包（沒有上限）
    auto: true, sell: 2,           // 自動換裝；自動賣掉比身上弱的：0 關、1 N、2 N+R、3 SR 以下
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
  // 1: (s) => { s.newField = 0; },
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
  s.g = Math.max(1, s.g | 0); s.best = Math.max(s.g, s.best | 0); s.lv = Math.max(1, s.lv | 0);
  s.veh = cap(s.veh | 0, 0, VEHICLES.length - 1);
  s.bag = (Array.isArray(s.bag) ? s.bag : []).filter((x) => x && KINDS[x.k] && x.id);
  for (const sl of SLOTS) if (s.eq[sl] && !KINDS[s.eq[sl].k]) delete s.eq[sl];
  s.sk = s.sk.filter((id) => SKILLS.some((x) => x.id === id)).slice(0, SKILL_SLOTS);
  if (!Array.isArray(s.news)) s.news = [];
  return { s, migrated, fresh: false };
}

// ---------------- 數值計算 ----------------
const gearMul = (it) => scaleG(it.ilv, 1, BAL.gearG, BAL.gearL) * BAL.rare[it.r];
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
    const o = itemStats(it), um = Math.pow(BAL.up, s.slv[sl] | 0);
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

export function mobAt(g, boss = null) {
  const hp = scaleG(g, BAL.mobHp, BAL.mobHpG, BAL.mobHpL), atk = scaleG(g, BAL.mobAtk, BAL.mobAtkG, BAL.mobAtkL);
  if (!boss) return { hp, atk, ref: atk };
  const r = boss.region;
  return { hp: hp * (r ? BAL.rbossHp : BAL.bossHp), atk: atk * (r ? BAL.rbossAtk : BAL.bossAtk), ref: atk };
}
// 一場戰鬥：多久打倒、會不會先倒下
export function fight(P, m, isBoss) {
  const hp = isBoss ? m.hp : m.hp * (1 - (P.exec || 0));
  const tk = hp / Math.max(0.01, P.dps * (isBoss ? 1 + P.brk : 1 + P.aoe));   // 範圍：雜魚清得快；破甲：BOSS 打得痛
  const red = P.def / (P.def + 40 * m.ref / BAL.mobAtk);   // 防禦減傷：跟怪物等級比
  const inc = Math.max(0, m.atk * (1 - red) * (1 - P.stun) - P.shieldPs);
  const taken = inc * tk;
  const win = taken < P.hp && (!isBoss || tk <= BAL.bossLimit);
  return { tk, taken, win, inc };
}

// ---------------- 掉寶 ----------------
function makeItem(s, ilv, rarityW, slot = null) {
  const pool = slot ? KINDS.map((k, i) => (k.s === slot ? i : -1)).filter((i) => i >= 0) : KINDS.map((_, i) => i);
  const k = pool[Math.floor(rnd(s) * pool.length)];
  return { id: s.nid++, k, r: pickW(s, rarityW), ilv: Math.max(1, ilv) };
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
function gainItem(s, it, now, why) {
  const sl = KINDS[it.k].s, cur = s.eq[sl];
  const better = !cur || itemCp(s, it, sl) > stats(s).cp;
  if (it.r >= 3) note(s, now, `${why}獲得 ${RARITY[it.r]}「${KINDS[it.k].n}」`, "loot");
  if (s.auto && better) {
    s.eq[sl] = it;
    if (cur) stash(s, cur, now);
    return "equip";
  }
  stash(s, it, now);
  return "bag";
}
function stash(s, it, now) {
  if (sellable(s, it)) { const v = sellValue(it); s.cr += v.cr; s.scrap += v.scrap; return; }
  s.bag.push(it);
  if (s.bag.length > BAL.bagSoft) {   // 自動整理：關卡等級最低的先賣（低 30 關的裝備大約只剩 1/10 強），上鎖和 UR 不動
    const pw = (x) => x.ilv + x.r * 5;
    const cand = s.bag.filter((x) => !x.lock && x.r < 4).sort((a, b) => pw(a) - pw(b));
    const drop = new Set(cand.slice(0, s.bag.length - BAL.bagSoft + 50).map((x) => x.id));
    s.bag = s.bag.filter((x) => { if (!drop.has(x.id)) return true; const v = sellValue(x); s.cr += v.cr; s.scrap += v.scrap; return false; });
  }
}
// 碎片：這一區還沒拿到的線索（聊天已經問出來的、已經合成的都跳過）
function fragGain(s, st, r, now) {
  const have = (q, i) => (st && st.clues && (st.clues[q] || []).includes(i)) || (st && st.solved && st.solved.includes(q)) || s.keys[q + ":" + i];
  const pool = fragPool(r).filter((id) => { const [q, i] = id.split(":"); return !have(q, +i); });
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
  for (const x of BOOSTS) if ((s.boost[x.k] | 0) > t) b[x.k] = x.mul;
  return b;
}
function gateOpen(ctx, boss) {
  return !boss || !boss.gate || !!(ctx.st && ctx.st.solved && ctx.st.solved.includes(boss.gate));
}
export const offlineCap = (s) => VEHICLES[s.veh].off * HOUR;

export function simulate(s, ctx, now) {
  const rep = { from: s.last, ms: 0, kills: 0, cr: 0, xp: 0, lv: 0, items: 0, equips: 0, frags: 0, bosses: [], capped: false, g0: s.g };
  if (now <= s.last) return rep;
  let span = now - s.last;
  if (span > offlineCap(s)) { span = offlineCap(s); rep.capped = true; }
  let t = now - span;   // 模擬時鐘（毫秒）
  const end = now;
  const cr0 = s.cr, xp0 = s.st.kills;
  let genItems = 0, guard = 0;
  daily(s, t);
  while (t < end && guard++ < 5000) {
    const reg = regionOf(s.g);
    const buffs = buffsAt(s, ctx, t);
    const P = stats(s, buffs);
    const boss = bossAt(s.g);
    const walk = BAL.walk / VEHICLES[s.veh].speed;
    if (boss && s.k === 0) {
      // BOSS 關：門關著或還在冷卻就退回上一關掛機
      if (!gateOpen(ctx, boss)) { s.blocked = "gate"; s.g = Math.max(1, s.g - 1); s.k = 0; s.push = false; continue; }
      if (t < s.bossAt) { s.g = Math.max(1, s.g - 1); s.k = 0; s.push = false; continue; }
      const m = mobAt(s.g, boss), f = fight(P, m, true);
      const dur = Math.min(f.tk, BAL.bossLimit) + walk;
      t += dur * 1000;
      s.db++;
      if (f.win) {
        s.st.bosses++;
        const first = !s.bclr.includes(s.g);
        const crk = scaleG(s.g, BAL.crKill, BAL.crG, 0) * (1 + P.cr);
        const crG = Math.round(crk * (boss.region ? 40 : 15));
        s.cr += crG; s.code += boss.region ? 6 : 3;
        s.sh += first ? (boss.region ? 50 : 20) : 2;
        s.scrap += boss.region ? 40 : 15;
        if (first) {
          s.bclr.push(s.g);
          const bc = bossClue(s.g);
          if (bc && !(ctx.st && ctx.st.solved && ctx.st.solved.includes(bc.q))) giveKey(s, bc.q + ":" + bc.i, t);
          note(s, t, `打倒了 BOSS「${boss.n}」！`, "boss");
        }
        gainItem(s, makeItem(s, s.g, BAL.rarityBoss), t, "BOSS 掉落：");
        rep.bosses.push({ g: s.g, n: boss.n, win: true });
        s.g++; s.k = 0; s.blocked = ""; s.bossAt = 0;
        if (s.g > s.best) s.best = s.g;
        enterRegion(s, t);
      } else {
        s.bossAt = t + BAL.bossRetry;
        s.blocked = "boss";
        rep.bosses.push({ g: s.g, n: boss.n, win: false });
        if (!rep.bosses.some((b) => !b.win && b.g === s.g && b !== rep.bosses[rep.bosses.length - 1])) note(s, t, `挑戰「${boss.n}」失敗，先回去練一下`, "lose");
        s.g = Math.max(1, s.g - 1); s.k = 0; s.push = false;
      }
      continue;
    }
    // 一般關：一隻一隻打（同一關的一批一起算）
    const m = mobAt(s.g), f = fight(P, m, false);
    if (!f.win) {   // 打不贏：退一關
      if (s.g > 1) { s.g--; s.k = 0; s.blocked = "weak"; s.push = false; continue; }
    }
    const per = (f.tk + walk) * 1000;
    const canPush = f.win && f.tk <= BAL.pushKill;
    const nextBoss = bossAt(s.g + 1);
    const wantPush = canPush && !s.hold && (!nextBoss || (gateOpen(ctx, nextBoss) && t >= s.bossAt));
    // 這一批打幾隻：要推進就打到這關結束；掛機就一次算 20 分鐘（之後會重新檢查升級、換裝）
    let n = wantPush ? BAL.stageKills - s.k : Math.max(1, Math.floor(Math.min(end - t, 20 * MIN) / per));
    n = Math.max(1, Math.min(n, Math.floor((end - t) / per) || 1));
    if (t + per > end && !wantPush) break;
    t += n * per;
    const crk = scaleG(s.g, BAL.crKill, BAL.crG, 0) * (1 + P.cr);
    s.cr += Math.round(n * crk);
    gainXp(s, Math.round(n * (BAL.xpKill + s.g / 2) * (1 + P.xp)), t, rep);
    s.st.kills += n; s.dk += n; rep.kills += n;
    // 掉落
    const nd = binom(s, n, BAL.drop * (1 + P.drop));
    for (let i = 0; i < nd; i++) {
      const it = makeItem(s, s.g, BAL.rarityMob);
      if (genItems++ >= BAL.maxGenItems) { const v = sellValue(it); s.cr += v.cr; s.scrap += v.scrap; continue; }
      if (gainItem(s, it, t, "") === "equip") rep.equips++;
      rep.items++;
    }
    const nf = binom(s, n, BAL.fragDrop * (1 + P.drop * 0.5));
    for (let i = 0; i < nf; i++) if (fragGain(s, ctx.st, reg, t)) rep.frags++;
    s.code += binom(s, n, BAL.codeDrop);
    s.sh += binom(s, n, BAL.shardDrop);
    if (wantPush) {
      s.k += n;
      if (s.k >= BAL.stageKills) { s.g++; s.k = 0; s.blocked = ""; if (s.g > s.best) s.best = s.g; enterRegion(s, t); }
    } else {
      s.k = 0;
      s.blocked = !f.win || !canPush ? (s.blocked === "weak" ? "weak" : "slow")
        : nextBoss && !gateOpen(ctx, nextBoss) ? "gate"
        : nextBoss && t < s.bossAt ? "boss" : "";
      // 掛機時看能不能再往前推（BOSS 冷卻結束、變強了）
      if (canPush && nextBoss && t >= s.bossAt && gateOpen(ctx, nextBoss)) s.push = true;
    }
    if (twDay(t) !== s.day) daily(s, t);
  }
  rep.ms = span;
  rep.cr = s.cr - cr0;
  s.st.play += span;
  s.last = now;
  return rep;
}
function gainXp(s, xp, t, rep) {
  s.xp += xp;
  rep.xp += xp;
  while (s.xp >= xpNeed(s.lv)) {
    s.xp -= xpNeed(s.lv); s.lv++; rep.lv++;
    const sk = SKILLS.find((x) => x.lv === s.lv);
    if (sk) {
      note(s, t, `學會了駭客程式「${sk.n}」`, "skill");
      if (s.sk.length < SKILL_SLOTS) s.sk.push(sk.id);
    }
  }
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
const priceOf = (s, base) => Math.round(base * scaleG(s.best, 1, BAL.crG, 0) * 10);
function shopRoll(s, now, force = false) {
  const slot = Math.floor(now / BAL.shopEvery);
  if (!force && s.shop.slot === slot && s.shop.items.length) return;
  s.shop.slot = slot;
  if (!force) s.shop.rr = 0;
  s.shop.items = [];
  for (let i = 0; i < 4; i++) {
    const it = makeItem(s, s.best, BAL.rarityShop);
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
      s.cr += cr; s.scrap += sc;
      return { ok: n > 0, msg: n ? `賣掉 ${n} 件，得到 ${cr} 信用點、${sc} 零件` : "沒有可以賣的" };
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
    case "sellMode": s.sell = cap(a.m | 0, 0, 3); return { ok: true, msg: "自動賣出：" + ["關", "N", "N、R", "SR 以下"][s.sell] };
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
      const sl = SLOTS.includes(a.slot) ? a.slot : null;
      if (!sl) return fail("沒有這個部位");
      let n = 0;
      for (let i = 0; i < (a.n === 10 ? 10 : 1); i++) {
        const c = enhanceCost(s.slv[sl] | 0);
        if (s.cr < c.cr || s.scrap < c.scrap) { if (!n) return fail(`需要 ${c.cr} 信用點、${c.scrap} 零件`); break; }
        s.cr -= c.cr; s.scrap -= c.scrap; s.slv[sl] = (s.slv[sl] | 0) + 1; n++;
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
      const lv = s.skl[sk.id] | 0, c = skillCost(lv);
      if (s.code < c.code || s.cr < c.cr) return fail(`需要 ${c.code} 原始碼、${c.cr} 信用點`);
      s.code -= c.code; s.cr -= c.cr; s.skl[sk.id] = lv + 1;
      return { ok: true, msg: `「${sk.n}」升到 Lv.${lv + 2}` };
    }
    case "vehicle": {
      const nx = VEHICLES[s.veh + 1];
      if (!nx) return fail("已經是最好的載具了");
      if (s.cr < nx.cost || s.scrap < nx.scrap) return fail(`需要 ${nx.cost} 信用點、${nx.scrap} 零件`);
      s.cr -= nx.cost; s.scrap -= nx.scrap; s.veh++;
      note(s, now, `換了新載具「${nx.n}」`, "veh");
      return { ok: true, msg: `換成「${nx.n}」` };
    }
    case "shopBuy": {
      shopRoll(s, now);
      const e = s.shop.items[a.i | 0];
      if (!e || e.sold) return fail("賣完了");
      if (s.cr < e.price) return fail("信用點不夠");
      s.cr -= e.price; e.sold = true;
      const it = { ...e.it, id: s.nid++ };
      gainItem(s, it, now, "商店：");
      return { ok: true, msg: `買了「${KINDS[it.k].n}」` };
    }
    case "shopReroll": {
      if (s.sh < BAL.shopReroll) return fail(`需要 ${BAL.shopReroll} 霓晶`);
      s.sh -= BAL.shopReroll; s.shop.rr++;
      shopRoll(s, now, true);
      return { ok: true, msg: "商店換了一批貨" };
    }
    case "boost": {
      const b = BOOSTS.find((x) => x.k === a.k);
      if (!b) return fail("沒有這個");
      const price = priceOf(s, b.price);
      if (s.cr < price) return fail("信用點不夠");
      s.cr -= price;
      s.boost[b.k] = Math.max(now, s.boost[b.k] | 0) + b.dur;
      return { ok: true, msg: `用了「${b.n}」` };
    }
    case "gacha": {
      const n = a.n === 10 ? 10 : 1, cost = n === 10 ? BAL.gacha10 : BAL.gachaCost;
      if (s.sh < cost) return fail(`需要 ${cost} 霓晶`);
      s.sh -= cost;
      const got = [];
      for (let i = 0; i < n; i++) {
        s.gacha.pity++; s.gacha.n++; s.st.pulls++;
        const it = makeItem(s, s.best, BAL.rarityGacha);
        if (s.gacha.pity >= BAL.gachaPity && it.r < 3) it.r = 3;
        if (it.r >= 3) { s.gacha.pity = 0; s.st.ssr++; }
        const where = gainItem(s, it, now, "黑市扭蛋：");
        got.push({ ...view(it), where });
      }
      return { ok: true, msg: `抽了 ${n} 次`, got };
    }
    case "push": s.push = true; s.hold = false; s.bossAt = 0; if (s.blocked === "boss") s.blocked = ""; return { ok: true, msg: "往前推進" };
    case "farm": s.hold = true; return { ok: true, msg: "停在這關掛機" };
    case "claim": {
      const m = MISSIONS.find((x) => x.k === a.k);
      if (!m || s.dclaim.includes(m.k)) return fail("已經領過了");
      if (m.prog(s, ctx) < m.need(s)) return fail("還沒完成");
      s.dclaim.push(m.k); s.sh += m.sh;
      return { ok: true, msg: `領到 ${m.sh} 霓晶` };
    }
    case "seen": if (!s.seen.includes(a.r | 0)) s.seen.push(a.r | 0); return { ok: true };
  }
  return fail("不認得的操作");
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
export function gameView(s, ctx, now, rep = null) {
  shopRoll(s, now);
  const buffs = buffsAt(s, ctx, now);
  const P = stats(s, buffs), boss = bossAt(s.g), reg = regionOf(s.g);
  const nb = boss || bossAt(Math.ceil(s.g / 10) * 10);
  const m = mobAt(s.g, boss && s.k === 0 ? boss : null);
  const f = fight(P, m, !!(boss && s.k === 0));
  const K = gameKeys();
  const keys = Object.keys(s.keys).map((id) => {
    const [q, i] = id.split(":");
    const found = ctx.st && ((ctx.st.clues && (ctx.st.clues[q] || []).includes(+i)) || (ctx.st.solved || []).includes(q));
    return { id, q, qn: QUEST_NAME[q], w: K[q][+i], used: s.keys[id] === 2 || found };
  });
  const frags = Object.entries(s.frag).map(([id, n]) => { const [q] = id.split(":"); return { id, q, qn: QUEST_NAME[q], n, need: BAL.fragNeed }; });
  const mobi = (s.g * 7 + s.k) % 4;
  return {
    v: s.v, now, g: s.g, k: s.k, need: BAL.stageKills, best: s.best, push: s.push, hold: s.hold, blocked: s.blocked, bossAt: s.bossAt,
    region: { id: reg.id, name: reg.name, intro: reg.intro, seen: s.seen.includes(reg.id), from: reg.from, to: reg.to },
    boss: boss && s.k === 0 ? { n: boss.n, k: boss.k, line: boss.line, region: boss.region, gate: boss.gate || null, open: gateOpen(ctx, boss) } : null,
    nextBoss: nb ? { g: nb.g, n: nb.n, k: nb.k, gate: nb.gate || null, gateName: nb.gate ? QUEST_NAME[nb.gate] : null, open: gateOpen(ctx, nb) } : null,
    mob: { n: MOBS[Math.min(3, reg.id - 1)][mobi], k: MOB_KIND[mobi], pal: reg.id - 1, hp: Math.round(m.hp), atk: Math.round(m.atk) },
    fight: { tk: +f.tk.toFixed(2), win: f.win, taken: Math.round(f.taken) },
    lv: s.lv, xp: s.xp, xpNeed: xpNeed(s.lv), cr: s.cr, sh: s.sh, scrap: s.scrap, code: s.code,
    stats: { atk: Math.round(P.atk), hp: Math.round(P.hp), def: Math.round(P.def), aps: +P.aps.toFixed(2), crit: Math.round(P.crit * 100), cdmg: Math.round(150 + P.cdmg * 100 - 50),
      dps: Math.round(P.dps), hit: Math.round(P.hitDps), sk: Math.round(P.skDps), dr: Math.round(P.ddps), ram: Math.round(P.ram), regen: +P.regen.toFixed(1), util: Math.round(P.util * 100),
      drop: Math.round(P.drop * 100), crb: Math.round(P.cr * 100), xpb: Math.round(P.xp * 100), cp: P.cp },
    buffs: { chat: Math.round((buffs.chat || 0) * 100), chatUntil: ctx.aff && ctx.aff.last ? ctx.aff.last + BAL.chatBuff : 0, boost: s.boost },
    eq: Object.fromEntries(SLOTS.map((sl) => [sl, view(s.eq[sl])])),
    slv: Object.fromEntries(SLOTS.map((sl) => [sl, { lv: s.slv[sl] | 0, cost: enhanceCost(s.slv[sl] | 0) }])),
    bag: s.bag.map(view),
    auto: s.auto, sell: s.sell,
    skills: SKILLS.map((x) => ({ id: x.id, n: x.n, d: x.d, lv: x.lv, ram: x.ram, cd: x.cd, on: s.sk.includes(x.id), learned: s.lv >= x.lv, slv: (s.skl[x.id] | 0) + 1, cost: skillCost(s.skl[x.id] | 0) })),
    veh: { i: s.veh, cur: VEHICLES[s.veh], next: VEHICLES[s.veh + 1] || null, list: VEHICLES.map((x) => x.n) },
    shop: { items: s.shop.items.map((e) => ({ ...view(e.it), price: e.price, sold: e.sold })), next: (s.shop.slot + 1) * BAL.shopEvery, rr: BAL.shopReroll },
    boosts: BOOSTS.map((b) => ({ k: b.k, n: b.n, d: b.d, price: priceOf(s, b.price), until: s.boost[b.k] | 0 })),
    gacha: { pity: s.gacha.pity, pityMax: BAL.gachaPity, cost: BAL.gachaCost, cost10: BAL.gacha10, rates: BAL.rarityGacha },
    keys, frags,
    missions: MISSIONS.map((m) => ({ k: m.k, n: m.n, sh: m.sh, need: m.need(s), prog: Math.min(m.need(s), m.prog(s, ctx)), done: s.dclaim.includes(m.k) })),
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
  const reg = regionOf(s.g), nb = bossAt(Math.ceil(s.g / 10) * 10);
  let p = `【冒險近況】葬在網頁上帶著你在霓港冒險（掛機遊戲，你是主角）：你們在「${reg.name}」第 ${s.g} 關（最遠到第 ${s.best} 關），你現在 Lv.${s.lv}。`;
  if (s.blocked === "gate" && nb && nb.gate) p += `前面的 BOSS「${nb.n}」被擋著，要先解開${QUEST_NAME[nb.gate]}的謎題才打得過去。`;
  else if (s.blocked === "boss" && nb) p += `剛剛打 BOSS「${nb.n}」打輸了，正在練功。`;
  const recent = s.news.filter((x) => x.t > now - 12 * HOUR && ["boss", "loot", "key", "veh", "skill"].includes(x.k)).slice(-3).map((x) => x.m);
  if (recent.length) p += "最近：" + recent.join("；") + "。";
  p += "大約每五次回答才提一次冒險，用一句話吐槽或嘴硬地關心戰況，不要每次都講，也不要打斷他正在問的事。";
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
export async function gameRoom(storage, path, request, now = Date.now()) {
  const [raw, aff, st] = await Promise.all([storage.get("game"), storage.get("aff"), storage.get("st")]);
  const ctx = { aff: aff || null, st: st || null };
  const fx = gameFix(raw, now);
  if (fx.future) return jres({ error: "存檔版本比伺服器新，請重新整理" }, 409);
  const s = fx.s;
  if (fx.migrated) await storage.put("game_bak", raw);
  const save = () => storage.put("game", s);
  if (path === "/game/peek") {
    simulate(s, ctx, now);
    await save();
    return jres({ prompt: gamePrompt(s, ctx, now), region: gameRegion(s), keys: Object.keys(s.keys).filter((k) => s.keys[k] === 1) });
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
    let a = {};
    try { a = await request.json(); } catch (e) {}
    const r = gameAct(s, ctx, a || {}, now);
    await save();
    return jres({ r, s: gameView(s, ctx, now, null) });
  }
  if (fx.fresh) note(s, now, "冒險開始：晞亞接下了第七區的第一份委託", "region");
  await save();
  return jres({ s: gameView(s, ctx, now, rep.kills || rep.bosses.length ? rep : null) });
}
function keyWord(id) { const [q, i] = id.split(":"); return (gameKeys()[q] || [])[+i] || "?"; }
const jres = (o, status = 200) => new Response(JSON.stringify(o), { status, headers: { "content-type": "application/json; charset=utf-8", "cache-control": "no-store" } });
