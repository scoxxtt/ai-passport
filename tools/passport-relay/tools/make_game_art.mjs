// 冒險美術打包：讀 web/art/art.json（裡面的 "file" 寫圖檔名，圖放在 web/art/ 資料夾），
// 把圖變成內嵌資料，寫進 src/gameart.js。改了圖或 art.json 就在 tools/passport-relay 資料夾跑：node tools/make_game_art.mjs
// 圖都要是 PNG、背景透明。格式說明在 web/game.html 的「美術檔」那段註解，和企劃書的美術章節。
import fs from "node:fs";
import path from "node:path";
import { buildAuto } from "./make_hero_art.mjs";
import { buildBadgePack } from "./make_badge_pack.mjs";
const here = path.dirname(new URL(import.meta.url).pathname.replace(/^\/([A-Za-z]:)/, "$1"));
const ART = path.join(here, "..", "web", "art");
const OUT = path.join(here, "..", "src", "gameart.js");
const man = path.join(ART, "art.json");
// 先處理照固定檔名放的晞亞（web/art/hero/）和武器（web/art/weapon/）；art.json 有寫的同一項會蓋過自動的
console.log("處理 web/art/hero、weapon、enemy、drone …");
let auto;
try { auto = buildAuto(); } catch (e) { console.log("FAILED: " + e.message); console.log("圖沒有更新。照上面那行改好再跑一次。"); process.exit(1); }
const user = fs.existsSync(man) ? JSON.parse(fs.readFileSync(man, "utf8").replace(/^\uFEFF/, "")) : {};
const merge = (a, b) => { if (!b || typeof b !== "object" || Array.isArray(b)) return b === undefined ? a : b; const r = { ...(a && typeof a === "object" && !Array.isArray(a) ? a : {}) }; for (const [k, v] of Object.entries(b)) r[k] = merge(r[k], v); return r; };
const j = merge(auto, user);
if (!Object.keys(j).length) console.log("沒有任何圖：全部用程式畫的暫代圖");
let bytes = 0, n = 0;
const walk = (o) => {
  if (Array.isArray(o)) return o.map(walk);
  if (!o || typeof o !== "object") return o;
  const r = {};
  for (const [k, v] of Object.entries(o)) {
    if (k === "file") {
      const f = path.join(ART, v);
      if (!fs.existsSync(f)) throw new Error("找不到圖檔：" + v);
      const b = fs.readFileSync(f);
      if (b.readUInt32BE(0) !== 0x89504e47) throw new Error("不是 PNG：" + v);
      r.src = "data:image/png;base64," + b.toString("base64");
      r.w0 = b.readUInt32BE(16); r.h0 = b.readUInt32BE(20);
      bytes += b.length; n++;
    } else r[k] = walk(v);
  }
  return r;
};
const out = walk(j);
// v33：工牌用的美術包（同一份設定，轉成工牌直接能畫的格式），一起寫進 gameart.js，工牌進冒險時從伺服器下載
let pack = null;
try { pack = buildBadgePack(j, ART); } catch (e) { console.log("注意：工牌美術包沒做成（" + e.message + "），工牌會用程式畫的暫代圖"); }
const badge = pack && pack.count > 1 ? pack.buf : null;
fs.writeFileSync(OUT, "// 由 tools/make_game_art.mjs 從 web/art/art.json 和圖檔產生，請勿手改。\nexport const GAME_ART = " + JSON.stringify(out) + ";\n" +
  (badge ? "export const GAME_BADGE = \"" + badge.toString("base64") + "\";\nexport const GAME_BADGE_HASH = \"" + badge.readUInt32LE(8).toString(16).padStart(8, "0") + "\";\n" : ""));
console.log(`寫好了 src/gameart.js：${n} 張圖，${(bytes / 1024).toFixed(1)} KB`);
if (badge) console.log(`工牌美術包：${pack.count} 項，${(badge.length / 1024).toFixed(1)} KB（工牌上限 1024 KB）`);
if (badge && badge.length > 1024 * 1024) console.log("注意：工牌美術包超過 1 MB，工牌放不下，會用程式畫的暫代圖。請把圖縮小或減少顏色");
if (bytes > 1.5 * 1024 * 1024) console.log("注意：圖太大了（Worker 免費方案整包上限 3 MB），請把圖縮小或減少顏色");
