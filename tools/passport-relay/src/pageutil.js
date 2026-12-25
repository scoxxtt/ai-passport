// v41：工牌整頁畫面共用的小工具（Podcast、日記）
// 字寬：中文 12、英數 7（寧可算寬一點，畫面上不會超出去）
export const uw = (s) => [...String(s)].reduce((n, c) => n + (c.charCodeAt(0) > 0xff ? 12 : 7), 0);
export function cut(s, px) {
  if (uw(s) <= px) return s;
  let o = "", n = 12;
  for (const c of s) { const w = uw(c); if (n + w > px) break; o += c; n += w; }
  return o.trimEnd() + "…";
}
// 去掉工牌字型沒有的表情符號、控制字元；tab 和換行是欄位分隔，不能留
export const clean = (s) => String(s == null ? "" : s).normalize("NFC").replace(/[\p{Extended_Pictographic}\u{1F1E6}-\u{1F1FF}\u{E0000}-\u{E007F}\uFE0F\u200B-\u200F\u20E3]/gu, "").replace(/[\t\r\n]+/g, " ").replace(/ {2,}/g, " ").trim();
export function wrap(s, px) {
  const out = [];
  for (const para of String(s).split("\n")) {
    let ln = "", w = 0;
    for (const t of para.match(/[A-Za-z0-9'.-]+|./gu) || []) {   // 英文單字不拆開
      const k = uw(t);
      if (w + k > px && ln && !/^[，。！？、；：」』）…]$/.test(t)) { out.push(ln.trimEnd()); ln = ""; w = 0; if (t === " ") continue; }
      ln += t; w += k;
    }
    out.push(ln.trimEnd());
  }
  return out;
}
const DN = "日一二三四五六";
export const tw = (ms) => new Date(ms + 8 * 3600000).toISOString().slice(0, 10);
export const md = (day) => +day.slice(5, 7) + "/" + +day.slice(8, 10);
export const mdw = (day) => md(day) + " " + DN[new Date(day + "T00:00:00Z").getUTCDay()];
export const pick = (a) => a[Math.floor(Math.random() * a.length)];
