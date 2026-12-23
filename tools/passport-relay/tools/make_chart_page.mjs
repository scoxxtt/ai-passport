// 把 web/chartcalc.js 合進 web/chart.src.html，產生 web/chart.html（伺服器直接送出這一份）。
// 改了那兩個檔就在 tools/passport-relay 資料夾跑：node tools/make_chart_page.mjs
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const web = path.join(path.dirname(fileURLToPath(import.meta.url)), "..", "web");
const read = (f) => fs.readFileSync(path.join(web, f), "utf8").replace(/\r\n/g, "\n");
const calc = read("chartcalc.js"), src = read("chart.src.html"), MARK = "/*__CHARTCALC__*/", DOC = "<!DOCTYPE html>";
if (/<\/script/i.test(calc)) throw new Error("chartcalc.js 裡不能出現 </script");
if (src.split(MARK).length !== 2) throw new Error("chart.src.html 裡要剛好有一個 " + MARK);
if (!src.startsWith(DOC)) throw new Error("chart.src.html 要用 " + DOC + " 開頭");
// 說明註解放在 DOCTYPE 後面，放前面瀏覽器會進相容模式
const out = src.replace(DOC, () => DOC + "\n<!-- 由 tools/make_chart_page.mjs 從 chart.src.html 和 chartcalc.js 產生，請勿手改 -->").replace(MARK, () => "\n" + calc);
fs.writeFileSync(path.join(web, "chart.html"), out);
console.log("寫好了 web/chart.html：" + (Buffer.byteLength(out) / 1024).toFixed(1) + " KB");
