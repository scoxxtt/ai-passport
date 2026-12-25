// v45：工牌 ↔ 電腦。語音輸入（講的話變成字，打進電腦游標所在的輸入框）、呼叫器（Claude Code 在等你、做完了）。
// 電腦上跑 tools/pclink/pc_link.ps1，用常開連線連進工牌的房間；這條連線會休眠，閒著不吃免費額度。
const te = new TextEncoder();
export const sha = async (t) => [...new Uint8Array(await crypto.subtle.digest("SHA-256", te.encode(t)))].map((b) => b.toString(16).padStart(2, "0")).join("");
const HEX = /^[0-9a-f]{64}$/;
const clip = (s, n) => [...String(s || "").replace(/[\u0000-\u001f\u007f]+/g, " ").trim()].slice(0, n).join("");
const NOTICE_MS = 30 * 60 * 1000;

export const pcCmd = (q) => /^(幫我|請)?(打開|開啟|進入|切換到?|切到|換成|開|用)?(語音|電腦)?(輸入|打字)(模式|法)$/.test(String(q || "").replace(/[\s，。！!？?、]/g, ""));

// 工牌的鑰匙：第一次帶鑰匙來就記住（只存雜湊），之後沒帶或不對的一律不理。還沒有鑰匙的舊韌體照舊能用
export async function keyOk(state, key) {
  const old = await state.storage.get("bkey");
  if (!HEX.test(key || "")) return !old;
  const h = await sha(key);
  if (!old) { await state.storage.put("bkey", h); return true; }
  return old === h;
}

export class PcLink {
  constructor(state) { this.state = state; this.wait = new Map(); this.seq = 0; }
  get on() { return !!this.state.getWebSockets; }
  socks(tag) { return this.on ? this.state.getWebSockets(tag) : []; }
  async auto() { return (await this.state.storage.get("autosend")) === 1; }
  async pager() { return (await this.state.storage.get("pager")) === 1; }
  async list() { return (await this.state.storage.get("pcs")) || []; }
  async web(op, o) {
    let L = await this.list();
    if (op === "add") {
      if (!HEX.test(o.h || "")) return { error: "bad" };
      L = [...L.filter((x) => x.h !== o.h), { h: o.h, n: clip(o.n, 24) || "電腦", t: Date.now() }].slice(-5);
      await this.state.storage.put("pcs", L);
      await this.tellBadge();
    } else if (op === "del") {
      L = L.filter((x) => x.h.slice(0, 12) !== o.h);
      await this.state.storage.put("pcs", L);
      for (const ws of this.socks("pc")) if ((ws.deserializeAttachment() || {}).h?.slice(0, 12) === o.h) try { ws.close(4001, "removed"); } catch (e) { /* 已經斷了 */ }
      await this.tellBadge();
    } else if (op === "rekey") await this.state.storage.delete("bkey");
    else if (op === "auto") await this.state.storage.put("autosend", o.on ? 1 : 0);   // v47 講完直接送出（預設關，只在 Claude 的視窗）
    else if (op === "pager") {   // v46 呼叫器開關（預設關）。語音輸入不受影響
      await this.state.storage.put("pager", o.on ? 1 : 0);
      if (!o.on) await this.state.storage.delete("notice");
      await this.tellBadge();
    }
    const up = this.socks("pc").map((ws) => (ws.deserializeAttachment() || {}).h);
    return { auto: await this.auto(), pager: await this.pager(), pcs: L.map((x) => ({ h: x.h.slice(0, 12), n: x.n, on: up.includes(x.h) })) };
  }
  async accept(request) {
    if (request.headers.get("upgrade") !== "websocket") return new Response("Expected WebSocket\n", { status: 426 });
    const h = await sha((request.headers.get("authorization") || "").replace(/^Bearer /, ""));
    const pc = (await this.list()).find((x) => x.h === h);
    if (!pc) return new Response("not linked\n", { status: 401 });
    for (const ws of this.socks("pc")) if ((ws.deserializeAttachment() || {}).h === h) try { ws.close(4000, "replaced"); } catch (e) { /* 已經斷了 */ }
    const [client, server] = Object.values(new WebSocketPair());
    this.state.acceptWebSocket(server, ["pc"]);
    server.serializeAttachment({ pc: 1, h, n: pc.n });
    return new Response(null, { status: 101, webSocket: client });
  }
  // 工牌：0＝有電腦要通知（螢幕關了也保持連線）、1＝現在就有事、x＝沒有電腦
  async flag() {
    if (!(await this.pager()) || !(await this.list()).length) return "x";
    return (await this.notices()).length ? "1" : "0";
  }
  async tellBadge(ws) {
    const f = await this.flag();
    for (const b of ws ? [ws] : this.socks("badge")) try { b.send(new Uint8Array([0, 78, f.charCodeAt(0)])); } catch (e) { /* 已經斷了 */ }
  }
  async notices() { return ((await this.state.storage.get("notice")) || []).filter((x) => Date.now() - x.t < NOTICE_MS); }
  async onPc(ws, data) {
    let m;
    try { m = JSON.parse(data); } catch (e) { return; }
    const a = ws.deserializeAttachment() || {};
    if (m.id && this.wait.has(m.id)) { this.wait.get(m.id)(ws, m); return; }
    if (m.t === "notice" && /^(ask|done)$/.test(m.k)) {
      if (!(await this.pager())) return;
      const sid = clip(m.sid, 40), L = (await this.notices()).filter((x) => x.sid !== sid);
      L.push({ k: m.k, d: clip(m.d, 24) || a.n, s: clip(m.s, 40), n: a.n, sid, t: Date.now() });
      await this.state.storage.put("notice", L.slice(-5));
      await this.tellBadge();
    } else if (m.t === "clear") {
      const L = await this.notices(), K = L.filter((x) => x.sid !== clip(m.sid, 40));
      if (K.length !== L.length) await this.state.storage.put("notice", K);
    }
  }
  // 送給電腦、等它回話
  ask(socks, m, ms, all) {
    const id = `${Date.now().toString(36)}-${++this.seq}`, got = [];
    return new Promise((res) => {
      const end = () => { clearTimeout(tm); this.wait.delete(id); res(got); };
      const tm = setTimeout(end, ms);
      this.wait.set(id, (ws, r) => { got.push([ws, r]); if (!all || got.length >= socks.length) end(); });
      let n = 0;
      for (const ws of socks) try { ws.send(JSON.stringify({ ...m, id })); n++; } catch (e) { /* 已經斷了 */ }
      if (!n) end();
    });
  }
  async pick() {   // 兩台都開著：用最近有人在動的那台
    const L = this.socks("pc");
    if (L.length < 2) return L[0] || null;
    const r = (await this.ask(L, { t: "idle" }, 700, true)).sort((a, b) => (a[1].ms ?? 1e12) - (b[1].ms ?? 1e12));
    return r.length ? r[0][0] : L[L.length - 1];
  }
  async openPage() {
    const L = await this.list(), ws = await this.pick();
    if (!L.length) return { t: "[思考]還沒有電腦可以輸入。先在電腦上裝好小程式，再連一次。" };
    if (!ws) return { t: "[思考]電腦那邊沒有回應。看一下是不是關機了，或小程式沒開。" };
    return { t: "[平常]好，你講，我幫你打。", page: `W\t${(ws.deserializeAttachment() || {}).n || "電腦"}\n` };
  }
  // 語音輸入這一輪。hear() 回傳聽到的字；回傳給工牌看的「狀態\n內容」
  async type(hear, cancelled) {
    const ws = await this.pick();
    if (!ws) return "電腦沒有連上\n";
    const s = clip(await hear(), 1000);
    if (!s) return "沒聽清楚，再說一次\n";
    if (cancelled()) return "";
    const r = (await this.ask([ws], { t: "type", s, auto: (await this.auto()) ? 1 : 0 }, 7000))[0];
    if (!r) return "電腦沒有回應\n" + s;
    if (!r[1].ok) return clip(r[1].why, 24) + "\n" + s;
    this.last = ws;
    return (r[1].sent ? "已送出" : r[1].why ? clip(r[1].why, 24) : "已輸入，短按確認送出") + "\n" + s;
  }
  async enter() {
    const ws = this.last && this.socks("pc").includes(this.last) ? this.last : await this.pick();
    if (!ws) return "電腦沒有連上\n";
    const r = (await this.ask([ws], { t: "enter" }, 4000))[0];
    return !r ? "電腦沒有回應\n" : r[1].ok ? "送出了\n" : clip(r[1].why, 24) + "\n";
  }
  // 呼叫器：她要說的話、要顯示的字。拿走就清掉
  async takeNotice() {
    const L = await this.notices();
    await this.state.storage.delete("notice");
    if (!L.length) return null;
    const one = (x) => (x.k === "ask" ? `${x.d}在等你按。` : `${x.d}好了，自己去看。`);
    const say = L.length === 1 ? (L[0].k === "ask" ? "[冷淡]喂，" : "[平常]") + one(L[0]) : `[冷淡]喂，有 ${L.length} 個在叫你。`;
    const show = L.map((x) => (L.length > 1 ? "\n" + one(x) : "") + `\n${x.n}${x.s ? "：「" + x.s + "」" : ""}`).join("");
    return { say, show };
  }
}

export const PC_HTML = `<!doctype html><html lang="zh-Hant"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>晞亞｜連接電腦</title>
<style>body{margin:0;background:#050810;color:#e8f6ff;font:16px/1.7 system-ui,"Noto Sans TC",sans-serif}main{max-width:440px;margin:0 auto;padding:28px 18px}h1{font-size:20px;color:#00f0ff;margin:0 0 14px}
button,input{font:inherit;border:0;padding:11px 18px}button{background:#00f0ff;color:#050810;font-weight:700;cursor:pointer}button.s{background:#18232f;color:#9fb4c4;padding:6px 12px;font-weight:400}input{background:#0d141d;color:#fff;width:100%;box-sizing:border-box;margin-bottom:10px;border-left:2px solid #00f0ff}
.c{background:#0d141d;border-left:2px solid #00f0ff;padding:14px;margin:0 0 16px}.r{display:flex;justify-content:space-between;align-items:center;gap:10px;padding:8px 0;border-bottom:1px solid #18232f}small{color:#8298a8}a{color:#00f0ff}</style>
<main><h1>連接電腦</h1><div id="login" hidden><p>先輸入網頁的密碼。</p><input id="pw" type="password" autocomplete="current-password" aria-label="網頁密碼"><button id="go">登入</button></div>
<div id="new" class="c" hidden><b id="nm"></b><br>這台電腦要接上工牌：你對工牌講的話，會打進這台電腦。<br><small>只有你剛剛自己在這台電腦上執行安裝，才按連接。</small><p style="margin:12px 0 0"><button id="add">連接這台電腦</button></p></div>
<p id="msg"></p><div id="list"></div><div class="r" id="ag" hidden><span>講完直接送出：<b id="at"></b><br><small>只在 Claude 的視窗。別的程式一律要短按確認才送出。</small></span><button class="s" id="ab"></button></div><div class="r" id="pg" hidden><span>呼叫器：<b id="pt"></b><br><small>Claude Code 在等你、做完了，工牌會出聲叫你。語音輸入不受影響。</small></span><button class="s" id="pb"></button></div><p><small>工牌整個清空過、連不上伺服器時才需要：</small> <button class="s" id="rk">重新認工牌</button></p><p><a href="/web">回去找晞亞</a></p></main>
<script>const $=(i)=>document.getElementById(i),P=new URLSearchParams(location.hash.slice(1)),H=/^[0-9a-f]{64}$/.test(P.get("h")||"")?P.get("h"):"",N=(P.get("n")||"電腦").slice(0,24);
const api=async(op,o)=>{const r=await fetch("/web/pc/"+op,{method:"POST",credentials:"same-origin",headers:{"content-type":"application/json"},body:JSON.stringify(o||{})});if(r.status===401){$("login").hidden=false;$("new").hidden=true;throw 0}return r.json()};
let PG=false,AU=false;const show=(j,done)=>{$("login").hidden=true;AU=!!j.auto;$("at").textContent=AU?"開":"關";$("ab").textContent=AU?"關掉":"打開";PG=!!j.pager;$("ag").hidden=$("pg").hidden=!(j.pcs||[]).length;$("pt").textContent=PG?"開":"關";$("pb").textContent=PG?"關掉":"打開";$("nm").textContent=N;$("new").hidden=!H||done||(j.pcs||[]).some(x=>x.h===H.slice(0,12));$("list").replaceChildren(...(j.pcs||[]).map(x=>{const d=document.createElement("div");d.className="r";const t=document.createElement("span");t.textContent=x.n+(x.on?"（連線中）":"（沒連線）");const b=document.createElement("button");b.className="s";b.textContent="移除";b.onclick=()=>api("del",{h:x.h}).then(show).catch(()=>{});d.append(t,b);return d}))};
$("go").onclick=async()=>{const r=await fetch("/web/login",{method:"POST",credentials:"same-origin",headers:{"content-type":"application/json"},body:JSON.stringify({pw:$("pw").value})});$("pw").value="";if(r.ok){$("msg").textContent="";load()}else $("msg").textContent="密碼不對。"};
$("add").onclick=()=>api("add",{h:H,n:N}).then(j=>{show(j,true);$("msg").textContent="接好了，可以關掉這一頁。";setTimeout(load,6000)}).catch(()=>{});
$("ab").onclick=()=>api("auto",{on:!AU}).then(j=>{show(j);$("msg").textContent=j.auto?"以後在 Claude 講完就直接送出。":"以後要短按確認才送出。"}).catch(()=>{});
$("pb").onclick=()=>api("pager",{on:!PG}).then(j=>{show(j);$("msg").textContent=j.pager?"打開了，跟工牌說一句話就會生效。":"關掉了，工牌不會再叫你。"}).catch(()=>{});
$("rk").onclick=()=>api("rekey").then(()=>{$("msg").textContent="好了，工牌下一次連線就會重新認。"}).catch(()=>{});
const load=()=>api("list").then(j=>show(j)).catch(()=>{});load();</script></html>`;
