// 劇情燒機測試的題目和預期答案（故意編碼過，免得看到劇透）。內容由 storytest.js 解開使用。
const SCRIPT = [
  "IRdWMTsZCdG1m0gxDXArN1gSAfhKVhFqahNAgdLYG1Z06K2UzPKh6AdUOCQv1raR/stTFFJ9MHl4Omtgk9fuvcS42JOTDRsreQdb",
  "UDUBdLn8l/jLDlBMMmuOk9wkRkSTv7LkEhVqNHtbFSE5KpXUIEZxRkd0LlW+h+v6scis5KpLDS4IaWdxTjUERw5cLXoaQ1K81xqC",
  "3vur39PGq+ZHQS/4g+qMgLT8bRslbntPGlgpWJnDwvi0lP7ujLkKZgVsRGPJsbcOSwwxcsiUua3BNkkKUfSQh9+redP8kZmmXFhg",
  "ambFiK69/JyUbFd017Kqrcag1t+q/VZuKwcgEFV3bunbmoLuwrWh5OUSUDccKTUwVXsKQ1NfIjdPEUy5u2obXy/6mIv/+/pDD2I8",
  "fArei8b7V3kueB/ZzPaip1cMY/ituNOgpo6EkuT5lNWQ//lbV5fx34zrxr7xfxRcQnIyCmsqCM+UiPC2rRYgKjDJybbxPHxFNVZE",
  "U0N7KG8CRyphypqIeRxuUAAYfZPhnsjrzuHFt8kFDnNSOlEOUzkEgYKPNydUTyI6Z4ceXGM2N3Dx8vxGEGkkexcYOj76fSpyMW8T",
  "HApy0byfxcrJjdux5BhFWms+OXhVDxiD9In5pMqGooHxRQQsd0qJke2+5gJce7fcvZ2irjLSwaSgYWVHvqhfRhWi85XFmchngI7Q",
  "rvvWlYGqqEiXzrDswMOHlpsAQT0oRS1TM3ktqIv36P3Cm/P3slkRWxJhT3b2pLwDXDEqB8WhoHuLh4a7KSwxXGAuRERPP2dYEk0r",
  "IN7eHDx7Rhc+YH2KyoWap6207eyNCm10PjNlB31tYvzLpInqwKy+9BExSiAEUhQkamDWjs/qt+7jje72EUx8KhwnUwoqdZaD/pWG",
  "1JmJ7exsFHRMMWtFPXFvn8rGs6Ok2Ju2+B02vK7T1pmz6A6L8tqyks9Oa3bPl9C/8piRgad82K/JiZdVBSNiP5CN5uLikIWv+7Ya",
  "HWBkeIGsn/unfVopBmpAA2AJ+Mbv57y6iZPL51cGZi18DRIDELtLW1I5Og9BBzcnzZwrU3ZNKkf8+QlZdGw5DEFaNysPYwGwt9jF",
  "vau+WgVmegzLt+GiJTdPX1VIEHGpv09LVeGb9EBeIDvH11dLd0wICCRyvwdNKXZdED4vI8URdj1rakk9IS+Kw5dydgBbLGTLl4ms",
  "/t2Mnq61XTpdp4LtjNbFL7iCpA==",
].join("");
//
// 劇情模式燒機測試（badge_test.py --story）：電腦先叫 /storytest 開啟，之後這台工牌在開發者模式下的每一題，
// 伺服器都不聽錄音，改用上面這份題目，用另外一份「測試用」劇情進度和對話記憶回答（真的進度和好感度不會動，
// 好感度只讀）。工牌螢幕只顯示「劇情測試 第 N 題：對／錯，模式對／錯」，不顯示題目、她的回答和劇情。
// 判斷：回答開頭的劇情標籤要在預期的那幾個裡面，回答完的模式（一般／劇情）要跟預期一樣。
// 給 Claude 看的細節（她實際給的標籤、模式、回答開頭）編碼後放在除錯資訊的 d= 後面。
import { Buffer } from "node:buffer";

let items = null;
export function testItems() {
  if (items) return items;
  const key = Buffer.from("zang-bench-0811");
  const b = Buffer.from(SCRIPT, "base64");
  for (let i = 0; i < b.length; i++) b[i] = b[i] ^ key[i % key.length] ^ (i * 13 & 255);
  items = JSON.parse(b.toString("utf8"));
  return items;
}

export const TEST_MINUTES = 30;   // 開啟後最多維持多久（電腦沒叫關掉也會自己停）

// 回答完：對不對、模式對不對、給 Claude 的編碼細節
export function testJudge(item, verdict, mode, answer) {
  const v = verdict || "";
  // k：回答裡一定要有其中一個詞（基本資料題用：答案要對）
  const ok = Object.prototype.hasOwnProperty.call(item.a, v) && (!item.k || item.k.some((w) => String(answer || "").includes(w)));
  const want = ok ? item.a[v] : Object.values(item.a)[0];
  const modeOk = mode === want;
  const raw = Buffer.from(`${v || "-"}|${mode}|${String(answer || "").replace(/\s+/g, " ").trim()}`).subarray(0, 81);
  const key = Buffer.from("zang-log");
  const d = Buffer.alloc(raw.length);
  for (let i = 0; i < raw.length; i++) d[i] = raw[i] ^ key[i % key.length];
  return { ok, modeOk, d: d.toString("base64") };
}
