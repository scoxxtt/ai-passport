// v41：Podcast。集數讀節目自己的公開 RSS，音檔照原始網址串流（不下載、不存）。
// v42：找節目的順序：內建的 → Podcast Index（要 PODCAST_KEY、PODCAST_SECRET）→ 網頁版由瀏覽器問 Apple（Apple 會擋雲端伺服器）。
// 工牌：伺服器一段一段抓音檔，照播放速度從原本的語音連線送過去。網頁：直接給網址讓瀏覽器播。
import { clean, cut, md, tw, pick } from "./pageutil.js";
import { soundSame } from "./homo.js";

const UA = "passport-relay/1 (personal podcast player)";
const MAX_SUBS = 12, MAX_EPS = 10, FRESH = 20 * 60 * 1000;
const key = (id) => "pod:" + id;
export async function podGet(store, id) {
  const p = (await store.get(key(id))) || {};
  return { subs: p.subs || [], list: p.list || null, eps: p.eps || null, prog: p.prog || {}, last: p.last || null,
    seen: p.seen || (p.eps && p.eps.f ? [{ n: p.eps.n, f: p.eps.f, a: [] }] : []) };   // v43 seen：打開過的節目，不用加也叫得到
}
const podPut = (store, id, p) => {
  const k = Object.keys(p.prog);
  if (k.length > 60) for (const x of k.sort((a, b) => p.prog[a].t - p.prog[b].t).slice(0, k.length - 60)) delete p.prog[x];
  return store.put(key(id), p);
};

// ---- 聽懂要做什麼 ----
const NUM = { 一: 1, 二: 2, 兩: 2, 三: 3, 四: 4, 五: 5, 六: 6, 七: 7, 八: 8, 九: 9, 十: 10 };
const num = (t) => (/^\d+$/.test(t) ? +t : t === "半" ? 0.5 : t.length === 1 ? NUM[t] || 0 : /^十/.test(t) ? 10 + (NUM[t[1]] || 0) : /十$/.test(t) ? NUM[t[0]] * 10 : /十/.test(t) ? NUM[t[0]] * 10 + (NUM[t[2]] || 0) : 0);
const cn = (t) => {   // 第幾集：36、三十六、一百零二
  if (/^\d+$/.test(t)) return +t;
  let n = 0, d = 0;
  for (const c of t) { if (c === "百") { n += (d || 1) * 100; d = 0; } else if (c === "十") { n += (d || 1) * 10; d = 0; } else d = c === "零" ? 0 : NUM[c] || 0; }
  return n + d;
};
const norm = (s) => String(s || "").toLowerCase().replace(/[\s，。！!？?、「」『』《》\-_＿|｜:：.·]/g, "");
const subHit = (p, q) => {
  const n = norm(q);
  let best = null, len = 0;
  for (const s of p.subs) for (const a of [s.n, ...(s.a || [])]) { const k = norm(a); if (k.length >= 2 && n.includes(k) && k.length > len) { best = s; len = k.length; } }
  return best;
};
export function podCmd(text, p) {
  const raw = String(text || "").trim(), c = /^#pod (list|open|play|at|pos)(?: (\d+))?$/.exec(raw);
  if (c) return { op: c[1], i: +(c[2] || 0) };
  if (raw.startsWith("#pod got ")) {   // v42 瀏覽器找到的節目
    try { const o = JSON.parse(raw.slice(9)); if (!/^(add|find)$/.test(o.op)) return null;
      return { op: o.op, q: cut(clean(o.q), 90), ep: o.ep ? +o.ep : null, nth: +o.nth || 0, latest: !!o.latest, all: (Array.isArray(o.l) ? o.l : []).slice(0, 6).filter((x) => x && web(x.f)).map((x) => ({ n: clean(x.n), f: web(x.f) })) }; } catch (e) { return null; }
  }
  if (raw.startsWith("#")) return null;
  if (/^https?:\/\/\S+$/i.test(raw)) return /rss|feed|\.xml/i.test(raw) && web(raw) ? { op: "url", u: web(raw) } : null;   // v42 直接貼節目的 RSS 網址
  const q = raw.replace(/[\s，。！!、「」『』《》]/g, "").replace(/[？?]$/, "");
  if (!q || q.length > 40) return null;
  let m;
  const PW = "(podcast|播客|節目)";
  if (p.last && Date.now() - p.last.t < 30 * 60 * 1000 && (m = /^(幫我|請)?(快轉|往後跳?|前進|跳過|跳|倒轉|倒退|往前跳?|退回?)(\d+|[一二兩三四五六七八九十半]+)(秒|分鐘?)$/.exec(q)))
    return { op: "seek", d: num(m[3]) * (m[4] === "秒" ? 1 : 60) * (/倒|退|往前/.test(m[2]) ? -1 : 1) };
  if (p.last && /^(幫我)?(繼續|接著)(聽|播放?|放)?(剛剛|剛才|上次|昨天)?(的|那個|那集|那一集|沒聽完的)*(podcast|播客|節目|集)?$/i.test(q) && (Date.now() - p.last.t < 10 * 60 * 1000 || /聽|播|放|集|節目|podcast/i.test(q))) return { op: "resume" };
  if ((m = /^(幫我)?(?:把|將)(.+?)(?:加到|加進|加入|存到|存進)(我的|我)?(常聽的?)?節目(清單|裡面?)?$/.exec(q)) || (m = /^(幫我)?(?:追蹤|訂閱)(.+?)(?:的?(?:podcast|播客|節目))?$/i.exec(q)))
    return /^(這個|這集|這一集|它|他)$/.test(m[2]) ? { op: "addcur" } : { op: "add", q: m[2].replace(new RegExp("(這個)?" + PW + "$", "i"), "") || m[2] };
  if ((m = /^(幫我)?(?:取消追蹤|取消訂閱|退訂)(.+)$/.exec(q)) || (m = /^(幫我)?(?:把|將)(.+?)從(我的)?節目(清單|裡面?)?(刪掉|移除|拿掉|刪除)$/.exec(q))) return { op: "del", q: m[2] };
  if (/嗎$|怎麼|為什麼|是什麼|好聽|推薦|不想|不要|[你妳](有|在|也|會)/.test(q)) { if (!/^(我的節目|我追的|節目|今天有|有).{0,4}(什麼|沒有)?新/.test(q)) return null; }
  if (/^(打開|開|看|給我看|叫出)?(我的|我追的|我常聽的)(podcast|播客|節目)(清單|列表)?$/i.test(q) || /^(打開|開|我要聽|我想聽|想聽|聽|播)(podcast|播客)$/i.test(q) || /^(我的|我追的)?(節目|podcast|播客)?(今天)?有(什麼|沒有)新(的)?(集|集數|節目|一集)(嗎)?$/i.test(q) || /^(我追的|我的節目|節目|podcast|播客)(今天)?有(什麼|沒有)新的?(嗎)?$/i.test(q) || (p.subs.length && /^(今天)?有(什麼|沒有)新的(嗎)?$/.test(q))) return { op: "list" };
  if ((m = /^(?:幫我|請|我要|我想|想|可以)?(?:放|[播撥]放?|聽|打開|開)(?:一下)?(.+)$/i.exec(q))) {
    let rest = m[1], ep = null, nth = 0, latest = false, hint = false, e;
    const N = "(\\d{1,4}|[零一二兩三四五六七八九十百]{1,7})";
    if ((e = new RegExp("(?:的)?(?:倒數|倒数|到數)(?:第)?" + N + "集?$").exec(rest))) { nth = cn(e[1]); hint = true; rest = rest.slice(0, e.index); }   // 倒數第二集＝第二新
    else if ((e = /(?:的)?(?:上一|前一|上)集$/.exec(rest))) { nth = -1; hint = true; rest = rest.slice(0, e.index); }
    else if ((e = new RegExp("(?:的)?第" + N + "集$").exec(rest))) { ep = cn(e[1]); hint = true; rest = rest.slice(0, e.index); }
    else if ((e = /(?:的)?(\d{1,4})集$/.exec(rest)) || (e = /(?:的)?ep\.?(\d{1,4})$/i.exec(rest))) { ep = +e[1]; hint = true; rest = rest.slice(0, e.index); }
    else if ((e = /(?:的)?(?:最新|最近|新)(?:的)?(?:那)?(?:一)?集?(?:的)?$/.exec(rest))) { latest = true; hint = /集/.test(e[0]) || /最新/.test(e[0]); rest = rest.slice(0, e.index); }
    const r2 = rest.replace(new RegExp("(的|這個|那個)?" + PW + "$", "i"), "");
    if (r2 !== rest) { hint = true; rest = r2; }
    const r3 = rest.replace(new RegExp("^" + PW + "(的|裡的)?", "i"), "");   // 「播放 Podcast 島錄」
    if (r3 !== rest) { hint = true; rest = r3; }
    if (!rest && (nth || ep) && p.last && p.eps && p.eps.n === p.last.n) return { op: "sub", s: { n: p.eps.n, f: p.eps.f }, ep, nth };   // 正在聽的節目：「放上一集」
    if (!rest) return hint ? { op: "list" } : null;
    const s = subHit(p, rest) || known(p, rest);
    if (s) return latest || ep || nth ? { op: "sub", s, ep, nth } : { op: "sub", s, show: true };
    if (hint && rest.length <= 24) return { op: "find", q: rest, ep, nth, latest };
    return null;
  }
  return null;
}

// ---- 抓資料 ----
const ent = (s) => s.replace(/<!\[CDATA\[([\s\S]*?)\]\]>/g, "$1").replace(/&lt;/g, "<").replace(/&gt;/g, ">").replace(/&quot;/g, '"').replace(/&#39;|&apos;/g, "'")
  .replace(/&#(x?)([0-9a-f]+);/gi, (_, x, n) => { try { return String.fromCodePoint(parseInt(n, x ? 16 : 10)); } catch (e) { return ""; } }).replace(/&amp;/g, "&");
const tag = (x, n) => { const m = new RegExp(`<${n}(?:\\s[^>]*)?>([\\s\\S]*?)</${n}>`, "i").exec(x); return m ? ent(m[1]).trim() : ""; };
const secs = (t) => (/^\d+$/.test(t) ? +t : String(t).split(":").reduce((a, b) => a * 60 + (parseInt(b, 10) || 0), 0));
const hash = (s) => { let h = 5381; for (const c of s) h = ((h * 33) ^ c.codePointAt(0)) >>> 0; return h.toString(36); };
// 常聽的節目直接記網址，不用搜尋
const KNOWN = [
  { n: "呱吉", f: "https://feeds.soundon.fm/podcasts/ecd31076-d12d-46dc-ba11-32d24b41cca5.xml", a: ["新資料夾"] },
  { n: "台灣通勤第一品牌", f: "https://anchor.fm/s/1ea77470/podcast/rss", a: ["台通", "通勤第一品牌"] },
  { n: "雪克唄杯＿雪瑞Ｘ唄姬ㄉ烏托邦", f: "https://feeds.soundon.fm/podcasts/fd1ab5d2-1ea3-4178-b9dd-6cf7828761c3.xml", a: ["好口貝", "雪克唄杯"] },
];
const known = (p, q) => {   // 加過的、打開過的、內建的：先找一樣的，再找同音的
  const n = norm(q), L = [...p.subs, ...(p.seen || []), ...KNOWN], names = (s) => [s.n, ...(s.a || [])].map(norm);
  return n.length < 2 ? null : L.find((s) => names(s).includes(n)) || L.find((s) => names(s).some((a) => soundSame(a, n))) || null;
};
export const podNames = (p) => [...new Set([...KNOWN.flatMap((s) => [s.a[0] === "台通" ? s.n : s.a[0], s.n]), ...(p ? [...p.subs, ...(p.seen || [])] : []).flatMap((s) => [s.n, ...(s.a || [])])]
  .filter((n) => /^[\u4e00-\u9fffA-Za-z0-9]{2,10}$/.test(n)))].slice(0, 14);   // 給語音辨識參考的名字
const remember = (p, s, q) => {
  if (KNOWN.some((x) => x.f === s.f)) return;
  const old = p.seen.find((x) => x.f === s.f), a = [...new Set([...(old && old.a || []), ...(q && norm(q) !== norm(s.n) ? [q] : [])])].slice(-3);
  p.seen = [{ n: s.n, f: s.f, a }, ...p.seen.filter((x) => x.f !== s.f)].slice(0, 20);
};
const web = (u) => { try { const x = new URL(u); return /^https?:$/.test(x.protocol) && !/^(localhost|127\.|10\.|192\.168\.|169\.254\.|\[)/.test(x.hostname) ? x.href : ""; } catch (e) { return ""; } };
export function parseFeed(xml, want) {
  const head = xml.split(/<item[\s>]/i)[0], out = { n: clean(tag(head, "title")), eps: [] };
  for (const m of xml.matchAll(/<item[\s>]([\s\S]*?)<\/item>/gi)) {
    const x = m[1], e = /<enclosure\s([^>]*)>/i.exec(x), u = e && /\burl\s*=\s*["']([^"']+)["']/i.exec(e[1]), type = e && /\btype\s*=\s*["']([^"']+)["']/i.exec(e[1]);
    const url = u && web(ent(u[1]));
    if (!url) continue;
    const t = clean(tag(x, "title"));
    const sure = want && new RegExp(`(ep\\.?|#|[(（])\\s*0*${want}(\\D|$)|第\\s*0*${want}\\s*[集期話回]`, "i").test(t);
    if (want && !sure && !new RegExp(`(^|\\D)0*${want}(\\D|$)`).test(t)) continue;
    const d = Date.parse(tag(x, "pubDate"));
    out.eps.push({ t, d: isNaN(d) ? "" : tw(d), s: secs(tag(x, "itunes:duration")), u: url, k: hash(tag(x, "guid") || url), mp3: !type || /mpeg|mp3/i.test(type[1]) || /\.mp3(\?|$)/i.test(url) });
    if (sure) { out.eps = out.eps.slice(-1); break; }   // 標題寫明「EP1、第 1 集、(1)」的優先
    if (!want && out.eps.length >= MAX_EPS) break;
  }
  return out;
}
// 最新的集數都排在最前面：讀到夠了就停（有些節目整份超過 2MB）
export async function feed(url, want = 0) {
  const r = await fetch(url, { headers: { "user-agent": UA }, signal: AbortSignal.timeout(12000) });
  if (!r.ok || !r.body) throw new Error("feed " + r.status);
  const rd = r.body.getReader(), dec = new TextDecoder(), cap = want ? 6e6 : 5e5;
  let x = "", n = 0, seen = 0;
  for (;;) {
    const { done, value } = await rd.read();
    if (done) break;
    x += dec.decode(value, { stream: true }); n += value.length;
    if (!want && n - seen > 60000) { seen = n; if ((x.match(/<\/item>/gi) || []).length >= MAX_EPS) break; }
    if (n > cap) break;
  }
  rd.cancel().catch(() => {});
  const f = parseFeed(x, want);
  if (want && f.eps.length > 1) f.eps = want === 1 ? f.eps.slice(-1) : f.eps.slice(0, 1);
  return f;
}
export async function search(q, k, sec) {   // Podcast Index：免費的公開節目目錄
  const t = String(Math.floor(Date.now() / 1000)), h = await crypto.subtle.digest("SHA-1", new TextEncoder().encode(k + sec + t));
  const r = await fetch("https://api.podcastindex.org/api/1.0/search/byterm?max=6&q=" + encodeURIComponent(q), {
    headers: { "user-agent": UA, "x-auth-key": k, "x-auth-date": t, authorization: [...new Uint8Array(h)].map((b) => b.toString(16).padStart(2, "0")).join("") }, signal: AbortSignal.timeout(5000) });
  if (!r.ok) throw new Error("search " + r.status);
  return ((await r.json()).feeds || []).filter((x) => web(x.url) && !x.dead).map((x) => ({ n: clean(x.title), f: web(x.url) }));
}

// ---- 排成畫面（一行一筆、tab 分欄；工牌 page_ui.c 和網頁 app.js 照同一份畫）----
const rows = (L) => L.map((f) => f.map((x) => clean(x)).join("\t")).join("\n") + "\n";
const hm = (s) => (s >= 3600 ? `${Math.floor(s / 3600)} 時 ${String(Math.floor(s / 60) % 60).padStart(2, "0")} 分` : `${Math.max(1, Math.round(s / 60))} 分`);
const when = (d) => (!d ? "" : d === tw(Date.now()) ? "今天" : d.slice(0, 4) === tw(Date.now()).slice(0, 4) ? md(d) : d.slice(0, 4));
const noShow = (t, show) => t.replace(((q) => new RegExp("^(?:[【\\[《(（]\\s*" + q + "\\s*[】\\]》)）]|" + q + "(?![】\\]》)）]))[\\s:：|｜-]*"))(show.replace(/[.*+?^${}()|[\]\\]/g, "\\$&")), "") || t;
const pct = (p, e) => { const g = p.prog[e.k]; return !g ? 0 : g.d ? 100 : e.s ? Math.max(1, Math.min(99, Math.round(g.s * 100 / e.s))) : 1; };
function listPage(p, title, list) {
  const L = [["K", "0", title, `${list.length} 個`]];
  for (const s of list) L.push(["s", cut(s.n, 150), cut(s.e ? noShow(s.e, s.n) : "", 200), s.nw ? "新集" : when(s.d)]);
  const g = p.last && p.prog[p.last.k];
  if (g && !g.d && title === "我的節目") L.push(["r", cut(noShow(p.last.t1, p.last.n), 206), p.last.s ? `剩 ${Math.max(1, Math.round((p.last.s - g.s) / 60))} 分` : ""]);
  return rows(L);
}
function epPage(p) {
  const L = [["K", "1", cut(p.eps.n, 110), "最新 " + p.eps.l.length + " 集"]];
  for (const e of p.eps.l) L.push(["i", cut(noShow(e.t, p.eps.n), 204), [when(e.d), e.s ? hm(e.s) : ""].filter(Boolean).join(" · "), pct(p, e)]);
  return rows(L);
}
const LINE_PLAY = (e, pos) => pos > 60 ? pick(["「接著上次那邊。我有記得。」", "「你上次停在這裡。」"]) : e.s > 6000 ? pick(["「一個半小時以上，你認真？」", "「好長。我先去睡一下。」"]) : pick(["「我也一起聽。安靜。」", "「開始了，別講話。」", "「這集看標題就很怪。」"]);
const LINE_STOP = ["「停這麼久，睡著了？」", "「我幫你記著，停在這。」", "「幹嘛停？我在聽耶。」"];
function playPage(e, show, pos) {
  let t = noShow(e.t, show), a = t, b = "";
  const m = /^(.{2,16}?)[:：]\s*(.+)$/.exec(t) || /^(EP\.?\s*\d+)[.\s]+(.+)$/i.exec(t);
  if (m) { a = m[1]; b = m[2]; }
  if (!b) { a = cut(t, 200); if (a !== t) { b = cut(t.slice(a.length - 1), 200); a = a.slice(0, -1); } }
  return rows([["P", cut(show, 120), cut(a, 200), cut(b, 200), [when(e.d), cut(show, 130)].filter(Boolean).join(" · "), e.s, Math.round(pos), LINE_PLAY(e, pos), pick(LINE_STOP)]]);
}

// ---- 音檔 → 工牌：照播放速度送，不會塞爆 ----
const BR1 = [0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320], BR2 = [0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160];
export function mp3Info(u8, at = 0) {   // 找第一個 MP3 frame 的位元率（連續兩個對得上才算）
  for (let i = at; i + 4 < u8.length; i++) {
    const one = (j) => {
      if (u8[j] !== 0xff || (u8[j + 1] & 0xe6) !== 0xe2) return null;   // Layer III
      const v = (u8[j + 1] >> 3) & 3, bi = u8[j + 2] >> 4, si = (u8[j + 2] >> 2) & 3;
      if (v === 1 || !bi || bi === 15 || si === 3) return null;
      const br = (v === 3 ? BR1 : BR2)[bi], sr = [44100, 48000, 32000][si] / (v === 3 ? 1 : v === 2 ? 2 : 4);
      return { br, sr, len: Math.floor((v === 3 ? 144 : 72) * br * 1000 / sr) + ((u8[j + 2] >> 1) & 1) };
    };
    const a = one(i);
    if (a && a.len > 20 && (i + a.len + 4 >= u8.length || one(i + a.len))) return { at: i, ...a };
  }
  return null;
}
const SEG = 3 * 1024 * 1024, LEAD = 8;
const nap = (ms) => new Promise((r) => setTimeout(r, ms));
async function range(src, from, to) {
  for (const u of [src.final, src.url]) {   // 轉址後的網址固定用同一個（有些主機每次轉址的廣告不一樣，位置會跑掉）；過期了才重新要
    if (!u) continue;
    const r = await fetch(u, { headers: { range: `bytes=${from}-${to}`, "user-agent": UA }, signal: AbortSignal.timeout(20000) });
    if (r.status === 416) return { buf: new Uint8Array(0), total: from };
    if (r.status !== 206 && r.status !== 200) { r.body && r.body.cancel().catch(() => {}); continue; }
    src.final = r.url || u;
    const cr = /\/(\d+)\s*$/.exec(r.headers.get("content-range") || "");
    if (r.status === 206) return { buf: new Uint8Array(await r.arrayBuffer()), total: cr ? +cr[1] : 0 };
    // 主機不支援從中間開始：自己跳過前面
    const rd = r.body.getReader(), out = new Uint8Array(to - from + 1);
    let off = 0, k = 0;
    while (k < out.length) {
      const { done, value } = await rd.read();
      if (done) break;
      const s = Math.max(0, from - off);
      if (s < value.length) { const part = value.subarray(s, s + out.length - k); out.set(part, k); k += part.length; }
      off += value.length;
    }
    rd.cancel().catch(() => {});
    return { buf: out.subarray(0, k), total: +(r.headers.get("content-length") || 0) };
  }
  throw new Error("audio");
}
export async function openAudio(e, pos) {
  const src = { url: e.u, final: null };
  let h = await range(src, 0, 16383), id3 = 0;
  if (h.buf[0] === 0x49 && h.buf[1] === 0x44 && h.buf[2] === 0x33) id3 = 10 + ((h.buf[6] & 127) << 21 | (h.buf[7] & 127) << 14 | (h.buf[8] & 127) << 7 | (h.buf[9] & 127));
  const total = h.total;
  if (id3 + 4096 > h.buf.length) h = await range(src, id3, id3 + 16383); else h = { buf: h.buf.subarray(id3) };
  const f = mp3Info(h.buf);
  if (!f) throw new Error("not mp3");
  const base = id3 + f.at;
  let bps = f.br * 125;
  if (total && e.s > 60) { const avg = (total - base) / e.s; if (avg > bps * 0.5 && avg < bps * 2) bps = avg; }   // 變動位元率：用平均的算位置
  return { src, base, total, bps, br: f.br, sr: f.sr };
}
export async function stream(a, pos, send, cancelled, wait = nap) {
  let off = a.base + Math.floor(pos * a.bps), sent = 0, next = null;
  const t0 = Date.now(), get = (o) => range(a.src, o, o + SEG - 1).catch((e) => e), at = () => Math.min(pos + (Date.now() - t0) / 1000, pos + sent / a.bps);
  let cur = await get(off);
  if (cur instanceof Error) throw cur;
  for (;;) {
    if (cancelled()) return { pos: at(), end: false };
    if (!cur.buf.length) return { pos: pos + sent / a.bps, end: true };
    off += cur.buf.length;
    const last = cur.buf.length < SEG || (cur.total && off >= cur.total);
    for (let i = 0; i < cur.buf.length; i += 1024) {
      while (sent / a.bps - (Date.now() - t0) / 1000 > LEAD) { if (cancelled()) return { pos: at(), end: false }; await wait(200); }
      if (cancelled()) return { pos: at(), end: false };
      if (!next && !last && i > cur.buf.length / 2) next = get(off);
      const part = cur.buf.subarray(i, i + 1024);
      await send(part);
      sent += part.length;
    }
    if (last) return { pos: pos + sent / a.bps, end: true };
    cur = await (next || get(off));
    next = null;
    if (cur instanceof Error) { cur = await get(off); if (cur instanceof Error) throw cur; }
  }
}

// ---- 執行 ----
// io: { say(句子), text(只顯示), page(畫面), audio(bytes), badge, cancelled }；回傳要記進對話的話
export async function podRun(c, store, id, io) {
  const p = await podGet(store, id), save = () => podPut(store, id, p);
  const no = async (t) => { await io.say(t); return t.replace(/^\[[^\]]*\]/, ""); };
  const refresh = async () => {
    await Promise.all(p.subs.map(async (s) => {
      if (Date.now() - (s.ck || 0) < FRESH) return;
      try { const e = (await feed(s.f)).eps[0]; s.ck = Date.now(); if (e) { s.e = e.t; s.d = e.d; s.k = e.k; } } catch (e) { console.log("feed failed", s.n, String(e.message || e)); }
    }));
    for (const s of p.subs) s.nw = !!(s.d && !p.prog[s.k] && Date.now() - Date.parse(s.d) < 4 * 86400000);
  };
  const open = async (s) => {
    if (p.eps && p.eps.f === s.f && p.eps.l.length && Date.now() - (p.eps.at || 0) < 5 * 60 * 1000) return p.eps.l.length;   // 剛抓過就不重抓
    const f = await feed(s.f); p.eps = { n: s.n, f: s.f, l: f.eps, at: Date.now() }; await save(); return p.eps.l.length; };
  const play = async (e, show, pos) => {
    if (!e.mp3 && io.badge) return no("[思考]這集的檔案不是 MP3，我這邊播不了。用網頁可以。");
    if (e.s && pos > e.s - 20) pos = 0;
    const g = p.prog[e.k] || (p.prog[e.k] = { s: 0 });
    g.s = Math.round(pos); g.t = Date.now(); g.d = 0;
    p.last = { k: e.k, n: show, t1: e.t, s: e.s, t: Date.now(), ep: e };
    if (!io.badge) { await save(); await io.page(playPage(e, show, pos), { u: e.u, pos }); return `（開始播 ${show}：${e.t}）`; }
    let a;
    try { a = await openAudio(e, pos); } catch (x) { console.log("audio failed", String(x.message || x)); return no("[思考]這集的音檔我抓不到。換一集，或等一下再試。"); }
    await save();
    await io.page(playPage(e, show, pos));
    console.log("pod play", show, e.t, Math.round(pos), "s,", a.br, "kbps", a.sr);
    let mark = Date.now(), r;
    const t0 = Date.now();
    const keep = async (s, done) => { const n = await podGet(store, id), h = n.prog[e.k] || (n.prog[e.k] = {}); h.s = Math.round(s); h.t = Date.now(); h.d = done ? 1 : 0; if (n.last && n.last.k === e.k) n.last.t = Date.now(); await podPut(store, id, n); };
    try {
      r = await stream(a, pos, async (b) => { await io.audio(b); if (Date.now() - mark > 60000) { mark = Date.now(); await keep(pos + (mark - t0) / 1000); } }, io.cancelled);
    } catch (x) { console.log("stream failed", String(x.message || x)); await keep(pos + (Date.now() - t0) / 1000); return ""; }
    await keep(Math.max(0, r.pos), r.end);
    return r.end ? `（放完 ${show}：${e.t}）` : "";
  };
  const playNth = (n, show) => {   // 倒數第 n 集；-1＝上一集（正在聽這個節目就往前一集，不然是第二新的）
    const L = p.eps.l, at = n < 0 && p.last && p.last.n === show ? L.findIndex((e) => e.k === p.last.k) : -1;
    const e = L[n < 0 ? (at < 0 ? 1 : at + 1) : n - 1], g = e && p.prog[e.k];
    return e ? play(e, show, g && !g.d ? g.s : 0) : no(`[思考]太前面了，我這邊只翻得到最新 ${L.length} 集。說第幾集，我直接去找。`);
  };
  const resume = (d = 0) => { const l = p.last, g = l && p.prog[l.k]; return l ? play(l.ep, l.n, Math.max(0, (g ? g.s : 0) + d)) : no("[思考]你還沒有聽到一半的。"); };
  try {
    if (c.op === "list") {
      if (!p.subs.length) return no("[平常]你還沒有存節目。跟我說「把節目的名字加到我的節目」，我就去找。");
      await refresh();
      p.list = p.subs.map((s) => ({ n: s.n, f: s.f }));
      await save();
      const nw = p.subs.filter((s) => s.nw).length;
      const t = nw ? `[平常]有 ${nw} 個有新的。自己挑。` : "[平常]都在這，沒有新的。";
      await io.say(t); await io.page(listPage(p, "我的節目", p.subs));
      return t.slice(4);
    }
    if (c.op === "open") {
      if (p.list && c.i === p.list.length && p.last) return resume();   // 最下面那格：接著聽
      const s = p.list && p.list[c.i];
      if (!s) return no("[思考]這個節目我找不到了，再叫一次清單。");
      remember(p, s);
      if (!(await open(s))) return no("[思考]這個節目沒有可以聽的集數。");
      await io.text(`${s.n}，挑一集。`); await io.page(epPage(p));
      return "";
    }
    if (c.op === "play") {
      const e = p.eps && p.eps.l[c.i];
      if (!e) return no("[思考]這集我找不到了，再打開一次。");
      const g = p.prog[e.k];
      return play(e, p.eps.n, g && !g.d ? g.s : 0);
    }
    if (c.op === "at") return p.last ? play(p.last.ep, p.last.n, c.i) : no("[思考]剛剛在聽哪一集？我忘了。");
    if (c.op === "pos") {   // 網頁：回報聽到哪
      if (p.last) { const g = p.prog[p.last.k] || (p.prog[p.last.k] = {}); g.s = c.i; g.t = p.last.t = Date.now(); g.d = p.last.s && c.i > p.last.s - 30 ? 1 : 0; await save(); }
      return "";
    }
    if (c.op === "resume") return resume();
    if (c.op === "seek") return resume(c.d);
    if (c.op === "del") {
      const s = subHit(p, c.q) || p.subs.find((x) => [x.n, ...(x.a || [])].some((a) => soundSame(norm(a), norm(c.q))));
      if (!s) return no("[思考]你的節目裡沒有這個。");
      p.subs = p.subs.filter((x) => x !== s); await save();
      return no(`[平常]好，${s.n}拿掉了。`);
    }
    if (c.op === "sub") {
      if (c.ep) { const e = (await feed(c.s.f, c.ep)).eps[0]; return e ? play(e, c.s.n, (p.prog[e.k] && !p.prog[e.k].d && p.prog[e.k].s) || 0) : no(`[思考]${c.s.n}第 ${c.ep} 集，我沒找到。`); }
      if (!(await open(c.s))) return no("[思考]這個節目沒有可以聽的集數。");
      if (c.nth) return playNth(c.nth, c.s.n);
      if (c.show) { await io.text(`${c.s.n}，挑一集。`); await io.page(epPage(p)); return ""; }
      const e = p.eps.l[0], g = p.prog[e.k];
      return play(e, c.s.n, g && !g.d ? g.s : 0);
    }
    if (c.op === "url") {
      const f = await feed(c.u);
      if (!f.eps.length) return no("[思考]這個網址裡沒有可以聽的集數。");
      if (p.subs.some((x) => x.f === c.u)) return no(`[平常]${f.n}本來就在了。`);
      if (p.subs.length >= MAX_SUBS) return no(`[冷淡]最多記 ${MAX_SUBS} 個，先拿掉一個。`);
      p.subs.push({ n: f.n || "沒有名字的節目", f: c.u, a: [] }); await save();
      return no(`[開心]好，${f.n}加進去了。`);
    }
    if (c.op === "add" || c.op === "addcur" || c.op === "find") {
      if (c.op === "addcur" && !p.last && !p.eps) return no("[思考]哪一個？你跟我說節目名字。");
      let hit;
      if (c.op === "addcur") hit = p.eps && (!p.last || p.eps.n === p.last.n) ? p.eps : p.eps || null;
      if (!hit) {
        let all = c.all || null, why = "";
        const kn = all ? null : known(p, c.q || (p.last && p.last.n));
        if (kn) all = [kn];
        else if (!all) {
          all = [];
          if (io.key && io.secret) try { all = await search(c.q || p.last.n, io.key.trim(), io.secret.trim()); } catch (e) { why = String(e.message || e); console.log("pod search failed", why); }
          if (!all.length && !io.badge) { await io.text("我找找。"); await io.page("F\n", { find: { op: c.op, q: c.q || p.last.n, ep: c.ep || 0, nth: c.nth || 0, latest: c.latest ? 1 : 0 } }); return ""; }
          if (!all.length && (why || !io.key)) return no("[思考]這個我這邊查不到，用網頁加一次，之後就能叫我放。");
        }
        if (!all.length) return no(`[思考]「${cut(c.q, 120)}」我沒找到。換個說法試試，或去網頁打字。`);
        const n = norm(c.q || p.last.n), ex = all.filter((x) => norm(x.n) === n), near = all.filter((x) => norm(x.n).includes(n));
        hit = ex[0] || (near.length === 1 && near[0]) || (all.length === 1 && all[0]);
        if (kn) hit = kn;
        if (!hit) {
          p.list = (near.length ? near : all).slice(0, 5); await save();
          const t = c.op === "add" ? "[思考]有好幾個，先打開對的那個，再跟我說「把這個加到我的節目」。" : "[思考]有好幾個，你要哪個？";
          await io.say(t); await io.page(listPage(p, "你要哪個", p.list));
          return t.slice(4);
        }
      }
      if (c.op === "find") {
        const s = { n: hit.n, f: hit.f };
        remember(p, s, c.q);
        if (c.ep) { const e = (await feed(s.f, c.ep)).eps[0]; return e ? play(e, s.n, 0) : no(`[思考]${s.n}第 ${c.ep} 集，我沒找到。`); }
        if (!(await open(s))) return no("[思考]這個節目沒有可以聽的集數。");
        if (c.nth) return playNth(c.nth, s.n);
        if (c.latest) return play(p.eps.l[0], s.n, 0);
        await io.text(`${s.n}，挑一集。`); await io.page(epPage(p));
        return "";
      }
      const old = p.subs.find((x) => x.f === hit.f);
      if (old) return no(`[平常]${old.n}本來就在了。`);
      if (p.subs.length >= MAX_SUBS) return no(`[冷淡]最多記 ${MAX_SUBS} 個，先拿掉一個。`);
      const al = [...(hit.a || [])]; if (c.q && norm(c.q) !== norm(hit.n) && !al.some((a) => norm(a) === norm(c.q))) al.push(c.q);
      p.subs.push({ n: hit.n, f: hit.f, a: al }); await save();
      return no(`[開心]好，${hit.n}加進去了。`);
    }
  } catch (e) {
    console.log("pod failed", c.op, String(e.message || e));
    return no("[思考]節目那邊沒有回應。等一下再試。");
  }
  return "";
}
