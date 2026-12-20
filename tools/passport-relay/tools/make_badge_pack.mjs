// v33：工牌冒險用的美術包（XAP1 格式）。由 tools/make_game_art.mjs 呼叫，不用單獨跑。
// 把網頁版用的同一份美術設定（art.json + 自動處理的圖）轉成工牌直接能畫的格式：
//   每張圖 = 調色盤（最多 255 色，RGB565，第 0 色透明）+ 每個像素 1 byte 的索引。
// 工牌把整包存在自己的快閃記憶體分割區（game），畫的時候直接從快閃記憶體讀，不佔 RAM。
// 格式（little-endian）：
//   檔頭 16 bytes：'XAP1'、u32 總長度、u32 CRC32（第 12 byte 到結尾）、u16 項目數、u16 版本
//   索引：項目數 × { char key[20]（補 0）, u32 位置 }，照 key 排序（工牌用二分搜尋找）
//   每一項：u16 寬、u16 高、u16 色數、u8 參數數、u8 保留、u16 調色盤[色數]、i16 參數[參數數]、u8 像素[寬×高]
// 參數的意思見下面各 build 函式的註解，工牌那邊在 main/adv_art.h 有對照。
import fs from "node:fs";
import path from "node:path";
import { readPngBuf, quantize } from "./make_hero_art.mjs";

export const NONE = -32768;          // 參數「沒有設定」
const KEYLEN = 20;
const FX_THEMES = ["virus", "bio", "rogue", "void", "volt"];

const crcT = new Int32Array(256).map((_, n) => { let c = n; for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1; return c; });
export const crc32 = (buf) => { let c = -1; for (const v of buf) c = crcT[(c ^ v) & 255] ^ (c >>> 8); return (c ^ -1) >>> 0; };
const rgb565 = (r, g, b) => ((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3);
// v36：NONE 本身要原樣留著（以前被夾成 -32767，工牌認不出「沒設定」，武器偏到畫面外、攻擊那列畫不出來）
const num = (v, d = NONE) => (v == null || v === "" || isNaN(+v) ? d : +v === NONE ? NONE : Math.max(-32767, Math.min(32767, Math.round(+v))));
const pt = (p) => (Array.isArray(p) ? [num(p[0], 0), num(p[1], 0)] : [NONE, NONE]);

// 圖 → { w, h, pal:[565…], pix:Uint8Array }（透明度 < 128 = 透明；超過 255 色才減色）
function indexed(img) {
  const map = new Map(), pal = [0], pix = new Uint8Array(img.w * img.h);
  let over = false;
  for (let i = 0; i < img.w * img.h; i++) {
    const o = i * 4;
    if (img.d[o + 3] < 128) continue;
    const c = rgb565(img.d[o], img.d[o + 1], img.d[o + 2]);
    let k = map.get(c);
    if (k == null) { if (pal.length >= 256) { over = true; break; } k = pal.length; pal.push(c); map.set(c, k); }
    pix[i] = k;
  }
  if (!over) return { w: img.w, h: img.h, pal, pix };
  const q = quantize({ w: img.w, h: img.h, d: Uint8ClampedArray.from(img.d, (v, i) => (i % 4 === 3 ? (v >= 128 ? 255 : 0) : v)) }, 256);
  return { w: img.w, h: img.h, pal: q.pal.map((c, i) => (i ? rgb565(c[0], c[1], c[2]) : 0)), pix: q.idx };
}

// 網頁版 eyeSpots 的同一套：圖上半部最亮的紅點（沒有紅的找青藍色的燈），最多兩個，回傳比例 ×1000
function eyeSpots(img) {
  const w = img.w, h = Math.ceil(img.h * 0.45), d = img.d;
  const pick = (test) => { const p = []; for (let i = 0; i < w * h; i++) { const o = i * 4; if (d[o + 3] > 0 && test(d[o], d[o + 1], d[o + 2])) p.push([i % w, Math.floor(i / w)]); } return p; };
  let pts = pick((r, g2, b2) => r >= 150 && r - g2 >= 60 && r - b2 >= 40);
  if (!pts.length) pts = pick((r, g2, b2) => r <= 140 && g2 >= 150 && b2 >= 170);
  const gs = [];
  for (const q of pts) { const gr = gs.find((G) => G.some((o) => Math.abs(o[0] - q[0]) <= 2 && Math.abs(o[1] - q[1]) <= 2)); gr ? gr.push(q) : gs.push([q]); }
  gs.sort((a, b) => b.length - a.length);
  const cen = (G) => [G.reduce((s2, o) => s2 + o[0], 0) / G.length / w, G.reduce((s2, o) => s2 + o[1], 0) / G.length / img.h];
  const out = gs.length ? [cen(gs[0])] : [];
  if (gs[1] && gs[1].length * 2 >= gs[0].length) { const e2 = cen(gs[1]); if (Math.abs(e2[0] - out[0][0]) * w > 2) out.push(e2); }
  return out.map((e) => [Math.round(e[0] * 1000), Math.round(e[1] * 1000)]);
}

export function buildBadgePack(j, artDir) {
  const items = new Map();   // key → { w, h, pal, pix, meta }
  const cache = new Map();
  const load = (def) => {
    if (!def || !def.file) return null;
    const f = path.join(artDir, def.file);
    if (!cache.has(f)) cache.set(f, fs.existsSync(f) ? readPngBuf(fs.readFileSync(f), def.file) : null);
    return cache.get(f);
  };
  const add = (key, img, meta = []) => {
    if (key.length >= KEYLEN) throw new Error("美術包代號太長：" + key);
    const it = img ? indexed(img) : { w: 0, h: 0, pal: [], pix: new Uint8Array(0) };
    if (meta.length > 255) throw new Error("參數太多：" + key);
    items.set(key, { ...it, meta: meta.map((v) => num(v, NONE)) });
  };
  const H = j.hero || {};
  const behind = (v) => (v == null ? -1 : v ? 1 : 0);
  // 晞亞的三套身體 h1 h2 h3（+ 前手那層 h1f…）
  // 參數：0 格寬 1 格高 2 auto(0/1) 3 flip 4 weaponBehind(-1/0/1)
  //       5 待機列 6 待機格數 7 攻擊列(NONE=沒有) 8 攻擊格數
  //       9~16 握把點 待機0 xy、待機1 xy、攻擊0 xy、攻擊1 xy
  //       17~24 前手點 同上（NONE = 沒有）
  //       25 weaponAngle 26~27 weaponOffset 28 rise 29 lean（NONE = 沒寫）
  //       30 受傷列 31 受傷格數 32 駭客列 33 駭客格數（NONE = 沒有，用待機列）
  //       34~35 受傷握把點 36~37 駭客握把點 38~39 手掌點 cast（NONE = 沒寫）
  for (const id of ["1", "2", "3"]) {
    const A = H[id], img = load(A);
    if (!A || !img) continue;
    const fw = num(A.fw, 64), fh = num(A.fh, 64), rows = A.rows || {};
    const ri = rows.idle || [0, 1], ra = rows.attack;
    const hp = (an, f) => { const L = (A.hand && (A.hand[an] || A.hand.idle)) || []; return pt(L[Math.min(f, L.length - 1)]); };
    const rw = (r) => (Array.isArray(r) ? [num(r[0], 0), num(r[1], 1)] : [NONE, 0]);
    const fp = (an, f) => { const L = A.fore && (A.fore[an] || A.fore.idle); return L ? pt(L[Math.min(f, L.length - 1)]) : [NONE, NONE]; };
    const auto = !!(A.rows && (A.auto || !A.rows.attack));
    add("h" + id, img, [fw, fh, auto ? 1 : 0, A.flip ? 1 : 0, behind(A.weaponBehind), ri[0], ri[1], ra ? ra[0] : NONE, ra ? ra[1] : 0,
      ...hp("idle", 0), ...hp("idle", 1), ...hp("attack", 0), ...hp("attack", 1),
      ...fp("idle", 0), ...fp("idle", 1), ...fp("attack", 0), ...fp("attack", 1),
      A.weaponAngle, ...(A.weaponOffset != null ? pt(A.weaponOffset) : [NONE, NONE]), A.rise, A.lean,
      ...rw(rows.hurt), ...rw(rows.special), ...hp("hurt", 0), ...hp("special", 0), ...pt(A.cast)]);
    const fr = A.front && load(A.front);
    if (fr) add("h" + id + "f", fr);
  }
  // 受傷擋格 hg（+ hgf）：0 格寬 1 格高 2 張數 3 flip 4 weaponBehind 5~16 每張 握把xy 指向xy（最多 3 張，NONE = 沒有）
  if (H.guard && load(H.guard)) {
    const G = H.guard, n = Math.min(3, num(G.n, 1)), meta = [num(G.fw, 80), num(G.fh, 80), n, G.flip ? 1 : 0, behind(G.weaponBehind)];
    for (let i = 0; i < 3; i++) { const h = G.hand && G.hand.hurt && G.hand.hurt[i], a = G.aim && G.aim[i]; meta.push(...pt(h), ...pt(a)); }
    add("hg", load(G), meta);
    if (G.front && load(G.front)) add("hgf", load(G.front));
  }
  // 駭客 hk：0 格寬 1 格高 2~3 手掌點 4 flip
  if (H.hack && load(H.hack)) add("hk", load(H.hack), [num(H.hack.fw, 80), num(H.hack.fh, 80), ...(H.hack.cast ? pt(H.hack.cast) : [62, 14]), H.hack.flip ? 1 : 0]);
  // 駭客 HUD hu：0 格寬 1 格高 2 張數 3~4 錨點 5 dx 6 dy 7 skewX×100 8 skewY×100 9 tint 10 左右翻（v34 預設翻）
  if (H.hud && load(H.hud)) {
    const U = H.hud, im = load(U);
    add("hu", im, [num(U.fw, im.w), num(U.fh, im.h), num(U.n, 1), ...(U.anchor ? pt(U.anchor) : [0, num(U.fh, im.h) >> 1]), num(U.dx, 2), num(U.dy, 0), Math.round((+U.skewX || 0) * 100), Math.round((+U.skewY || 0) * 100), U.tint ? 1 : 0, U.flip === false ? 0 : 1]);
  }
  // 武器 w_<外觀>：0~1 握把 2~3 槍口 4~5 前手（NONE）6 angle 7~8 offset 9 保留原色(1)/整把染色(0)
  for (const [k, W] of Object.entries(j.weapon || {})) {
    const im = load(W);
    if (!im) continue;
    add("w_" + k, im, [...(W.grip ? pt(W.grip) : [0, im.h - 1]), ...(W.muzzle ? pt(W.muzzle) : [im.w - 1, 0]), ...pt(W.fore), W.angle, ...(W.offset ? pt(W.offset) : [0, 0]), W.color ? 1 : 0]);
  }
  // 敵人 e_<代號>：0 自動找到的眼睛數 1~4 眼睛 xy（比例 ×1000）
  for (const [k, E] of Object.entries(j.enemy || {})) {
    const im = load(E);
    if (!im) continue;
    const ey = eyeSpots(im);
    add("e_" + k, im, [ey.length, ...(ey[0] || [NONE, NONE]), ...(ey[1] || [NONE, NONE])]);
  }
  // 敵人微調 f_<代號或代號_big>（沒圖）：0~1 offset 2 scale×100 3 眼睛數 4~7 眼睛 xy（比例 ×1000；大於 1 的是像素，工牌換算）
  for (const [k, F] of Object.entries(j.enemyFit || {})) {
    const ey = Array.isArray(F.eyes) ? F.eyes.slice(0, 2) : [];
    const e = ey.map((p) => (p[0] <= 1 && p[1] <= 1 ? [Math.round(p[0] * 1000), Math.round(p[1] * 1000)] : [Math.round(p[0]), Math.round(p[1]) + 20000]));
    add("f_" + k, null, [...(F.offset ? pt(F.offset) : [0, 0]), +F.scale > 0 ? Math.round(+F.scale * 100) : 100, e.length, ...(e[0] || [NONE, NONE]), ...(e[1] || [NONE, NONE])]);
  }
  // 場景背景 bg<區>（v34）：120×112，整張不透明
  for (const [k, B] of Object.entries(j.bg || {})) { const im = load(B); if (im && /^\d$/.test(k)) add("bg" + k, im); }
  // 無人機 d_<外觀>
  for (const [k, D] of Object.entries(j.dronePic || {})) { const im = load(D); if (im) add("d_" + k, im); }
  // 全域設定 cfg：0 weaponAngle 1~2 weaponOffset 3 weaponBehind 4 無人機開(1)/關(0) 5~6 無人機位移
  //   7 換色開關 8 loop2 9 elite 10 infect 11 特效開關（位元：1 elite 2 boss 4 eyes 8 rage 16 infect 32 area）
  //   12~21 每區特效主題（0 virus 1 bio 2 rogue 3 void 4 volt）
  const RC = j.recolor === false ? null : Object.assign({ loop2: 150, elite: 40, infect: 90 }, j.recolor || {});
  const F = j.fx === false ? {} : Object.assign({ elite: true, boss: true, eyes: true, rage: true, infect: true, area: true }, j.fx || {});
  const fxm = ["elite", "boss", "eyes", "rage", "infect", "area"].reduce((m, k, i) => m | (F[k] ? 1 << i : 0), 0);
  const TH = Array.isArray(j.fxTheme) && j.fxTheme.length ? j.fxTheme : ["virus", "virus", "void", "bio", "rogue", "bio", "void", "bio", "volt", "rogue"];
  add("cfg", null, [j.weaponAngle, ...(j.weaponOffset != null ? pt(j.weaponOffset) : [0, 0]), behind(j.weaponBehind), j.drone === false ? 0 : 1, ...(Array.isArray(j.drone) ? pt(j.drone) : [0, 0]),
    RC ? 1 : 0, RC ? +RC.loop2 || 0 : 0, RC ? +RC.elite || 0 : 0, RC ? +RC.infect || 0 : 0, fxm,
    ...Array.from({ length: 10 }, (_, i) => Math.max(0, FX_THEMES.indexOf(TH[i % TH.length])))]);

  // ---- 寫成一包 ----
  const keys = [...items.keys()].sort((a, b) => (a < b ? -1 : a > b ? 1 : 0));   // 代號都是英數字，跟 C 的 strcmp 同順序
  const hdr = 16, idx = keys.length * (KEYLEN + 4);
  const blobs = keys.map((k) => {
    const it = items.get(k), np = it.pal.length, nm = it.meta.length;
    const b = Buffer.alloc(8 + np * 2 + nm * 2 + it.w * it.h);
    b.writeUInt16LE(it.w, 0); b.writeUInt16LE(it.h, 2); b.writeUInt16LE(np, 4); b[6] = nm;   // 色數最多 256，u8 放不下
    it.pal.forEach((c, i) => b.writeUInt16LE(c, 8 + i * 2));
    it.meta.forEach((v, i) => b.writeInt16LE(v, 8 + np * 2 + i * 2));
    Buffer.from(it.pix).copy(b, 8 + np * 2 + nm * 2);
    return b;
  });
  let off = hdr + idx;
  const offs = blobs.map((b) => { const o = off; off += (b.length + 3) & ~3; return o; });   // 每項 4 byte 對齊
  const out = Buffer.alloc(off);
  out.write("XAP1", 0, "ascii");
  out.writeUInt32LE(off, 4);
  out.writeUInt16LE(keys.length, 12); out.writeUInt16LE(1, 14);
  keys.forEach((k, i) => { out.write(k, hdr + i * (KEYLEN + 4), "ascii"); out.writeUInt32LE(offs[i], hdr + i * (KEYLEN + 4) + KEYLEN); });
  blobs.forEach((b, i) => b.copy(out, offs[i]));
  out.writeUInt32LE(crc32(out.subarray(12)), 8);
  return { buf: out, count: keys.length };
}
