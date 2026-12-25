// v41：晞亞的日記。每天一篇，照當天真的聊過的內容寫；比較私密的那一段，好感度到了才看得到（沒到的話，內容不會送出去）。
import { clean, wrap, tw, md, mdw, uw } from "./pageutil.js";

const KEEP = 14, SHOW = 6, LOCK = 80, WIDE = 194, ROWS = 12;
const MOODS = { 開心: 0, 得意: 0, 平靜: 1, 無聊: 1, 想睡: 1, 害羞: 2, 期待: 2, 煩: 3, 生氣: 3, 難過: 3, 不想說: 3 };
export const diaryCmd = (text) => {
  const raw = String(text || "").trim(), c = /^#diary (\d+)$/.exec(raw);
  if (c) return { op: "read", i: +c[1] };
  const q = raw.replace(/[\s，。！!？?、「」]/g, "");
  return q.length <= 16 && !/不要|不想|別|[你妳]會|[你妳]有(沒有)?寫/.test(q) && /(看|打開|開|給我|翻|偷看|秀).{0,6}日記|^([你妳]|晞亞)?的?日記(本)?$/.test(q) ? { op: "view" } : null;
};
export async function diaryLog(store, id, u, a) {   // 每一句對話記一筆，等一下寫日記用；隔天就丟掉
  if (!u || !a || u.startsWith("#")) return null;
  const k = "dlog:" + id, day = tw(Date.now());
  let l = await store.get(k), old = null;
  if (!l || l.d !== day) { old = l && l.t.length >= 2 ? l : null; l = { d: day, t: [] }; }
  l.t.push([String(u).slice(0, 80), String(a).slice(0, 100)]);
  if (l.t.length > 40) l.t.splice(10, l.t.length - 40);   // 留開頭 10 句和最後 30 句
  await store.put(k, l);
  return old;   // 換日了：把昨天的寫完
}
export function parseDiary(t) {
  t = String(t || "").replace(/<think>[\s\S]*?<\/think>/g, "").replace(/[*#]/g, "").trim();
  const m = /心情\s*[:：]\s*[「『\[]?([^\s」』\]。，]{1,6})/.exec(t);
  let body = m ? t.slice(m.index + m[0].length).replace(/^[」』\]。，\s]+/, "") : t;
  const s = body.split(/\n?\s*[【\[]?秘密[】\]]?\s*[:：]?\s*\n?/);
  const tidy = (x, n) => String(x || "").split("\n").map((y) => clean(y.replace(/^\s*(日記|內文|正文)\s*[:：]\s*/, ""))).filter(Boolean).join("\n").slice(0, n);
  const main = tidy(s[0], 170), sec = tidy(s.slice(1).join(""), 80);
  return main.length >= 12 ? { m: m && MOODS[m[1]] != null ? m[1] : "平靜", t: main, x: sec } : null;
}
export async function diaryWrite(store, id, log, ask, base) {
  const sys = base + "\n【這次的任務】睡前寫今天的日記。這次不是聊天，不要加方括號標籤、日期、標題或符號。\n" +
    "照這個格式：第一行「心情：」加一個詞（" + Object.keys(MOODS).join("、") + " 選一個）。第二行開始寫日記，60 到 110 個字，分 2 到 4 小段，句子要短。最後另起一行寫「秘密」，再換行寫 20 到 45 個字，是你不好意思讓他看到的真心話。\n" +
    "日記是寫給自己看的，稱呼他用「他」。只寫下面對話裡真的有的事，加上你自己的感想，不要編他沒說過、沒做過的事。嘴硬、好笑、有你的個性。他說的難過的事、身體、錢或私事，只能輕輕帶過，不要寫細節。";
  const t = await ask(sys, `今天是 ${md(log.d)}。今天的對話：\n` + log.t.map(([u, a]) => `他：${u}\n你：${a}`).join("\n"), 900);
  const p = parseDiary(t);
  if (!p) return false;
  const k = "diary:" + id, all = ((await store.get(k)) || []).filter((e) => e.d !== log.d);
  all.push({ d: log.d, n: log.t.length, ...p });
  all.sort((a, b) => (a.d < b.d ? 1 : -1));
  await store.put(k, all.slice(0, KEEP));
  return true;
}
export function diaryPage(all, score) {
  const L = [["D", Math.min(SHOW, all.length)]];
  for (const e of all.slice(0, SHOW)) {
    const open = score >= LOCK, sec = e.x ? wrap(e.x, WIDE) : [];
    const main = [];
    for (const para of e.t.split("\n")) { if (main.length) main.push(""); main.push(...wrap(para, WIDE)); }
    let ls = main.slice();
    const need = sec.length ? sec.length + 1 : 0;
    while (ls.length + need > ROWS && ls.includes("")) ls.splice(ls.lastIndexOf(""), 1);   // 放不下先拿掉空行
    if (ls.length + need > ROWS) ls = ls.slice(0, ROWS - need);
    L.push(["e", mdw(e.d), e.m, MOODS[e.m] || 0, sec.length && !open ? LOCK : 0]);
    for (const x of ls) L.push(["l", x]);
    if (sec.length) { if (ls.length + need <= ROWS) L.push(["l", ""]); for (const x of sec) L.push(open ? ["y", x] : ["x", Math.min(204, uw(x))]); }   // 沒解鎖：只送寬度，不送字
  }
  return L.map((f) => f.join("\t")).join("\n") + "\n";
}
export async function diaryRun(c, store, id, io, ask, base, score) {
  let all = (await store.get("diary:" + id)) || [];
  if (c.op === "read") {
    const e = all[c.i];
    if (!e) { await io.say("[思考]那篇不見了。"); return "那篇不見了。"; }
    for (const x of (`[平常]${mdw(e.d).split(" ")[0]}。` + e.t.replace(/\n/g, "") + (e.x && score < LOCK ? "後面不念。" : e.x || "")).match(/[^。！？!?…]+[。！？!?…]*/g) || []) await io.say(x);
    return `（念了 ${md(e.d)} 的日記給他聽）`;
  }
  const log = await store.get("dlog:" + id), had = log && all.find((e) => e.d === log.d);
  if (log && log.t.length >= 2 && (!had || log.t.length - had.n >= 4)) {
    await io.text("等我一下，還在寫。\n");
    if (await diaryWrite(store, id, log, ask, base).catch((e) => (console.log("diary failed", String(e.message || e)), false))) all = await store.get("diary:" + id);
  }
  if (!all.length) { await io.say("[冷淡]還沒有東西可以寫。先跟我多講幾句。"); return "還沒有東西可以寫。"; }
  const t = score >= LOCK ? "[平常]拿去。看完要還我。" : "[冷淡]只能看一點點。黑掉的不要問。";
  await io.say(t); await io.page(diaryPage(all, score));
  return t.slice(4);
}
