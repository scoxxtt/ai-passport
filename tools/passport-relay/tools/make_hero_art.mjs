// 晞亞和武器的圖：照固定檔名丟進資料夾，這支程式自動去背、縮小、減色、找標記點、排成動畫表。
// 不用手寫座標。由 tools/make_game_art.mjs 自動呼叫（也可以單獨跑：node tools/make_hero_art.mjs）。
// 規則寫在 web/art/README.txt 和企劃書第 8 節。只用 Node 內建功能，不用另外裝套件。
import fs from "node:fs";
import path from "node:path";
import zlib from "node:zlib";

const here = path.dirname(new URL(import.meta.url).pathname.replace(/^\/([A-Za-z]:)/, "$1"));
const ART = path.join(here, "..", "web", "art");
const HERO = path.join(ART, "hero"), WEAP = path.join(ART, "weapon"), OUT = path.join(ART, "build");
const ENEMY = path.join(ART, "enemy"), DRONE = path.join(ART, "drone"), BG = path.join(ART, "bg");
const FW = 80, FH = 80, FEET = 78;   // 一格 80×80，腳底在第 78 行
const say = (s) => console.log(s);
// art.json 裡跟打包有關的設定：weaponScale（武器整體放大倍數，預設 1）、weaponSize（單一武器的寬度，例如 { "pistol": 26 }）、
// weaponTint（"full" = 整把染成稀有度顏色；預設保留原色、外面描稀有度顏色的邊）、hudWidth（駭客 HUD 圖的寬度，預設 32）、heroColors（晞亞的圖最多幾色，預設 64）
const CFG = (() => { try { const f = path.join(ART, "art.json"); return fs.existsSync(f) ? JSON.parse(fs.readFileSync(f, "utf8").replace(/^\uFEFF/, "")) : {}; } catch (e) { return {}; } })();

// ---------- PNG 讀寫 ----------
function readPng(file) { return readPngBuf(fs.readFileSync(file), file); }
// v33：工牌美術包也用（讀 art.json 裡內嵌的圖），所以拆成讀 Buffer 的版本
export function readPngBuf(b, file = "圖") {
  if (b.length < 8 || b.readUInt32BE(0) !== 0x89504e47) throw new Error(`${path.basename(file)} 不是 PNG（要存成 .png，不能是 webp 或 jpg 改副檔名）`);
  let p = 8, w = 0, h = 0, depth = 8, type = 6, inter = 0, pal = null, trns = null;
  const idat = [];
  while (p < b.length) {
    const len = b.readUInt32BE(p), t = b.toString("ascii", p + 4, p + 8), d = b.subarray(p + 8, p + 8 + len);
    if (t === "IHDR") { w = d.readUInt32BE(0); h = d.readUInt32BE(4); depth = d[8]; type = d[9]; inter = d[12]; }
    else if (t === "PLTE") pal = d;
    else if (t === "tRNS") trns = d;
    else if (t === "IDAT") idat.push(d);
    else if (t === "IEND") break;
    p += 12 + len;
  }
  if (inter) throw new Error(`${path.basename(file)} 是「交錯式」PNG，請另存時取消交錯（interlace）`);
  const ch = { 0: 1, 2: 3, 3: 1, 4: 2, 6: 4 }[type];
  if (!ch) throw new Error(`${path.basename(file)} 的 PNG 格式不支援`);
  const bpp = Math.max(1, (ch * depth) >> 3), stride = (w * ch * depth + 7) >> 3;
  const raw = zlib.inflateSync(Buffer.concat(idat)), px = Buffer.alloc(stride * h);
  let prev = Buffer.alloc(stride);
  for (let y = 0; y < h; y++) {
    const f = raw[y * (stride + 1)], line = raw.subarray(y * (stride + 1) + 1, (y + 1) * (stride + 1)), out = px.subarray(y * stride, (y + 1) * stride);
    for (let x = 0; x < stride; x++) {
      const a = x >= bpp ? out[x - bpp] : 0, up = prev[x], c = x >= bpp ? prev[x - bpp] : 0;
      let v = line[x];
      if (f === 1) v += a; else if (f === 2) v += up; else if (f === 3) v += (a + up) >> 1;
      else if (f === 4) { const pp = a + up - c, pa = Math.abs(pp - a), pb = Math.abs(pp - up), pc = Math.abs(pp - c); v += pa <= pb && pa <= pc ? a : pb <= pc ? up : c; }
      out[x] = v & 255;
    }
    prev = out;
  }
  const img = { w, h, d: new Uint8ClampedArray(w * h * 4) };
  const sample = (y, i) => {   // 第 i 個樣本（已換成 0–255）
    if (depth === 8) return px[y * stride + i];
    if (depth === 16) return px[y * stride + i * 2];
    const per = 8 / depth, byte = px[y * stride + Math.floor(i / per)], sh = 8 - depth * (1 + (i % per));
    const v = (byte >> sh) & ((1 << depth) - 1);
    return type === 3 ? v : Math.round((v * 255) / ((1 << depth) - 1));
  };
  for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) {
    const o = (y * w + x) * 4;
    if (type === 3) { const i = sample(y, x); img.d[o] = pal[i * 3]; img.d[o + 1] = pal[i * 3 + 1]; img.d[o + 2] = pal[i * 3 + 2]; img.d[o + 3] = trns && i < trns.length ? trns[i] : 255; }
    else if (type === 0 || type === 4) { const g = sample(y, x * ch); img.d[o] = img.d[o + 1] = img.d[o + 2] = g; img.d[o + 3] = type === 4 ? sample(y, x * ch + 1) : 255; }
    else { img.d[o] = sample(y, x * ch); img.d[o + 1] = sample(y, x * ch + 1); img.d[o + 2] = sample(y, x * ch + 2); img.d[o + 3] = type === 6 ? sample(y, x * ch + 3) : 255; }
  }
  return img;
}
const crcT = new Int32Array(256).map((_, n) => { let c = n; for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1; return c; });
const crc = (buf) => { let c = -1; for (const v of buf) c = crcT[(c ^ v) & 255] ^ (c >>> 8); return (c ^ -1) >>> 0; };
const chunk = (t, d) => { const l = Buffer.alloc(4); l.writeUInt32BE(d.length); const td = Buffer.concat([Buffer.from(t, "ascii"), d]); const c = Buffer.alloc(4); c.writeUInt32BE(crc(td)); return Buffer.concat([l, td, c]); };
function exactPal(img, n) {   // 顏色本來就不超過 n-1 種（例如已經減過色的背景）：照原色，不再減一次
  const pal = [[0, 0, 0]], map = new Map(), idx = new Uint8Array(img.w * img.h);
  for (let i = 0; i < img.w * img.h; i++) {
    if (!img.d[i * 4 + 3]) continue;
    const k = (img.d[i * 4] << 16) | (img.d[i * 4 + 1] << 8) | img.d[i * 4 + 2];
    let j = map.get(k);
    if (j === undefined) { if (pal.length >= n) return null; j = pal.length; map.set(k, j); pal.push([img.d[i * 4], img.d[i * 4 + 1], img.d[i * 4 + 2]]); }
    idx[i] = j;
  }
  return { pal, idx };
}
function writePng(file, img, colors, exact) {   // 減成最多 colors 色、第 0 色透明的調色盤 PNG
  const { pal, idx } = (exact && exactPal(img, colors)) || quantize(img, colors);
  const hd = Buffer.alloc(13); hd.writeUInt32BE(img.w); hd.writeUInt32BE(img.h, 4); hd[8] = 8; hd[9] = 3;
  const raw = Buffer.alloc((img.w + 1) * img.h);
  for (let y = 0; y < img.h; y++) for (let x = 0; x < img.w; x++) raw[y * (img.w + 1) + 1 + x] = idx[y * img.w + x];
  const pl = Buffer.alloc(pal.length * 3); pal.forEach((c, i) => { pl[i * 3] = c[0]; pl[i * 3 + 1] = c[1]; pl[i * 3 + 2] = c[2]; });
  fs.writeFileSync(file, Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), chunk("IHDR", hd), chunk("PLTE", pl), chunk("tRNS", Buffer.from([0])), chunk("IDAT", zlib.deflateSync(raw, { level: 9 })), chunk("IEND", Buffer.alloc(0))]));
}
// 減色：先 median cut（挑「像素多 × 顏色跨度大」的那群切），再用 k-means 微調幾輪，讓每個顏色貼近原圖、頭髮的飽和色不會被平均成灰灰的；第 0 色留給透明
export function quantize(img, n) {
  const pts = [];
  for (let i = 0; i < img.w * img.h; i++) if (img.d[i * 4 + 3]) pts.push(i);
  let boxes = [pts];
  const span = (bx) => { let best = -1, bc = 0; for (let c = 0; c < 3; c++) { let lo = 255, hi = 0; for (const i of bx) { const v = img.d[i * 4 + c]; if (v < lo) lo = v; if (v > hi) hi = v; } if (hi - lo > best) { best = hi - lo; bc = c; } } return [best, bc]; };
  while (boxes.length < n - 1) {
    let bi = -1, bc = 0, br = 0;
    boxes.forEach((bx, k) => { if (bx.length < 2) return; const [r, c] = span(bx), sc = r * Math.sqrt(bx.length); if (r > 0 && sc > br) { br = sc; bi = k; bc = c; } });
    if (bi < 0) break;
    const bx = boxes[bi].sort((a, b) => img.d[a * 4 + bc] - img.d[b * 4 + bc]), m = bx.length >> 1;
    boxes.splice(bi, 1, bx.slice(0, m), bx.slice(m));
  }
  let cen = boxes.filter((b) => b.length).map((bx) => { const s = [0, 0, 0]; for (const i of bx) for (let c = 0; c < 3; c++) s[c] += img.d[i * 4 + c]; return s.map((v) => v / bx.length); });
  const near = (i) => { let bk = 0, bd = Infinity; for (let k = 0; k < cen.length; k++) { const c = cen[k], dr = img.d[i * 4] - c[0], dg = img.d[i * 4 + 1] - c[1], db = img.d[i * 4 + 2] - c[2], d = 2 * dr * dr + 4 * dg * dg + 3 * db * db; if (d < bd) { bd = d; bk = k; } } return bk; };
  const lab = new Int32Array(img.w * img.h);
  for (let it = 0; it < 6; it++) {
    const sum = cen.map(() => [0, 0, 0, 0]);
    for (const i of pts) { const k = (lab[i] = near(i)), q = sum[k]; q[0] += img.d[i * 4]; q[1] += img.d[i * 4 + 1]; q[2] += img.d[i * 4 + 2]; q[3]++; }
    cen = cen.map((c, k) => (sum[k][3] ? [sum[k][0] / sum[k][3], sum[k][1] / sum[k][3], sum[k][2] / sum[k][3]] : c));
  }
  const pal = [[0, 0, 0], ...cen.map((c) => c.map(Math.round))], idx = new Uint8Array(img.w * img.h);
  for (const i of pts) idx[i] = near(i) + 1;
  return { pal, idx };
}

// ---------- 圖的處理 ----------
const MARK = { grip: [255, 0, 255], fore: [0, 255, 0], cast: [0, 0, 255], muzzle: [255, 0, 0] };   // 洋紅 握把、綠 前手、藍 手掌、紅 槍口
const near = (d, o, c, tol) => Math.abs(d[o] - c[0]) <= tol && Math.abs(d[o + 1] - c[1]) <= tol && Math.abs(d[o + 2] - c[2]) <= tol && d[o + 3] > 200;
function removeBackground(img) {   // 背景不透明的話：從圖的四邊把跟邊框同色的底色去掉（例如白底）
  const { w, h, d } = img;
  let seeThrough = 0;
  for (let x = 0; x < w; x++) { if (d[x * 4 + 3] < 250) seeThrough++; if (d[((h - 1) * w + x) * 4 + 3] < 250) seeThrough++; }
  if (seeThrough > w / 2) return false;   // 已經是透明背景
  const bg = [d[0], d[1], d[2]], seen = new Uint8Array(w * h), st = [];
  const push = (x, y) => { const i = y * w + x; if (seen[i]) return; seen[i] = 1; const o = i * 4; if (Math.abs(d[o] - bg[0]) + Math.abs(d[o + 1] - bg[1]) + Math.abs(d[o + 2] - bg[2]) < 60) st.push(i); };
  for (let x = 0; x < w; x++) { push(x, 0); push(x, h - 1); }
  for (let y = 0; y < h; y++) { push(0, y); push(w - 1, y); }
  while (st.length) { const i = st.pop(), x = i % w, y = (i / w) | 0; d[i * 4 + 3] = 0; if (x) push(x - 1, y); if (x < w - 1) push(x + 1, y); if (y) push(x, y - 1); if (y < h - 1) push(x, y + 1); }
  return true;
}
function takeMarks(img, name) {   // 找出標記點（記中心位置），再把標記塗回周圍的顏色
  const { w, h, d } = img, found = {};
  for (const [k, c] of Object.entries(MARK)) {
    const hit = new Uint8Array(w * h); let n = 0;
    for (let i = 0; i < w * h; i++) if (near(d, i * 4, c, 24)) { hit[i] = 1; n++; }
    if (!n) continue;
    // 分成一塊一塊，取最大那一塊的中心（太小的雜點不算）
    const lab = new Int32Array(w * h).fill(-1), blobs = [];
    for (let i = 0; i < w * h; i++) if (hit[i] && lab[i] < 0) {
      const st = [i], px = []; lab[i] = blobs.length;
      while (st.length) { const j = st.pop(); px.push(j); const x = j % w, y = (j / w) | 0; for (const [dx, dy] of [[1, 0], [-1, 0], [0, 1], [0, -1]]) { const xx = x + dx, yy = y + dy; if (xx < 0 || yy < 0 || xx >= w || yy >= h) continue; const q = yy * w + xx; if (hit[q] && lab[q] < 0) { lab[q] = blobs.length; st.push(q); } } }
      blobs.push(px);
    }
    blobs.sort((a, b) => b.length - a.length);
    if (blobs[0].length < 4) continue;
    if (blobs.length > 1 && blobs[1].length >= 4) say(`  注意：${name} 有 ${blobs.length} 個${{ grip: "洋紅", fore: "綠", cast: "藍", muzzle: "紅" }[k]}色標記，用最大的那個`);
    let sx = 0, sy = 0; for (const j of blobs[0]) { sx += j % w; sy += (j / w) | 0; }
    found[k] = [sx / blobs[0].length, sy / blobs[0].length];
    for (const bl of blobs) if (bl.length >= 4) for (const j of bl) d[j * 4 + 3] = 1;   // 先標成「要補」
  }
  // 補色：要補的像素一圈一圈用旁邊的顏色填
  for (let pass = 0; pass < 60; pass++) {
    let left = 0;
    const nd = d.slice();
    for (let i = 0; i < w * h; i++) if (d[i * 4 + 3] === 1) {
      const x = i % w, y = (i / w) | 0; let s = [0, 0, 0, 0], n = 0, t = 0;
      for (const [dx, dy] of [[1, 0], [-1, 0], [0, 1], [0, -1]]) { const xx = x + dx, yy = y + dy; if (xx < 0 || yy < 0 || xx >= w || yy >= h) continue; const o = (yy * w + xx) * 4; if (d[o + 3] === 1) continue; if (d[o + 3] < 128) { t++; continue; } for (let c = 0; c < 4; c++) s[c] += d[o + c]; n++; }
      if (n) { for (let c = 0; c < 4; c++) nd[i * 4 + c] = s[c] / n; } else if (t) nd[i * 4 + 3] = 0; else left++;
    }
    d.set(nd);
    if (!left) break;
  }
  for (let i = 0; i < w * h; i++) if (d[i * 4 + 3] === 1) d[i * 4 + 3] = 0;
  return found;
}
function bbox(img, fromY = 0) {   // 不透明部分的範圍
  let x0 = img.w, y0 = img.h, x1 = -1, y1 = -1;
  for (let y = fromY; y < img.h; y++) for (let x = 0; x < img.w; x++) if (img.d[(y * img.w + x) * 4 + 3] >= 128) { if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y; }
  return x1 < 0 ? null : { x0, y0, x1, y1 };
}
function scale(img, s) {   // 面積平均縮小（顏色用不透明度加權），縮完透明度只留全有或全無
  const W = Math.max(1, Math.round(img.w * s)), H = Math.max(1, Math.round(img.h * s)), out = { w: W, h: H, d: new Uint8ClampedArray(W * H * 4) };
  for (let Y = 0; Y < H; Y++) for (let X = 0; X < W; X++) {
    const sx0 = X / s, sx1 = (X + 1) / s, sy0 = Y / s, sy1 = (Y + 1) / s;
    let r = 0, g = 0, b = 0, a = 0, n = 0;
    for (let y = Math.floor(sy0); y < Math.min(img.h, Math.ceil(sy1)); y++) for (let x = Math.floor(sx0); x < Math.min(img.w, Math.ceil(sx1)); x++) {
      const o = (y * img.w + x) * 4, al = img.d[o + 3]; r += img.d[o] * al; g += img.d[o + 1] * al; b += img.d[o + 2] * al; a += al; n++;
    }
    const o = (Y * W + X) * 4;
    if (n && a / n >= 110) { out.d[o] = r / a; out.d[o + 1] = g / a; out.d[o + 2] = b / a; out.d[o + 3] = 255; }
  }
  return out;
}
// 縮小後讓晞亞清楚一點、顏色亮一點：AI 圖縮成 80 格高時，細節和顏色會被平均成灰灰濁濁的中間色。
// 先做一次銳化（只看不透明的鄰居，不會把邊緣吃黑），再稍微拉高飽和度和對比。art.json 的 "heroVivid"：0 = 不處理，1 = 預設，2 = 更強
const VIV = Math.max(0, Math.min(2, CFG.heroVivid == null ? 1 : +CFG.heroVivid || 0));
function vivid(img) {
  if (!VIV) return img;
  const { w, h, d } = img, o = new Uint8ClampedArray(d), sharp = 0.6 * VIV, sat = 1 + 0.2 * VIV, con = 1 + 0.08 * VIV;
  for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) {
    const i = (y * w + x) * 4; if (d[i + 3] < 128) continue;
    let r = 0, g = 0, b = 0, n = 0;
    for (let yy = Math.max(0, y - 1); yy <= Math.min(h - 1, y + 1); yy++) for (let xx = Math.max(0, x - 1); xx <= Math.min(w - 1, x + 1); xx++) {
      const j = (yy * w + xx) * 4; if (d[j + 3] < 128) continue; r += d[j]; g += d[j + 1]; b += d[j + 2]; n++;
    }
    let c = [d[i] + sharp * (d[i] - r / n), d[i + 1] + sharp * (d[i + 1] - g / n), d[i + 2] + sharp * (d[i + 2] - b / n)];
    const L = 0.299 * c[0] + 0.587 * c[1] + 0.114 * c[2];
    c = c.map((v) => ((L + (v - L) * sat - 128) * con + 128) * (1 + 0.05 * VIV));   // 再亮 5%：補回掃描線吃掉的亮度
    o[i] = c[0]; o[i + 1] = c[1]; o[i + 2] = c[2];
  }
  return { w, h, d: o };
}
function blank(w, h) { return { w, h, d: new Uint8ClampedArray(w * h * 4) }; }
function paste(dst, src, dx, dy, clip) {   // clip = [x0, y0]：只貼進從那裡開始的一格 80×80
  for (let y = 0; y < src.h; y++) for (let x = 0; x < src.w; x++) {
    const X = x + dx, Y = y + dy; if (X < 0 || Y < 0 || X >= dst.w || Y >= dst.h) continue;
    if (clip && (X < clip[0] || Y < clip[1] || X >= clip[0] + FW || Y >= clip[1] + FH)) continue;
    const o = (y * src.w + x) * 4; if (src.d[o + 3] < 128) continue;
    dst.d.set(src.d.subarray(o, o + 4), (Y * dst.w + X) * 4);
  }
}
const CACHE = {};
function load(file, noMarks) {   // noMarks：敵人、無人機的圖沒有標記點，霓虹的洋紅、綠色要原樣留著
  if (CACHE[file]) return CACHE[file];
  const img = readPng(file), name = path.basename(file);
  removeBackground(img);
  const marks = noMarks ? {} : takeMarks(img, name);
  return (CACHE[file] = { img, marks, name });
}

// ---------- 晞亞 ----------
const SETS = { "1": "pistol", "2": "long", "3": "melee" };
const ANIMS = [["idle", 2], ["attack", 2]];
const f = (n) => path.join(HERO, n + ".png");
const has = (n) => fs.existsSync(f(n));
let heroScale = 0;
const HCOL = Math.max(4, Math.min(255, CFG.heroColors || 64));
function pickScale() {   // 所有晞亞的圖用同一個縮放：最高（最寬）的那張剛好塞進一格，換武器時她才不會忽大忽小
  let s = Infinity;
  const names = fs.readdirSync(HERO).filter((n) => /\.png$/i.test(n) && !/_front|hack_hud/.test(n));
  for (const n of names) { const b = bbox(load(path.join(HERO, n)).img); if (b) s = Math.min(s, (FEET - 2) / (b.y1 - b.y0 + 1), (FW - 4) / (b.x1 - b.x0 + 1)); }
  return s;
}
function frameOf(src, s, place) {   // 縮小、腳底貼第 78 行、腰腿置中；回傳這一格的圖和標記點
  const sm = vivid(scale(src.img, s)), bb = bbox(sm);
  if (!bb) throw new Error(`${src.name} 整張是空的（去背把人也去掉了？）`);
  const low = bbox(sm, Math.round(bb.y1 - (bb.y1 - bb.y0) * 0.4)) || bb;
  const dx = place ? place.dx : Math.round(FW / 2 - (low.x0 + low.x1) / 2), dy = place ? place.dy : FEET - bb.y1;
  const m = {}; for (const [k, v] of Object.entries(src.marks)) m[k] = [Math.round(v[0] * s + dx), Math.round(v[1] * s + dy)];
  return { sm, dx, dy, m };
}
function buildHero() {
  const out = {};
  if (!fs.existsSync(HERO)) return out;
  heroScale = pickScale();
  for (const [id, key] of Object.entries(SETS)) {
    if (!has(`${key}_idle1`)) continue;
    const srcs = {};
    // 沒有攻擊圖（或攻擊圖跟待機圖是同一張）：攻擊那一列直接用待機圖，遊戲會自己做「起身、開火後座、蹲回」的動作
    const auto = !has(`${key}_attack1`) || fs.readFileSync(f(`${key}_attack1`)).equals(fs.readFileSync(f(`${key}_idle1`)));
    for (const [a, n] of ANIMS) for (let i = 1; i <= n; i++) {
      const b = a === "attack" && auto ? "idle" : a;
      const nm = has(`${key}_${b}${i}`) ? `${key}_${b}${i}` : `${key}_${b}1`;
      srcs[`${a}${i}`] = { file: nm, ...load(f(nm)) };
    }
    const s = heroScale;
    const sheet = blank(FW * 2, FH * 2), front = blank(FW * 2, FH * 2);
    const def = { fw: FW, fh: FH, rows: {}, hand: {}, fore: {} };
    if (auto) def.auto = true;
    let anyFront = false, anyFore = false;
    ANIMS.forEach(([a, n], row) => {
      def.rows[a] = [row, n, a === "idle" ? 2 : 10]; def.hand[a] = []; def.fore[a] = [];
      for (let i = 1; i <= n; i++) {
        const src = srcs[`${a}${i}`], fr = frameOf(src, s);
        // 只有一張待機圖時，第二格往下沉 1 像素當呼吸（攻擊列借用待機圖時也一樣）
        const sink = i === 2 && src.file === `${key}_idle1` && (a === "idle" || auto) ? 1 : 0;
        paste(sheet, fr.sm, (i - 1) * FW + fr.dx, row * FH + fr.dy + sink, [(i - 1) * FW, row * FH]);
        if (!fr.m.grip) throw new Error(`${src.file}.png 沒有洋紅色（#FF00FF）的握把標記點`);
        def.hand[a].push([fr.m.grip[0], fr.m.grip[1] + sink]);
        if (fr.m.fore) { anyFore = true; def.fore[a].push([fr.m.fore[0], fr.m.fore[1] + sink]); }
        else def.fore[a].push(null);
        const fn = src.file.replace(`${key}_`, `${key}_front_`);
        if (id === "2" && has(fn)) {   // 長槍類的前手那一層：跟身體同一張畫布、同樣的位置
          anyFront = true;
          const fs2 = load(f(fn)), ff = frameOf(fs2, s, { dx: fr.dx, dy: fr.dy });
          paste(front, ff.sm, (i - 1) * FW + fr.dx, row * FH + fr.dy + sink, [(i - 1) * FW, row * FH]);
        }
      }
    });
    if (id === "2" && !anyFore) say("  注意：長槍類沒有綠色（#00FF00）的前手標記點，槍不會轉角度去對前手");
    if (!anyFore) delete def.fore; else for (const a in def.fore) def.fore[a] = def.fore[a].map((p, k) => p || def.hand[a][k]);
    fs.mkdirSync(OUT, { recursive: true });
    writePng(path.join(OUT, `hero_${key}.png`), sheet, HCOL); def.file = `build/hero_${key}.png`;
    if (anyFront) { writePng(path.join(OUT, `hero_${key}_front.png`), front, HCOL); def.front = { file: `build/hero_${key}_front.png` }; }
    out[id] = def;
    say(`  晞亞 ${{ "1": "手槍類", "2": "長槍類", "3": "近戰" }[id]}：好了${auto ? "（沒有攻擊圖，攻擊動作由程式做）" : ""}`);
  }
  const guards = ["guard1", "guard2", "guard3"].filter(has);
  if (guards.length) {
    // 防禦圖（三套共用）：洋紅點 = 握武器的位置，綠點 = 武器要指的方向（槍口或刀尖那邊）。
    // 有洋紅點的那張，遊戲會把當下裝的武器疊上去、轉到朝綠點；沒有綠點就維持待機時的角度；完全沒點就不畫武器
    const sheet = blank(FW * guards.length, FH), front = blank(FW * guards.length, FH);
    const hand = [], aim = [];
    let anyFront = false;
    guards.forEach((g, i) => {
      const fr = frameOf({ ...load(f(g)), name: g }, heroScale);
      paste(sheet, fr.sm, i * FW + fr.dx, fr.dy, [i * FW, 0]);
      hand.push(fr.m.grip || null); aim.push(fr.m.grip && fr.m.fore ? fr.m.fore : null);
      if (fr.m.fore && !fr.m.grip) say(`  注意：${g}.png 有綠點但沒有洋紅握把點，這張不會畫武器`);
      if (has(g.replace("guard", "guard_front"))) {   // 蓋在武器上面的那一層（例如擋在武器前的手）
        anyFront = true;
        const fs2 = load(f(g.replace("guard", "guard_front"))), ff = frameOf(fs2, heroScale, { dx: fr.dx, dy: fr.dy });
        paste(front, ff.sm, i * FW + fr.dx, fr.dy, [i * FW, 0]);
      }
    });
    fs.mkdirSync(OUT, { recursive: true });
    writePng(path.join(OUT, "hero_guard.png"), sheet, HCOL);
    out.guard = { file: "build/hero_guard.png", fw: FW, fh: FH, n: guards.length };
    const armed = hand.filter(Boolean).length;
    if (armed) { out.guard.hand = { hurt: hand }; out.guard.aim = aim; }
    if (anyFront) { writePng(path.join(OUT, "hero_guard_front.png"), front, HCOL); out.guard.front = { file: "build/hero_guard_front.png" }; }
    say(`  晞亞 受傷擋格：${guards.length} 張${armed ? `（${armed} 張會拿著當下的武器${aim.some(Boolean) ? "" : "，沒有綠點，武器維持待機角度"}）` : "（沒有洋紅點，不畫武器）"}`);
  }
  if (has("hack")) {
    const src = load(f("hack")), fr = frameOf(src, heroScale), sheet = blank(FW, FH);
    paste(sheet, fr.sm, fr.dx, fr.dy, [0, 0]);
    fs.mkdirSync(OUT, { recursive: true });
    writePng(path.join(OUT, "hero_hack.png"), sheet, HCOL);
    out.hack = { file: "build/hero_hack.png", fw: FW, fh: FH, cast: fr.m.cast || [62, 14] };
    if (!fr.m.cast) say("  注意：hack.png 沒有藍色（#0000FF）的手掌標記點，用預設位置");
    say("  晞亞 駭客技能：好了");
  }
  // 駭客技能的 HUD 圖（選用）：hack_hud.png，或 hack_hud1.png、hack_hud2.png… 會輪流播。藍點（#0000FF）= 貼在手掌的那一點，沒有藍點就用左邊中間
  const huds = has("hack_hud") ? ["hack_hud"] : ["hack_hud1", "hack_hud2", "hack_hud3", "hack_hud4"].filter(has);
  if (huds.length) {
    const tw = CFG.hudWidth || 32, srcs = huds.map((n) => load(f(n)));
    const b0 = bbox(srcs[0].img), s = tw / (b0.x1 - b0.x0 + 1);
    const fr = srcs.map((src) => ({ sm: scale(src.img, s), src })), hw = Math.max(...fr.map((x) => x.sm.w)), hh = Math.max(...fr.map((x) => x.sm.h));
    const sheet = { w: hw * fr.length, h: hh, d: new Uint8ClampedArray(hw * fr.length * hh * 4) };
    fr.forEach((x, i) => { for (let y = 0; y < x.sm.h; y++) for (let k = 0; k < x.sm.w; k++) { const o = (y * x.sm.w + k) * 4; if (x.sm.d[o + 3] >= 128) sheet.d.set(x.sm.d.subarray(o, o + 4), (y * sheet.w + i * hw + k) * 4); } });
    const m = srcs[0].marks.cast;
    fs.mkdirSync(OUT, { recursive: true });
    writePng(path.join(OUT, "hero_hud.png"), sheet, 32);
    out.hud = { file: "build/hero_hud.png", fw: hw, fh: hh, n: fr.length, anchor: m ? [Math.round(m[0] * s), Math.round(m[1] * s)] : [0, Math.round(hh / 2)] };
    say(`  晞亞 駭客 HUD：${fr.length} 張${m ? "" : "（沒有藍點，貼在圖的左邊中間）"}`);
  }
  return out;
}

// ---------- 武器 ----------
const WSIZE = { pistol: 16, smart: 18, smg: 20, disruptor: 20, rifle: 32, shotgun: 30, sniper: 40, rail: 36, launcher: 32, cannon: 40, knife: 14, katana: 32, baton: 20, wire: 12, fist: 16, saw: 30, glaive: 40 };
function buildWeapons() {
  const out = {};
  if (!fs.existsSync(WEAP)) return out;
  for (const fn of fs.readdirSync(WEAP).filter((n) => /\.png$/i.test(n)).sort()) {
    const key = fn.replace(/\.png$/i, "").toLowerCase(), src = load(path.join(WEAP, fn));
    const bb = bbox(src.img);
    if (!bb) { say(`  ${fn} 是空的，跳過`); continue; }
    const tw = Math.round(((CFG.weaponSize || {})[key] || (WSIZE[key] || 24) * (CFG.weaponScale || 1))), s = tw / (bb.x1 - bb.x0 + 1);
    const sm = vivid(scale(src.img, s)), b2 = bbox(sm), img = blank(b2.x1 - b2.x0 + 1, b2.y1 - b2.y0 + 1);
    paste(img, sm, -b2.x0, -b2.y0);
    const full = CFG.weaponTint === "full";
    if (full) for (let i = 0; i < img.w * img.h; i++) { const o = i * 4, g = Math.round(img.d[o] * 0.3 + img.d[o + 1] * 0.59 + img.d[o + 2] * 0.11); img.d[o] = img.d[o + 1] = img.d[o + 2] = Math.min(255, 60 + g * 0.8); }   // 灰階（遊戲裡再整把染成稀有度顏色）
    const pt = (k) => (src.marks[k] ? [Math.round(src.marks[k][0] * s - b2.x0), Math.round(src.marks[k][1] * s - b2.y0)] : null);
    const def = { file: `build/w_${key}.png`, grip: pt("grip") || [0, img.h - 1], muzzle: pt("muzzle") || [img.w - 1, 0] };
    if (pt("fore")) def.fore = pt("fore");
    if (!full) def.color = true;   // 保留原色，遊戲裡描稀有度顏色的邊
    if (!src.marks.grip) say(`  注意：${fn} 沒有洋紅色握把標記點，用左下角`);
    fs.mkdirSync(OUT, { recursive: true });
    writePng(path.join(OUT, `w_${key}.png`), img, full ? 8 : 32);
    out[key] = def;
    if (!WSIZE[key] && !(CFG.weaponSize || {})[key]) say(`  ${fn}：不在武器清單裡的新外觀，先縮成寬 ${tw} 像素`);
  }
  if (Object.keys(out).length) say(`  武器：${Object.keys(out).join("、")}`);
  return out;
}

// ---------- 敵人、無人機 ----------
// 敵人：web/art/enemy/<代號>.png，面向畫面左邊（朝晞亞）。大小照原圖比例，整組一個倍率，規則見 buildEnemies；
// 想讓某個區換一張：<代號>_<區號 0~9>.png（例如 punk_3.png = 義體診所街的混混）。art.json 的 enemySize 可以改單一隻的高度，例如 { "mech": 70 }
// 無人機：web/art/drone/<bee|shield|turret>.png，側面、朝右，縮成寬 16 格（art.json 的 droneSize 可改）
const MOBS = ["punk", "dog", "drone", "bot", "skater", "vendor", "psycho", "agent", "rat", "eel", "diver", "mutant", "crow", "ninja", "spark", "sentry", "crawler", "jelly", "spore", "hound", "crystal", "halo", "cube", "monolith"], BOSSK = ["cleaner", "brute", "surgeon", "crab", "volt", "guard", "captain", "mirror", "mech"];
function buildPics(dir, prefix, sizeOf, byWidth, colors, maxW) {
  const out = {};
  if (!fs.existsSync(dir)) return out;
  for (const fn of fs.readdirSync(dir).filter((n) => /\.png$/i.test(n)).sort()) {
    const key = fn.replace(/\.png$/i, "").toLowerCase(), t = sizeOf(key);
    if (!t) continue;
    const src = load(path.join(dir, fn), true), bb = bbox(src.img);
    if (!bb) { say(`  ${fn} 是空的，跳過`); continue; }
    // t 是數字 = 縮成這個高（或寬）；t 是 { s } = 照原圖大小乘上 s（同一張生圖裡的大小比例會留著），maxH 是太高時的上限
    let s = typeof t === "object" ? t.s : t / (byWidth ? bb.x1 - bb.x0 + 1 : bb.y1 - bb.y0 + 1);
    if (typeof t === "object" && t.maxH) s = Math.min(s, t.maxH / (bb.y1 - bb.y0 + 1));
    if (maxW) s = Math.min(s, maxW(key) / (bb.x1 - bb.x0 + 1)); // 太寬的（狗、螃蟹）改用寬度縮，免得蓋到晞亞
    const sm = vivid(scale(src.img, s)), b2 = bbox(sm), img = blank(b2.x1 - b2.x0 + 1, b2.y1 - b2.y0 + 1);
    paste(img, sm, -b2.x0, -b2.y0);
    fs.mkdirSync(OUT, { recursive: true });
    writePng(path.join(OUT, `${prefix}_${key}.png`), img, colors);
    out[key] = { file: `build/${prefix}_${key}.png` };
  }
  return out;
}
function buildEnemies() {
  // 大小規則：圖多大就畫多大。同一種（小怪／精英／BOSS）全部乘同一個倍率，所以生圖裡誰大誰小、每隻的長寬比例都照原樣。
  //   小怪 = 原圖 × enemyScale（預設 0.5）
  //   精英 = 小怪大小 × eliteScale（預設 1.25）；有 <代號>_elite.png 就用那張，沒有就把小怪圖放大
  //   BOSS = 原圖 × enemyScale × bossScale（預設 1.2），而且站得比小怪前面一點（往下 20 格）
  // 某一隻放大後會碰到上面的名條或太寬，整組的倍率一起降，不會只縮那一隻；會印出是誰卡住的。
  // art.json 的 enemySize 寫了某一隻，那一隻就改用固定高度（不算進整組）。單隻微調用網頁的【拖移調整】。
  const ES = CFG.enemySize || {}, num = (v, d) => (+v > 0 ? +v : d);
  const base = num(CFG.enemyScale, 0.5), eS = num(CFG.eliteScale, 1.25), bS = num(CFG.bossScale, 1.2);
  const kOf = (key) => key.split("_")[0], isBoss = (key) => BOSSK.includes(kOf(key)), isMob = (key) => MOBS.includes(kOf(key));
  const files = fs.existsSync(ENEMY) ? fs.readdirSync(ENEMY).filter((n) => /\.png$/i.test(n)) : [];
  const keyOf = (n) => n.replace(/\.png$/i, "").toLowerCase(), keys = files.map(keyOf);
  const dim = {};
  for (const n of files) { const bb = bbox(load(path.join(ENEMY, n), true).img); if (bb) dim[keyOf(n)] = [bb.x1 - bb.x0 + 1, bb.y1 - bb.y0 + 1]; }
  // 整組倍率：想要的倍率，跟「最高／最寬那隻剛好塞得下」的倍率，取小的
  const tier = (want, list, maxH, maxW, name) => {
    let s = want, who = "";
    for (const k of list) { if (ES[k] || ES[kOf(k)] || !dim[k]) continue; const f = Math.min(maxH / dim[k][1], maxW / dim[k][0]); if (f < s) { s = f; who = k; } }
    if (who) say(`  ${name}整組倍率被 ${who.replace("_elite", "（精英）")} 卡住：只能放到 ${(s / base).toFixed(2)} 倍（想要 ${(want / base).toFixed(2)} 倍），不然會碰到上面名條或太寬`);
    return s;
  };
  const mobKeys = keys.filter((k) => isMob(k) && !/_elite/.test(k)), eliteKeys = keys.filter((k) => isMob(k) && /_elite/.test(k)), bossKeys = keys.filter(isBoss);
  const sM = tier(base, mobKeys, 46, 56, "小怪");
  const sE = tier(sM * eS, eliteKeys.concat(mobKeys.filter((k) => !keys.includes(k.replace(/^([a-z]+)/, "$1_elite")))), 52, 72, "精英");
  const sB = tier(base * bS, bossKeys, 72, 92, "BOSS");
  const fixed = (key, mul) => { const v = ES[key] || ES[kOf(key)]; return v ? Math.round(v * mul) : 0; };
  const out = buildPics(ENEMY, "e", (key) => (/_elite/.test(key) ? 0 : fixed(key, 1) || { s: isBoss(key) ? sB : sM }), false, 48);
  // 精英專用圖：punk_elite.png、punk_elite_3.png → 遊戲裡叫 punk_big、punk_big_3
  for (const [k, v] of Object.entries(buildPics(ENEMY, "ee", (key) => (/_elite/.test(key) && isMob(key) ? fixed(key.replace("_elite", ""), eS) || { s: sE } : 0), false, 48))) out[k.replace("_elite", "_big")] = v;
  // 沒有精英圖的小怪：把小怪圖放大一張備用
  for (const [k, v] of Object.entries(buildPics(ENEMY, "eb", (key) => (isMob(key) && !/_elite/.test(key) && !keys.includes(key.replace(/^([a-z]+)/, "$1_elite")) ? fixed(key, eS) || { s: sE } : 0), false, 48))) {
    const bk = k.replace(/^([a-z]+)/, "$1_big");
    if (!out[bk]) out[bk] = v;
  }
  const ks = Object.keys(out).filter((k) => !/_big/.test(k));
  if (ks.length) say(`  敵人：${ks.join("、")}（小怪 ×${sM.toFixed(3)}、精英 ×${sE.toFixed(3)}、BOSS ×${sB.toFixed(3)}）`);
  if (eliteKeys.length) say(`  精英專用圖：${eliteKeys.map((k) => k.replace("_elite", "")).join("、")}`);
  for (const k of ks) { const b = kOf(k); if (!MOBS.includes(b) && !BOSSK.includes(b)) say(`  注意：${k}.png 不是敵人代號（小怪 ${MOBS.join(" ")}；BOSS ${BOSSK.join(" ")}），不會用到`); }
  return out;
}
function buildDrones() {
  const out = buildPics(DRONE, "d", () => CFG.droneSize || 16, true, 24);
  if (Object.keys(out).length) say(`  無人機：${Object.keys(out).join("、")}`);
  return out;
}

// v34：場景背景 web/art/bg/bg0.png ~ bg9.png（數字 = 區，跟 game.js 的 SCENES 同順序；第 11~20 關重複用、程式蓋暗紅）。
// 不去背（整張不透明）；不是 120×112 的先照比例裁掉多的邊再縮；減成 bgColors 色（預設 64）
function buildBgs() {
  const out = {};
  if (!fs.existsSync(BG)) return out;
  const BW = 120, BH = 112, cols = Math.max(8, Math.min(255, CFG.bgColors || 64));
  for (const fn of fs.readdirSync(BG).filter((n) => /^bg\d\.png$/i.test(n)).sort()) {
    const n = fn.match(/\d/)[0];
    let img = readPng(path.join(BG, fn));
    for (let i = 0; i < img.w * img.h; i++) img.d[i * 4 + 3] = 255;
    if (img.w !== BW || img.h !== BH) {
      const k = Math.max(BW / img.w, BH / img.h), cw = Math.round(BW / k), ch = Math.round(BH / k), c = blank(cw, ch);
      const x0 = (img.w - cw) >> 1, y0 = img.h - ch;   // 左右置中、留下面（地板）
      for (let y = 0; y < ch; y++) c.d.set(img.d.subarray(((y + y0) * img.w + x0) * 4, ((y + y0) * img.w + x0 + cw) * 4), y * cw * 4);
      img = scale(c, BW / cw);
      const fix = blank(BW, BH); paste(fix, img, 0, 0); for (let i = 0; i < BW * BH; i++) fix.d[i * 4 + 3] = 255; img = fix;
    }
    fs.mkdirSync(OUT, { recursive: true });
    writePng(path.join(OUT, `bg_${n}.png`), img, cols, true);
    out[n] = { file: `build/bg_${n}.png` };
  }
  if (Object.keys(out).length) say(`  場景背景：${Object.keys(out).map((n) => "bg" + n).join("、")}`);
  return out;
}

export function buildAuto() {
  const auto = {}, hero = buildHero(), weapon = buildWeapons(), enemy = buildEnemies(), dronePic = buildDrones(), bg = buildBgs();
  if (Object.keys(bg).length) auto.bg = bg;
  if (Object.keys(hero).length) auto.hero = hero;
  if (Object.keys(weapon).length) auto.weapon = weapon;
  if (Object.keys(enemy).length) auto.enemy = enemy;
  if (Object.keys(dronePic).length) auto.dronePic = dronePic;
  return auto;
}
if (process.argv[1] && path.resolve(process.argv[1]) === path.resolve(new URL(import.meta.url).pathname.replace(/^\/([A-Za-z]:)/, "$1"))) {
  const a = buildAuto();
  say(JSON.stringify(a, null, 1).slice(0, 2000));
}
