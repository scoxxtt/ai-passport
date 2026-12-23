// 把 web/chartcalc.js、web/chartread.js 合進 web/chart.src.html，產生 web/chart.html（伺服器直接送出這一份）。
// 改了這幾個檔就在 tools/passport-relay 資料夾跑：node tools/make_chart_page.mjs
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const web = path.join(path.dirname(fileURLToPath(import.meta.url)), "..", "web");
const read = (f) => fs.readFileSync(path.join(web, f), "utf8").replace(/\r\n/g, "\n");
const calc = read("chartcalc.js"), words = read("chartread.js"), src = read("chart.src.html"), MARK = "/*__CHARTCALC__*/", MARK2 = "/*__CHARTREAD__*/", DOC = "<!DOCTYPE html>";
if (/<\/script/i.test(calc + words)) throw new Error("chartcalc.js、chartread.js 裡不能出現 </script");
for (const m of [MARK, MARK2]) if (src.split(m).length !== 2) throw new Error("chart.src.html 裡要剛好有一個 " + m);
if (!src.startsWith(DOC)) throw new Error("chart.src.html 要用 " + DOC + " 開頭");
// 說明註解放在 DOCTYPE 後面，放前面瀏覽器會進相容模式
const out = src.replace(DOC, () => DOC + "\n<!-- 由 tools/make_chart_page.mjs 從 chart.src.html、chartcalc.js、chartread.js 產生，請勿手改 -->").replace(MARK, () => "\n" + calc).replace(MARK2, () => "\n" + words);
fs.writeFileSync(path.join(web, "chart.html"), out);
console.log("寫好了 web/chart.html：" + (Buffer.byteLength(out) / 1024).toFixed(1) + " KB");
