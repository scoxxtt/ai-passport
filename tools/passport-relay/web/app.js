// 網頁版晞亞：照工牌（main/chat_ui.c、chat_app.c）的畫面和按鍵做的模擬器。
// 畫面是 240×320 的 canvas，用工牌同一份圖和字型（/web/assets.json），每 60ms 一格（跟工牌一樣）。
"use strict";
(() => {
const VER = "__VER__";
const $ = (i) => document.getElementById(i);

// ---- 跟工牌一樣的尺寸 ----
const W = 240, H = 320, TOP_H = 22;
const BOX_X = 6, BOX_Y = 250, BOX_W = 228, BOX_H = 66, BOX_PAD = 8, LINE_PX = 16;
const PAGE_LINES = Math.floor((BOX_H - 2 * BOX_PAD - 2) / LINE_PX);
const LABEL_W = BOX_W - 2 * BOX_PAD - 2;
const WRAP_PX = 206;
const MS_PER_CHAR = 190, TYPE_FAST_MS = 30, TICK = 60;
const DLG_IDLE_TICKS = Math.floor(5000 / 60);
const MOOD_IDLE_TICKS = Math.floor(3000 / 60);   // 講完、字打完後 3 秒，表情換回普通臉
const HEARTS = 10, HEART_Y = 306;
const NAME_TEXT = "晞亞811";
const MENU_ROW_H = 22, MENU_TOP = 31, MENU_VIS = 10;
const HOLD_MS = 2000, EGG_SEQ_MS = 2000, MAX_RECORD_MS = 12000;

const THEMES = [
  { bg: "#05060A", card: "#0E1018", ink: "#E6F9FF", dim: "#6B8794", line: "#1D2A36", idle: "#00F0FF", rec: "#FF2A6D", think: "#00F0FF", speak: "#00F0FF",
    error: "#FF2A6D", offline: "#4F6A75", title: "#00F0FF", accent: "#00F0FF", frame: "#00F0FF", sel_bg: "#00F0FF", sel_ink: "#05060A", value: "#00F0FF" },
  { bg: "#05060A", card: "#0E1018", ink: "#E6F9FF", dim: "#6B8794", line: "#1D2A36", idle: "#EEAED8", rec: "#FF2A6D", think: "#EEAED8", speak: "#EEAED8",
    error: "#FF2A6D", offline: "#4F6A75", title: "#EEAED8", accent: "#EEAED8", frame: "#EEAED8", sel_bg: "#EEAED8", sel_ink: "#05060A", value: "#EEAED8" },
];
let th = THEMES[0];

const ST = { IDLE: 0, REC: 1, THINK: 2, SPEAK: 3, ERROR: 4, OFFLINE: 5 };
let state = ST.IDLE, statusText = "";

// ---- 設定（存在這個瀏覽器）----
const DEFS = [   // v36：順序照工牌的設定選單（劇情模式、語音、亮度、螢幕關閉、語速），工牌沒有的三項放在後面
  { k: "story", name: "劇情模式", def: 0, labels: ["關閉", "開啟"] },
  { k: "speak", name: "語音", def: 0, labels: ["開啟", "關閉"] },
  { k: "bri", name: "亮度", def: 3, labels: ["40%", "60%", "80%", "100%"] },
  { k: "scr", name: "螢幕關閉", def: 2, labels: ["1 分鐘", "3 分鐘", "5 分鐘", "10 分鐘", "30 分鐘", "1 小時", "2 小時", "永不"] },
  { k: "speed", name: "語速", def: 1, labels: ["慢", "正常", "快"] },
  { k: "mode", name: "對話模式", def: 0, labels: ["按住說話", "按一下開始"] },
  { k: "voice", name: "聲音", def: 0, labels: ["曉臻", "曉雨"] },
  { k: "pitch", name: "音調", def: 2, labels: ["原聲", "稍高", "高", "更高"] },
  { k: "crt", name: "CRT 效果", def: 3, labels: ["關閉", "柔和", "三原色", "粗三原色"] },   // v39
];
const BRIGHT = [40, 60, 80, 100];   // 網頁版最暗 40%，免得暗到看不見
const SCREEN_S = [60, 180, 300, 600, 1800, 3600, 7200, 0];
const VOICES = ["zh-TW-HsiaoChenNeural", "zh-TW-HsiaoYuNeural"];
const PITCHES = ["+0Hz", "+15Hz", "+25Hz", "+35Hz"];
const RATES = ["-5%", "+10%", "+25%"];
const set = {};
for (const d of DEFS) {
  const v = parseInt(localStorage.getItem("set_" + d.k), 10);
  set[d.k] = v >= 0 && v < d.labels.length ? v : d.def;
}
const setSave = (k) => localStorage.setItem("set_" + k, String(set[k]));
let volume = Math.min(100, Math.max(10, parseInt(localStorage.getItem("vol") || "70", 10) || 70));
let affRst = localStorage.getItem("aff_rst") === "1";   // 設定裡按了重設，下一句話告訴伺服器
let notesRst = localStorage.getItem("notes_rst") === "1";   // v37：設定裡按了忘記聊天筆記，下一句話告訴伺服器
let smPending = localStorage.getItem("sm_p") === "1";

// ---- 素材 ----
let C = null;
const IMG = {}, FONT = {};
async function loadAssets() {
  const r = await fetch("/web/assets.json?v=" + VER);
  const a = await r.json();
  C = a.c;
  await Promise.all(Object.entries(a.img).map(([k, v]) => new Promise((res) => {
    const im = new Image();
    im.onload = res; im.onerror = res;
    im.src = v.d;
    IMG[k] = im;
  })));
  for (const [n, f] of Object.entries(a.font)) {
    const bm = Uint8Array.from(atob(f.bm), (c) => c.charCodeAt(0));
    const map = new Map();
    let cp = 0;
    for (let i = 0; i < f.cps.length; i++) { cp += f.cps[i]; map.set(cp, i); }
    FONT[n] = { lh: f.lh, bl: f.bl, bpp: f.bpp, g: f.g, bm, map, cache: new Map() };
  }
}

// ---- 畫圖 ----
// v39：先把 240×320 的畫面畫在 low，再交給 CRT（WebGL）放大到螢幕上；瀏覽器沒有 WebGL 就直接放大
const cv = $("scr");
const low = document.createElement("canvas");
low.width = W; low.height = H;
const ctx = low.getContext("2d", { willReadFrequently: false });
let S = 2;
const CRT = window.makeCRT ? makeCRT(cv, low, W, H) : null;
const flat2d = CRT ? null : cv.getContext("2d");
function fit() {
  const keysH = 46 + 12, barH = 44 + 12, hintH = 40 + 12;   // 冒險頁用同一組數字，兩頁的框才會一樣大
  const availH = window.innerHeight - keysH - barH - hintH - 30;
  const availW = Math.min(window.innerWidth - 20, 720);
  const scale = Math.max(1, Math.min(availW / W, availH / H));
  const dpr = window.devicePixelRatio || 1;
  S = CRT ? scale * dpr : Math.max(1, Math.floor(scale * dpr));   // v39：有 CRT 就不用整數倍，剛好貼齊螢幕寬
  cv.width = Math.round(W * S); cv.height = Math.round(H * S);
  cv.style.width = (W * S / dpr) + "px";
  cv.style.height = (H * S / dpr) + "px";
  $("bar").style.maxWidth = (W * S / dpr) + "px";
  $("keys").style.width = (W * S / dpr) + "px";   // 五顆鍵不超出框的左右
}
window.addEventListener("resize", fit);

const rgb = (hex) => [parseInt(hex.slice(1, 3), 16), parseInt(hex.slice(3, 5), 16), parseInt(hex.slice(5, 7), 16)];
function rect(x, y, w, h, c, a = 1) {
  ctx.globalAlpha = a;
  ctx.fillStyle = c;
  ctx.fillRect(x, y, w, h);
  ctx.globalAlpha = 1;
}
function line(x0, y0, x1, y1, c) {   // 1px 寬的線（Bresenham），跟工牌的 lv_line 一樣是一格一格的像素
  ctx.fillStyle = c;
  x0 = Math.round(x0); y0 = Math.round(y0); x1 = Math.round(x1); y1 = Math.round(y1);
  const dx = Math.abs(x1 - x0), dy = -Math.abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
  let e = dx + dy;
  for (;;) {
    ctx.fillRect(x0, y0, 1, 1);
    if (x0 === x1 && y0 === y1) break;
    const e2 = 2 * e;
    if (e2 >= dy) { e += dy; x0 += sx; }
    if (e2 <= dx) { e += dx; y0 += sy; }
  }
}
function poly(pts, c) { for (let i = 1; i < pts.length; i++) line(pts[i - 1][0], pts[i - 1][1], pts[i][0], pts[i][1], c); }
function dots(x, y, cols, rows, c) { for (let r = 0; r < rows; r++) for (let k = 0; k < cols; k++) rect(x + k * 4, y + r * 4, 1, 1, c); }
function plus(cx, cy, c) { rect(cx - 3, cy, 7, 1, c); rect(cx, cy - 3, 1, 7, c); }
function hatch(x, y, n, h, step, c) { for (let k = 0; k < n; k++) line(x + k * step, y + h - 1, x + k * step + h, y, c); }
function pix(x, y, rows, key, c) {
  ctx.fillStyle = c;
  for (let r = 0; r < rows.length; r++) for (let k = 0; k < rows[r].length; k++) if (rows[r][k] === key) ctx.fillRect(x + k, y + r, 1, 1);
}
function img(name, x, y) { const im = IMG[name]; if (im && im.complete && im.naturalWidth) ctx.drawImage(im, x, y); }

// 全螢幕外框：四角切角、左側階梯缺口、右側內線、上方留空（照 screen_frame）
function screenFrame(top, c) {
  const F = [[60, 0], [8, 0], [1, 7], [1, 177], [4, 180], [4, 237], [1, 240], [1, 288], [8, 295], [231, 295], [238, 288], [238, 7], [231, 0], [176, 0]];
  poly(F.map(([x, y]) => [x, y + top]), c);
  poly([[238, top + 14], [235, top + 17], [235, top + 100]], c);
  rect(3, top + 40, 2, 7, c); rect(3, top + 51, 2, 7, c); rect(3, top + 62, 2, 4, c);
  rect(186, top - 1, 30, 2, c);
  dots(210, top + 4, 5, 2, c);
  hatch(12, top + 287, 6, 5, 5, c);
  plus(228, top + 284, c);
}

// ---- 字型（工牌的點陣字：俐方體 12px、Chakra Petch 13px）----
const FB_FONT = "14px 'Noto Sans TC','PingFang TC','Microsoft JhengHei',sans-serif";
function glyph(font, i, color) {
  const key = i + color;
  let c = font.cache.get(key);
  if (c) return c;
  const g = font.g, idx = g[i * 6], w = g[i * 6 + 2], h = g[i * 6 + 3];
  c = document.createElement("canvas");
  c.width = Math.max(1, w); c.height = Math.max(1, h);
  if (w && h) {
    const x = c.getContext("2d"), id = x.createImageData(w, h), [r, gg, b] = rgb(color);
    let bit = idx * 8;
    for (let p = 0; p < w * h; p++) {
      let v = 0;
      for (let k = 0; k < font.bpp; k++) { v = (v << 1) | ((font.bm[bit >> 3] >> (7 - (bit & 7))) & 1); bit++; }
      const a = font.bpp === 1 ? v * 255 : Math.round(v * 255 / ((1 << font.bpp) - 1));
      id.data[p * 4] = r; id.data[p * 4 + 1] = gg; id.data[p * 4 + 2] = b; id.data[p * 4 + 3] = a;
    }
    x.putImageData(id, 0, 0);
  }
  font.cache.set(key, c);
  return c;
}
const fbW = new Map();
function charW(font, cp) {
  const i = font.map.get(cp);
  if (i !== undefined) return (font.g[i * 6 + 1] + 8) >> 4;
  let w = fbW.get(cp);
  if (w === undefined) { ctx.font = FB_FONT; w = Math.round(ctx.measureText(String.fromCodePoint(cp)).width); fbW.set(cp, w); }
  return w;
}
function drawChar(font, cp, x, y, color) {
  const i = font.map.get(cp);
  if (i !== undefined) {
    const g = font.g, w = g[i * 6 + 2], h = g[i * 6 + 3], ox = g[i * 6 + 4], oy = g[i * 6 + 5];
    if (w && h) ctx.drawImage(glyph(font, i, color), x + ox, y + (font.lh - font.bl) - h - oy);
    return (g[i * 6 + 1] + 8) >> 4;
  }
  ctx.font = FB_FONT; ctx.fillStyle = color; ctx.textBaseline = "alphabetic";
  ctx.fillText(String.fromCodePoint(cp), x, y + font.lh - font.bl);
  return charW(font, cp);
}
function text(font, s, x, y, color) { for (const ch of s) x += drawChar(font, ch.codePointAt(0), x, y, color); return x; }
function textW(font, s) { let w = 0; for (const ch of s) w += charW(font, ch.codePointAt(0)); return w; }
function bold(font, s, x, y, color) { text(font, s, x, y, color); text(font, s, x + 1, y, color); return textW(font, s) + 1; }

// ---- 斷行（照 wrap_text：標點不放行首、括號不放行尾、英數單字不切開）----
const NO_START = new Set([0xFF0C, 0x3002, 0x3001, 0xFF01, 0xFF1F, 0xFF1B, 0xFF1A, 0x300D, 0x300F, 0xFF09, 0x3011, 0x300B, 0x3009,
  0x2026, 0x2014, 0xFF5E, 0xFF0E, 0x3015, 0x2019, 0x201D, 0x00B7, 0xFF05, 0x30FC, 44, 46, 33, 63, 59, 58, 41, 93, 125, 37]);
const NO_END = new Set([0x300C, 0x300E, 0xFF08, 0x3010, 0x300A, 0x3008, 0x3014, 0x2018, 0x201C, 40, 91, 123]);
const isWord = (c) => (c >= 48 && c <= 57) || (c >= 65 && c <= 90) || (c >= 97 && c <= 122) || c === 39 || c === 45;
function wrapText(s) {
  const out = [];
  let ln = [], w = 0, qnl = -1;
  for (const ch of s) {
    if (ch === "\n") { if (qnl < 0) qnl = out.length; out.push("\n"); ln = []; w = 0; continue; }
    const cp = ch.codePointAt(0), cw = charW(FONT.cubic, cp);
    if (ln.length > 0 && w + cw > WRAP_PX) {
      const cnt = ln.length, at = (k) => (k === cnt ? cp : ln[k].cp);
      let b = cnt;
      for (let k = 0; k < 3 && b > 1 && NO_START.has(at(b)); k++) b--;
      for (let k = 0; k < 2 && b > 1 && NO_END.has(ln[b - 1].cp); k++) b--;
      if (isWord(at(b))) {
        let a = b;
        while (a > 0 && isWord(ln[a - 1].cp) && b - a < 20) a--;
        if (a > 0 && !isWord(ln[a - 1].cp)) b = a;
      }
      const pos = b < cnt ? ln[b].o : out.length;
      out.splice(pos, 0, "\n");
      ln = ln.slice(b).map((e) => ({ cp: e.cp, w: e.w, o: e.o + 1 }));
      w = ln.reduce((t, e) => t + e.w, 0);
    }
    ln.push({ cp, w: cw, o: out.length });
    out.push(ch);
    w += cw;
  }
  return { arr: out, qnl };
}

// ---- 字幕打字機（駭客風，照 type_tick）----
const TYPE_NOISE = "#$%&*+/<=>?@0123456789ABCDEFXZ";
let typeBuf = [], typePos = 0, typeAcc = 0, tTick = 0, typeScroll = 0, typeDone = true, typeQEnd = 0, noise = "#";
function typeSet(s, now) {
  const { arr, qnl } = wrapText(s);
  let same = 0;
  const lim = Math.min(typePos, arr.length);
  while (same < lim && arr[same] === typeBuf[same]) same++;
  const cont = typeBuf.length > 0 && same > 0 && same + 6 >= typePos;
  typeBuf = arr;
  if (!cont) { typePos = 0; typeAcc = 0; typeScroll = -1; }
  else if (same < typePos) typePos = same;
  typeQEnd = 0;
  if (arr.slice(0, 3).join("") === "你問：") typeQEnd = qnl >= 0 ? qnl + 1 : arr.length;
  if (now) { typeScroll = -1; typePos = arr.length; }
  typeDone = typePos >= typeBuf.length;
}
function typePace() {
  if (typePos < typeQEnd) return TYPE_FAST_MS;
  if (state === ST.SPEAK) return MS_PER_CHAR;
  if (state === ST.THINK) return 0;
  return TYPE_FAST_MS;
}
function caretPos() {   // 已經打出來的字後面在哪裡（label 裡的座標）
  let x = 0, y = 0;
  for (let i = 0; i < typePos; i++) {
    const ch = typeBuf[i];
    if (ch === "\n") { x = 0; y += LINE_PX; continue; }
    x += charW(FONT.cubic, ch.codePointAt(0));
  }
  return { x, y };
}
let caret = { x: 0, y: 0 }, decoding = false, cursorOn = false;
function typeTick() {
  tTick++;
  let typing = typePos < typeBuf.length;
  const pace = typing ? typePace() : 0;
  if (pace > 0) {
    typeAcc += TICK;
    while (typeAcc >= pace && typePos < typeBuf.length) { typeAcc -= pace; typePos++; }
    typing = typePos < typeBuf.length;
    if (!typing) { typeDone = true; idleTicks = 0; }
  }
  const p = caretPos();
  decoding = typing && pace > 0 && typeBuf[typePos] !== "\n";
  if (decoding && p.x + 16 > LABEL_W) { p.x = 0; p.y += LINE_PX; }
  if (decoding) noise = TYPE_NOISE[rand(0, TYPE_NOISE.length - 1)];
  caret = p;
  cursorOn = (typing || Math.floor(tTick / 8) % 2 === 0) && state !== ST.REC;
  const ln = Math.floor(p.y / LINE_PX);
  typeScroll = ln >= PAGE_LINES ? (ln - (PAGE_LINES - 1)) * LINE_PX : 0;
}

// ---- 人物：待機動作、眨眼、雜訊、眼鏡（照 sway_tick、face_tick、glitch_tick）----
const rand = (a, b) => a + Math.floor(Math.random() * (b - a + 1));
const SWAY_TILT = [[0, 3], [2, 2], [1, 6], [2, 2], [0, 2], [3, 2], [4, 6], [3, 2], [0, 4], [-1, 0]];
const SWAY_LOOK = [[10, 25], [-1, 4], [11, 25], [-1, 0]];
const SWAY_BUBBLE = [[12, 12], [13, 12], [14, 7], [19, 9], [14, 6], [15, 18], [-1, 0]];
let faceFrame = -1, sway = null, swayStep = 0, swayLeft = 0, swayWait = 40, egg = null;
let blinkLeft = 0, blinkWait = 20, eyesClosed = false;
let glitchLeft = 0, glitchWait = 150, faceX = 0, glitchBars = [];
let glasses = -1, glassesAt = 0;
let mood = 0, level = 0;
let dlgShown = false, idleTicks = DLG_IDLE_TICKS, poke = false;
let affScore = -1, affFloor = 0;

const calm = () => state === ST.IDLE || state === ST.OFFLINE;
function glassesTick(now) {
  if (glasses >= 0 && now < glassesAt) return;
  glasses = glasses < 0 ? rand(0, 2) : (glasses + 1 + rand(0, 1)) % 3;
  glassesAt = now + rand(10, 30) * 60000;
}
function swayTick() {
  if (egg) {
    if (!calm() || dlgShown) { egg = null; faceFrame = -1; }
    else {
      if (--egg.left > 0) return true;
      egg = null; faceFrame = -1;
      swayWait = 35 + rand(0, 30);
      return false;
    }
  }
  const ok = calm() && !dlgShown;
  if (!ok) {
    if (sway) { sway = null; faceFrame = -1; }
    swayWait = 35 + rand(0, 30);
    return false;
  }
  if (!sway) {
    if (--swayWait > 0) return false;
    const pick = [SWAY_TILT];
    if (glasses <= 0) pick.push(SWAY_LOOK);   // 轉頭沒有眼鏡圖：戴眼鏡時不轉頭
    pick.push(SWAY_BUBBLE);
    sway = pick[rand(0, pick.length - 1)];
    swayStep = 0;
  } else if (--swayLeft > 0) {
    return true;
  } else {
    swayStep++;
  }
  const [f, t] = sway[swayStep];
  faceFrame = f;
  if (t === 0) { sway = null; swayWait = 65 + rand(0, 70); return false; }
  swayLeft = t;
  return true;
}
function startEgg() {   // 上下上下：網頁版沒有你放進工牌的彩蛋圖，用替身（泡泡破那張）停約 3 秒
  if (!calm()) return;
  idleTicks = DLG_IDLE_TICKS; dlgShown = false;
  sway = null;
  egg = { left: 50 };
  faceFrame = 10 + (C.egg_head >= 0 ? C.egg_head : 5);
}
function glitchTick() {
  if (glitchLeft <= 0) {
    if (!(calm() && !dlgShown)) return;
    if (--glitchWait > 0) return;
    glitchLeft = 4 + rand(0, 3);
    glitchWait = 130 + rand(0, 200);
  }
  if (--glitchLeft <= 0) { faceX = 0; glitchBars = []; return; }
  faceX = rand(0, 8) - 4;
  glitchBars = [];
  for (let i = 0; i < 3; i++) {
    if (rand(0, 2) === 0) continue;
    glitchBars.push({ x: rand(0, W - 40) - 10, y: TOP_H + rand(0, BOX_Y - TOP_H - 30), w: 30 + rand(0, 110), h: 1 + rand(0, 2), c: rand(0, 1) ? th.speak : th.rec });
  }
}
function dlgTick() {
  if (poke) { poke = false; idleTicks = 0; }
  const idle = calm() && typeDone;
  if (!idle) idleTicks = 0;
  else if (idleTicks < DLG_IDLE_TICKS) idleTicks++;
  const hide = idleTicks >= DLG_IDLE_TICKS;
  if (mood && idleTicks >= MOOD_IDLE_TICKS) mood = 0;
  if (hide && dlgShown) { dlgShown = false; mood = 0; }
  else if (!hide && !dlgShown) dlgShown = true;
}
function faceTick() {
  glitchTick();
  typeTick();
  dlgTick();
  if (swayTick()) return;
  if (blinkLeft > 0) { if (--blinkLeft === 0) eyesClosed = false; }
  else if (--blinkWait <= 0) { blinkLeft = state === ST.THINK ? 5 : 2; blinkWait = 20 + rand(0, 30); eyesClosed = true; }
}

// ---- 一格畫面 ----
// v39：轉檔時每隔一列壓暗 62%、每三欄壓暗 88%。顯示時除回去，掃描線改由 CRT 統一處理（圖檔不動）
const FH = 298, faceCv = document.createElement("canvas");
faceCv.width = W; faceCv.height = FH;
const faceCtx = faceCv.getContext("2d", { willReadFrequently: true });
const UNROW = 1 / 0.62, UNCOL = 1 / 0.88, UNT = [1 / 0.96, 1, 1 / 1.04];
const LUT = [0, 1, 2, 3].map((m) => UNT.map((t) => Uint8ClampedArray.from({ length: 256 }, (_, v) => v * t * (m & 1 ? UNROW : 1) * (m & 2 ? UNCOL : 1))));
function cleanFace() {
  const d = faceCtx.getImageData(0, 0, W, FH), q = d.data;
  for (let y = 0, i = 0; y < FH; y++) for (let x = 0; x < W; x++, i += 4) {
    const l = LUT[(y & 1) | (x % 3 === 2 ? 2 : 0)];
    q[i] = l[0][q[i]]; q[i + 1] = l[1][q[i + 1]]; q[i + 2] = l[2][q[i + 2]];
  }
  faceCtx.putImageData(d, 0, 0);
}
let faceKey = "";
function drawFace() {
  const key = [faceFrame, mood, eyesClosed, state === ST.SPEAK ? (level >= 30 ? 2 : level >= 8 ? 1 : 0) : 0, glasses].join();
  if (key !== faceKey) { faceKey = key; faceCtx.fillStyle = th.bg; faceCtx.fillRect(0, 0, W, FH); facePaint(); cleanFace(); }
  ctx.drawImage(faceCv, faceX, TOP_H);
}
function facePaint() {
  const fx = 0, fy = 0, img = (name, x, y) => { const im = IMG[name]; if (im && im.naturalWidth) faceCtx.drawImage(im, x, y); };
  let f = faceFrame;
  const full = f >= 0 && f < 10, wink = f === 19;
  if (f === 19) f = 10 + C.wink_head;
  const head = f >= 10 && f < 20;
  img(full ? "avatar_idle_" + f : "avatar_base", fx, fy);
  const mouthImg = state === ST.SPEAK ? (level >= 30 ? "avatar_mouth_open" : level >= 8 ? "avatar_mouth_half" : "avatar_mouth_closed") : "avatar_mouth_closed";
  if (!full && !head && mood === 0) img(eyesClosed ? "avatar_eyes_closed" : "avatar_eyes_open", fx + C.eyes_xy[0], fy + C.eyes_xy[1]);
  if (mood > 0) {
    const k = ["happy", "surprised", "think", "wink"][mood - 1];
    img("avatar_mood_" + k + "_eyes", fx + C.mood_eyes_xy[mood - 1][0], fy + C.mood_eyes_xy[mood - 1][1]);
    // 表情的嘴只在嘴巴閉著時畫；說話張嘴時改用一般的嘴（表情的嘴比較寬，疊著畫會在旁邊留下一截微笑的線）
    if (mouthImg === "avatar_mouth_closed") img("avatar_mood_" + k + "_mouth", fx + C.mood_mouth_xy[mood - 1][0], fy + C.mood_mouth_xy[mood - 1][1]);
  }
  if (!full && !head && !(mood > 0 && mouthImg === "avatar_mouth_closed")) img(mouthImg, fx + C.mouth_xy[0], fy + C.mouth_xy[1]);
  if (head) {
    const i = f - 10, hx = fx + C.head_xy[i][0], hy = fy + C.head_xy[i][1];
    img("avatar_head_" + i, hx, hy);
    if (wink) img("avatar_wink", hx + C.wink_xy[0], hy + C.wink_xy[1]);
  }
  let k = -1;
  if (glasses > 0) {
    const g = faceFrame;
    if (g < 0 || (g >= 12 && g < 20)) k = 0;
    else if (g < 5) k = g;
  }
  if (k >= 0) {
    const nm = ["gold", "black"][glasses - 1], xy = C.glasses_xy[glasses - 1][k];
    img("avatar_glasses_" + nm + "_" + k, fx + xy[0], fy + xy[1]);
  }
}

const WIFI = ["..333333333..", ".3.........3.", "3...22222...3", "...2.....2...", "..2..111..2..", "....1...1....", ".............", ".....000.....", ".....000....."];
const SPK = ["...#......", "..##....2.", "####..1..2", "####...1.2", "####...1.2", "####...1.2", "####..1..2", "..##....2.", "...#......"];
const BOLT = ["...##", "..##.", ".####", "..##.", ".##.."];
let online = true, battery = null, clock = "--:--";
function drawTopbar() {
  rect(0, 0, W, TOP_H, th.bg);
  const c = th.speak;
  for (let i = 0; i < 4; i++) pix(9, 7, WIFI, String(i), !online ? (i === 0 ? th.rec : th.dim) : c);
  const cw = textW(FONT.chakra, clock) + 1;
  bold(FONT.chakra, clock, Math.round((W - cw) / 2), 4, th.ink);
  // 音量：喇叭＋五格
  pix(30, 7, SPK, "#", c);
  for (let i = 0; i < 5; i++) rect(39 + i * 3, 14 - i, 2, 2 + i, volume > i * 20 ? c : th.line);
  const soc = battery ? battery.soc : -1, chg = battery ? battery.chg : false;
  const low = soc >= 0 && soc < 15 && !chg, bc = low ? th.rec : c;
  const s = soc < 0 ? "--" : String(soc);
  const bw = textW(FONT.chakra, s) + 1, ix = W - 9 - 19, iy = 7;
  bold(FONT.chakra, s, ix - 5 - bw, 4, low ? th.rec : th.ink);
  rect(ix, iy, 17, 1, bc); rect(ix, iy + 8, 17, 1, bc); rect(ix, iy, 1, 9, bc); rect(ix + 16, iy, 1, 9, bc);
  rect(ix + 17, iy + 3, 2, 3, bc);
  const fw = soc > 0 ? Math.max(1, Math.round(13 * Math.min(100, soc) / 100)) : 0;
  if (chg) pix(ix + 6, iy + 2, BOLT, "#", c);
  rect(ix + 2, iy + 2, fw, 5, bc);
  if (chg) { ctx.save(); ctx.beginPath(); ctx.rect(ix + 2, iy + 2, fw, 5); ctx.clip(); pix(ix + 6, iy + 2, BOLT, "#", th.bg); ctx.restore(); }
  rect(0, TOP_H - 1, W, 1, th.line);
  rect(Math.round((W - cw) / 2) - 6, TOP_H - 1, cw + 12, 1, c);
}
// 劇情模式的粉紅愛心：用黃色那組換色（外框粉紅 #EEAED8，裡面填深一點的粉紅，才分得出來）
function pinkHearts() {
  for (const k of Object.keys(IMG)) {
    if (!k.startsWith("avatar_heart_part_y_")) continue;
    const im = IMG[k];
    if (!im.naturalWidth) continue;
    const c = document.createElement("canvas");
    c.width = im.naturalWidth; c.height = im.naturalHeight;
    const x = c.getContext("2d");
    x.drawImage(im, 0, 0);
    const d = x.getImageData(0, 0, c.width, c.height), p = d.data;
    for (let i = 0; i < p.length; i += 4) {
      if (!p[i + 3]) continue;
      if (p[i] > 200 && p[i + 1] > 200 && p[i + 2] < 80) { p[i] = 0xEE; p[i + 1] = 0xAE; p[i + 2] = 0xD8; }
      else if (p[i] > 200 && p[i + 2] > 150) { p[i] = 0xFF; p[i + 1] = 0x4F; p[i + 2] = 0x9A; }
    }
    x.putImageData(d, 0, 0);
    const n = new Image();
    n.src = c.toDataURL();
    IMG[k.replace("_y_", "_p_")] = n;
  }
}
function drawHearts() {
  if (affScore < 0) return;
  const hw = C.heart_w, hh = C.heart_h, x0 = W / 2 - (HEARTS * hw + (HEARTS - 1) * 2) / 2;
  for (let i = 0; i < HEARTS; i++) {
    const lo = i * 10, hi = lo + 10;
    let name;
    if (hi <= affFloor) name = "avatar_heart_lock";
    else {
      const part = Math.max(0, Math.min(10, affScore - lo));
      name = (th === THEMES[1] ? "avatar_heart_part_p_" : "avatar_heart_part_") + Math.floor((part * hh + 5) / 10);
    }
    img(name, x0 + i * (hw + 2), HEART_Y);
  }
}
function stateColor() {
  switch (state) {
    case ST.REC: return th.rec;
    case ST.THINK: return th.think;
    case ST.SPEAK: return th.speak;
    case ST.ERROR: return th.error;
    case ST.OFFLINE: return th.offline;
    default: return th.idle;
  }
}
// 四角括號：框住畫面，不再整圈壓在臉上
function brackets(x, y, w, h, n, c) {
  const r = x + w - 1, b = y + h - 1;
  poly([[x, y + n], [x, y + 4], [x + 4, y], [x + n, y]], c); poly([[r - n, y], [r - 4, y], [r, y + 4], [r, y + n]], c);
  poly([[x, b - n], [x, b - 4], [x + 4, b], [x + n, b]], c); poly([[r - n, b], [r - 4, b], [r, b - 4], [r, b - n]], c);
}
// 左上、右下切角的實心框
function chip(x, y, w, h, k, c) { for (let r = 0; r < h; r++) { const a = Math.max(0, k - r), b = Math.max(0, k - (h - 1 - r)); rect(x + a, y + r, w - a - b, 1, c); } }
function chipLine(x, y, w, h, k, c) { const r = x + w - 1, b = y + h - 1; poly([[x + k, y], [r, y], [r, b - k], [r - k, b], [x, b], [x, y + k], [x + k, y]], c); }
function shade(y0, y1, a) { const g = ctx.createLinearGradient(0, y0, 0, y1); g.addColorStop(0, "rgba(5,6,10,0)"); g.addColorStop(1, "rgba(5,6,10," + a + ")"); ctx.fillStyle = g; ctx.fillRect(0, y0, W, H - y0); }
const eq = [0, 0, 0, 0, 0];
function drawDialog() {
  const x0 = BOX_X, y0 = BOX_Y, x1 = x0 + BOX_W - 1, y1 = 311, c = th.frame;
  shade(BOX_Y - 56, BOX_Y + 6, 0.9);
  chip(x0, y0, BOX_W, y1 - y0 + 1, 0, "rgba(10,13,21,.82)");
  rect(x0, y0, 2, y1 - y0 + 1, c);   // 左邊一條主色
  ctx.save();
  ctx.beginPath(); ctx.rect(x0, y0 + 5, BOX_W, 306 - y0 - 5); ctx.clip();
  const lx = x0 + BOX_PAD + 1, ly = y0 + BOX_PAD - Math.max(0, typeScroll);
  let x = 0, y = 0;
  for (let i = 0; i < typePos; i++) {
    const ch = typeBuf[i];
    if (ch === "\n") { x = 0; y += LINE_PX; continue; }
    const cp = ch.codePointAt(0);
    if (ly + y > y0 - LINE_PX && ly + y < y0 + BOX_H) drawChar(FONT.cubic, cp, lx + x, ly + y, i < typeQEnd ? th.dim : th.ink);   // 你問的那句淡一點
    x += charW(FONT.cubic, cp);
  }
  if (decoding) drawChar(FONT.cubic, noise.charCodeAt(0), lx + caret.x, ly + caret.y, th.speak);
  if (cursorOn) rect(lx + caret.x + (decoding ? 8 : 1), ly + caret.y + 1, 6, 12, th.speak);
  ctx.restore();
  // 框線：下緣在愛心的位置留缺口
  const hx = affScore >= 0 ? HEARTS * (C.heart_w + 2) / 2 + 5 : 0;
  rect(x0, y0, BOX_W, 1, c); rect(x1, y0, 1, 16, c); rect(x1, y1 - 8, 1, 9, c);
  rect(x1, y0 + 16, 1, y1 - y0 - 24, th.line);
  rect(x0, y1, W / 2 - hx - x0, 1, c); rect(W / 2 + hx, y1, x1 - W / 2 - hx + 1, 1, c);
  if (hx) { rect(W / 2 - hx, y1 - 3, 1, 7, c); rect(W / 2 + hx, y1 - 3, 1, 7, c); }
  // 名字
  const nw = textW(FONT.cubic, NAME_TEXT) + 16, ny = y0 - 11;
  chip(x0, ny, nw, 17, 5, th.accent);
  text(FONT.cubic, NAME_TEXT, x0 + 9, ny + 2, th.sel_ink);
  // 狀態：聽、想、說各有自己的小動畫
  if (statusText) {
    const sc = stateColor(), sw = textW(FONT.cubic, statusText), bw = sw + 32, bx = x1 - bw + 1, by = ny;
    chip(bx, by, bw, 17, 5, th.card); chipLine(bx, by, bw, 17, 5, sc);
    if (state === ST.REC || state === ST.SPEAK) {
      for (let i = 0; i < 4; i++) {
        const want = state === ST.REC ? rand(2, 9) : Math.min(9, 1 + level / 9 * (0.6 + Math.random() * 0.7));
        eq[i] += (want - eq[i]) * 0.55;
        const h = Math.max(1, Math.round(eq[i]));
        rect(bx + 8 + i * 3, by + 8 - (h >> 1), 2, h, sc);
      }
    } else if (state === ST.THINK) { for (let i = 0; i < 3; i++) rect(bx + 8 + i * 4, by + 7, 3, 3, Math.floor(tTick / 4) % 3 === i ? sc : th.line); }
    else { const on = Math.floor(tTick / 10) % 2 === 0; rect(bx + 11, by + 7, 4, 4, on ? sc : th.line); }
    text(FONT.cubic, statusText, bx + 23, by + 2, state === ST.IDLE ? th.ink : sc);
  }
}
function drawMain() {
  rect(0, 0, W, H, th.bg);
  drawFace();
  for (const b of glitchBars) rect(b.x, b.y, b.w, b.h, b.c, 0.8);
  drawTopbar();
  if (dlgShown) { brackets(4, TOP_H + 4, W - 8, BOX_Y - TOP_H - 22, 14, th.frame); drawDialog(); }
  else { shade(270, 320, 0.85); brackets(4, TOP_H + 4, W - 8, H - TOP_H - 8, 14, th.frame); }
  drawHearts();
}

// ---- 設定選單（照 chat_ui_show_menu）----
let menu = null;   // { sel, confirm: 0/1/2, page: "menu"|"msg"|"prog", msg, msgUntil }
function menuRows() {
  const rows = DEFS.map((d) => ({ name: d.name, value: d.labels[set[d.k]], k: d.k }));
  rows.push({ name: "重設好感度", value: "", act: "aff" });
  rows.push({ name: "忘記聊天筆記", value: "", act: "notes" });   // v37：晞亞記得的葬的事（工牌也是同一份）
  rows.push({ name: "劇情進度", value: "", act: "prog" });
  rows.push({ name: "電量", value: battery && battery.soc >= 0 ? battery.soc + "%" : "--", act: "info" });
  rows.push({ name: "離開", value: "", act: "exit" });
  return rows;
}
const ICON = {
  story: [".##...##.", "####.####", "#########", "#########", ".#######.", "..#####..", "...###...", "....#...."],
  speak: ["...#.....", "..##..#..", "####...#.", "####.#.#.", "####.#.#.", "####...#.", "..##..#..", "...#....."],
  bri: ["....#....", ".#.....#.", "...###...", "..#####..", "#.#####.#", "..#####..", "...###...", ".#.....#.", "....#...."],
  scr: ["...###...", "..##.....", ".##......", ".##......", ".##......", ".###...#.", "..#####..", "...###..."],
  speed: ["#...#....", "##..##...", "###.###..", "########.", "########.", "###.###..", "##..##...", "#...#...."],
  mode: ["...###...", "...###...", "...###...", ".#.###.#.", ".#.###.#.", "..#...#..", "...###...", "....#....", "..#####.."],
  voice: ["....#....", "....#.#..", "..#.#.#..", "#.#.#.#.#", "#.#.#.#.#", "..#.#.#..", "....#.#..", "....#...."],
  pitch: ["....####.", "....#..#.", "....#..#.", "....#..#.", ".####..#.", "####.###.", "####.###.", ".##......"],
  crt: ["#########", "#.......#", "#.#####.#", "#.......#", "#.#####.#", "#.......#", "#########", "...###..."],
  aff: [".##...##.", "###.#.###", "####.####", "###.#####", ".###.###.", "..#.###..", "...###...", "....#...."],
  notes: ["...###...", "#########", ".........", ".#######.", ".#.#.#.#.", ".#.#.#.#.", ".#.#.#.#.", ".#######."],
  prog: ["#........", "#######..", "########.", "#######..", "#........", "#........", "#........"],
  info: [".......", "########.", "#......#.", "#.####.##", "#.####.##", "#......#.", "########."],
  exit: ["#####....", "#...#..#.", "#......##", "#..######", "#......##", "#...#..#.", "#####...."],
};
const TIPS = {
  story: "開啟後，跟晞亞解謎、推進劇情。畫面會換成粉紅色。", speak: "關閉後只出字，不念出來。", bri: "調整這個網頁畫面的亮度。",
  scr: "多久沒操作就把畫面關掉。按任意鍵會再打開。", speed: "晞亞說話的快慢。", mode: "按住說話，或按一下開始、再按一下送出。",
  voice: "選晞亞用哪一種聲音說話。", pitch: "數字越高，聲音越細。", crt: "映像管質感。三原色是老電視的紅綠藍格子，粗的顆粒更大。",
  aff: "回到陌生 20 分，不能復原。", notes: "清掉晞亞記下的你的事。", prog: "看主線和支線解到哪裡。", info: "這台裝置現在的電量。", exit: "回到跟晞亞聊天的畫面。",
};
let menuY = -1;   // 選取框的位置（會滑過去）
const rowId = (r) => r.k || r.act;
function header(title, right) {
  rect(0, 0, W, H, th.bg);
  for (let y = 0; y < H; y += 8) for (let x = (y / 8 % 2) * 4 + 2; x < W; x += 8) rect(x, y, 1, 1, "#0D131C");
  const tw = textW(FONT.cubic, title) + 25;
  chip(8, 6, tw, 18, 5, th.accent);
  bold(FONT.cubic, title, 20, 8, th.sel_ink);
  rect(8 + tw + 4, 23, W - tw - 20, 1, th.line); rect(8 + tw + 4, 23, 18, 1, th.frame);
  if (right) text(FONT.chakra, right, W - 9 - textW(FONT.chakra, right), 6, th.dim);
}
function footer(parts) {   // [[鍵, 說明], …]
  const gap = parts.length > 2 ? 8 : 14;
  let w = -gap;
  for (const [k, t] of parts) w += textW(FONT.cubic, k) + 9 + textW(FONT.cubic, t) + gap;
  let x = Math.round((W - w) / 2);
  for (const [k, t] of parts) {
    const kw = textW(FONT.cubic, k) + 5;
    rect(x, 302, kw, 14, th.line);
    text(FONT.cubic, k, x + 3, 303, th.frame);
    x = text(FONT.cubic, t, x + kw + 4, 303, th.dim) + gap;
  }
}
const menuFirst = (n, sel) => (n > MENU_VIS ? Math.max(0, Math.min(n - MENU_VIS, sel - Math.floor(MENU_VIS / 2))) : 0);
function drawMenu() {
  const rows = menuRows(), n = rows.length, sel = menu.sel, first = menuFirst(n, sel);
  header("設定", String(sel + 1).padStart(2, "0") + " / " + String(n).padStart(2, "0"));
  const track = MENU_VIS * MENU_ROW_H - 4, th0 = Math.round(track * MENU_VIS / n);
  rect(234, MENU_TOP, 1, track, th.line);
  rect(233, MENU_TOP + Math.round((track - th0) * first / Math.max(1, n - MENU_VIS)), 3, th0, th.frame);
  const goal = MENU_TOP + (sel - first) * MENU_ROW_H;
  menuY = menuY < 0 ? goal : Math.abs(goal - menuY) < 1.5 ? goal : menuY + (goal - menuY) * 0.6;
  const my = Math.round(menuY), warn = (r) => r.act === "aff" || r.act === "notes";
  chip(8, my, 220, MENU_ROW_H - 2, 5, warn(rows[sel]) ? th.rec : th.sel_bg);
  for (let j = first; j < Math.min(n, first + MENU_VIS); j++) {
    const r = rows[j], y = MENU_TOP + (j - first) * MENU_ROW_H, on = j === sel && Math.abs(my - y) < 8, ty = y + 3;
    const ink = on ? th.sel_ink : warn(r) ? th.rec : th.ink;
    if (!on && j !== sel) rect(16, y + MENU_ROW_H - 2, 204, 1, "#121A24");
    pix(16, y + 6, ICON[rowId(r)], "#", on ? th.sel_ink : warn(r) ? th.rec : th.value);
    (on ? bold : text)(FONT.cubic, r.name, 33, ty, ink);
    const vc = on ? th.sel_ink : th.value, off = on ? "rgba(5,6,10,.28)" : th.line;
    if (r.k) {
      const d = DEFS.find((q) => q.k === r.k), v = set[r.k], m = d.labels.length;
      const lx = 220 - textW(FONT.cubic, r.value);
      text(FONT.cubic, r.value, lx, ty, vc);
      const onoff = m === 2 && d.labels.includes("開啟");
      if (onoff) {   // 開關
        const yes = d.labels[v] === "開啟", sx = 164;
        rect(sx, y + 6, 20, 9, yes ? vc : off); rect(yes ? sx + 11 : sx + 1, y + 7, 8, 7, yes ? (on ? th.sel_bg : th.bg) : (on ? th.sel_ink : th.dim));
      } else {       // 一段一段的刻度，最右邊對齊
        const step = m > 4 ? 4 : 7, bw = step - 2, x0 = Math.min(170, lx - 6) - m * step;
        for (let i = 0; i < m; i++) rect(x0 + i * step, y + 7, bw, 7, (d.k === "voice" || d.k === "mode" ? i === v : i <= v) ? vc : off);
      }
    } else if (r.value) text(FONT.cubic, r.value, 220 - textW(FONT.cubic, r.value), ty, vc);
    else if (r.act !== "exit") pix(214, y + 6, ["#...", "##..", "###.", "####", "###.", "##..", "#..."], "#", on ? th.sel_ink : warn(r) ? th.rec : th.dim);
  }
  // 說明欄
  rect(8, 256, 224, 39, th.card); rect(8, 256, 2, 39, warn(rows[sel]) ? th.rec : th.frame);
  let tx = 17, tyy = 260;
  for (const ch of TIPS[rowId(rows[sel])]) {
    const w = charW(FONT.cubic, ch.codePointAt(0));
    if (tx + w > 226 && !NO_START.has(ch.codePointAt(0))) { tx = 17; tyy += 16; }
    tx += drawChar(FONT.cubic, ch.codePointAt(0), tx, tyy, th.ink);
  }
  const a = rows[sel];
  footer([["▲▼", "選擇"], ["確認", a.k ? "切換" : a.act === "info" ? "—" : a.act === "exit" ? "離開" : "打開"]].filter((q) => q[1] !== "—"));
}
function drawMessage(msg) {   // 空一行以後的部分是按鍵說明
  const [body, keys] = msg.split("\n\n"), lines = body.split("\n"), ask = !!keys, c = ask ? th.rec : th.frame;
  header("設定", VER);
  const h = 40 + lines.length * 18 + (ask ? 24 : 0), y0 = Math.round((H - h) / 2);
  chip(14, y0, 212, h, 8, th.card); chipLine(14, y0, 212, h, 8, c);
  if (ask) for (let x = 24; x < 214; x += 10) line(x, y0 + 9, x + 5, y0 + 4, th.rec);   // 警示斜紋
  let y = y0 + 23;
  lines.forEach((l, i) => { const x = Math.round((W - textW(FONT.cubic, l)) / 2); (i === 0 ? bold : text)(FONT.cubic, l, x, y, i === 0 ? th.ink : th.dim); y += 18; });
  if (ask) {
    const ks = keys.split("\n").map((l) => l.replace(/^再?按(確認鍵|其他鍵)/, "$1 "));
    y += 8;
    ks.forEach((l, i) => {
      const x = 24 + i * 98, w = 94, lx = x + Math.round((w - textW(FONT.cubic, l)) / 2);
      if (i === 0) { chip(x, y, w, 20, 5, th.rec); text(FONT.cubic, l, lx, y + 3, th.bg); }
      else { chipLine(x, y, w, 20, 5, th.dim); text(FONT.cubic, l, lx, y + 3, th.ink); }
    });
  }
}
let progress = null;
function drawProgress() {
  header("劇情進度", "");
  if (!progress) { text(FONT.cubic, "讀取中…", 17, 40, th.dim); footer([["任意鍵", "返回"]]); return; }
  let y = 32;
  const sect = (t) => { text(FONT.cubic, t, 10, y, th.frame); rect(10 + textW(FONT.cubic, t) + 6, y + 7, 214 - textW(FONT.cubic, t), 1, th.line); y += 18; };
  const row = (name, q) => {
    rect(8, y, 224, 20, q.active ? "#14202C" : th.card);
    rect(8, y, 2, 20, q.solved || q.active ? th.frame : th.line);
    text(FONT.cubic, name, 17, y + 3, q.locked ? th.dim : th.ink);
    if (q.solved || q.locked) {
      const v = q.solved ? "已解開" : "需要 ♥" + q.gate;
      text(FONT.cubic, v, 225 - textW(FONT.cubic, v), y + 3, q.solved ? th.value : th.dim);
    } else {
      const v = q.clues + "/" + q.total;
      text(FONT.chakra, v, 225 - textW(FONT.chakra, v), y + 2, th.ink);
      for (let i = 0; i < q.total; i++) rect(196 - (q.total - i) * 9, y + 7, 7, 6, i < q.clues ? th.value : th.line);
    }
    y += 22;
  };
  sect("主線"); progress.main.forEach((q) => row("第" + "一二三"[q.n - 1] + "章", q));
  y += 4; sect("支線"); progress.side.forEach((q) => row("支線 " + q.n, q));
  footer([["任意鍵", "返回"]]);
}

// ---- v40：命盤三頁（跟晞亞說「給我看星盤」叫出來；跟工牌同一個版面）----
// 0 今日運勢、1 西洋星盤、2 紫微十二宮。▲▼ 換頁（紫微頁先換宮位，到底才換頁），確認＝叫晞亞講這一頁，按住 ▼ 離開
let fort = null;   // { p, sel, d: 命盤資料, at: 最後按鍵時間 }
const F_IDLE = 90000, YEL = "#FCEE0A", MUTC = { 祿: "#00FF9C", 權: "#00F0FF", 科: YEL, 忌: "#FF2A6D" };
const F_SIGN = ["牡羊", "金牛", "雙子", "巨蟹", "獅子", "處女", "天秤", "天蠍", "射手", "摩羯", "水瓶", "雙魚"], F_SHORT = "羊牛雙蟹獅處秤蠍射摩瓶魚";
const F_CELL = { 巳: [0, 0], 午: [0, 1], 未: [0, 2], 申: [0, 3], 辰: [1, 0], 酉: [1, 3], 卯: [2, 0], 戌: [2, 3], 寅: [3, 0], 丑: [3, 1], 子: [3, 2], 亥: [3, 3] };
const fDay = () => new Date(Date.now() + 8 * 3600000).toISOString().slice(0, 10);
const fName = (n) => (/宮$/.test(n) ? n : n + "宮");
const tx = (t, x, y, c) => text(FONT.cubic, t, x, y, c), tw = (t) => textW(FONT.cubic, t), txc = (t, x, y, c) => tx(t, Math.round(x - tw(t) / 2), y, c), txr = (t, r, y, c) => tx(t, r - tw(t), y, c);
async function openFort(page) {
  try {
    const r = await fetch("/web/chart/data", { credentials: "same-origin" });
    const d = r.ok ? await r.json() : null;
    if (!d || turn || rec) return;
    menu = null;
    fort = { p: page, sel: d.zw ? Math.max(0, d.zw.pal.findIndex((q) => q.soul)) : 0, d, at: Date.now() };
  } catch (e) { /* 沒網路：留在對話畫面 */ }
}
function closeFort() { fort = null; podStop(); showIdle(); }
function fortKey(k) {
  fort.at = Date.now();
  if (fort.pg) { pgKey(k); return; }
  if (k === "ok") {
    const z = fort.d.zw, q = fort.p === 0 ? "我今天運勢怎樣？" : fort.p === 1 ? "我的星盤怎麼看？" : z ? `我命盤的${fName(z.pal[fort.sel].n)}怎麼看？` : "我的命盤怎麼看？";
    fort = null;
    ask(null, q);
    return;
  }
  const d = k === "up" ? -1 : 1;
  if (fort.p === 2 && fort.d.zw && fort.sel + d >= 0 && fort.sel + d < 12) { fort.sel += d; return; }
  fort.p = (fort.p + d + 3) % 3;
  if (fort.p === 2) fort.sel = d > 0 ? 0 : 11;
}
const fFoot = (a) => footer([["▲▼", a], ["確認", "聽她說"], ["按住▼", "離開"]]);
function drawToday(c) {
  const d = c.days[fDay()], z = c.zw;
  header("今日運勢", fDay().slice(5).replace("-", "/"));
  if (!d) { tx("今天的資料用完了。", 17, 44, th.ink); tx("打開網頁的命盤頁就會更新。", 17, 62, th.dim); fFoot("換頁"); return; }
  const moon = /月亮在(..)(?:（你的第(\d+)宮）)?/.exec(d.t), mt = moon ? `月亮 ${moon[1]}${moon[2] ? `・第${moon[2]}宮` : ""}` : "";
  let y = 32;
  rect(8, y, 224, 42, th.card); rect(8, y, 2, 42, YEL);
  if (z && d.ix) {
    const p = z.pal[d.ix[3]], st = p.maj.map((q) => q[0]).join(" ") || "空宮";
    tx("命宮走到", 17, y + 3, th.dim); bold(FONT.cubic, fName(p.n), 71, y + 3, YEL);
    txr((/^流日(..)/.exec(d.t) || ["", ""])[1] + "日", 225, y + 3, th.dim); tx(st, 17, y + 22, th.ink); txr(mt, 225, y + 22, th.ink);
    y += 49;
    [...d.t.matchAll(/([^；、，。]{2})化([祿權科忌])在(.+?宮)/g)].slice(0, 4).forEach((m, i) => {
      const x = 8 + (i % 2) * 113, yy = y + (i >> 1) * 27, col = MUTC[m[2]];
      rect(x, yy, 111, 23, th.card); chip(x, yy, 21, 23, 5, col); txc(m[2], x + 11, yy + 5, th.bg);
      tx(m[1], x + 27, yy + 5, th.ink); txr(m[3], x + 106, yy + 5, col);
    });
    y += 61;
  } else { tx("今天的月亮", 17, y + 3, th.dim); tx(mt, 17, y + 22, th.ink); y += 52; }
  const sect = (t) => { tx(t, 10, y, th.frame); rect(16 + tw(t), y + 7, 214 - tw(t), 1, th.line); y += 18; };
  const tr = [...d.t.matchAll(/行運(.+?)本命(..)/g)];
  sect("星象");
  if (!tr.length) { tx("今天沒有特別的相位", 20, y, th.dim); y += 17; }
  for (const m of tr) { rect(11, y + 6, 3, 3, th.frame); tx(`${m[1]} 本命${m[2]}`, 20, y, th.ink); y += 17; }
  const re = /逆行中：(.+?)。/.exec(d.t);
  if (re) {
    y += 5; sect("逆行中");
    let x = 10;
    for (const n of re[1].split("、")) { const w = tw(n) + 12; if (x + w > 232) { x = 10; y += 21; } chipLine(x, y, w, 18, 4, th.rec); tx(n, x + 6, y + 2, th.rec); x += w + 5; }
  }
  fFoot("換頁");
}
function circle(cx, cy, r, c) { let x = r, y = 0, e = 1 - r; while (x >= y) { for (const [a, b] of [[x, y], [y, x], [-x, y], [-y, x], [x, -y], [y, -x], [-x, -y], [-y, -x]]) rect(cx + a, cy + b, 1, 1, c); y++; if (e < 0) e += 2 * y + 1; else { x--; e += 2 * (y - x) + 1; } } }
function drawWheel(c) {
  const w = c.west, cx = 120, cy = 139, ref = w.asc == null ? 0 : w.asc, G = "#2B3A4C";
  header("西洋星盤", "2 / 3");
  const at = (l, r) => { const q = (180 + l - ref) * Math.PI / 180; return [cx + r * Math.cos(q), cy - r * Math.sin(q)]; };
  const ray = (l, a, b, col) => { const p = at(l, a), q = at(l, b); line(p[0], p[1], q[0], q[1], col); };
  for (const r of [108, 90, 50]) circle(cx, cy, r, G);
  for (let i = 0; i < 12; i++) { ray(i * 30, 108, 50, G); const p = at(i * 30 + 15, 99); txc(F_SHORT[i], p[0], Math.round(p[1]) - 8, th.frame); }
  for (const q of w.aspects) if (q.t !== "合") { const p = at(w.planets[q.a].lon, 49), r = at(w.planets[q.b].lon, 49); line(p[0], p[1], r[0], r[1], q.t === "三分" || q.t === "六合" ? "#0A7F88" : "#8A1B40"); }
  if (w.asc != null) { ray(w.mc, 90, 50, th.ink); ray(w.asc, 90, 50, YEL); }
  const put = [];
  for (const p of [...w.planets].sort((a, b) => a.lon - b.lon)) {   // 太近的往內錯開
    let k = 0;
    while (k < 2 && put.some((o) => { const d = Math.abs(o.l - p.lon); return o.k === k && Math.min(d, 360 - d) < 11 + k * 2; })) k++;
    put.push({ l: p.lon, k });
    const q = at(p.lon, 82 - k * 13), x = Math.round(q[0]), y = Math.round(q[1]);
    rect(x - 6, y - 7, 13, 14, th.bg); txc(p.k, x, y - 8, p.retro ? th.rec : th.ink);
  }
  const sg = (l) => F_SIGN[Math.floor(l / 30)] + Math.floor(l % 30) + "°";
  const box = [["太陽", w.planets[0].lon, th.ink], ["月亮", w.planets[1].lon, th.ink], ["上升", w.asc, YEL]];
  box.forEach(([n, l, col], i) => { const x = 8 + i * 75; rect(x, 254, 74, 40, th.card); rect(x, 254, 2, 40, col); tx(n, x + 8, 257, th.dim); tx(l == null ? "不知道" : sg(l), x + 8, 274, l == null ? th.dim : col); });
  fFoot("換頁");
}
function drawZiwei(c) {
  const z = c.zw;
  if (!z) { header("紫微十二宮", "3 / 3"); tx("沒有出生時間，排不出紫微。", 17, 44, th.ink); tx("到網頁的命盤頁補上時間就有。", 17, 62, th.dim); fFoot("換頁"); return; }
  rect(0, 0, W, H, th.bg);
  const d = c.days[fDay()], ix = (d && d.ix) || [], LT = [["限", "#6B8794"], ["年", th.rec], ["月", "#00F0FF"], ["日", YEL]];
  z.pal.forEach((p, i) => {
    const [r, k] = F_CELL[p.eb], x = k * 60, y = r * 74 + 2, on = i === fort.sel;
    rect(x + 1, y + 1, 58, 72, on ? "#0B2A33" : "#0A0D15");
    if (p.soul || on) { const col = on ? th.frame : th.rec; rect(x + 1, y + 1, 58, 1, col); rect(x + 1, y + 72, 58, 1, col); rect(x + 1, y + 1, 1, 72, col); rect(x + 58, y + 1, 1, 72, col); }
    if (!p.maj.length) tx("空宮", x + 5, y + 4, th.dim);
    p.maj.forEach((q, j) => { const e = tx(q[0], x + 5, y + 4 + j * 16, YEL); if (q[2]) { rect(e + 2, y + 5 + j * 16, 14, 14, MUTC[q[2]]); tx(q[2], e + 3, y + 4 + j * 16, th.bg); } });
    let rx = x + 56;
    LT.forEach(([t, col], j) => { if (ix[j] === i) { rect(rx - 14, y + 39, 14, 14, col); tx(t, rx - 13, y + 38, th.bg); rx -= 16; } });
    tx(p.n, x + 5, y + 56, on ? th.frame : th.ink); tx(p.eb, x + 43, y + 56, th.dim);
  });
  const p = z.pal[fort.sel], o = z.pal[(fort.sel + 6) % 12];
  rect(62, 78, 116, 144, th.card); brackets(62, 78, 116, 144, 9, th.frame);
  bold(FONT.cubic, fName(p.n) + (p.body ? "・身" : ""), 70, 84, th.frame); txr(p.hs + p.eb, 171, 84, th.dim); rect(70, 101, 100, 1, th.line);
  tx(p.maj.length ? "主星" : "借星", 70, 106, th.dim); tx((p.maj.length ? p : o).maj.map((q) => q[0]).join(" "), 100, 106, YEL);
  tx("輔星", 70, 124, th.dim);
  const mi = p.min.map((q) => q[0]);
  if (!mi.length) tx("無", 100, 124, th.dim);
  for (let k = 0; k < Math.min(6, mi.length); k += 2) tx(mi.slice(k, k + 2).join(" "), 100, 124 + k * 8, th.ink);
  tx("大限", 70, 175, th.dim); tx(`${p.rng[0]}～${p.rng[1]} 歲`, 100, 175, th.ink);
  rect(70, 194, 100, 1, th.line); tx(`屬${z.zodiac}・${z.ju}`, 70, 199, th.dim);
  fFoot("換宮");
}
function drawFort() { if (fort.pg) { drawPg(fort); return; } [drawToday, drawWheel, drawZiwei][fort.p](fort.d); }

// ---- v41：日記、Podcast 清單、播放器（跟工牌的 page_ui.c 同一份資料、同一個版面）----
let podEl = null, podAt = 0;   // 播 Podcast 用的播放器（直接播節目原本的網址）
const podWave = new Array(32).fill(0);
async function podFind(o) {   // v42：伺服器查不到的節目，改由瀏覽器問 Apple 的公開目錄
  let l = [];
  try {
    const r = await fetch("https://itunes.apple.com/search?media=podcast&country=TW&limit=6&term=" + encodeURIComponent(o.q), { signal: AbortSignal.timeout(8000) });
    if (!r.ok) throw new Error("HTTP " + r.status);
    l = ((await r.json()).results || []).filter((x) => x.feedUrl).map((x) => ({ n: String(x.collectionName).slice(0, 60), f: x.feedUrl }));
  } catch (e) { if (!turn && !rec) setAnswer("節目目錄沒有回應（" + (e.message || e) + "）。可以直接貼節目的 RSS 網址。"); return; }
  if (!turn && !rec) ask(null, "#pod got " + JSON.stringify({ ...o, l }));
}
function openPg(m) {
  if (m.find) { if (!turn && !rec) podFind(m.find); return; }
  const rows = String(m.s).split("\n").filter(Boolean).map((l) => l.split("\t"));
  if (!rows.length || turn || rec) return;
  menu = null;
  fort = { pg: rows[0][0], r: rows, sel: 0, at: Date.now(), n: rows.filter((q) => /^[esir]$/.test(q[0])).length };
  if (fort.pg !== "P") return;
  podEl = podEl || new Audio();
  podEl.preload = "auto";
  podEl.src = m.u;
  fort.src = m.u; fort.pos = +m.pos || 0; fort.st = 1;
  const el = podEl, f = fort;
  el.onloadedmetadata = () => { if (f.pos > 0) el.currentTime = f.pos; };
  el.onended = () => { f.st = 2; podSave(); };
  el.onerror = () => { if (fort === f && f.st === 1) { f.st = 0; f.bad = 1; } };
  setVolumeOut();
  el.play().catch(() => { f.st = 0; });
  podAt = Date.now();
}
function podSave() {   // 告訴伺服器聽到哪：工牌和網頁接得起來
  if (!podEl || !podEl.currentTime) return;
  fetch("/web/chat?vo=0", { method: "POST", credentials: "same-origin", keepalive: true, headers: { "content-type": "application/json" }, body: JSON.stringify({ text: "#pod pos " + Math.floor(podEl.currentTime) }) }).catch(() => {});
}
function podStop() { if (podEl && podEl.src && !podEl.paused) { podEl.pause(); podSave(); } }
addEventListener("pagehide", podStop);
function pgKey(k) {
  const f = fort;
  if (f.pg === "P") {
    if (k !== "ok") { volumeApply(k === "up" ? 10 : -10); return; }
    if (f.st === 2) { fort = null; ask(null, "#pod list"); return; }
    if (f.st === 1) { f.st = 0; podEl.pause(); podSave(); } else { f.bad = 0; f.st = 1; podEl.play().catch(() => { f.st = 0; f.bad = 1; }); }
    return;
  }
  if (k !== "ok") { f.sel = (f.sel + (k === "up" ? -1 : 1) + f.n) % f.n; return; }
  const q = f.pg === "D" ? "#diary " + f.sel : (+f.r[0][1] ? "#pod play " : "#pod open ") + f.sel;
  fort = null;
  ask(null, q);
}
const hms = (n) => { n = Math.max(0, Math.floor(n)); const z = (v) => String(v).padStart(2, "0"); return n >= 3600 ? `${Math.floor(n / 3600)}:${z(Math.floor(n / 60) % 60)}:${z(n % 60)}` : `${z(Math.floor(n / 60))}:${z(n % 60)}`; };
function drawPg(f) { (f.pg === "D" ? drawDiary : f.pg === "K" ? drawPods : drawPlayer)(f); }
function drawDiary(f) {
  let i = -1, k = -1;
  while (++i < f.r.length) if (f.r[i][0] === "e" && ++k === f.sel) break;
  const e = f.r[i];
  header("晞亞的日記", ""); txr(e[1], 231, 6, th.dim);
  rect(8, 31, 224, 264, th.card); rect(8, 31, 2, 264, th.frame);
  for (let j = 0; j < 12; j++) rect(18, 71 + j * 17, 206, 1, "#18232F");
  tx("心情", 18, 36, th.dim); chip(46, 35, tw(e[2]) + 12, 17, 4, ["#00FF9C", "#00F0FF", YEL, "#FF2A6D"][e[3] & 3]); tx(e[2], 52, 36, th.bg);
  for (let j = 0; ++i < f.r.length && j < 12; j++) {
    const [t, v] = f.r[i], y = 56 + j * 17;
    if (t === "x") rect(18, y + 1, Math.max(12, Math.min(206, +v)), 13, "#2A3644");
    else if (t === "l" || t === "y") tx(v || "", 18, y, t === "y" ? "#FF2A6D" : th.ink);
    else break;
  }
  if (+e[4]) { ["##.##", "#####", "#####", ".###.", "..#.."].forEach((q, y) => [...q].forEach((c, x) => { if (c === "#") rect(19 + x, 266 + y, 1, 1, "#FF2A6D"); })); tx(`好感度 ${e[4]} 解鎖`, 29, 261, "#FF2A6D"); }
  tx(`${f.sel + 1} / ${f.n} 篇`, 18, 277, th.dim);
  footer([["▲▼", "換天"], ["確認", "聽她念"], ["按住▼", "離開"]]);
}
function drawPods(f) {
  const h = f.r[0], eps = +h[1], last = f.r[f.r.length - 1], res = last[0] === "r" ? last : null, items = f.n - (res ? 1 : 0), rh = eps ? 53 : 54;
  const vis = !eps && (res || items <= 4) ? 4 : 5, mx = Math.max(0, items - vis), first = f.sel >= items ? mx : Math.max(0, Math.min(mx, f.sel - vis + 1));
  f.lay = { first, vis, rh, items };
  header(h[2], ""); txr(h[3], 231, 6, th.dim);
  if (items > vis) { const tr = vis * rh - 5, q = Math.floor(tr * vis / items); rect(235, 32, 1, tr, th.line); rect(234, 32 + Math.floor((tr - q) * first / mx), 3, q, th.frame); }
  for (let j = first; j < items && j < first + vis; j++) {
    const r = f.r[j + 1], y = 32 + (j - first) * rh, on = j === f.sel, ink = on ? th.bg : th.ink, sub = on ? "#0B3A42" : th.dim;
    if (on) chip(8, y, 224, rh - 5, 7, th.frame); else rect(8, y, 224, rh - 5, th.card);
    if (eps) {
      const pc = +r[3];
      tx(r[1], 18, y + 6, pc >= 100 && !on ? th.dim : ink); tx(r[2], 18, y + 25, sub);
      if (pc >= 100) txr("聽過", 222, y + 25, sub); else if (pc > 0) { rect(162, y + 31, 60, 4, on ? "#0B8A96" : th.line); rect(162, y + 31, Math.max(2, Math.floor(60 * pc / 100)), 4, on ? th.bg : YEL); }
    } else {
      if (on) bold(FONT.cubic, r[1], 20, y + 7, ink); else tx(r[1], 20, y + 7, ink);
      tx(r[2], 20, y + 27, sub);
      if (r[3] === "新集") { chip(186, y + 6, 34, 17, 4, "#FF2A6D"); tx(r[3], 191, y + 7, "#E8F6FF"); } else txr(r[3], 222, y + 7, sub);
    }
  }
  if (res) {
    const on = f.sel === items;
    if (on) chip(8, 252, 224, 43, 7, YEL); else { rect(8, 252, 224, 43, th.card); rect(8, 252, 2, 43, YEL); }
    tx("接著聽", 17, 256, on ? th.bg : YEL); txr(res[2], 225, 256, on ? th.bg : th.dim); tx(res[1], 17, 275, on ? th.bg : th.ink);
  }
  footer([["▲▼", "選擇"], ["確認", eps || (res && f.sel === items) ? "播放" : "打開"], ["按住▼", "離開"]]);
}
function drawPlayer(f) {
  const p = f.r[0], len = podEl && isFinite(podEl.duration) && podEl.duration > 0 ? podEl.duration : +p[5], pos = Math.min(len || 1e9, (podEl && podEl.currentTime) || f.pos), now = Date.now();
  if (f.st === 1 && now - podAt > 130) { podAt = now; podWave.push(podEl && !podEl.paused && podEl.readyState > 2 ? 15 + Math.random() * 75 : 0); podWave.shift(); }   // 別的網站的聲音讀不到音量，波形只是裝飾
  if (f.st === 1) f.at = now;   // 播著就不會自己關掉
  header(f.st === 1 ? "播放中" : f.st === 2 ? "播完了" : "暫停", "");
  for (let i = 0; i < 10; i++) rect(172 + i * 6, 18 - i, 4, 3 + i, volume > i * 10 ? th.frame : th.line);
  brackets(12, 34, 216, 112, 12, th.frame);
  podWave.forEach((v, i) => { const q = 3 + Math.floor((f.st === 1 ? v : 0) * 84 / 100); for (let k = 0; k < q; k += 5) rect(24 + i * 6, 90 - (q >> 1) + k, 4, 3, f.st !== 1 ? th.line : i > 26 ? th.ink : th.frame); });
  bold(FONT.cubic, p[2], 16, 156, YEL); tx(p[3], 16, 175, th.ink); tx(p[4], 16, 193, th.dim);
  const w = len > 0 ? Math.floor(208 * pos / len) : 0;
  rect(16, 220, 208, 4, th.line); rect(16, 220, w, 4, th.frame); rect(14 + w, 216, 5, 12, th.ink);
  tx(hms(pos), 16, 230, th.ink); if (len > 0) txr(hms(len), 224, 230, th.dim);
  rect(8, 254, 224, 40, th.card); rect(8, 254, 2, 40, "#FF2A6D");
  tx(f.bad ? "「播不出來，再按一次確認。」" : f.st === 1 ? p[7] : f.st === 2 ? "「播完了。換一個？」" : p[8], 17, 258, th.ink); tx("跟我說話的時候會先停下來", 17, 276, th.dim);
  footer([["▲▼", "音量"], ["確認", f.st === 1 ? "暫停" : f.st === 2 ? "選節目" : "繼續"], ["按住▼", "離開"]]);
}

// ---- 螢幕開關、亮度 ----
let screenOff = false, lastInput = Date.now();
function applyBright() { cv.style.filter = screenOff ? "brightness(0)" : "brightness(" + BRIGHT[set.bri] / 100 + ")"; }
function wakeInput() {   // 有按鍵：記下時間。螢幕關著就打開（這一下不做別的事）
  lastInput = Date.now();
  if (screenOff) { screenOff = false; applyBright(); return true; }
  return false;
}

function render() {
  ctx.imageSmoothingEnabled = false;
  if (fort) drawFort();
  else if (!menu) drawMain();
  else if (menu.page === "msg") drawMessage(menu.msg);
  else if (menu.page === "prog") drawProgress();
  else drawMenu();
  if (CRT) return CRT(glitchLeft > 0 && !menu && !fort ? 6 : 0, S, set.crt);
  flat2d.imageSmoothingEnabled = false;
  flat2d.drawImage(low, 0, 0, cv.width, cv.height);
}

// ---- 聲音：播放回答（串流 MP3）＋對嘴用的音量 ----
let actx = null, analyser = null, gain = null, audioEl = null, levelBuf = null;
function audioInit() {
  if (actx) { if (actx.state === "suspended") actx.resume().catch(() => {}); return; }
  const AC = window.AudioContext || window.webkitAudioContext;
  if (!AC) return;
  actx = new AC();
  audioEl = new Audio();
  audioEl.preload = "auto";
  try {
    const src = actx.createMediaElementSource(audioEl);
    analyser = actx.createAnalyser();
    analyser.fftSize = 512;
    levelBuf = new Float32Array(analyser.fftSize);
    gain = actx.createGain();
    src.connect(analyser); analyser.connect(gain); gain.connect(actx.destination);
  } catch (e) { analyser = null; }
  setVolumeOut();
}
function setVolumeOut() { if (gain) gain.gain.value = volume / 100; else if (audioEl) audioEl.volume = volume / 100; }
function levelTick() {
  if (!analyser || state !== ST.SPEAK) { level = 0; return; }
  analyser.getFloatTimeDomainData(levelBuf);
  let s = 0;
  for (let i = 0; i < levelBuf.length; i++) s += levelBuf[i] * levelBuf[i];
  level = Math.min(100, Math.round(Math.sqrt(s / levelBuf.length) * 400));
}
// 一輪回答的語音：支援 MediaSource 的瀏覽器邊收邊播，不支援的收完再播
function makePlayer(onStart, onEnd) {
  const p = { chunks: [], done: false, started: false, stopped: false, ms: null, sb: null, queue: [] };
  const MS = window.MediaSource;
  const start = () => {
    if (p.started || p.stopped) return;
    p.started = true;
    audioEl.onplaying = () => onStart();
    audioEl.onended = () => { if (!p.stopped) onEnd(); };
    audioEl.onerror = () => { if (!p.stopped) onEnd(); };
    audioEl.play().catch(() => { if (!p.stopped) onEnd(); });
  };
  if (audioEl && MS && MS.isTypeSupported && MS.isTypeSupported("audio/mpeg")) {
    p.ms = new MS();
    audioEl.src = URL.createObjectURL(p.ms);
    p.ms.addEventListener("sourceopen", () => {
      try { p.sb = p.ms.addSourceBuffer("audio/mpeg"); } catch (e) { p.sb = null; return; }
      p.sb.addEventListener("updateend", pump);
      pump();
    });
  }
  function pump() {
    if (!p.sb || p.sb.updating || p.stopped) return;
    if (p.queue.length) {
      const n = p.queue.reduce((t, c) => t + c.length, 0), all = new Uint8Array(n);
      let o = 0;
      for (const c of p.queue) { all.set(c, o); o += c.length; }
      p.queue = [];
      try { p.sb.appendBuffer(all); } catch (e) { /* 壞掉就算了 */ }
      if (!p.started && n) setTimeout(start, 0);
      return;
    }
    if (p.done && p.ms.readyState === "open") { try { p.ms.endOfStream(); } catch (e) {} }
  }
  p.push = (u8) => {
    if (p.stopped) return;
    p.got = true;
    if (p.ms) { p.queue.push(u8); pump(); } else p.chunks.push(u8);
  };
  p.end = () => {
    p.done = true;
    if (p.ms) {
      if (!p.got) { p.stopped = true; onEnd(); return; }   // 這輪沒有語音
      pump();
      return;
    }
    if (!audioEl || !p.chunks.length) { onEnd(); return; }
    audioEl.src = URL.createObjectURL(new Blob(p.chunks, { type: "audio/mpeg" }));
    start();
  };
  p.stop = () => { p.stopped = true; try { audioEl.pause(); } catch (e) {} };
  return p;
}

// ---- 對話 ----
let turn = null;   // 正在進行的這一輪 { ctrl, player, text, ended, audio }
let pendingTalk = false;
function setState(s, st) { state = s; if (st !== undefined) statusText = st; if (s === ST.REC && mood) mood = 0; }
function showIdle() {
  if (!online) setState(ST.OFFLINE, "連不上伺服器");
  else setState(ST.IDLE, set.mode === 1 ? "按一下確認鍵開始聊天" : "按住確認鍵說話");
}
function setAnswer(t) { typeSet(t, false); idleTicks = 0; }
function opts() {
  const q = new URLSearchParams();
  q.set("vo", set.speak === 0 ? "1" : "0");
  q.set("v", VOICES[set.voice]); q.set("p", PITCHES[set.pitch]); q.set("r", RATES[set.speed]);
  if (affRst) q.set("ar", "1");
  if (notesRst) q.set("nr", "1");
  if (smPending) q.set("sm", String(set.story));
  return q.toString();
}
function interrupt() {
  if (!turn) return;
  turn.dead = true;
  try { turn.ctrl.abort(); } catch (e) {}
  if (turn.player) turn.player.stop();
  turn = null;
}
// v38：選項對話的按鈕，按下去等於把那句打字送出
function showOpts(list) {
  $("opts").replaceChildren(...(list || []).map((s) => {
    const b = document.createElement("button");
    b.type = "button";
    b.textContent = s;
    b.onclick = () => { b.blur(); ask(null, s); };
    return b;
  }));
}
async function ask(body, typed) {
  fort = null;
  podStop();
  interrupt();
  showOpts([]);
  audioInit();
  const t = { ctrl: new AbortController(), text: typed && typed[0] !== "#" ? "你問：" + typed + "\n" : "", ended: false, audioDone: false, dead: false, spoke: false };
  turn = t;
  poke = true;
  setState(ST.THINK, typed ? "思考中…" : "傳送中…");
  if (typed) setAnswer(t.text);
  const speakOn = set.speak === 0;
  const finish = () => {
    if (t.dead || !t.ended || (speakOn && !t.audioDone)) return;
    turn = null;
    if (!t.pg && !t.text.replace(/^你問：.*\n/, "").trim()) { setAnswer(t.text + "（沒有回應）"); }
    showIdle();
    loadState();
    if (pendingTalk) { pendingTalk = false; startRec(); }
    else if (t.pg) openPg(t.pg);   // v41 日記、Podcast
    else if (t.page != null) openFort(t.page);   // v40：她說完就把那一頁叫出來
  };
  t.player = speakOn && audioEl ? makePlayer(() => { if (!t.dead) setState(ST.SPEAK, "回答中"); },
    () => { t.audioDone = true; finish(); }) : null;
  if (!t.player) t.audioDone = true;
  try {
    const isWav = body instanceof Blob;
    const r = await fetch("/web/chat?" + opts(), {
      method: "POST", signal: t.ctrl.signal,
      headers: { "content-type": isWav ? "audio/wav" : "application/json" },
      body: isWav ? body : JSON.stringify({ text: typed }),
    });
    if (r.status === 401) { showLogin(); throw new Error("請先登入"); }
    if (!r.ok) throw new Error("伺服器回應 " + r.status);
    online = true;
    if (affRst) { affRst = false; localStorage.removeItem("aff_rst"); }
    if (notesRst) { notesRst = false; localStorage.removeItem("notes_rst"); }
    if (smPending) { smPending = false; localStorage.removeItem("sm_p"); }
    if (!typed) setState(ST.THINK, "思考中…");
    const rd = r.body.getReader(), dec = new TextDecoder();
    let buf = "";
    for (;;) {
      const { done, value } = await rd.read();
      if (done) break;
      if (t.dead) return;
      buf += dec.decode(value, { stream: true });
      let i;
      while ((i = buf.indexOf("\n")) >= 0) {
        const ln = buf.slice(0, i);
        buf = buf.slice(i + 1);
        if (!ln) continue;
        let m;
        try { m = JSON.parse(ln); } catch (e) { continue; }
        if (m.t === "T") {
          t.text += m.s;
          // 語音關掉：回答的字一出來就當作開始回答（照工牌 cb_text）
          if ((!speakOn || !t.player) && !t.spoke && (!t.text.startsWith("你問：") || /\n./.test(t.text))) { t.spoke = true; setState(ST.SPEAK, "回答中"); }
          setAnswer(t.text);
        } else if (m.t === "M") {
          const f = m.m.split(",");
          const names = ["normal", "happy", "surprised", "think", "wink"];
          const mi = names.indexOf(f[0]);
          if (mi >= 0) mood = mi;
          if (f.length >= 3) { affScore = +f[1]; affFloor = +f[2]; }
          if (f.length >= 4) setStory(f[3] === "1", false);
        } else if (m.t === "C") {
          if (Array.isArray(m.o)) showOpts(m.o);
        } else if (m.t === "V") {
          if (m.s) t.pg = m;
          else if (m.p >= 0 && m.p <= 2) t.page = m.p | 0;
        } else if (m.t === "A") {
          if (t.player) t.player.push(Uint8Array.from(atob(m.b), (c) => c.charCodeAt(0)));
        }
      }
    }
    t.ended = true;
    if (t.player) t.player.end();
    finish();
  } catch (e) {
    if (t.dead) return;
    if (turn === t) turn = null;
    if (t.player) t.player.stop();
    online = navigator.onLine !== false && !/Failed to fetch|NetworkError|Load failed/.test(String(e.message));
    setAnswer((t.text ? t.text : "") + "出錯了：" + (e.message || e));
    setState(ST.ERROR, "錯誤");
    setTimeout(() => { if (state === ST.ERROR && !turn) showIdle(); }, 4000);
  }
}
function sendTyped() {
  const v = $("in").value.replace(/\s+/g, " ").trim();
  if (!v) return;
  $("in").value = "";
  wakeInput();
  if (menu) return;
  egg = null;
  if (rec) stopRec(false);
  ask(null, v.slice(0, 200));
}

// ---- 錄音（瀏覽器麥克風 → 16kHz WAV → 伺服器聽寫，跟工牌同一條路）----
let rec = null, micStream = null;
async function startRec() {
  if (rec || menu) return;
  interrupt();
  audioInit();
  if (!actx || !navigator.mediaDevices || !navigator.mediaDevices.getUserMedia) {
    setAnswer("這個瀏覽器不能錄音，可以改用下面的打字。");
    setState(ST.ERROR, "錯誤");
    setTimeout(() => { if (state === ST.ERROR && !turn) showIdle(); }, 4000);
    return;
  }
  egg = null;
  poke = true;
  try {
    if (!micStream) micStream = await navigator.mediaDevices.getUserMedia({ audio: { echoCancellation: true, noiseSuppression: true, autoGainControl: true } });
  } catch (e) {
    setAnswer("沒辦法用麥克風：" + (e.message || e.name) + "\n可以改用下面的打字。");
    setState(ST.ERROR, "錯誤");
    setTimeout(() => { if (state === ST.ERROR && !turn) showIdle(); }, 4000);
    return;
  }
  if (rec || menu || (set.mode === 0 && !held.ok)) { showIdle(); return; }   // 第一次要等瀏覽器問麥克風權限：放開了就不錄
  const src = actx.createMediaStreamSource(micStream);
  const proc = actx.createScriptProcessor(4096, 1, 1);
  const mute = actx.createGain(); mute.gain.value = 0;
  const r = { src, proc, mute, chunks: [], t0: Date.now(), rate: actx.sampleRate, started: false, quietMs: 0, floor: 0, floorN: 0, tap: set.mode === 1 };
  rec = r;
  proc.onaudioprocess = (ev) => {
    if (rec !== r) return;
    const d = ev.inputBuffer.getChannelData(0);
    r.chunks.push(new Float32Array(d));
    // 按一下模式：照工牌的 VAD（開頭 0.3 秒當背景音量，講完安靜 1.2 秒就結束，6 秒沒說話就取消）
    if (r.tap) {
      let s = 0;
      for (let i = 0; i < d.length; i++) s += d[i] * d[i];
      const rms = Math.sqrt(s / d.length), ms = d.length / r.rate * 1000, el = Date.now() - r.t0;
      if (el < 300) { r.floor += rms; r.floorN++; return; }
      const base = r.floorN ? r.floor / r.floorN : 0.005;
      let thr = Math.max(base * 3, 0.02);
      if (r.started) thr = thr * 2 / 3;
      if (rms > thr) { r.loud = (r.loud || 0) + 1; r.quietMs = 0; if (r.loud >= 2) r.started = true; }
      else { r.loud = 0; if (r.started) r.quietMs += ms; }
      if (r.started && r.quietMs >= 1200) setTimeout(() => stopRec(true), 0);
      else if (!r.started && el >= 6000) setTimeout(() => { stopRec(false); setAnswer("沒聽到聲音，再按一下說一次。"); showIdle(); }, 0);
    }
  };
  src.connect(proc); proc.connect(mute); mute.connect(actx.destination);
  setState(ST.REC, r.tap ? "聆聽中 1 秒" : "錄音中 1 秒");
  r.timer = setInterval(() => {
    const sec = Math.floor((Date.now() - r.t0) / 1000) + 1;
    if (rec === r) statusText = (r.tap ? "聆聽中 " : "錄音中 ") + sec + " 秒";
    if (Date.now() - r.t0 >= MAX_RECORD_MS) stopRec(true);
  }, 200);
}
function stopRec(send) {
  const r = rec;
  if (!r) return;
  rec = null;
  clearInterval(r.timer);
  try { r.src.disconnect(); r.proc.disconnect(); r.mute.disconnect(); } catch (e) {}
  if (!send) { showIdle(); return; }
  const n = r.chunks.reduce((t, c) => t + c.length, 0);
  if (n / r.rate < 0.3) { setAnswer("太短了，按住再說一次。"); showIdle(); return; }
  ask(toWav(r.chunks, n, r.rate), null);
}
function toWav(chunks, n, rate) {
  const all = new Float32Array(n);
  let o = 0;
  for (const c of chunks) { all.set(c, o); o += c.length; }
  const out = Math.floor(n * 16000 / rate), pcm = new Int16Array(out), step = rate / 16000;
  for (let i = 0; i < out; i++) {   // 簡單平均降取樣到 16kHz
    const a = Math.floor(i * step), b = Math.min(n, Math.floor((i + 1) * step));
    let s = 0;
    for (let k = a; k < b; k++) s += all[k];
    const v = b > a ? s / (b - a) : all[a] || 0;
    pcm[i] = Math.max(-32768, Math.min(32767, Math.round(v * 32767)));
  }
  const buf = new ArrayBuffer(44 + pcm.length * 2), dv = new DataView(buf);
  const str = (off, s) => { for (let i = 0; i < s.length; i++) dv.setUint8(off + i, s.charCodeAt(i)); };
  str(0, "RIFF"); dv.setUint32(4, 36 + pcm.length * 2, true); str(8, "WAVE"); str(12, "fmt ");
  dv.setUint32(16, 16, true); dv.setUint16(20, 1, true); dv.setUint16(22, 1, true); dv.setUint32(24, 16000, true);
  dv.setUint32(28, 32000, true); dv.setUint16(32, 2, true); dv.setUint16(34, 16, true); str(36, "data");
  dv.setUint32(40, pcm.length * 2, true);
  new Int16Array(buf, 44).set(pcm);
  return new Blob([buf], { type: "audio/wav" });
}

// ---- 劇情模式、好感度、狀態 ----
function setStory(on, fromUser) {
  th = THEMES[on ? 1 : 0];
  document.body.classList.toggle("story", on);
  if (set.story !== (on ? 1 : 0)) { set.story = on ? 1 : 0; setSave("story"); }
}
async function loadState() {
  try {
    const r = await fetch("/web/state", { cache: "no-store" });
    if (r.status === 401) { showLogin(); return false; }
    const s = await r.json();
    if (!affRst) { affScore = s.score; affFloor = s.floor; }
    if (!smPending) setStory(!!s.mode, false);
    progress = s.quests;
    online = true;
    return true;
  } catch (e) { online = false; return true; }
}
function showLogin() { $("login").style.display = "flex"; setTimeout(() => $("pw").focus(), 50); }

// ---- 按鍵（螢幕下的三顆鍵、鍵盤方向鍵和空白鍵）----
const held = { up: false, down: false, ok: false };
let holdTimer = null, volBefore = 0, eggKeys = [];
function volumeApply(d) {
  volume = Math.max(10, Math.min(100, volume + d));
  localStorage.setItem("vol", String(volume));
  setVolumeOut();
}
setInterval(() => { if (podEl) { podEl.volume = volume / 100; if (!fort || fort.pg !== "P") podStop(); } }, 200);   // 離開播放器就停
function keyDown(k) {
  if (held[k]) return;
  held[k] = true;
  $(k === "up" ? "kUp" : k === "down" ? "kDn" : "kOk").classList.add("down");
  audioInit();
  if (wakeInput()) return;
  if (egg) { egg = null; faceFrame = -1; }
  if (menu) { menuKey(k); return; }
  if (fort) {   // 上下鍵放開才算（按住 ▼ 2 秒＝離開）
    if (k === "ok") { fortKey(k); return; }
    fort.at = Date.now(); fort.dn = k;
    clearTimeout(holdTimer);
    if (k === "down") holdTimer = setTimeout(() => { if (fort && held.down) { fort.dn = null; closeFort(); } }, HOLD_MS);
    return;
  }
  if (k === "ok") {
    poke = true;
    if (set.mode === 1) {   // 按一下模式：聆聽中再按一下＝結束
      if (rec) stopRec(true);
      else { if (turn) interrupt(); startRec(); }
    } else {
      if (turn) { interrupt(); }
      startRec();
    }
    return;
  }
  // 上下鍵：音量 ±10；上下上下 2 秒內按完＝隱藏表情；按住 2 秒＝設定（下）／去冒險（上，v26）
  eggKeys.push({ k, t: Date.now() });
  if (eggKeys.length > 4) eggKeys.shift();
  if (eggKeys.length === 4 && eggKeys.map((e) => e.k).join() === "up,down,up,down" && eggKeys[3].t - eggKeys[0].t < EGG_SEQ_MS) {
    eggKeys = [];
    if (!turn && !rec) startEgg();
  }
  volBefore = volume;
  volumeApply(k === "up" ? 10 : -10);
  clearTimeout(holdTimer);
  holdTimer = setTimeout(() => {
    if (!held[k] || turn || rec) return;
    volume = volBefore; localStorage.setItem("vol", String(volume)); setVolumeOut();
    if (k === "down") openMenu();
    else location.href = "/web/game";
  }, HOLD_MS);
}
function keyUp(k) {
  if (!held[k]) return;
  held[k] = false;
  $(k === "up" ? "kUp" : k === "down" ? "kDn" : "kOk").classList.remove("down");
  if (k === "ok" && set.mode === 0 && rec) stopRec(true);
  if (k !== "ok") clearTimeout(holdTimer);
  if (fort && k !== "ok" && fort.dn === k) { fort.dn = null; fortKey(k); }
}
function bindKey(el, k) {
  el.addEventListener("pointerdown", (e) => { e.preventDefault(); el.setPointerCapture && el.setPointerCapture(e.pointerId); keyDown(k); });
  const up = (e) => { e.preventDefault(); keyUp(k); };
  el.addEventListener("pointerup", up);
  el.addEventListener("pointercancel", up);
  el.addEventListener("contextmenu", (e) => e.preventDefault());
}
bindKey($("kUp"), "up"); bindKey($("kOk"), "ok"); bindKey($("kDn"), "down");
// 兩側兩顆＝工牌的「按住 2 秒」：左＝去冒險，右＝打開／關掉設定（標籤跟著變）
function holdKey(id, fn) {
  const el = $(id);
  el.addEventListener("pointerdown", (e) => { e.preventDefault(); el.classList.add("down"); audioInit(); });
  const up = (e) => { e.preventDefault(); if (!el.classList.contains("down")) return; el.classList.remove("down"); if (e.type === "pointerup") fn(); };
  el.addEventListener("pointerup", up);
  el.addEventListener("pointercancel", up);
  el.addEventListener("contextmenu", (e) => e.preventDefault());
}
holdKey("kHu", () => { fort = null; if (menu) closeMenu(); interrupt(); if (rec) stopRec(false); location.href = "/web/game"; });
holdKey("kHd", () => { if (fort) closeFort(); else if (menu) closeMenu(); else openMenu(); });
setInterval(() => { const t = menu || fort ? "離開" : "設定"; if ($("kHd").textContent !== t) $("kHd").textContent = t; }, 200);
const KEYMAP = { ArrowUp: "up", ArrowDown: "down", " ": "ok" };
document.addEventListener("keydown", (e) => {
  if (e.target === $("in") || e.target === $("pw")) return;
  const k = KEYMAP[e.key] || (e.key === "Enter" ? "ok" : null);
  if (!k) return;
  e.preventDefault();
  if (!e.repeat) keyDown(k);
});
document.addEventListener("keyup", (e) => {
  if (e.target === $("in") || e.target === $("pw")) return;
  const k = KEYMAP[e.key] || (e.key === "Enter" ? "ok" : null);
  if (!k) return;
  e.preventDefault();
  keyUp(k);
});
window.addEventListener("blur", () => { for (const k of ["up", "down", "ok"]) keyUp(k); });

// ---- 設定選單的操作 ----
function openMenu() { fort = null; interrupt(); if (rec) stopRec(false); menuY = -1; menu = { sel: 0, page: "menu", confirm: 0 }; }
function closeMenu() { menu = null; showIdle(); }
function menuMsg(msg, ms, then) {
  menu.page = "msg"; menu.msg = msg;
  if (ms) setTimeout(() => { if (menu && menu.page === "msg") { menu.page = "menu"; if (then) then(); } }, ms);
}
function menuKey(k) {
  if (menu.page === "prog") { menu.page = "menu"; return; }
  if (menu.page === "msg") {
    if (menu.confirm === 3 && k === "ok") {   // v37：忘記聊天筆記（確認一次）
      menu.confirm = 0;
      notesRst = true; localStorage.setItem("notes_rst", "1");
      menuMsg("下一句話送出時\n晞亞會忘掉記下的事", 1800);
      return;
    }
    if (menu.confirm === 1 && k === "ok") { menu.confirm = 2; menuMsg("真的要重設嗎？\n會回到陌生 20 分，無法復原\n\n再按確認鍵重設\n按其他鍵取消"); return; }
    if (menu.confirm === 2 && k === "ok") {
      menu.confirm = 0;
      affRst = true; localStorage.setItem("aff_rst", "1");
      affScore = 20; affFloor = 20;
      menuMsg("好感度已重設", 1500);
      return;
    }
    if (menu.confirm) { menu.confirm = 0; menu.page = "menu"; }
    return;
  }
  const rows = menuRows();
  if (k === "up") menu.sel = (menu.sel + rows.length - 1) % rows.length;
  else if (k === "down") menu.sel = (menu.sel + 1) % rows.length;
  else menuActivate(rows[menu.sel]);
}
function menuActivate(row) {
  if (row.k) {
    const d = DEFS.find((x) => x.k === row.k);
    set[row.k] = (set[row.k] + 1) % d.labels.length;
    setSave(row.k);
    if (row.k === "bri") applyBright();
    if (row.k === "story") {   // 劇情模式：馬上換顏色，也馬上告訴伺服器
      setStory(set.story === 1, true);
      fetch("/web/mode", { method: "POST", headers: { "content-type": "application/json" }, body: JSON.stringify({ sm: set.story }) })
        .then((r) => (r.ok ? r.json() : null)).then((s) => { if (s) progress = s.quests; })
        .catch(() => { smPending = true; localStorage.setItem("sm_p", "1"); });
    }
    return;
  }
  if (row.act === "notes") { menu.confirm = 3; menuMsg("要讓晞亞忘掉\n她記下的你的事嗎？\n\n按確認鍵忘掉\n按其他鍵取消"); return; }
  if (row.act === "aff") { menu.confirm = 1; menuMsg("確定要重設好感度嗎？\n\n按確認鍵繼續\n按其他鍵取消"); return; }
  if (row.act === "prog") { menu.page = "prog"; loadState(); return; }
  if (row.act === "exit") closeMenu();
}
cv.addEventListener("pointerdown", (e) => {   // 手機上直接點選單的那一列
  audioInit();
  if (wakeInput()) return;
  if (fort && fort.pg) {   // v41：點清單的那一列＝打開；日記點一下換天；播放器點一下暫停／繼續
    const r = cv.getBoundingClientRect(), y = (e.clientY - r.top) / r.height * H, l = fort.lay;
    if (fort.pg === "K") { const i = l.items < fort.n && y >= 252 ? l.items : l.first + Math.floor((y - 32) / l.rh); if (y >= 32 && i < fort.n) { fort.sel = i; fortKey("ok"); } }
    else fortKey(fort.pg === "D" ? "down" : "ok");
    return;
  }
  if (fort) {   // 點宮位選那一宮，點其他地方換下一頁
    const r = cv.getBoundingClientRect(), k = Math.floor((e.clientX - r.left) / r.width * W / 60), j = Math.floor(((e.clientY - r.top) / r.height * H - 2) / 74);
    const i = fort.p === 2 && fort.d.zw ? fort.d.zw.pal.findIndex((q) => F_CELL[q.eb][0] === j && F_CELL[q.eb][1] === k) : -1;
    fort.at = Date.now();
    if (i >= 0) fort.sel = i;
    else if (fort.p !== 2) fort.p++;
    else fort.p = 0;
    return;
  }
  if (!menu) return;
  if (menu.page !== "menu") { menuKey("ok"); return; }
  const r = cv.getBoundingClientRect(), y = (e.clientY - r.top) / r.height * H;
  const rows = menuRows(), n = rows.length;
  const first = menuFirst(n, menu.sel);
  const j = first + Math.floor((y - MENU_TOP) / MENU_ROW_H);
  if (y < MENU_TOP || j < first || j >= n || j >= first + MENU_VIS) return;
  menu.sel = j;
  menuActivate(rows[j]);
});

// ---- 主迴圈：每 60ms 一格 ----
let lastClock = 0;
function tick() {
  const now = Date.now();
  if (now - lastClock > 1000) {
    lastClock = now;
    const d = new Date();
    clock = String(d.getHours()).padStart(2, "0") + ":" + String(d.getMinutes()).padStart(2, "0");
    glassesTick(now);
    const off = SCREEN_S[set.scr];
    if (off && !screenOff && !turn && !rec && now - lastInput > off * 1000) { screenOff = true; applyBright(); }
  }
  if (turn || rec || (fort && fort.pg === "P" && fort.st === 1)) lastInput = now;
  levelTick();
  if (fort && now - fort.at > F_IDLE) closeFort();   // 一分半沒按鍵：回對話
  if (!menu && !fort) faceTick();
  render();
}

async function init() {
  fit();
  applyBright();
  await loadAssets();
  pinkHearts();
  $("load").style.display = "none";
  typeSet("想問什麼都可以問我！\n按住確認鍵說話，或在下面打字。上下鍵調音量；按住下鍵 2 秒打開設定。", true);
  showIdle();
  setInterval(tick, TICK);
  const ok = await loadState();
  if (!ok) return;
  if (navigator.getBattery) {
    navigator.getBattery().then((b) => {
      const upd = () => { battery = { soc: Math.round(b.level * 100), chg: b.charging }; };
      upd();
      b.addEventListener("levelchange", upd);
      b.addEventListener("chargingchange", upd);
    }).catch(() => {});
  }
  window.addEventListener("online", () => { online = true; if (calm()) showIdle(); });
  window.addEventListener("offline", () => { online = false; if (calm()) showIdle(); });
}
$("send").onclick = sendTyped;
$("in").addEventListener("keydown", (e) => { if (e.key === "Enter" && !e.isComposing) { e.preventDefault(); sendTyped(); } });
$("go").onclick = async () => {
  const r = await fetch("/web/login", { method: "POST", headers: { "content-type": "application/json" }, body: JSON.stringify({ pw: $("pw").value }) });
  $("pw").value = "";
  if (r.ok) { $("lerr").textContent = ""; $("login").style.display = "none"; loadState(); }
  else $("lerr").textContent = r.status === 503 ? "還沒設定網頁密碼" : "密碼不對";
};
$("pw").addEventListener("keydown", (e) => { if (e.key === "Enter") $("go").onclick(); });
init().catch((e) => { $("load").textContent = "讀取失敗：" + (e.message || e); });
})();
